#include "gltf_internal.h"

#include <string.h>

typedef struct json_cursor {
    const unsigned char *at, *end;
    const asset_deadline *deadline;
    size_t next_check;
} json_cursor;

static bool digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static void whitespace(json_cursor *json)
{
    while (json->at != json->end &&
        (*json->at == ' ' || *json->at == '\t' || *json->at == '\r' || *json->at == '\n')) {
        ++json->at;
    }
}

static bool consume(json_cursor *json, unsigned char expected)
{
    if (json->at == json->end || *json->at != expected) {
        return false;
    }
    ++json->at;
    return true;
}

static bool utf8(json_cursor *json, unsigned char first)
{
    const unsigned length = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (first < 0xc2 || first > 0xf4 || (size_t)(json->end - json->at) < length) {
        return false;
    }
    const unsigned char second = *json->at;
    if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
        (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) {
        return false;
    }
    for (unsigned i = 0; i < length; ++i) {
        if ((*json->at++ & 0xc0U) != 0x80U) {
            return false;
        }
    }
    return true;
}

static int unicode_escape(json_cursor *json)
{
    if (json->end - json->at < 4) {
        return -1;
    }
    int point = 0;
    for (size_t i = 0; i < 4; ++i) {
        const int digit = asset_hex_digit(*json->at++);
        if (digit < 0) {
            return -1;
        }
        point = point * 16 + digit;
    }
    return point;
}

static bool string(json_cursor *json)
{
    if (!consume(json, '"')) {
        return false;
    }
    while (json->at != json->end) {
        const unsigned char c = *json->at++;
        if (c == '"') {
            return true;
        }
        if (c < 32U || (c >= 128U && !utf8(json, c))) {
            return false;
        }
        if (c != '\\') {
            continue;
        }
        if (json->at == json->end || *json->at == 0) {
            return false;
        }
        const unsigned char escape = *json->at++;
        if (escape == 'u') {
            const int point = unicode_escape(json);
            if (point < 0 || (point >= 0xdc00 && point <= 0xdfff)) {
                return false;
            }
            if (point >= 0xd800 && point <= 0xdbff) {
                if (!consume(json, '\\') || !consume(json, 'u')) {
                    return false;
                }
                const int low = unicode_escape(json);
                if (low < 0xdc00 || low > 0xdfff) {
                    return false;
                }
            }
        } else if (strchr("\"\\/bfnrt", escape) == NULL) {
            return false;
        }
    }
    return false;
}

static bool digits(json_cursor *json)
{
    const unsigned char *begin = json->at;
    while (json->at != json->end && digit(*json->at)) {
        ++json->at;
    }
    return json->at != begin;
}

static bool number(json_cursor *json)
{
    consume(json, '-');
    if (!consume(json, '0') && !digits(json)) {
        return false;
    }
    if (consume(json, '.') && !digits(json)) {
        return false;
    }
    if (consume(json, 'e') || consume(json, 'E')) {
        if (!consume(json, '+')) {
            consume(json, '-');
        }
        return digits(json);
    }
    return true;
}

static bool value(json_cursor *json, unsigned depth)
{
    whitespace(json);
    const size_t remaining = (size_t)(json->end - json->at);
    if (remaining == 0 || depth > 128) {
        return false;
    }
    if (remaining <= json->next_check) {
        if (asset_deadline_check(json->deadline) != SULFUR_ASSET_FAILURE_NONE) {
            return false;
        }
        json->next_check = remaining > 4096 ? remaining - 4096 : 0;
    }
    if (*json->at == '"') {
        return string(json);
    }
    const bool object = *json->at == '{';
    if (object || *json->at == '[') {
        ++json->at;
        const unsigned char end = object ? '}' : ']';
        whitespace(json);
        if (consume(json, end)) {
            return true;
        }
        do {
            whitespace(json);
            if (object) {
                if (!string(json)) {
                    return false;
                }
                whitespace(json);
                if (!consume(json, ':')) {
                    return false;
                }
            }
            if (!value(json, depth + 1U)) {
                return false;
            }
            whitespace(json);
        } while (consume(json, ','));
        return consume(json, end);
    }
    const char *literal = *json->at == 't' ? "true" : *json->at == 'f' ? "false" :
        *json->at == 'n' ? "null" : NULL;
    if (literal == NULL) {
        return number(json);
    }
    const size_t length = strlen(literal);
    if (length > remaining || memcmp(json->at, literal, length) != 0) {
        return false;
    }
    json->at += length;
    return true;
}

bool gltf_json_valid(const void *data, size_t size, const asset_deadline *deadline)
{
    const unsigned char *bytes = data;
    json_cursor json = {bytes, bytes + size, deadline, size};
    if (!value(&json, 0)) {
        return false;
    }
    whitespace(&json);
    return json.at == json.end;
}
