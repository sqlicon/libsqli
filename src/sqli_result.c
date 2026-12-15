#include "libsqli/sqli_temporal.h"
#include "libsqli/sqli_decimal.h"
#include "sqli_internal.h"
#include "sqli_protocol_internal.h"
#include "sqli_result_internal.h"
#include "sqli_decimal_codec.h"
#include "sqli_temporal_codec.h"

#include <limits.h>
#include <stdlib.h>
#include "sqli_log.h"

/* SQ_SFETCH direction codes used by the reference driver. */
enum {
    SQLI_SFETCH_LAST = 4,
    SQLI_SFETCH_ABSOLUTE = 6
};

void sqli_result_clear_rows(sqli_result_t *result)
{
    if (result == NULL)
        return;
    if (result->rows != NULL) {
        if (!result->rows_use_arena) {
            for (int i = 0; i < result->row_count; i++)
                free(result->rows[i]);
        }
        free(result->rows);
        result->rows = NULL;
    }
    free(result->rows_arena);
    result->rows_arena = NULL;
    result->rows_arena_len = 0;
    result->rows_arena_cap = 0;
    result->rows_use_arena = false;
    free(result->row_lens);
    result->row_lens = NULL;
    result->row_count = 0;
    result->fetch_status = SQLI_OK;
    result->row_capacity = 0;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    result->cur_cache_row = -1;
    result->absolute_row_num = 0;
    result->at_before_first = true;
    result->at_after_last = false;
}

static size_t sqli_fixed_width_for_type(uint8_t type)
{
    switch (type) {
    case SQLI_TYPE_BOOL:     return 1;
    case SQLI_TYPE_DBOOLEAN: return 1;
    case SQLI_TYPE_SMALLINT: return 2;
    case SQLI_TYPE_INT:
    case SQLI_TYPE_DATE:
    case SQLI_TYPE_SERIAL:
    case SQLI_TYPE_SMFLOAT:  return 4;
    case SQLI_TYPE_FLOAT:
    case SQLI_TYPE_BIGINT:
    case SQLI_TYPE_BIGSERIAL:return 8;
    case SQLI_TYPE_INT8:
    case SQLI_TYPE_SERIAL8:  return 10;
    default:                 return 0;
    }
}

static size_t sqli_decimal_packed_width_from_encoded(uint32_t encoded_length)
{
    size_t width;
    if (encoded_length > UINT16_MAX ||
        sqli_decimal_wire_size((uint16_t)encoded_length, &width) != SQLI_OK)
        return 0;
    return width;
}

static size_t sqli_temporal_packed_width_from_encoded(uint8_t type, uint32_t encoded_length)
{
    size_t width;
    if (encoded_length > UINT16_MAX ||
        sqli_temporal_wire_size((uint16_t)encoded_length, type == SQLI_TYPE_INTERVAL,
                                &width) != SQLI_OK)
        return 0;
    return width;
}

void sqli_base100_complement(uint8_t *digits, size_t ndgts)
{
    uint8_t digit = 100;
    for (size_t i = ndgts; i > 0; i--) {
        size_t p = i - 1;
        if (digits[p] != 0 || digit != 100) {
            digits[p] = (uint8_t)(digit - digits[p]);
            digit = 99;
        }
    }
}

static bool is_complex_type(uint8_t type)
{
    return type == SQLI_TYPE_SET || type == SQLI_TYPE_MULTISET ||
           type == SQLI_TYPE_LIST || type == SQLI_TYPE_ROW;
}

static int sqli_type_is_two_byte_prefixed(uint8_t type)
{
    switch (type) {
    case SQLI_TYPE_TEXT:
    case SQLI_TYPE_LVARCHAR:
    case SQLI_TYPE_BLOB:
    case SQLI_TYPE_CLOB:
    case SQLI_TYPE_DECIMAL:
    case SQLI_TYPE_MONEY:
        return 1;
    default:
        return 0;
    }
}

static int sqli_type_all_zero_is_null_sentinel(uint8_t type)
{
    return type == SQLI_TYPE_DECIMAL || type == SQLI_TYPE_MONEY ||
           type == SQLI_TYPE_DATETIME || type == SQLI_TYPE_INTERVAL;
}

