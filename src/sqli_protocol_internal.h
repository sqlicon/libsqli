#ifndef SQLI_PROTOCOL_INTERNAL_H
#define SQLI_PROTOCOL_INTERNAL_H

#include "sqli_internal.h"

bool sqli_protocol_has_buffered_data(sqli_conn_t *conn, int fd);
sqli_status sqli_conn_read_exact(sqli_conn_t *conn, int fd, uint8_t *buf, size_t count);
sqli_status sqli_conn_drain_done(sqli_conn_t *conn, int fd, bool *saw_eot);
sqli_status sqli_send_stmt_close_cursor(sqli_conn_t *conn, int stmt_id);
void sqli_stmt_close_release(sqli_conn_t *conn, int stmt_id);
int64_t sqli_decode_ifx_int8(const uint8_t *buf, bool *is_null);
sqli_status sqli_fetchblob_materialize(sqli_result_t *result, size_t col_index,
                                       uint8_t **blob_buf, size_t *blob_len);
sqli_status sqli_receive_lob_read(sqli_conn_t *conn, uint8_t *out, size_t capacity,
                                  size_t *bytes_read);
bool sqli_is_lob_like_type(uint8_t type);
bool sqli_is_legacy_lob_type(uint8_t type);

#endif
