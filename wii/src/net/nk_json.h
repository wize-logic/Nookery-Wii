/* Minimal JSON reading, for GitHub's answer to the launcher's Check for updates
 * (melee-wii's so_json, the reader only).
 *
 * Reading works in place, without allocation: an NkJson is a view of one value
 * inside the original text, and lookups walk the text. */
#ifndef NK_JSON_H
#define NK_JSON_H

#include <stdint.h>

enum {
    NK_JSON_INVALID = 0,
    NK_JSON_NULL,
    NK_JSON_BOOL,
    NK_JSON_NUMBER,
    NK_JSON_STRING,
    NK_JSON_ARRAY,
    NK_JSON_OBJECT,
};

typedef struct {
    const char* start; /* the value's first character */
    const char* end;   /* one past its last */
} NkJson;

/* Parses a whole document: 0 when `text` holds exactly one valid value
 * (whitespace around it allowed) */
int nk_json_parse(NkJson* doc, const char* text, uint32_t len);
int nk_json_type(const NkJson* v);

/* An object's member: 0, with `out`, when `key` is there */
int nk_json_get(const NkJson* object, const char* key, NkJson* out);
/* An array's items */
int nk_json_count(const NkJson* array);
int nk_json_at(const NkJson* array, int index, NkJson* out);

/* A string, unescaped into `out` (UTF-8, always NUL-terminated): 0, or < 0
 * when it is not a string or does not fit (it is not cut short) */
int nk_json_string(const NkJson* v, char* out, int size);
/* A member's string, or `fallback` when it is missing or not a string */
void nk_json_get_string(const NkJson* object, const char* key, char* out, int size, const char* fallback);

#endif
