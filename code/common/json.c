#include "json.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct JsonToken {
    JsonType type;
    int first, next;
    const char *key, *text;
    size_t start, end;
};

static bool valid_utf8(const unsigned char *text, size_t length)
{
    size_t i = 0;
    while (i < length) {
        unsigned c = text[i++];
        if (c < 0x80) continue;
        if (c < 0xc2 || c > 0xf4 || i == length) return false;
        unsigned bytes = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        unsigned low = c == 0xe0 ? 0xa0 : c == 0xf0 ? 0x90 : 0x80;
        unsigned high = c == 0xed ? 0x9f : c == 0xf4 ? 0x8f : 0xbf;
        if (length - i < bytes || text[i] < low || text[i] > high) return false;
        while (bytes-- > 0) {
            if ((text[i++] & 0xc0) != 0x80) return false;
        }
    }
    return true;
}

static char peek(const Json *doc)
{
    return doc->position < doc->length ? doc->source[doc->position] : '\0';
}

static bool take(Json *doc, char c)
{
    if (peek(doc) != c) return false;
    ++doc->position;
    return true;
}

static void whitespace(Json *doc)
{
    while (peek(doc) != '\0' && strchr(" \t\r\n", peek(doc))) ++doc->position;
}

static bool hex4(Json *doc, unsigned *value)
{
    *value = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned c = (unsigned char)peek(doc);
        unsigned digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return false;
        *value = (*value << 4) + digit;
        ++doc->position;
    }
    return true;
}