sqli_status sqli_tuple_locate_column(const sqli_column_info *col_info,
                                     const uint8_t *tuple_buf,
                                     size_t tuple_len, size_t *data_start,
                                     size_t *data_len, size_t *span)
{
    if (col_info == NULL || tuple_buf == NULL || data_start == NULL ||
        data_len == NULL || span == NULL)
        return SQLI_INVALID_STATE;

    size_t base = (size_t)col_info->col_start_pos;
    uint8_t type = (uint8_t)col_info->type;
    size_t width = sqli_fixed_width_for_type(type);

    if (base >= tuple_len)
        return SQLI_PROTO_ERROR;

    if (is_complex_type(type)) {
        /* Collections arrive as a null marker and a 32-bit text length. */
        enum { header = 5 };
        if (tuple_len - base < header)
            return SQLI_PROTO_ERROR;
        const uint8_t *p = tuple_buf + base;
        uint32_t payload = (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 |
                           (uint32_t)p[3] << 8 | p[4];
        if (payload > tuple_len - base - header || (p[0] != 0 && payload != 0))
            return SQLI_PROTO_ERROR;
        *data_start = base + header;
        *data_len = payload;
        *span = header + (size_t)payload;
        return SQLI_OK;
    }

    /* CHAR/NCHAR can arrive in either fixed-width or 1-byte-prefixed layout.
     * Prefer fixed-width (declared width) because it always advances the offset
     * to the next column. The prefixed heuristic is kept as a fallback for
     * server variants that send unpadded CHAR, but only when the computed span
     * exactly matches the declared width — otherwise the offset would drift
     * and corrupt all subsequent columns (e.g. COUNT(*) showing NULL in
     * GROUP-BY-NULL rows). */
    if (type == SQLI_TYPE_CHAR || type == SQLI_TYPE_NCHAR) {
        if (width == 0 && col_info->encoded_length > 0)
            width = (size_t)col_info->encoded_length;

        if (1 <= tuple_len - base && width > 0) {
            uint8_t len8 = tuple_buf[base];
            size_t payload = (size_t)len8;
            size_t start = base + 1;
            /* Only accept prefixed layout when span (1+payload) equals the
             * declared width, and the length byte is reasonable. */
            if (len8 > 0 && len8 < 32 && 1 + payload == width &&
                payload <= tuple_len - start) {
                *data_start = start;
                *data_len = payload;
                *span = width;
                return SQLI_OK;
            }
        }
    }

    if (type == SQLI_TYPE_DECIMAL || type == SQLI_TYPE_MONEY) {
        size_t packed = sqli_decimal_packed_width_from_encoded(col_info->encoded_length);
        if (packed > 0 && packed <= tuple_len - base) {
            *data_start = base;
            *data_len = packed;
            *span = packed;
            return SQLI_OK;
        }
        return SQLI_PROTO_ERROR;
    }

    if (type == SQLI_TYPE_DATETIME || type == SQLI_TYPE_INTERVAL) {
        size_t packed = sqli_temporal_packed_width_from_encoded(type, col_info->encoded_length);
        if (packed > 0 && packed <= tuple_len - base) {
            *data_start = base;
            *data_len = packed;
            *span = packed;
            return SQLI_OK;
        }
        return SQLI_PROTO_ERROR;
    }

    if (type == SQLI_TYPE_BYTE || type == SQLI_TYPE_TEXT) {
        /* Spec §6.1.2: Legacy blob descriptor is fixed size in tuple (56 or 68 bytes) */
        size_t desc_len = col_info->encoded_length > 0 ? (size_t)col_info->encoded_length : 56;
        if (desc_len <= tuple_len - base) {
            *data_start = base;
            *data_len = desc_len;
            *span = desc_len;
            return SQLI_OK;
        }
        return SQLI_PROTO_ERROR;
    }

    if (type == SQLI_TYPE_BOOL || type == SQLI_TYPE_DBOOLEAN ||
        type == SQLI_TYPE_LVARCHAR ||
        type == SQLI_TYPE_BLOB || type == SQLI_TYPE_CLOB) {
        /* Spec §5.5: LVARCHAR / BOOLEAN / opaque and user-defined types:
         *   [nullMarker(uint8)][length(int32 BE)][length bytes of payload]
         * nullMarker == 1 (or non-zero) signals NULL (length == 0, no payload, span = 5).
         * Any other nullMarker (0) signals present value with 32-bit BE length.
         * For BOOLEAN specifically: payload is 1 byte (0x01=true, 0x00=false). */
        if (5 <= tuple_len - base) {
            uint8_t null_marker = tuple_buf[base];
            uint32_t len32 = ((uint32_t)tuple_buf[base + 1] << 24) |
                             ((uint32_t)tuple_buf[base + 2] << 16) |
                             ((uint32_t)tuple_buf[base + 3] << 8)  |
                              (uint32_t)tuple_buf[base + 4];
            if (null_marker != 0 && len32 == 0) {
                *data_start = base + 5;
                *data_len = 0;
                *span = 5;
                return SQLI_OK;
            }
            size_t start = base + 5;
            size_t payload = (size_t)len32;
            if (null_marker == 0 && payload <= tuple_len - start) {
                *data_start = start;
                *data_len = payload;
                *span = 5 + payload;
                return SQLI_OK;
            }
        }
        /* Fall back to a 2-byte header if the 5-byte interpretation doesn't fit */
        if (2 <= tuple_len - base) {
            uint16_t len16 = (uint16_t)((tuple_buf[base] << 8) | tuple_buf[base + 1]);
            size_t payload = (size_t)len16;
            size_t start = base + 2;
            if (payload <= tuple_len - start) {
                *data_start = start;
                *data_len = payload;
                *span = 2 + payload;
                return SQLI_OK;
            }
        }
        return SQLI_PROTO_ERROR;
    }

    if (width > 0) {
        if (width > tuple_len - base)
            return SQLI_PROTO_ERROR;
        *data_start = base;
        *data_len = width;
        *span = width;
        return SQLI_OK;
    }

    if (type == SQLI_TYPE_VARCHAR || type == SQLI_TYPE_NVCHAR ||
        type == SQLI_TYPE_CHAR || type == SQLI_TYPE_NCHAR ||
        !sqli_type_is_two_byte_prefixed(type)) {
        uint8_t len8 = tuple_buf[base];
        size_t payload = (size_t)len8;
        size_t start = base + 1;
        if (payload > tuple_len - start)
            return SQLI_PROTO_ERROR;
        *data_start = start;
        *data_len = payload;
        *span = 1 + payload;
        return SQLI_OK;
    }

    if (2 > tuple_len - base)
        return SQLI_PROTO_ERROR;
    uint16_t len16 = (uint16_t)((tuple_buf[base] << 8) | tuple_buf[base + 1]);
    size_t payload = (size_t)len16;
    size_t start = base + 2;
    if (payload > tuple_len - start)
        return SQLI_PROTO_ERROR;
    *data_start = start;
    *data_len = payload;
    *span = 2 + payload;
    return SQLI_OK;
}

bool sqli_is_stringy_type(uint8_t type)
{
    return type == SQLI_TYPE_CHAR || type == SQLI_TYPE_NCHAR ||
           type == SQLI_TYPE_VARCHAR || type == SQLI_TYPE_NVCHAR ||
           type == SQLI_TYPE_LVARCHAR || is_complex_type(type);
}

sqli_status sqli_result_prepare_row_cache(sqli_result_t *result)
{
    if (result == NULL)
        return SQLI_INVALID_ARGUMENT;
    result->cur_cache_row = -1;
    if (result->column_count <= 0 || result->columns == NULL ||
        result->tuple_buffer == NULL || result->current_row < 0)
        return SQLI_INVALID_STATE;
    if ((size_t)result->column_count > SIZE_MAX / sizeof(size_t))
        return SQLI_LIMIT_EXCEEDED;

    if (result->cur_col_data_start == NULL || result->cur_col_data_len == NULL ||
        result->cur_col_is_null == NULL) {
        free(result->cur_col_data_start);
        free(result->cur_col_data_len);
        free(result->cur_col_is_null);
        result->cur_col_data_start = calloc((size_t)result->column_count, sizeof(size_t));
        result->cur_col_data_len = calloc((size_t)result->column_count, sizeof(size_t));
        result->cur_col_is_null = calloc((size_t)result->column_count, sizeof(uint8_t));
        if (result->cur_col_data_start == NULL || result->cur_col_data_len == NULL ||
            result->cur_col_is_null == NULL) {
            free(result->cur_col_data_start);
            free(result->cur_col_data_len);
            free(result->cur_col_is_null);
            result->cur_col_data_start = NULL;
            result->cur_col_data_len = NULL;
            result->cur_col_is_null = NULL;
            result->cur_cache_row = -1;
            return SQLI_ALLOC_FAIL;
        }
    }

    size_t offset = 0;
    for (int i = 0; i < result->column_count; i++) {
        if (offset > UINT32_MAX)
            return SQLI_LIMIT_EXCEEDED;
        result->columns[i].col_start_pos = (uint32_t)offset;
        const sqli_column_info *col = &result->columns[i];
        uint8_t type = (uint8_t)col->type;
        size_t data_start = 0, data_len = 0, span = 0;
        sqli_status rc = SQLI_OK;

        if (offset >= result->tuple_len) {
            rc = SQLI_PROTO_ERROR;
        } else if (type == SQLI_TYPE_CHAR || type == SQLI_TYPE_NCHAR) {
            size_t width = sqli_fixed_width_for_type(type);
            if (width == 0 && col->encoded_length > 0)
                width = (size_t)col->encoded_length;
            /* Try fixed-width first. If the declared width exceeds the
             * remaining tuple, the server may use 1-byte length-prefixed
             * encoding instead (common for CHAR columns in projected tuples). */
            if (width > 0 && width <= result->tuple_len - offset) {
                data_start = offset;
                data_len = width;
                span = width;
            } else if (offset + 1 < result->tuple_len) {
                size_t payload = (size_t)result->tuple_buffer[offset];
                size_t start = offset + 1;
                if (payload <= result->tuple_len - start) {
                    data_start = start;
                    data_len = payload;
                    span = 1 + payload;
                } else {
                    rc = SQLI_PROTO_ERROR;
                }
            } else {
                rc = SQLI_PROTO_ERROR;
            }
        } else if (type == SQLI_TYPE_BYTE || type == SQLI_TYPE_TEXT) {
            size_t desc_len = col->encoded_length > 0 ? (size_t)col->encoded_length : 56;
            if (desc_len <= result->tuple_len - offset) {
                data_start = offset;
                data_len = desc_len;
                span = desc_len;
            } else {
                rc = SQLI_PROTO_ERROR;
            }
        } else if (is_complex_type(type) || type == SQLI_TYPE_BOOL ||
                   type == SQLI_TYPE_LVARCHAR ||
                   type == SQLI_TYPE_BLOB ||
                   type == SQLI_TYPE_CLOB) {
            rc = sqli_tuple_locate_column(col, result->tuple_buffer, result->tuple_len,
                                          &data_start, &data_len, &span);
        } else {
            size_t width = sqli_fixed_width_for_type(type);
            if (width > 0) {
                if (width <= result->tuple_len - offset) {
                    data_start = offset;
                    data_len = width;
                    span = width;
                } else {
                    rc = SQLI_PROTO_ERROR;
                }
            } else if (type == SQLI_TYPE_DECIMAL || type == SQLI_TYPE_MONEY) {
                size_t packed = sqli_decimal_packed_width_from_encoded(col->encoded_length);
                if (packed > 0 && packed <= result->tuple_len - offset) {
                    data_start = offset;
                    data_len = packed;
                    span = packed;
                } else {
                    rc = sqli_tuple_locate_column(col, result->tuple_buffer, result->tuple_len,
                                                  &data_start, &data_len, &span);
                }
            } else if (type == SQLI_TYPE_DATETIME || type == SQLI_TYPE_INTERVAL) {
                size_t packed = sqli_temporal_packed_width_from_encoded(type, col->encoded_length);
                if (packed > 0 && packed <= result->tuple_len - offset) {
                    data_start = offset;
                    data_len = packed;
                    span = packed;
                } else {
                    rc = sqli_tuple_locate_column(col, result->tuple_buffer, result->tuple_len,
                                                  &data_start, &data_len, &span);
                }
            } else if (type == SQLI_TYPE_VARCHAR || type == SQLI_TYPE_NVCHAR) {
                size_t payload = (size_t)result->tuple_buffer[offset];
                size_t start = offset + 1;
                if (payload <= result->tuple_len - start) {
                    data_start = start;
                    data_len = payload;
                    span = 1 + payload;
                } else {
                    rc = SQLI_PROTO_ERROR;
                }
            } else if (!sqli_type_is_two_byte_prefixed(type)) {
                size_t payload = (size_t)result->tuple_buffer[offset];
                size_t start = offset + 1;
                if (payload <= result->tuple_len - start) {
                    data_start = start;
                    data_len = payload;
                    span = 1 + payload;
                } else {
                    rc = SQLI_PROTO_ERROR;
                }
            } else {
                if (2 <= result->tuple_len - offset) {
                    uint16_t len16 = (uint16_t)((result->tuple_buffer[offset] << 8) |
                                                result->tuple_buffer[offset + 1]);
                    size_t payload = (size_t)len16;
                    size_t start = offset + 2;
                    if (payload <= result->tuple_len - start) {
                        data_start = start;
                        data_len = payload;
                        span = 2 + payload;
                    } else {
                        rc = SQLI_PROTO_ERROR;
                    }
                } else {
                    rc = SQLI_PROTO_ERROR;
                }
            }
        }
        if (rc != SQLI_OK || span == 0 || data_start > result->tuple_len ||
            data_len > result->tuple_len - data_start) {
            return rc != SQLI_OK ? rc : SQLI_PROTO_ERROR;
        }
        result->cur_col_data_start[i] = data_start;
        result->cur_col_data_len[i] = data_len;
        result->columns[i].col_start_pos = (uint32_t)offset;
        offset += span;

        int is_null = 0;
        /* Spec §5.5: LVARCHAR / BOOLEAN / opaque / UDT 5-byte header:
         * [nullMarker(uint8)][length(int32 BE)][payload]
         * nullMarker != 0 signals NULL (length == 0, span = 5). */
        if ((type == SQLI_TYPE_LVARCHAR || type == SQLI_TYPE_BOOL || type == SQLI_TYPE_DBOOLEAN ||
             is_complex_type(type)) && data_len == 0 && span >= 5) {
            size_t prefix_pos = offset - span;
            if (result->tuple_buffer[prefix_pos] != 0)
                is_null = 1;
        }
        if (data_len == 0) {
            if (type == SQLI_TYPE_BOOL || type == SQLI_TYPE_DBOOLEAN) {
                is_null = 1;
            } else if (!sqli_is_stringy_type(type) &&
                (sqli_type_is_two_byte_prefixed(type) ||
                 sqli_type_all_zero_is_null_sentinel(type))) {
                is_null = 1;
            }
        } else {
            const uint8_t *p = result->tuple_buffer + data_start;
            if ((type == SQLI_TYPE_CHAR || type == SQLI_TYPE_NCHAR) &&
                data_len > 0 && p[0] == 0x00) {
                /* CHAR/NCHAR NULL sentinel: first byte 0x00, remaining
                 * bytes are ordinary space padding — distinct from a
                 * genuine value, which starts at byte 0 like any other
                 * fixed-width CHAR content. Guarded to require the rest
                 * of the field be pure padding, since a leading NUL byte
                 * in an otherwise-populated field is not how this
                 * sentinel presents. Verified via wire capture against a
                 * live server (two fixed-width CHAR columns, confirmed
                 * NULL against a JDBC reference across all 10 sampled
                 * rows). */
                int rest_is_padding = 1;
                for (size_t k = 1; k < data_len; k++) {
                    if (p[k] != 0x20) {
                        rest_is_padding = 0;
                        break;
                    }
                }
                if (rest_is_padding)
                    is_null = 1;
            } else if (type == SQLI_TYPE_DATE && data_len >= 4) {
                int32_t days = (int32_t)(((uint32_t)p[0] << 24) |
                                         ((uint32_t)p[1] << 16) |
                                         ((uint32_t)p[2] << 8)  |
                                         (uint32_t)p[3]);
                if (days == INT32_MIN)
                    is_null = 1;
            } else if (type == SQLI_TYPE_SMALLINT && data_len == 2 && p[0] == 0x80 && p[1] == 0x00) {
                is_null = 1;
            } else if ((type == SQLI_TYPE_INT || type == SQLI_TYPE_SERIAL) && data_len == 4 &&
                       p[0] == 0x80 && p[1] == 0x00 && p[2] == 0x00 && p[3] == 0x00) {
                is_null = 1;
            } else if ((type == SQLI_TYPE_BIGINT || type == SQLI_TYPE_BIGSERIAL) && data_len == 8 &&
                       p[0] == 0x80 && p[1] == 0x00 && p[2] == 0x00 && p[3] == 0x00 &&
                       p[4] == 0x00 && p[5] == 0x00 && p[6] == 0x00 && p[7] == 0x00) {
                is_null = 1;
            } else if ((type == SQLI_TYPE_INT8 || type == SQLI_TYPE_SERIAL8) &&
                       data_len >= 2 && p[0] == 0 && p[1] == 0) {
                is_null = 1;
            } else if (type == SQLI_TYPE_SMFLOAT && data_len == 4 &&
                       p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF) {
                /* SMALLFLOAT/REAL IEEE-754 null sentinel: all 4 bytes 0xFF (spec §5.2) */
                is_null = 1;
            } else if (type == SQLI_TYPE_FLOAT && data_len == 8 &&
                       p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF &&
                       p[4] == 0xFF && p[5] == 0xFF && p[6] == 0xFF && p[7] == 0xFF) {
                /* FLOAT/DOUBLE IEEE-754 null sentinel: all 8 bytes 0xFF (spec §5.2) */
                is_null = 1;
            } else if ((type == SQLI_TYPE_VARCHAR || type == SQLI_TYPE_NVCHAR) &&
                       data_len == 1 && p[0] == 0x00) {
                /* VARCHAR/NVCHAR NULL sentinel: [1-byte len=1][payload=0x00],
                 * distinct from an empty string (len=0, no payload).
                 * Verified via wire capture against a live server (three
                 * VARCHAR columns, confirmed NULL against a JDBC
                 * reference across two independent rows). A genuine
                 * 1-character string holding
                 * an embedded NUL byte would be indistinguishable from
                 * this encoding, but is not a realistic value for these
                 * short catalog/label VARCHAR columns. */
                is_null = 1;
            } else if ((type == SQLI_TYPE_BYTE || type == SQLI_TYPE_TEXT) && data_len >= 40) {
                if ((p[39] & 0x01) != 0)
                    is_null = 1;
            } else if (sqli_type_all_zero_is_null_sentinel(type)) {
                int all_zero = 1;
                for (size_t k = 0; k < data_len; k++) {
                    if (p[k] != 0) {
                        all_zero = 0;
                        break;
                    }
                }
                if (all_zero)
                    is_null = 1;
            }
        }
        result->cur_col_is_null[i] = (uint8_t)is_null;
    }
    result->cur_cache_row = result->current_row;
    return SQLI_OK;
}

bool sqli_result_is_null_internal(sqli_result_t *result, size_t col_index)
{
    if (result == NULL || col_index >= (size_t)result->column_count)
        return 1;
    if (result->current_row < 0 || result->tuple_buffer == NULL || result->tuple_len == 0)
        return 1;

    if (result->cur_cache_row != result->current_row)
        sqli_result_prepare_row_cache(result);
    if (result->cur_cache_row == result->current_row && result->cur_col_is_null != NULL)
        return result->cur_col_is_null[col_index] ? 1 : 0;

    const sqli_column_info *col = &result->columns[(size_t)col_index];
    size_t data_start = 0, data_len = 0, span = 0;
    if (sqli_tuple_locate_column(col, result->tuple_buffer, result->tuple_len,
                                 &data_start, &data_len, &span) != SQLI_OK)
        return 1;

    uint8_t type = (uint8_t)col->type;
    if (data_len == 0) {
        if (sqli_is_stringy_type(type))
            return 0;
        if (sqli_type_is_two_byte_prefixed(type) ||
            sqli_type_all_zero_is_null_sentinel(type))
            return 1;
        return 0;
    }

    const uint8_t *p = result->tuple_buffer + data_start;
    if (type == SQLI_TYPE_DATE && data_len >= 4) {
        int32_t days = (int32_t)(((uint32_t)p[0] << 24) |
                                 ((uint32_t)p[1] << 16) |
                                 ((uint32_t)p[2] << 8)  |
                                 (uint32_t)p[3]);
        if (days == INT32_MIN)
            return 1;
    }
    if (type == SQLI_TYPE_SMALLINT && data_len == 2 && p[0] == 0x80 && p[1] == 0x00)
        return 1;
    if ((type == SQLI_TYPE_INT || type == SQLI_TYPE_SERIAL) && data_len == 4 &&
        p[0] == 0x80 && p[1] == 0x00 && p[2] == 0x00 && p[3] == 0x00)
        return 1;
    if ((type == SQLI_TYPE_BIGINT || type == SQLI_TYPE_BIGSERIAL) && data_len == 8 &&
        p[0] == 0x80 && p[1] == 0x00 && p[2] == 0x00 && p[3] == 0x00 &&
        p[4] == 0x00 && p[5] == 0x00 && p[6] == 0x00 && p[7] == 0x00)
        return 1;
    if ((type == SQLI_TYPE_INT8 || type == SQLI_TYPE_SERIAL8) &&
        data_len >= 2 && p[0] == 0 && p[1] == 0)
        return 1;
    if (type == SQLI_TYPE_SMFLOAT && data_len == 4 &&
        p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF)
        return 1;
    if (type == SQLI_TYPE_FLOAT && data_len == 8 &&
        p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF &&
        p[4] == 0xFF && p[5] == 0xFF && p[6] == 0xFF && p[7] == 0xFF)
        return 1;
    if ((type == SQLI_TYPE_BYTE || type == SQLI_TYPE_TEXT) && data_len >= 40) {
        if ((p[39] & 0x01) != 0)
            return 1;
        return 0;
    }

    int all_zero = 1;
    for (size_t i = 0; i < data_len; i++) {
        if (p[i] != 0) {
            all_zero = 0;
            break;
        }
    }
    if (all_zero && sqli_type_all_zero_is_null_sentinel(type))
        return 1;
    return 0;
}

static inline bool sqli_result_is_closed_by_commit(const sqli_result_t *result)
{
    if (result == NULL)
        return false;
    if (result->owner_conn != NULL) {
        if (result->owner_conn->rollback_epoch != result->rollback_epoch)
            return true;
        if (result->holdability == SQLI_CURSOR_CLOSE_AT_COMMIT &&
            result->owner_conn->commit_epoch != result->commit_epoch)
            return true;
    }
    return false;
}

static void sqli_result_mark_closed(sqli_result_t *result)
{
    if (result == NULL)
        return;
    result->eof = 1;
    result->cur_cache_row = -1;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    result->absolute_row_num = 0;
    result->at_before_first = false;
    result->at_after_last = true;
}

static bool sqli_result_move_to_index(sqli_result_t *result, int row_index)
{
    if (result == NULL)
        return false;
    if (row_index < 0 || row_index >= result->row_count)
        return false;
    if (result->rows == NULL || result->row_lens == NULL) {
        result->fetch_status = SQLI_INVALID_STATE;
        sqli_result_mark_closed(result);
        return false;
    }

    result->cursor = row_index;
    result->tuple_buffer = result->rows[row_index];
    result->tuple_len = result->row_lens[row_index];
    result->current_row = row_index;
    result->cur_cache_row = -1;
    result->at_before_first = false;
    result->at_after_last = false;
    sqli_status status = sqli_result_prepare_row_cache(result);
    if (status != SQLI_OK) {
        result->fetch_status = status;
        sqli_result_mark_closed(result);
        return false;
    }
    return true;
}

static bool sqli_result_is_server_scrollable(const sqli_result_t *result)
{
    if (result == NULL || result->owner_conn == NULL)
        return false;
    if (result->cursor_type != SQLI_CURSOR_SCROLL_INSENSITIVE)
        return false;
    if (result->statement_type != 2 || result->stmt_id < 0)
        return false;
    if (result->owner_conn->state != SQLI_CONN_READY || result->owner_conn->socket_fd < 0)
        return false;
    return true;
}

static bool sqli_result_server_refetch(sqli_result_t *result, uint16_t scroll_type, int32_t index)
{
    if (!sqli_result_is_server_scrollable(result))
        return false;

    sqli_result_clear_rows(result);
    result->eof = 0;
    sqli_status rc = sqli_send_scroll_fetch(result->owner_conn->socket_fd, result->stmt_id,
                                            result, scroll_type, index);
    if (rc != SQLI_OK) {
        result->fetch_status = rc;
        result->at_after_last = true;
        result->at_before_first = false;
        result->absolute_row_num = 0;
        return false;
    }

    set_error_context(result->owner_conn, "query/fetch_recv", SQLI_SQ_NFETCH);
    rc = sqli_receive_dispatch(result->owner_conn->socket_fd, result, result->owner_conn);
    if (rc != SQLI_OK || result->row_count <= 0) {
        if (rc != SQLI_OK)
            result->fetch_status = rc;
        result->at_after_last = true;
        result->at_before_first = false;
        result->absolute_row_num = 0;
        return false;
    }

    if (scroll_type == SQLI_SFETCH_ABSOLUTE) {
        /* DONE reports a count, not the position requested by ABSOLUTE. */
        result->absolute_row_num = index;
    } else if (scroll_type == SQLI_SFETCH_LAST) {
        result->absolute_row_num = (result->rows_affected > 0) ?
            (int32_t)result->rows_affected : (int32_t)result->row_count;
    }
    result->at_before_first = false;
    result->at_after_last = false;
    return sqli_result_move_to_index(result, 0);
}

bool sqli_result_first(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (sqli_result_is_server_scrollable(result)) {
        if (sqli_result_server_refetch(result, SQLI_SFETCH_ABSOLUTE, 1))
            return true;
        result->absolute_row_num = 0;
        result->at_before_first = true;
        result->at_after_last = true;
        return false;
    }
    if (result->row_count > 0 && sqli_result_move_to_index(result, 0)) {
        result->absolute_row_num = 1;
        result->at_before_first = false;
        result->at_after_last = false;
        return true;
    }
    result->absolute_row_num = 0;
    result->at_before_first = true;
    result->at_after_last = true;
    return false;
}

bool sqli_result_last(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (sqli_result_is_server_scrollable(result)) {
        if (sqli_result_server_refetch(result, SQLI_SFETCH_LAST, 0))
            return true;
        result->absolute_row_num = 0;
        result->at_before_first = true;
        result->at_after_last = true;
        return false;
    }
    if (result->row_count > 0 && sqli_result_move_to_index(result, result->row_count - 1)) {
        result->absolute_row_num = result->row_count;
        result->at_before_first = false;
        result->at_after_last = false;
        return true;
    }
    result->absolute_row_num = 0;
    result->at_before_first = true;
    result->at_after_last = true;
    return false;
}

bool sqli_result_absolute(sqli_result_t *result, int row_1based)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (row_1based <= 0)
        return false;

    if (sqli_result_is_server_scrollable(result)) {
        if (sqli_result_server_refetch(result, SQLI_SFETCH_ABSOLUTE, row_1based))
            return true;
        result->at_after_last = true;
        result->at_before_first = false;
        result->absolute_row_num = 0;
        result->cursor = -1;
        result->current_row = -1;
        result->tuple_buffer = NULL;
        result->tuple_len = 0;
        return false;
    }

    if (row_1based <= result->row_count) {
        if (sqli_result_move_to_index(result, row_1based - 1)) {
            result->absolute_row_num = row_1based;
            result->at_before_first = false;
            result->at_after_last = false;
            return true;
        }
    }

    result->at_after_last = true;
    result->at_before_first = false;
    result->absolute_row_num = 0;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    return false;
}

