/* json.h - thin helpers around the vendored cJSON (MIT, third_party/cjson). */
#ifndef COOGLE_JSON_H
#define COOGLE_JSON_H

#include <stddef.h>
#include "cJSON.h"

/* Read a whole file into a malloc'd NUL-terminated buffer. NULL on error. */
char *json_read_file(const char *path, size_t *len_out);
/* Parse a JSON file. Returns NULL on I/O or parse error (sets *err if given). */
cJSON *json_parse_file(const char *path, char *err, size_t err_size);
/* Parse a NUL-terminated JSON string. */
cJSON *json_parse_string(const char *text, char *err, size_t err_size);
/* Formatted JSON text, malloc'd (caller frees). */
char *json_print(const cJSON *item);
/* Compact single-line JSON text, malloc'd (caller frees). */
char *json_print_compact(const cJSON *item);

/* Convenience accessors that never return a dangling pointer for wrong types. */
const char *json_string(const cJSON *obj, const char *key);
int json_bool(const cJSON *obj, const char *key, int def);
int json_has(const cJSON *obj, const char *key);

#endif
