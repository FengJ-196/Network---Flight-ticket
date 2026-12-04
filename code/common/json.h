#ifndef FLIGHT_JSON_H
#define FLIGHT_JSON_H

#include <stdbool.h>
#include <stddef.h>

#define FRAME_MAX (1024 * 1024)
#define JSON_NONE (-1)

typedef enum {
    JSON_MISSING, JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT
} JsonType;

typedef struct JsonToken JsonToken;
typedef struct {
    const char *source;
    char *strings;
    JsonToken *tokens;
    int count, capacity;
    size_t length, position, used;
} Json;

bool json_parse(Json *doc, const char *source, size_t length);
void json_free(Json *doc);
JsonType json_type(const Json *doc, int token);
int json_get(const Json *doc, int token, const char *key);
int json_first(const Json *doc, int token);
int json_next(const Json *doc, int token);
const char *json_key(const Json *doc, int token);
const char *json_text(const Json *doc, int token);
const char *json_text_field(const Json *doc, int object, const char *key);
bool json_integer(const Json *doc, int token, long long *result);

typedef struct {
    char *text;
    size_t length, capacity;
    bool failed;
} Buffer;

void buffer_free(Buffer *buffer);
void buffer_bytes(Buffer *buffer, const char *text, size_t length);
void buffer_add(Buffer *buffer, const char *text);
void buffer_format(Buffer *buffer, const char *format, ...);
void buffer_string(Buffer *buffer, const char *text);
/* Append a field to the currently open object. */
void buffer_member(Buffer *object, const char *key);
void buffer_string_member(Buffer *object, const char *key, const char *value);
void buffer_pretty(Buffer *out, const Json *doc, int token, int depth);
void buffer_log_json(Buffer *out, const Json *doc, bool pretty);
void buffer_token(Buffer *buffer, const Json *doc, int token);

#endif