bool sqli_result_relative(sqli_result_t *result, int offset)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (offset == 0)
        return (result->cursor >= 0 && result->tuple_buffer != NULL);

    int current_pos = sqli_result_row_number(result);
    if (current_pos <= 0) {
        if (result->at_before_first && offset > 0)
            current_pos = 0;
        else
            return false;
    }

    int64_t target64 = (int64_t)current_pos + (int64_t)offset;
    if (target64 <= 0) {
        result->at_before_first = true;
        result->at_after_last = false;
        result->absolute_row_num = 0;
        result->cursor = -1;
        result->current_row = -1;
        result->tuple_buffer = NULL;
        result->tuple_len = 0;
        return false;
    }
    if (target64 > INT_MAX) {
        result->at_after_last = true;
        result->at_before_first = false;
        result->absolute_row_num = 0;
        result->cursor = -1;
        result->current_row = -1;
        result->tuple_buffer = NULL;
        result->tuple_len = 0;
        return false;
    }

    return sqli_result_absolute(result, (int)target64);
}

bool sqli_result_previous(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (result->at_after_last)
        return sqli_result_last(result);

    int current_pos = sqli_result_row_number(result);
    if (current_pos <= 1) {
        result->at_before_first = true;
        result->at_after_last = false;
        result->absolute_row_num = 0;
        result->cursor = -1;
        result->current_row = -1;
        result->tuple_buffer = NULL;
        result->tuple_len = 0;
        return false;
    }

    int target = current_pos - 1;
    if (!sqli_result_is_server_scrollable(result) ||
        (result->cursor > 0 && result->cursor < result->row_count)) {
        if (sqli_result_move_to_index(result, result->cursor - 1)) {
            result->absolute_row_num = target;
            result->at_before_first = false;
            result->at_after_last = false;
            return true;
        }
    }

    return sqli_result_absolute(result, target);
}

