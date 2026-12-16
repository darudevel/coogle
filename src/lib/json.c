#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *json_read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[got] = '\0';
    if (len_out) *len_out = got;
    return buf;
}

cJSON *json_parse_string(const char *text, char *err, size_t err_size) {
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(text, strlen(text), &end, 0);
    if (!root) {
        if (err && err_size) {
            const char *ep = cJSON_GetErrorPtr();
            if (ep) {
                char snippet[64];
                size_t i = 0;
                while (ep[i] && ep[i] != '\n' && ep[i] != '\r' && i + 1 < sizeof(snippet)) {
                    snippet[i] = ep[i];
                    i++;
                }
                snippet[i] = '\0';
                snprintf(err, err_size, "JSON parse error near: %.60s", snippet);
            } else {
                snprintf(err, err_size, "JSON parse error");
            }
        }
        return NULL;
    }
    if (err && err_size) err[0] = '\0';
    return root;
}

cJSON *json_parse_file(const char *path, char *err, size_t err_size) {
    size_t len = 0;
    char *text = json_read_file(path, &len);
    (void)len;
    if (!text) {
        if (err && err_size) snprintf(err, err_size, "cannot read %s", path);
        return NULL;
    }
    cJSON *root = json_parse_string(text, err, err_size);
    free(text);
    return root;
}

char *json_print(const cJSON *item) {
    return cJSON_Print(item);
}

char *json_print_compact(const cJSON *item) {
    return cJSON_PrintUnformatted(item);
}

const char *json_string(const cJSON *obj, const char *key) {
    if (!obj || !cJSON_IsObject(obj)) return NULL;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!v || !cJSON_IsString(v)) return NULL;
    return v->valuestring;
}

int json_bool(const cJSON *obj, const char *key, int def) {
    if (!obj || !cJSON_IsObject(obj)) return def;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!v) return def;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    return def;
}

int json_has(const cJSON *obj, const char *key) {
    if (!obj || !cJSON_IsObject(obj)) return 0;
    return cJSON_GetObjectItemCaseSensitive(obj, key) != NULL;
}