static bool unicode_escape(Json *doc)
{
    unsigned code, low;
    if (!hex4(doc, &code) || code == 0) return false;
    if (code >= 0xd800 && code <= 0xdbff) {
        if (!take(doc, '\\') || !take(doc, 'u') || !hex4(doc, &low) ||
            low < 0xdc00 || low > 0xdfff) return false;
        code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
    } else if (code >= 0xdc00 && code <= 0xdfff) {
        return false;
    }

    char *out = doc->strings + doc->used;
    if (code < 0x80) *out++ = (char)code;
    else if (code < 0x800) {
        *out++ = (char)(0xc0 | (code >> 6));
        *out++ = (char)(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        *out++ = (char)(0xe0 | (code >> 12));
        *out++ = (char)(0x80 | ((code >> 6) & 0x3f));
        *out++ = (char)(0x80 | (code & 0x3f));
    } else {
        *out++ = (char)(0xf0 | (code >> 18));
        *out++ = (char)(0x80 | ((code >> 12) & 0x3f));
        *out++ = (char)(0x80 | ((code >> 6) & 0x3f));
        *out++ = (char)(0x80 | (code & 0x3f));
    }
    doc->used = (size_t)(out - doc->strings);
    return true;
}

static const char *parse_string(Json *doc)
{
    if (!take(doc, '"')) return NULL;
    const char *result = doc->strings + doc->used;
    while (!take(doc, '"')) {
        unsigned char c = (unsigned char)peek(doc);
        if (c < 0x20) return NULL;
        ++doc->position;
        if (c == '\\') {
            c = (unsigned char)peek(doc);
            if (c == 0) return NULL;
            ++doc->position;
            const char *escapes = "\"\\/bfnrt";
            const char *escaped = strchr(escapes, c);
            if (escaped) c = (unsigned char)"\"\\/\b\f\n\r\t"[escaped - escapes];
            else if (c == 'u' && unicode_escape(doc)) continue;
            else return NULL;
        }
        doc->strings[doc->used++] = (char)c;
    }
    doc->strings[doc->used++] = '\0';
    return result;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool digits(Json *doc)
{
    if (!digit(peek(doc))) return false;
    do { ++doc->position; } while (digit(peek(doc)));
    return true;
}

static bool parse_number(Json *doc)
{
    take(doc, '-');
    if (!take(doc, '0') && !digits(doc)) return false;
    if (take(doc, '.') && !digits(doc)) return false;
    if (take(doc, 'e') || take(doc, 'E')) {
        if (!take(doc, '+')) take(doc, '-');
        return digits(doc);
    }
    return true;
}

static int parse_value(Json *doc, unsigned depth);

static bool parse_children(Json *doc, int parent, bool object, unsigned depth)
{
    char end = object ? '}' : ']';
    int previous = JSON_NONE;
    unsigned members = 0;
    whitespace(doc);
    if (take(doc, end)) return true;
    do {
        whitespace(doc);
        const char *key = NULL;
        if (object) {
            if (++members > 128) return false;
            key = parse_string(doc);
            if (!key || json_get(doc, parent, key) != JSON_NONE) return false;
            whitespace(doc);
            if (!take(doc, ':')) return false;
        }
        int child = parse_value(doc, depth + 1);
        if (child == JSON_NONE) return false;
        doc->tokens[child].key = key;
        if (previous == JSON_NONE) doc->tokens[parent].first = child;
        else doc->tokens[previous].next = child;
        previous = child;
        whitespace(doc);
    } while (take(doc, ','));
    return take(doc, end);
}

static bool literal(Json *doc, const char *value)
{
    size_t length = strlen(value);
    if (doc->length - doc->position < length ||
        memcmp(doc->source + doc->position, value, length) != 0) return false;
    doc->position += length;
    return true;
}

static int parse_value(Json *doc, unsigned depth)
{
    if (depth > 32 || doc->count >= 65536) return JSON_NONE;
    if (doc->count == doc->capacity) {
        int capacity = doc->capacity ? doc->capacity * 2 : 32;
        JsonToken *tokens = realloc(doc->tokens, (size_t)capacity * sizeof(*tokens));
        if (!tokens) return JSON_NONE;
        doc->tokens = tokens;
        doc->capacity = capacity;
    }
    whitespace(doc);
    int index = doc->count++;
    doc->tokens[index] = (JsonToken){.first = JSON_NONE, .next = JSON_NONE,
                                     .start = doc->position};
    if (take(doc, '{')) {
        doc->tokens[index].type = JSON_OBJECT;
        if (!parse_children(doc, index, true, depth)) return JSON_NONE;
    } else if (take(doc, '[')) {
        doc->tokens[index].type = JSON_ARRAY;
        if (!parse_children(doc, index, false, depth)) return JSON_NONE;
    } else if (peek(doc) == '"') {
        doc->tokens[index].type = JSON_STRING;
        doc->tokens[index].text = parse_string(doc);
        if (!doc->tokens[index].text) return JSON_NONE;
    } else if (literal(doc, "null")) doc->tokens[index].type = JSON_NULL;
    else if (literal(doc, "true") || literal(doc, "false")) doc->tokens[index].type = JSON_BOOL;
    else if (parse_number(doc)) doc->tokens[index].type = JSON_NUMBER;
    else return JSON_NONE;
    doc->tokens[index].end = doc->position;
    return index;
}

bool json_parse(Json *doc, const char *source, size_t length)
{
    *doc = (Json){.source = source, .length = length};
    if (length > FRAME_MAX || !valid_utf8((const unsigned char *)source, length)) return false;
    doc->strings = malloc(length + 1);
    if (!doc->strings || parse_value(doc, 0) == JSON_NONE) return false;
    whitespace(doc);
    return doc->position == length;
}

void json_free(Json *doc)
{
    free(doc->tokens);
    free(doc->strings);
}

JsonType json_type(const Json *doc, int token)
{
    return token < 0 || token >= doc->count ? JSON_MISSING : doc->tokens[token].type;
}

int json_first(const Json *doc, int token)
{
    return json_type(doc, token) == JSON_MISSING ? JSON_NONE : doc->tokens[token].first;
}

int json_next(const Json *doc, int token)
{
    return json_type(doc, token) == JSON_MISSING ? JSON_NONE : doc->tokens[token].next;
}

const char *json_key(const Json *doc, int token)
{
    return json_type(doc, token) == JSON_MISSING ? NULL : doc->tokens[token].key;
}

int json_get(const Json *doc, int token, const char *key)
{
    if (json_type(doc, token) != JSON_OBJECT) return JSON_NONE;
    for (int child = json_first(doc, token); child != JSON_NONE; child = json_next(doc, child)) {
        if (strcmp(doc->tokens[child].key, key) == 0) return child;
    }
    return JSON_NONE;
}

const char *json_text(const Json *doc, int token)
{
    return json_type(doc, token) == JSON_STRING ? doc->tokens[token].text : NULL;
}

const char *json_text_field(const Json *doc, int object, const char *key)
{
    return json_text(doc, json_get(doc, object, key));
}

bool json_integer(const Json *doc, int token, long long *result)
{
    if (json_type(doc, token) != JSON_NUMBER) return false;
    const JsonToken *node = &doc->tokens[token];
    char number[24];
    size_t length = node->end - node->start;
    if (length >= sizeof(number)) return false;
    memcpy(number, doc->source + node->start, length);
    number[length] = '\0';
    char *end;
    errno = 0;
    *result = strtoll(number, &end, 10);
    return errno == 0 && *end == '\0';
}

static bool reserve(Buffer *buffer, size_t length)
{
    if (buffer->failed) return false;
    if (length > FRAME_MAX - buffer->length) {
        buffer->failed = true;
        return false;
    }
    size_t required = buffer->length + length + 1;
    if (required <= buffer->capacity) return true;
    size_t capacity = buffer->capacity ? buffer->capacity : 256;
    while (capacity < required) capacity *= 2;
    char *text = realloc(buffer->text, capacity);
    if (!text) {
        buffer->failed = true;
        return false;
    }
    buffer->text = text;
    buffer->capacity = capacity;
    return true;
}

void buffer_bytes(Buffer *buffer, const char *text, size_t length)
{
    if (!reserve(buffer, length)) return;
    memcpy(buffer->text + buffer->length, text, length);
    buffer->length += length;
    buffer->text[buffer->length] = '\0';
}

void buffer_free(Buffer *buffer)
{
    free(buffer->text);
    *buffer = (Buffer){0};
}

void buffer_add(Buffer *buffer, const char *text)
{
    buffer_bytes(buffer, text, strlen(text));
}

void buffer_format(Buffer *buffer, const char *format, ...)
{
    if (buffer->failed) return;
    va_list arguments, copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0) buffer->failed = true;
    else if (reserve(buffer, (size_t)length)) {
        vsnprintf(buffer->text + buffer->length, (size_t)length + 1, format, arguments);
        buffer->length += (size_t)length;
    }
    va_end(arguments);
}

void buffer_string(Buffer *buffer, const char *text)
{
    if (!text) {
        buffer_add(buffer, "null");
        return;
    }
    buffer_add(buffer, "\"");
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '"' || *p == '\\') buffer_format(buffer, "\\%c", *p);
        else if (*p < 0x20) buffer_format(buffer, "\\u%04x", (unsigned)*p);
        else buffer_bytes(buffer, (const char *)p, 1);
    }
    buffer_add(buffer, "\"");
}