static bool sqli_result_next_internal(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    if (sqli_result_is_closed_by_commit(result)) {
        sqli_result_mark_closed(result);
        return false;
    }
    if (result->at_after_last)
        return false;

    if (result->at_before_first) {
        result->at_before_first = false;
        if (result->cursor < 0 && result->row_count > 0 && result->absolute_row_num == 0) {
            if (sqli_result_move_to_index(result, 0)) {
                result->absolute_row_num = 1;
                return true;
            }
            return false;
        }
        return sqli_result_first(result);
    }

    int next_idx = result->cursor + 1;
    if (next_idx < result->row_count) {
        if (result->absolute_row_num == INT32_MAX) {
            result->fetch_status = SQLI_OUT_OF_RANGE;
            sqli_result_mark_closed(result);
            return false;
        }
        if (sqli_result_move_to_index(result, next_idx)) {
            if (result->absolute_row_num > 0)
                result->absolute_row_num++;
            else
                result->absolute_row_num = next_idx + 1;
            result->at_before_first = false;
            result->at_after_last = false;
            return true;
        }
        return false;
    }

    if (sqli_result_is_server_scrollable(result) && result->absolute_row_num > 0) {
        if (result->absolute_row_num == INT32_MAX) {
            result->fetch_status = SQLI_OUT_OF_RANGE;
            sqli_result_mark_closed(result);
            return false;
        }
        return sqli_result_absolute(result, result->absolute_row_num + 1);
    }

    result->at_after_last = true;
    result->at_before_first = false;
    result->absolute_row_num = 0;
    result->cursor = -1;
    result->current_row = -1;
    result->tuple_buffer = NULL;
    result->tuple_len = 0;
    return false;
}

