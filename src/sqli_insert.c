#include "libsqli/sqli.h"
#include "sqli_internal.h"
#include "sqli_descriptor_internal.h"
#include "sqli_tcp.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum { insert_statement_type = 6, putinsert_opcode = 17,
       maximum_buffer_bytes = 16 * 1024 * 1024, put_header_capacity = 12,
       put_header_prefix_size = 6 };

struct sqli_insert_cursor {
    sqli_stmt_t *statement;
    uint8_t *buffer;
    size_t capacity;
    size_t row_size;
    size_t rows;
    bool failed;
};

static bool cursor_ready(const sqli_insert_cursor_t *cursor)
{
    if (cursor == NULL || cursor->failed || cursor->statement == NULL)
        return false;
    const sqli_stmt_t *stmt = cursor->statement;
    return stmt->conn != NULL && stmt->conn->state == SQLI_CONN_READY &&
        !(atomic_load(&stmt->conn->lifecycle) & SQLI_CONN_DISCARDED) &&
        stmt->conn->commit_epoch == stmt->result.commit_epoch &&
        stmt->conn->rollback_epoch == stmt->result.rollback_epoch;
}

sqli_status sqli_insert_cursor_open(sqli_conn_t *conn, const char *sql,
                                    size_t buffer_bytes, sqli_insert_cursor_t **out)
{
    if (conn == NULL || sql == NULL || out == NULL || buffer_bytes == 0)
        return SQLI_INVALID_ARGUMENT;
    if (buffer_bytes > maximum_buffer_bytes)
        return SQLI_LIMIT_EXCEEDED;
    sqli_insert_cursor_t *cursor = calloc(1, sizeof(*cursor));
    if (cursor == NULL) return SQLI_ALLOC_FAIL;
    sqli_status rc = sqli_prepare(conn, sql, NULL, &cursor->statement);
    if (rc != SQLI_OK) goto cleanup;
    sqli_stmt_t *stmt = cursor->statement;
    if (stmt->result.statement_type != insert_statement_type ||
        stmt->result.descriptor == NULL || stmt->param_count <= 0 ||
        stmt->param_count != stmt->result.column_count) {
        rc = SQLI_UNSUPPORTED;
        goto cleanup;
    }
    cursor->row_size = stmt->result.descriptor->info.tuple_size;
    if (cursor->row_size == 0 || cursor->row_size > INT16_MAX || cursor->row_size > buffer_bytes) {
        rc = SQLI_LIMIT_EXCEEDED;
        goto cleanup;
    }
    for (int i = 0; i < stmt->param_count; ++i) {
        const sqli_column_info *column = &stmt->result.columns[i];
        if (column->type != SQLI_TYPE_INT && column->type != SQLI_TYPE_SMALLINT &&
            column->type != SQLI_TYPE_CHAR) {
            rc = SQLI_UNSUPPORTED;
            goto cleanup;
        }
        if (column->col_start_pos > cursor->row_size ||
            column->encoded_length > cursor->row_size - column->col_start_pos ||
            column->encoded_length == 0 ||
            (column->type == SQLI_TYPE_INT && column->encoded_length != 4) ||
            (column->type == SQLI_TYPE_SMALLINT && column->encoded_length != 2)) {
            rc = SQLI_PROTO_ERROR;
            goto cleanup;
        }
    }
    cursor->buffer = malloc(buffer_bytes);
    if (cursor->buffer == NULL) { rc = SQLI_ALLOC_FAIL; goto cleanup; }
    cursor->capacity = buffer_bytes;
    rc = sqli_autobegin(conn, insert_statement_type);
    if (rc != SQLI_OK) goto cleanup;
    rc = sqli_send_open(stmt->socket_fd, stmt->stmt_id,
                        SQLI_CURSOR_FORWARD_ONLY, SQLI_CURSOR_CLOSE_AT_COMMIT);
    if (rc != SQLI_OK) {
        sqli_status disposal = sqli_conn_discard(conn);
        if (disposal != SQLI_OK) rc = disposal;
        goto cleanup;
    }
    sqli_result_t response = {.owner_conn = conn, .require_eot = true};
    rc = sqli_receive_dispatch(stmt->socket_fd, &response, conn);
    bool synchronized = response.saw_eot;
    sqli_result_cleanup(&response);
    if (!synchronized) {
        sqli_status disposal = sqli_conn_discard(conn);
        rc = disposal == SQLI_OK ? (rc == SQLI_OK ? SQLI_PROTO_ERROR : rc) : disposal;
    }
    if (rc != SQLI_OK) goto cleanup;
    stmt->insert_cursor = true;
    stmt->cursor_open = true;
    stmt->result.commit_epoch = conn->commit_epoch;
    stmt->result.rollback_epoch = conn->rollback_epoch;
    *out = cursor;
    return SQLI_OK;
cleanup:
    sqli_insert_cursor_destroy(cursor);
    return rc;
}

sqli_stmt_t *sqli_insert_cursor_statement(sqli_insert_cursor_t *cursor)
{
    return cursor_ready(cursor) ? cursor->statement : NULL;
}