void buffer_member(Buffer *object, const char *key)
{
    if (object->length && object->text[object->length - 1] != '{') buffer_add(object, ",");
    buffer_string(object, key);
    buffer_add(object, ":");
}

void buffer_string_member(Buffer *object, const char *key, const char *value)
{
    buffer_member(object, key);
    buffer_string(object, value);
}

void buffer_token(Buffer *buffer, const Json *doc, int token)
{
    JsonType type = json_type(doc, token);
    if (type == JSON_STRING) {
        buffer_string(buffer, json_text(doc, token));
    } else if (type == JSON_OBJECT || type == JSON_ARRAY) {
        buffer_add(buffer, type == JSON_OBJECT ? "{" : "[");
        bool first = true;
        int ordered[128], count = 0;
        if (type == JSON_OBJECT) {
            for (int child = json_first(doc, token); child != JSON_NONE; child = json_next(doc, child)) {
                int position = count++;
                while (position > 0 && strcmp(json_key(doc, child), json_key(doc, ordered[position - 1])) < 0) {
                    ordered[position] = ordered[position - 1];
                    --position;
                }
                ordered[position] = child;
            }
        }
        int position = 0;
        for (int child = type == JSON_OBJECT ? (count ? ordered[0] : JSON_NONE) : json_first(doc, token);
             child != JSON_NONE;
             child = type == JSON_OBJECT ? (++position < count ? ordered[position] : JSON_NONE) : json_next(doc, child)) {
            if (!first) buffer_add(buffer, ",");
            first = false;
            if (type == JSON_OBJECT) {
                buffer_string(buffer, json_key(doc, child));
                buffer_add(buffer, ":");
            }
            buffer_token(buffer, doc, child);
        }
        buffer_add(buffer, type == JSON_OBJECT ? "}" : "]");
    } else if (type != JSON_MISSING) {
        const JsonToken *node = &doc->tokens[token];
        buffer_bytes(buffer, doc->source + node->start, node->end - node->start);
    } else {
        buffer_add(buffer, "null");
    }
}

static void render_json(Buffer *out, const Json *doc, int token, int depth, bool pretty, bool redact)
{
    const char *key = json_key(doc, token);
    JsonType type = json_type(doc, token);
    if (redact && key && (!strcmp(key, "password") || (!strcmp(key, "sessionId") && type != JSON_NULL))) {
        buffer_string(out, "<redacted>");
        return;
    }
    if (type != JSON_OBJECT && type != JSON_ARRAY) {
        buffer_token(out, doc, token);
        return;
    }
    buffer_add(out, type == JSON_OBJECT ? "{" : "[");
    bool first = true;
    for (int child = json_first(doc, token); child != JSON_NONE; child = json_next(doc, child)) {
        if (!first) buffer_add(out, ",");
        first = false;
        if (pretty) buffer_format(out, "\n%*s", (depth + 1) * 2, "");
        if (type == JSON_OBJECT) {
            buffer_string(out, json_key(doc, child));
            buffer_add(out, pretty ? ": " : ":");
        }
        render_json(out, doc, child, depth + 1, pretty, redact);
    }
    if (pretty && !first) buffer_format(out, "\n%*s", depth * 2, "");
    buffer_add(out, type == JSON_OBJECT ? "}" : "]");
}

void buffer_pretty(Buffer *out, const Json *doc, int token, int depth)
{
    render_json(out, doc, token, depth, true, false);
}

void buffer_log_json(Buffer *out, const Json *doc, bool pretty)
{
    render_json(out, doc, 0, 0, pretty, true);
}