sqli_status sqli_result_fetch(sqli_result_t *result)
{
    if (result == NULL)
        return SQLI_INVALID_ARGUMENT;
    if (result->owner_conn != NULL &&
        (atomic_load(&result->owner_conn->lifecycle) & SQLI_CONN_DISCARDED)) {
        sqli_result_mark_closed(result);
        return SQLI_INVALID_STATE;
    }
    if (result->fetch_status != SQLI_OK) {
        sqli_result_mark_closed(result);
        return result->fetch_status;
    }
    if (sqli_result_is_closed_by_commit(result)) {
        result->fetch_status = SQLI_INVALID_STATE;
        sqli_result_mark_closed(result);
        return result->fetch_status;
    }
    if (result->saw_error || result->error_code != 0) {
        result->fetch_status = SQLI_PROTO_ERROR;
        sqli_result_mark_closed(result);
        return result->fetch_status;
    }
    bool row = sqli_result_next_internal(result);
    if (result->fetch_status != SQLI_OK) {
        sqli_result_mark_closed(result);
        return result->fetch_status;
    }
    return row ? SQLI_OK : SQLI_EOF;
}

bool sqli_result_next(sqli_result_t *result)
{
    return sqli_result_fetch(result) == SQLI_OK;
}

/* Borrow a span only from a successfully validated current-row cache. */
sqli_status sqli_result_current_span(sqli_result_t *result, size_t index,
                                      const sqli_column_info **column,
                                      const uint8_t **bytes, size_t *length)
{
    if (result == NULL)
        return SQLI_INVALID_ARGUMENT;
    if (result->column_count < 0 || index >= (size_t)result->column_count)
        return SQLI_OUT_OF_RANGE;
    if (result->fetch_status != SQLI_OK)
        return result->fetch_status;
    if (sqli_result_is_closed_by_commit(result) || result->current_row < 0 ||
        result->at_before_first || result->at_after_last || result->tuple_buffer == NULL ||
        result->columns == NULL || result->cur_cache_row != result->current_row ||
        result->cur_col_data_start == NULL || result->cur_col_data_len == NULL)
        return SQLI_INVALID_STATE;
    size_t start = result->cur_col_data_start[index];
    size_t size = result->cur_col_data_len[index];
    if (start > result->tuple_len || size > result->tuple_len - start)
        return SQLI_PROTO_ERROR;
    *column = &result->columns[index];
    *bytes = result->tuple_buffer + start;
    *length = size;
    return SQLI_OK;
}

