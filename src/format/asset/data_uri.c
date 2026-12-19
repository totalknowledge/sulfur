#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include "../asset_io_internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

int asset_hex_digit(unsigned char digit)
{
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    digit |= 32;
    return digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
}

static int escaped_octet(const char *payload, size_t size, size_t *position)
{
    const unsigned char digit = (unsigned char)payload[*position];
    if (digit != '%') {
        return digit;
    }
    if (size - *position < 3) {
        return -1;
    }
    const int high = asset_hex_digit((unsigned char)payload[*position + 1]);
    const int low = asset_hex_digit((unsigned char)payload[*position + 2]);
    *position += 2;
    return high >= 0 && low >= 0 ? high * 16 + low : -1;
}

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

sulfur_status asset_data_uri_decode_until(const char *uri, size_t max_bytes,
                                     char media_out[64], uint8_t **bytes_out,
                                     size_t *length_out, size_t *allocation, const asset_deadline *deadline)
{
    if (media_out == NULL || bytes_out == NULL || length_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bytes_out = NULL;
    *length_out = 0U;
    media_out[0] = '\0';
    if (allocation != NULL) {
        *allocation = 0;
    }
    if (uri == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    while (isspace((unsigned char)*uri)) ++uri;
    if (strncasecmp(uri, "data:", 5U) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *comma = strchr(uri + 5U, ',');
    if (comma == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const char *header = uri + 5U;
    size_t header_len = (size_t)(comma - header);
    bool is_base64 = false;
    const char *semi = memchr(header, ';', header_len);
    size_t media_len = semi != NULL ? (size_t)(semi - header) : header_len;
    if (media_len >= 64U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memcpy(media_out, header, media_len);
    media_out[media_len] = '\0';
    if (semi != NULL) {
        const char *p = semi;
        while (p < comma) {
            if ((size_t)(comma - p) >= 7U && strncmp(p, ";base64", 7U) == 0 &&
                (p + 7U == comma || p[7] == ';')) {
                is_base64 = true;
            }
            const char *next = memchr(p + 1U, ';', (size_t)(comma - (p + 1U)));
            p = next != NULL ? next : comma;
        }
    }
    const char *payload = comma + 1U;
    size_t payload_len = strlen(payload);
    size_t limit = max_bytes < SIZE_MAX ? max_bytes : SIZE_MAX - 1U;

    if (is_base64) {
        size_t capacity = (payload_len / 4U) * 3U + 3U;
        if (capacity > limit) {
            capacity = limit;
        }
        uint8_t *buf = malloc(capacity + 1U);
        if (buf == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size_t out = 0U;
        uint32_t quad = 0U;
        unsigned qcount = 0U, pad = 0U;
        bool finished = false;
        for (size_t i = 0U; i < payload_len; ++i) {
            if (deadline != NULL && i % 4096U == 0) {
                const sulfur_asset_failure failure = asset_deadline_check(deadline);
                if (failure != SULFUR_ASSET_FAILURE_NONE) {
                    free(buf);
                    return failure == SULFUR_ASSET_CANCELLED ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_RANGE;
                }
            }
            const int ch = escaped_octet(payload, payload_len, &i);
            if (ch < 0 || (finished && !isspace(ch))) {
                free(buf);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (isspace(ch)) continue;
            if (ch == '=') {
                quad <<= 6U;
                ++qcount;
                ++pad;
            } else {
                int v = b64_val(ch);
                if (v < 0 || pad > 0U) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                quad = (quad << 6U) | (uint32_t)v;
                ++qcount;
            }
            if (qcount == 4U) {
                if (pad > 2U || (pad != 0U &&
                    (quad & (pad == 2U ? 0xffffU : 0xffU)) != 0U)) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (3U - pad > capacity - out) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                buf[out++] = (uint8_t)((quad >> 16U) & 0xFFU);
                if (pad < 2U) buf[out++] = (uint8_t)((quad >> 8U) & 0xFFU);
                if (pad < 1U) buf[out++] = (uint8_t)(quad & 0xFFU);
                quad = 0U;
                qcount = 0U;
                finished = pad != 0U;
            }
        }
        if (qcount == 1U || (qcount != 0U && pad != 0U) ||
            (qcount == 2U && (quad & 15U) != 0U) ||
            (qcount == 3U && (quad & 3U) != 0U)) {
            free(buf);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (qcount == 2U) {
            if (capacity - out < 1U) { free(buf); return SULFUR_STATUS_INVALID_RANGE; }
            buf[out++] = (uint8_t)((quad >> 4U) & 0xFFU);
        } else if (qcount == 3U) {
            if (capacity - out < 2U) { free(buf); return SULFUR_STATUS_INVALID_RANGE; }
            buf[out++] = (uint8_t)((quad >> 10U) & 0xFFU);
            buf[out++] = (uint8_t)((quad >> 2U) & 0xFFU);
        }
        buf[out] = 0U;
        *bytes_out = buf;
        *length_out = out;
        if (allocation != NULL) {
            *allocation = capacity + 1U;
        }
        return SULFUR_STATUS_SUCCESS;
    }

    size_t capacity = payload_len < limit ? payload_len : limit;
    uint8_t *buf = malloc(capacity + 1U);
    if (buf == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t out = 0U;
    for (size_t i = 0U; i < payload_len; ++i) {
        if (deadline != NULL && i % 4096U == 0) {
            const sulfur_asset_failure failure = asset_deadline_check(deadline);
            if (failure != SULFUR_ASSET_FAILURE_NONE) {
                free(buf);
                return failure == SULFUR_ASSET_CANCELLED ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_RANGE;
            }
        }
        if (out == capacity) {
            free(buf);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const int byte = escaped_octet(payload, payload_len, &i);
        if (byte < 0) {
            free(buf);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        buf[out++] = (uint8_t)byte;
    }
    buf[out] = 0U;
    *bytes_out = buf;
    *length_out = out;
    if (allocation != NULL) {
        *allocation = capacity + 1U;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status asset_data_uri_decode(const char *uri, size_t max_bytes, char media[64],
    uint8_t **bytes, size_t *size, size_t *allocation)
{
    return asset_data_uri_decode_until(uri, max_bytes, media, bytes, size, allocation, NULL);
}

sulfur_status sulfur_asset_data_uri_decode(const char *uri, size_t max_bytes,
    char media[64], sulfur_asset_resource *resource)
{
    if (resource == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_asset_resource){0};
    uint8_t *bytes;
    size_t size;
    const sulfur_status status = asset_data_uri_decode(uri, max_bytes, media, &bytes, &size, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        *resource = (sulfur_asset_resource){bytes, size, asset_release_buffer, NULL};
    }
    return status;
}

sulfur_status sulfur_data_uri_decode(const char *uri, size_t max_bytes,
    char media_out[64], uint8_t **bytes_out, size_t *length_out)
{
    return asset_data_uri_decode(uri, max_bytes != 0U ? max_bytes : 64U * 1024U * 1024U,
        media_out, bytes_out, length_out, NULL);
}