static sqli_status encode_column(sqli_conn_t *conn, const sqli_column_info *column,
                                 const sqli_bound_param *parameter, uint8_t *out)
{
    size_t width = column->encoded_length;
    if (column->type == SQLI_TYPE_CHAR) {
        memset(out, ' ', width);
        if (parameter->is_null) { out[0] = 0; return SQLI_OK; }
        if (parameter->type != SQLI_BIND_STRING || parameter->sval == NULL)
            return SQLI_TYPE_MISMATCH;
        uint8_t *encoded = NULL;
        size_t length = 0;
        sqli_status rc = sqli_conn_encode_client_to_db(conn, parameter->sval, &encoded, &length);
        if (rc != SQLI_OK) return rc;
        if (length != 0 && encoded == NULL) rc = SQLI_ALLOC_FAIL;
        else if (length > width) rc = SQLI_OUT_OF_RANGE;
        else if (length != 0) memcpy(out, encoded, length);
        free(encoded);
        return rc;
    }
    if (!parameter->is_null && parameter->type != SQLI_BIND_INT)
        return SQLI_TYPE_MISMATCH;
    int32_t value = parameter->value.ival;
    if (width == 2) {
        if (!parameter->is_null && (value <= INT16_MIN || value > INT16_MAX))
            return SQLI_OUT_OF_RANGE;
        uint16_t bits = parameter->is_null ? UINT16_C(0x8000) : (uint16_t)value;
        out[0] = (uint8_t)(bits >> 8); out[1] = (uint8_t)bits;
    } else {
        if (!parameter->is_null && value == INT32_MIN) return SQLI_OUT_OF_RANGE;
        uint32_t bits = parameter->is_null ? UINT32_C(0x80000000) : (uint32_t)value;
        out[0] = (uint8_t)(bits >> 24); out[1] = (uint8_t)(bits >> 16);
        out[2] = (uint8_t)(bits >> 8); out[3] = (uint8_t)bits;
    }
    return SQLI_OK;
}

sqli_status sqli_insert_cursor_put(sqli_insert_cursor_t *cursor)
{
    if (!cursor_ready(cursor)) return SQLI_INVALID_STATE;
    if (cursor->rows >= INT16_MAX || cursor->rows >= cursor->capacity / cursor->row_size)
        return SQLI_LIMIT_EXCEEDED;
    sqli_stmt_t *stmt = cursor->statement;
    uint8_t *row = cursor->buffer + cursor->rows * cursor->row_size;
    memset(row, 0, cursor->row_size);
    for (int i = 0; i < stmt->param_count; ++i) {
        sqli_status rc = encode_column(stmt->conn, &stmt->result.columns[i], &stmt->params[i],
                                       row + stmt->result.columns[i].col_start_pos);
        if (rc != SQLI_OK) return rc;
    }
    ++cursor->rows;
    return SQLI_OK;
}

sqli_status sqli_insert_cursor_flush(sqli_insert_cursor_t *cursor, sqli_insert_flush_result *out)
{
    if (out == NULL) return SQLI_INVALID_ARGUMENT;
    if (!cursor_ready(cursor)) return SQLI_INVALID_STATE;
    sqli_insert_flush_result summary = {.submitted = cursor->rows, .rows_known = true};
    if (cursor->rows == 0) { *out = summary; return SQLI_OK; }
    sqli_stmt_t *stmt = cursor->statement;
    uint16_t id = (uint16_t)stmt->stmt_id;
    uint16_t size = (uint16_t)cursor->row_size;
    uint16_t count = (uint16_t)cursor->rows;
    uint8_t header[put_header_capacity] = {0, SQLI_SQ_ID, (uint8_t)(id >> 8), (uint8_t)id,
        0, putinsert_opcode};
    size_t header_size = put_header_prefix_size;
    if (!stmt->conn->caps.narrow_tuple) {
        header[header_size++] = 0;
        header[header_size++] = 0;
    }
    header[header_size++] = (uint8_t)(size >> 8);
    header[header_size++] = (uint8_t)size;
    header[header_size++] = (uint8_t)(count >> 8);
    header[header_size++] = (uint8_t)count;
    size_t bytes = cursor->rows * cursor->row_size;
    clear_error(stmt->conn);
    set_error_context(stmt->conn, "insert/flush", putinsert_opcode);
    cursor->rows = 0; /* A submitted batch is never implicitly retried. */
    sqli_status rc = SQLI_IO_ERROR;
    if (sqli_tcp_send(stmt->socket_fd, header, header_size) != (ssize_t)header_size ||
        sqli_tcp_send(stmt->socket_fd, cursor->buffer, bytes) != (ssize_t)bytes)
        goto uncertain;
    if ((bytes & 1u) != 0) {
        const uint8_t padding = 0;
        if (sqli_tcp_send(stmt->socket_fd, &padding, 1) != 1) goto uncertain;
    }
    rc = sqli_send_eot(stmt->socket_fd);
    if (rc != SQLI_OK) goto uncertain;
    sqli_result_t response = {.owner_conn = stmt->conn, .require_eot = true};
    rc = sqli_receive_dispatch(stmt->socket_fd, &response, stmt->conn);
    summary.rows_known = response.saw_done || response.saw_insert_error;
    summary.rows_inserted = response.rows_affected;
    bool synchronized = response.saw_eot;
    sqli_result_cleanup(&response);
    if (!synchronized || (summary.rows_known &&
        (summary.rows_inserted < 0 || (uint64_t)summary.rows_inserted > summary.submitted)))
        goto uncertain;
    if (rc == SQLI_OK && !summary.rows_known) rc = SQLI_PROTO_ERROR;
    cursor->failed = rc != SQLI_OK;
    *out = summary;
    return rc;
uncertain:
    summary.rows_known = false;
    cursor->failed = true;
    sqli_status disposal = sqli_conn_discard(stmt->conn);
    *out = summary;
    return disposal == SQLI_OK ? (rc == SQLI_OK ? SQLI_PROTO_ERROR : rc) : disposal;
}

void sqli_insert_cursor_destroy(sqli_insert_cursor_t *cursor)
{
    if (cursor == NULL) return;
    sqli_stmt_destroy(cursor->statement);
    free(cursor->buffer);
    free(cursor);
}