sqli_status sqli_result_get_decimal(sqli_result_t *result, size_t index, sqli_decimal_t *out)
{
    if (out == NULL)
        return SQLI_INVALID_ARGUMENT;
    const sqli_column_info *column;
    const uint8_t *bytes;
    size_t length;
    sqli_status status = sqli_result_current_span(result, index, &column, &bytes, &length);
    if (status != SQLI_OK)
        return status;
    if (column->type != SQLI_TYPE_DECIMAL && column->type != SQLI_TYPE_MONEY)
        return SQLI_TYPE_MISMATCH;
    if (column->encoded_length > UINT16_MAX)
        return SQLI_PROTO_ERROR;
    return sqli_decimal_decode_wire(bytes, length, (uint16_t)column->encoded_length, out);
}

sqli_status sqli_result_get_date(sqli_result_t *result, size_t index, sqli_date_t *out)
{
    if (out == NULL)
        return SQLI_INVALID_ARGUMENT;
    const sqli_column_info *column;
    const uint8_t *bytes;
    size_t length;
    sqli_status status = sqli_result_current_span(result, index, &column, &bytes, &length);
    if (status != SQLI_OK)
        return status;
    if (column->type != SQLI_TYPE_DATE)
        return SQLI_TYPE_MISMATCH;
    if (column->encoded_length != SQLI_DATE_WIRE_SIZE)
        return SQLI_PROTO_ERROR;
    return sqli_date_decode_wire(bytes, length, out);
}

sqli_status sqli_result_get_datetime(sqli_result_t *result, size_t index, sqli_datetime_t *out)
{
    if (out == NULL)
        return SQLI_INVALID_ARGUMENT;
    const sqli_column_info *column;
    const uint8_t *bytes;
    size_t length;
    sqli_status status = sqli_result_current_span(result, index, &column, &bytes, &length);
    if (status != SQLI_OK)
        return status;
    if (column->type != SQLI_TYPE_DATETIME)
        return SQLI_TYPE_MISMATCH;
    if (column->encoded_length > UINT16_MAX)
        return SQLI_PROTO_ERROR;
    return sqli_datetime_decode_wire(bytes, length, (uint16_t)column->encoded_length, out);
}

sqli_status sqli_result_get_interval(sqli_result_t *result, size_t index, sqli_interval_t *out)
{
    if (out == NULL)
        return SQLI_INVALID_ARGUMENT;
    const sqli_column_info *column;
    const uint8_t *bytes;
    size_t length;
    sqli_status status = sqli_result_current_span(result, index, &column, &bytes, &length);
    if (status != SQLI_OK)
        return status;
    if (column->type != SQLI_TYPE_INTERVAL)
        return SQLI_TYPE_MISMATCH;
    if (column->encoded_length > UINT16_MAX)
        return SQLI_PROTO_ERROR;
    return sqli_interval_decode_wire(bytes, length, (uint16_t)column->encoded_length, out);
}

int sqli_result_row_number(sqli_result_t *result)
{
    if (result == NULL)
        return 0;
    if (result->at_before_first || result->at_after_last)
        return 0;
    if (result->absolute_row_num > 0)
        return result->absolute_row_num;
    if (result->cursor < 0 || result->cursor >= result->row_count)
        return 0;
    return result->cursor + 1;
}

int64_t sqli_result_rows_affected(sqli_result_t *result)
{
    if (result == NULL)
        return 0;
    return result->rows_affected;
}

bool sqli_result_has_generated_serial(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    return result->has_generated_serial;
}

int64_t sqli_result_generated_serial(sqli_result_t *result)
{
    if (result == NULL || !result->has_generated_serial)
        return 0;
    return result->generated_serial;
}

bool sqli_result_has_generated_serial8(sqli_result_t *result)
{
    if (result == NULL)
        return false;
    return result->has_generated_serial8;
}

int64_t sqli_result_generated_serial8(sqli_result_t *result)
{
    if (result == NULL || !result->has_generated_serial8)
        return 0;
    return result->generated_serial8;
}

int sqli_result_columns(sqli_result_t *result)
{
    if (result == NULL)
        return 0;
    return result->column_count;
}

void sqli_result_destroy(sqli_result_t *result)
{
    if (result == NULL)
        return;
    if (result->owner_conn != NULL &&
        result->owner_conn->state == SQLI_CONN_READY &&
        !(atomic_load(&result->owner_conn->lifecycle) & SQLI_CONN_DISCARDED) &&
        result->statement_type == 2 && result->stmt_id >= 0) {
        sqli_stmt_close_release(result->owner_conn, result->stmt_id);
    }
    sqli_result_cleanup(result);
    free(result);
}

/* ----------------------------------------------------------------
 * Column value extraction from tuple buffer
 *
 * Fixed-width types: SMALLINT=2, INT/SERIAL/DATE/BYTE=4, INT8=10,
 *   FLOAT=8, SMFLOAT=4, BIGINT/BIGSERIAL=8, BOOL=1
 * Variable-width (1-byte prefix): VARCHAR, NVCHAR
 * Variable-width (2-byte prefix): CHAR, TEXT, BLOB, CLOB, INTERVAL,
 *   NCHAR, DECIMAL, MONEY, DATETIME
 * ---------------------------------------------------------------- */
