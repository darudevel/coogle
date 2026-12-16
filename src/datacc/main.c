/* coogle-datacc - merge stubs + documentation, validate, normalize, emit.
 *
 * Usage: coogle-datacc [repo-root]     (default ".")
 * Reads  <root>/data/stubs/<lib>/ JSON files, <root>/data/src/<lib>/ JSON files,
 *        <root>/data/aliases.json, <root>/data/tags.json, tests/search_cases.json
 * Writes <root>/web/db/{index.js,<lib>.js,cases.js}, <root>/build/coogle.db,
 *        <root>/build/report.txt, <root>/dist/Coogle/share/coogle/coogle.db
 */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "cdecl.h"
#include "ctype_norm.h"
#include "db.h"
#include "json.h"
#include "search.h"

/* ------------------------------------------------------------------ */
/* Globals / utilities                                                */
/* ------------------------------------------------------------------ */

static Arena g_arena;
static int g_errors = 0;

static void errf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    g_errors++;
}

typedef struct {
    char **items;
    int n, cap;
} StrVec;

static void sv_push(StrVec *v, const char *s) {
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 16;
        v->items = (char **)realloc(v->items, (size_t)v->cap * sizeof(char *));
        if (!v->items) abort();
    }
    v->items[v->n++] = arena_strdup(&g_arena, s);
}

static void sv_pushf(StrVec *v, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *buf = (char *)arena_alloc(&g_arena, (size_t)n + 1);
    vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 16;
        v->items = (char **)realloc(v->items, (size_t)v->cap * sizeof(char *));
        if (!v->items) abort();
    }
    v->items[v->n++] = buf;
}

typedef struct {
    char *data;
    size_t len, cap;
} TextBuf;

static void tb_append(TextBuf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 4096;
        while (nc < b->len + n + 1) nc *= 2;
        b->data = (char *)realloc(b->data, nc);
        if (!b->data) abort();
        b->cap = nc;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void tb_puts(TextBuf *b, const char *s) { tb_append(b, s, strlen(s)); }

static bool write_text_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        errf("cannot write %s", path);
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    if (!ok) errf("write failed for %s", path);
    return ok;
}

static bool file_exists(const char *path) {
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void ensure_dir(const char *path) {
    char tmp[MAX_PATH * 2];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            CreateDirectoryA(tmp, NULL);
            *p = saved;
        }
    }
    CreateDirectoryA(tmp, NULL);
}

static void ensure_parent_dir(const char *file_path) {
    char tmp[MAX_PATH * 2];
    snprintf(tmp, sizeof(tmp), "%s", file_path);
    char *slash = strrchr(tmp, '/');
    char *bslash = strrchr(tmp, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        *slash = '\0';
        ensure_dir(tmp);
    }
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* List *.json files in dir (sorted full paths). Returns count (malloc'd list). */
static int list_json_files(const char *dir, char ***out_files) {
    *out_files = NULL;
    char pattern[MAX_PATH * 2];
    snprintf(pattern, sizeof(pattern), "%s\\*.json", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    char **files = NULL;
    int n = 0, cap = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            files = (char **)realloc(files, (size_t)cap * sizeof(char *));
            if (!files) abort();
        }
        char full[MAX_PATH * 2];
        snprintf(full, sizeof(full), "%s/%s", dir, fd.cFileName);
        files[n++] = arena_strdup(&g_arena, full);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (n > 1) qsort(files, (size_t)n, sizeof(char *), cmp_strp);
    *out_files = files;
    return n;
}

/* ------------------------------------------------------------------ */
/* JSON helpers                                                       */
/* ------------------------------------------------------------------ */

static cJSON *jget(const cJSON *obj, const char *key) {
    if (!obj || !cJSON_IsObject(obj)) return NULL;
    return cJSON_GetObjectItemCaseSensitive(obj, key);
}

static bool is_str(const cJSON *v) { return v && cJSON_IsString(v) && v->valuestring; }
static bool is_nonempty_str(const cJSON *v) { return is_str(v) && v->valuestring[0] != '\0'; }
static bool is_bool_or_null(const cJSON *v) { return v && (cJSON_IsBool(v) || cJSON_IsNull(v)); }

static void jset_str(cJSON *obj, const char *key, const char *val) {
    cJSON_DeleteItemFromObjectCaseSensitive(obj, key);
    cJSON_AddStringToObject(obj, key, val ? val : "");
}

static void jset_bool(cJSON *obj, const char *key, bool val) {
    cJSON_DeleteItemFromObjectCaseSensitive(obj, key);
    cJSON_AddBoolToObject(obj, key, val ? 1 : 0);
}

/* ------------------------------------------------------------------ */
/* Tags                                                               */
/* ------------------------------------------------------------------ */

static StrVec g_tags;

static bool tag_exists(const char *tag) {
    for (int i = 0; i < g_tags.n; i++) {
        if (strcmp(g_tags.items[i], tag) == 0) return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Stubs                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    char *id, *name, *lib, *header, *signature;
    char **params;
    int nparams;
    bool variadic;
    int lib_index;
    CSignature sig;
    char *norm_sig;
} Stub;

static Stub *g_stubs = NULL;
static int g_nstubs = 0, g_stub_cap = 0;

static int cmp_stub_id(const void *a, const void *b) {
    const Stub *sa = (const Stub *)a;
    const Stub *sb = (const Stub *)b;
    if (sa->lib_index != sb->lib_index) return sa->lib_index - sb->lib_index;
    return strcmp(sa->id, sb->id);
}

/* Global id-sorted index into g_stubs */
static int *g_id_order = NULL;

static int cmp_stub_id_only(const void *a, const void *b) {
    int ia = *(const int *)a, ib = *(const int *)b;
    return strcmp(g_stubs[ia].id, g_stubs[ib].id);
}

static void build_id_index(void) {
    g_id_order = (int *)malloc((size_t)(g_nstubs ? g_nstubs : 1) * sizeof(int));
    if (!g_id_order) abort();
    for (int i = 0; i < g_nstubs; i++) g_id_order[i] = i;
    qsort(g_id_order, (size_t)g_nstubs, sizeof(int), cmp_stub_id_only);
}

static int lookup_stub(const char *id) {
    if (!id) return -1;
    int lo = 0, hi = g_nstubs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(g_stubs[g_id_order[mid]].id, id);
        if (c == 0) return g_id_order[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void load_stubs(const char *root) {
    for (int li = 0; li < COOGLE_NLIBS; li++) {
        char dir[MAX_PATH * 2];
        snprintf(dir, sizeof(dir), "%s/data/stubs/%s", root, COOGLE_LIBS[li]);
        char **files = NULL;
        int nf = list_json_files(dir, &files);
        for (int fi = 0; fi < nf; fi++) {
            char jerr[256];
            cJSON *rootj = json_parse_file(files[fi], jerr, sizeof(jerr));
            if (!rootj) {
                errf("%s: %s", files[fi], jerr);
                continue;
            }
            if (!cJSON_IsArray(rootj)) {
                errf("%s: top-level value must be an array", files[fi]);
                cJSON_Delete(rootj);
                continue;
            }
            int idx = 0;
            for (cJSON *it = rootj->child; it; it = it->next, idx++) {
                if (!cJSON_IsObject(it)) {
                    errf("%s[%d]: stub must be an object", files[fi], idx);
                    continue;
                }
                const char *id = json_string(it, "id");
                const char *name = json_string(it, "name");
                const char *lib = json_string(it, "lib");
                const char *header = json_string(it, "header");
                const char *sig = json_string(it, "signature");
                if (!is_nonempty_str(jget(it, "id")) || !is_nonempty_str(jget(it, "name")) ||
                    !is_nonempty_str(jget(it, "lib")) || !is_nonempty_str(jget(it, "header")) ||
                    !is_nonempty_str(jget(it, "signature"))) {
                    errf("%s[%d]: stub missing id/name/lib/header/signature", files[fi], idx);
                    continue;
                }
                if (strcmp(lib, COOGLE_LIBS[li]) != 0) {
                    errf("%s[%d]: stub %s has lib '%s' in folder '%s'", files[fi], idx, id, lib, COOGLE_LIBS[li]);
                    continue;
                }
                cJSON *jparams = jget(it, "params");
                if (!jparams || !cJSON_IsArray(jparams)) {
                    errf("%s[%d]: stub %s missing params array", files[fi], idx, id);
                    continue;
                }
                int np = cJSON_GetArraySize(jparams);
                Stub s;
                memset(&s, 0, sizeof(s));
                s.id = arena_strdup(&g_arena, id);
                s.name = arena_strdup(&g_arena, name);
                s.lib = arena_strdup(&g_arena, lib);
                s.header = arena_strdup(&g_arena, header);
                s.signature = arena_strdup(&g_arena, sig);
                s.lib_index = li;
                s.nparams = np;
                s.params = (char **)arena_calloc(&g_arena, (size_t)(np > 0 ? np : 1), sizeof(char *));
                int pi = 0;
                bool bad = false;
                for (cJSON *p = jparams->child; p; p = p->next, pi++) {
                    if (!is_str(p)) {
                        errf("%s[%d]: stub %s param %d is not a string", files[fi], idx, id, pi);
                        bad = true;
                        break;
                    }
                    if (p->valuestring[0] == '\0') {
                        s.params[pi] = arena_printf(&g_arena, "arg%d", pi + 1);
                    } else {
                        s.params[pi] = arena_strdup(&g_arena, p->valuestring);
                    }
                }
                if (bad) continue;
                cJSON *jv = jget(it, "variadic");
                s.variadic = jv && cJSON_IsBool(jv) && cJSON_IsTrue(jv);

                CParser parser;
                parser.arena = &g_arena;
                parser.error = NULL;
                if (!cdecl_parse_c_signature(&parser, s.signature, &s.sig)) {
                    errf("%s: stub %s: signature does not parse: %s (%s)", files[fi], id,
                         s.signature, parser.error ? parser.error : "?");
                    continue;
                }
                if (s.sig.nparams != np) {
                    errf("%s: stub %s: signature has %d parameters but params array has %d",
                         files[fi], id, s.sig.nparams, np);
                    continue;
                }
                s.variadic = s.sig.variadic;
                s.norm_sig = csig_canon(&parser, &s.sig);

                if (g_nstubs == g_stub_cap) {
                    g_stub_cap = g_stub_cap ? g_stub_cap * 2 : 256;
                    g_stubs = (Stub *)realloc(g_stubs, (size_t)g_stub_cap * sizeof(Stub));
                    if (!g_stubs) abort();
                }
                g_stubs[g_nstubs++] = s;
            }
            cJSON_Delete(rootj);
        }
    }
    if (g_nstubs == 0) {
        errf("no stub entries found under %s/data/stubs (run the extractor first)", root);
        return;
    }
    qsort(g_stubs, (size_t)g_nstubs, sizeof(Stub), cmp_stub_id);
    for (int i = 1; i < g_nstubs; i++) {
        if (strcmp(g_stubs[i - 1].id, g_stubs[i].id) == 0) {
            errf("duplicate stub id '%s'", g_stubs[i].id);
        }
    }
    build_id_index();
}

/* ------------------------------------------------------------------ */
/* Source loading and validation                                      */
/* ------------------------------------------------------------------ */

static cJSON **g_src_docs = NULL; /* aligned with g_stubs; NULL = stub only */
static const char **g_src_files = NULL;

typedef struct {
    int stub_only;
    int alloc_no_free;
    int owned_no_alloc;
} WarnCounts;

static WarnCounts g_warn;
static StrVec g_warn_lines;

static bool param_name_exists(const Stub *s, const char *name) {
    for (int i = 0; i < s->nparams; i++) {
        if (strcmp(s->params[i], name) == 0) return true;
    }
    return false;
}

static bool check_id_ref(const char *id, const char *what, const char *file, const char *eid) {
    if (lookup_stub(id) < 0) {
        errf("%s: %s: %s references unknown id '%s'", file, eid, what, id);
        return false;
    }
    return true;
}

static void validate_params(cJSON *e, const Stub *s, const char *file) {
    const char *eid = s->id;
    cJSON *params = jget(e, "params");
    if (!params || !cJSON_IsArray(params)) {
        errf("%s: %s: params must be an array", file, eid);
        return;
    }
    int n = cJSON_GetArraySize(params);
    if (n != s->nparams) {
        errf("%s: %s: params has %d entries but the prototype has %d parameters", file, eid, n, s->nparams);
        return;
    }
    int i = 0;
    for (cJSON *p = params->child; p; p = p->next, i++) {
        if (!cJSON_IsObject(p)) {
            errf("%s: %s: params[%d] must be an object", file, eid, i);
            continue;
        }
        const char *name = json_string(p, "name");
        if (!name) {
            errf("%s: %s: params[%d].name missing", file, eid, i);
        } else if (strcmp(name, s->params[i]) != 0) {
            errf("%s: %s: params[%d].name is '%s' but the prototype has '%s'", file, eid, i, name, s->params[i]);
        }
        const char *dir = json_string(p, "dir");
        if (!dir || (strcmp(dir, "in") != 0 && strcmp(dir, "out") != 0 && strcmp(dir, "inout") != 0)) {
            errf("%s: %s: params[%d].dir must be in/out/inout", file, eid, i);
        }
        if (!is_nonempty_str(jget(p, "desc"))) {
            errf("%s: %s: params[%d].desc must be a non-empty string", file, eid, i);
        }
        cJSON *nullable = jget(p, "nullable");
        if (nullable && !is_bool_or_null(nullable)) {
            errf("%s: %s: params[%d].nullable must be bool or null", file, eid, i);
        }
        cJSON *size_param = jget(p, "size_param");
        if (size_param && !cJSON_IsNull(size_param)) {
            if (!is_str(size_param) || !param_name_exists(s, size_param->valuestring)) {
                errf("%s: %s: params[%d].size_param does not name a parameter", file, eid, i);
            }
        }
        cJSON *nul = jget(p, "nul_terminated");
        if (nul && !cJSON_IsBool(nul)) {
            errf("%s: %s: params[%d].nul_terminated must be bool", file, eid, i);
        }
    }
}

static void validate_memory(cJSON *e, const Stub *s, const char *file) {
    const char *eid = s->id;
    cJSON *mem = jget(e, "memory");
    if (!mem || !cJSON_IsObject(mem)) {
        errf("%s: %s: memory object missing", file, eid);
        return;
    }
    cJSON *alloc = jget(mem, "allocates");
    bool alloc_set = false;
    if (!alloc) {
        errf("%s: %s: memory.allocates missing", file, eid);
    } else if (cJSON_IsBool(alloc)) {
        if (cJSON_IsTrue(alloc)) {
            errf("%s: %s: memory.allocates must be false or an object", file, eid);
        }
    } else if (cJSON_IsObject(alloc)) {
        alloc_set = true;
        if (!is_nonempty_str(jget(alloc, "what"))) {
            errf("%s: %s: memory.allocates.what must be a non-empty string", file, eid);
        }
        cJSON *fw = jget(alloc, "free_with");
        if (fw && !cJSON_IsNull(fw)) {
            if (!is_str(fw)) {
                errf("%s: %s: memory.allocates.free_with must be an id or null", file, eid);
            } else {
                check_id_ref(fw->valuestring, "memory.allocates.free_with", file, eid);
            }
        } else {
            g_warn.alloc_no_free++;
            sv_pushf(&g_warn_lines, "warning: %s: allocates is set but free_with is missing", eid);
        }
    } else {
        errf("%s: %s: memory.allocates must be false or an object", file, eid);
    }
    cJSON *frees = jget(mem, "frees");
    if (!frees || !cJSON_IsBool(frees)) errf("%s: %s: memory.frees must be a boolean", file, eid);
    cJSON *mut = jget(mem, "mutates");
    if (!mut || !cJSON_IsArray(mut)) {
        errf("%s: %s: memory.mutates must be an array", file, eid);
    } else {
        int mi = 0;
        for (cJSON *m = mut->child; m; m = m->next, mi++) {
            if (!is_str(m) || !param_name_exists(s, m->valuestring)) {
                errf("%s: %s: memory.mutates[%d] does not name a parameter", file, eid, mi);
            }
        }
    }
    cJSON *hs = jget(mem, "hidden_state");
    if (!hs) errf("%s: %s: memory.hidden_state missing (string or null)", file, eid);
    else if (!cJSON_IsNull(hs) && !is_str(hs)) errf("%s: %s: memory.hidden_state must be string or null", file, eid);
    cJSON *rpi = jget(mem, "returns_ptr_into");
    if (!rpi) errf("%s: %s: memory.returns_ptr_into missing (param name, \"static\" or null)", file, eid);
    else if (!cJSON_IsNull(rpi)) {
        if (!is_str(rpi) || (strcmp(rpi->valuestring, "static") != 0 && !param_name_exists(s, rpi->valuestring))) {
            errf("%s: %s: memory.returns_ptr_into must be null, a parameter name, or \"static\"", file, eid);
        }
    }
    cJSON *pair = jget(mem, "pair");
    if (!pair) errf("%s: %s: memory.pair missing (id or null)", file, eid);
    else if (!cJSON_IsNull(pair)) {
        if (!is_str(pair)) errf("%s: %s: memory.pair must be an id or null", file, eid);
        else check_id_ref(pair->valuestring, "memory.pair", file, eid);
    }
    cJSON *own = jget(jget(e, "returns"), "ownership");
    if (own && is_str(own) && strcmp(own->valuestring, "owned") == 0 && !alloc_set) {
        g_warn.owned_no_alloc++;
        sv_pushf(&g_warn_lines, "warning: %s: returns.ownership is owned but memory.allocates is false", eid);
    }
}

static void validate_src_entry(cJSON *e, const Stub *s, const char *file) {
    const char *eid = s->id;
    cJSON *v;
    if ((v = jget(e, "name")) && is_str(v) && strcmp(v->valuestring, s->name) != 0)
        errf("%s: %s: name '%s' differs from stub '%s'", file, eid, v->valuestring, s->name);
    if ((v = jget(e, "lib")) && is_str(v) && strcmp(v->valuestring, s->lib) != 0)
        errf("%s: %s: lib '%s' differs from stub '%s'", file, eid, v->valuestring, s->lib);
    if ((v = jget(e, "header")) && is_str(v) && strcmp(v->valuestring, s->header) != 0)
        errf("%s: %s: header '%s' differs from stub '%s'", file, eid, v->valuestring, s->header);
    if ((v = jget(e, "signature")) && is_str(v) && strcmp(v->valuestring, s->signature) != 0)
        errf("%s: %s: signature differs from the header prototype in the stub", file, eid);

    if (!is_nonempty_str(jget(e, "since"))) errf("%s: %s: since must be a non-empty string", file, eid);
    if (!is_nonempty_str(jget(e, "summary"))) errf("%s: %s: summary must be a non-empty string", file, eid);

    validate_params(e, s, file);

    cJSON *ret = jget(e, "returns");
    if (!ret || !cJSON_IsObject(ret)) {
        errf("%s: %s: returns object missing", file, eid);
    } else {
        if (!is_nonempty_str(jget(ret, "desc"))) errf("%s: %s: returns.desc must be a non-empty string", file, eid);
        const char *own = json_string(ret, "ownership");
        if (!own || (strcmp(own, "owned") != 0 && strcmp(own, "borrowed") != 0 &&
                     strcmp(own, "static") != 0 && strcmp(own, "none") != 0)) {
            errf("%s: %s: returns.ownership must be owned/borrowed/static/none", file, eid);
        }
        cJSON *oe = jget(ret, "on_error");
        if (oe && !cJSON_IsNull(oe) && !is_str(oe))
            errf("%s: %s: returns.on_error must be a string or null", file, eid);
    }

    cJSON *errno_a = jget(e, "errno");
    if (errno_a) {
        if (!cJSON_IsArray(errno_a)) errf("%s: %s: errno must be an array of strings", file, eid);
        else for (cJSON *x = errno_a->child; x; x = x->next)
            if (!is_str(x)) errf("%s: %s: errno entries must be strings", file, eid);
    }

    validate_memory(e, s, file);

    cJSON *safety = jget(e, "safety");
    if (!safety || !cJSON_IsObject(safety)) {
        errf("%s: %s: safety object missing", file, eid);
    } else {
        static const char *const keys[6] = {
            "thread_safe", "reentrant", "async_signal_safe",
            "bounds_checked", "deprecated", "dangerous"
        };
        for (int k = 0; k < 6; k++) {
            cJSON *b = jget(safety, keys[k]);
            if (!b) errf("%s: %s: safety.%s missing", file, eid, keys[k]);
            else if (!is_bool_or_null(b)) errf("%s: %s: safety.%s must be bool or null", file, eid, keys[k]);
        }
        cJSON *alts = jget(safety, "alternatives");
        if (!alts || !cJSON_IsArray(alts)) {
            errf("%s: %s: safety.alternatives must be an array", file, eid);
        } else {
            int ai = 0;
            for (cJSON *a = alts->child; a; a = a->next, ai++) {
                if (!is_str(a)) errf("%s: %s: safety.alternatives[%d] must be an id string", file, eid, ai);
                else check_id_ref(a->valuestring, "safety.alternatives", file, eid);
            }
        }
    }

    if (!is_nonempty_str(jget(e, "implementation")))
        errf("%s: %s: implementation must be a non-empty string", file, eid);
    cJSON *pit = jget(e, "pitfalls");
    if (!pit || !cJSON_IsArray(pit)) errf("%s: %s: pitfalls must be an array of strings", file, eid);
    else for (cJSON *x = pit->child; x; x = x->next)
        if (!is_str(x)) errf("%s: %s: pitfalls entries must be strings", file, eid);
    if (!is_str(jget(e, "example"))) errf("%s: %s: example must be a string", file, eid);

    cJSON *sa = jget(e, "see_also");
    if (!sa || !cJSON_IsArray(sa)) {
        errf("%s: %s: see_also must be an array", file, eid);
    } else {
        int si = 0;
        for (cJSON *x = sa->child; x; x = x->next, si++) {
            if (!is_str(x)) errf("%s: %s: see_also[%d] must be an id string", file, eid, si);
            else check_id_ref(x->valuestring, "see_also", file, eid);
        }
    }

    cJSON *tags = jget(e, "tags");
    if (!tags || !cJSON_IsArray(tags)) {
        errf("%s: %s: tags must be an array", file, eid);
    } else {
        for (cJSON *x = tags->child; x; x = x->next) {
            if (!is_str(x)) errf("%s: %s: tags entries must be strings", file, eid);
            else if (!tag_exists(x->valuestring))
                errf("%s: %s: unknown tag '%s' (not in data/tags.json)", file, eid, x->valuestring);
        }
    }

    cJSON *rev = jget(e, "reviewed");
    if (!rev || !cJSON_IsBool(rev)) errf("%s: %s: reviewed must be a boolean", file, eid);
    cJSON *nu = jget(e, "notes_uncertain");
    if (nu) {
        if (!cJSON_IsArray(nu)) errf("%s: %s: notes_uncertain must be an array of strings", file, eid);
        else for (cJSON *x = nu->child; x; x = x->next)
            if (!is_str(x)) errf("%s: %s: notes_uncertain entries must be strings", file, eid);
    }
}

static void load_src(const char *root) {
    g_src_docs = (cJSON **)arena_calloc(&g_arena, (size_t)(g_nstubs > 0 ? g_nstubs : 1), sizeof(cJSON *));
    g_src_files = (const char **)arena_calloc(&g_arena, (size_t)(g_nstubs > 0 ? g_nstubs : 1), sizeof(char *));
    for (int li = 0; li < COOGLE_NLIBS; li++) {
        char dir[MAX_PATH * 2];
        snprintf(dir, sizeof(dir), "%s/data/src/%s", root, COOGLE_LIBS[li]);
        char **files = NULL;
        int nf = list_json_files(dir, &files);
        for (int fi = 0; fi < nf; fi++) {
            char jerr[256];
            cJSON *rootj = json_parse_file(files[fi], jerr, sizeof(jerr));
            if (!rootj) {
                errf("%s: %s", files[fi], jerr);
                continue;
            }
            if (!cJSON_IsArray(rootj)) {
                errf("%s: top-level value must be an array", files[fi]);
                cJSON_Delete(rootj);
                continue;
            }
            int idx = 0;
            for (cJSON *it = rootj->child; it; it = it->next, idx++) {
                if (!cJSON_IsObject(it)) {
                    errf("%s[%d]: entry must be an object", files[fi], idx);
                    continue;
                }
                const char *id = json_string(it, "id");
                if (!is_nonempty_str(jget(it, "id"))) {
                    errf("%s[%d]: entry missing string id", files[fi], idx);
                    continue;
                }
                int si = lookup_stub(id);
                if (si < 0) {
                    errf("%s: %s: no stub with this id (prototypes come from headers)", files[fi], id);
                    continue;
                }
                if (g_src_docs[si]) {
                    errf("%s: %s: duplicate source entry (already defined in %s)", files[fi], id, g_src_files[si]);
                    continue;
                }
                g_src_docs[si] = it;
                g_src_files[si] = arena_strdup(&g_arena, files[fi]);
                validate_src_entry(it, &g_stubs[si], g_src_files[si]);
            }
            /* keep rootj alive: entries point into it */
        }
    }
    /* pair symmetry */
    for (int i = 0; i < g_nstubs; i++) {
        if (!g_src_docs[i]) continue;
        cJSON *pair = jget(jget(g_src_docs[i], "memory"), "pair");
        if (!pair || !is_str(pair)) continue;
        int bi = lookup_stub(pair->valuestring);
        if (bi < 0) continue; /* already reported */
        if (!g_src_docs[bi]) {
            errf("%s: %s: memory.pair = '%s' but that entry has no source docs on the other side",
                 g_src_files[i], g_stubs[i].id, pair->valuestring);
            continue;
        }
        cJSON *bp = jget(jget(g_src_docs[bi], "memory"), "pair");
        if (!bp || !is_str(bp) || strcmp(bp->valuestring, g_stubs[i].id) != 0) {
            errf("%s: %s: memory.pair = '%s' is not symmetric (the target does not point back)",
                 g_src_files[i], g_stubs[i].id, pair->valuestring);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Merging / index emission                                           */
/* ------------------------------------------------------------------ */

static int ownership_code(const char *s) {
    if (!s) return COOGLE_OWN_NONE;
    if (strcmp(s, "owned") == 0) return COOGLE_OWN_OWNED;
    if (strcmp(s, "borrowed") == 0) return COOGLE_OWN_BORROWED;
    if (strcmp(s, "static") == 0) return COOGLE_OWN_STATIC;
    return COOGLE_OWN_NONE;
}

static void add_bool_or_null(cJSON *obj, const char *key, const cJSON *v) {
    if (!v || cJSON_IsNull(v)) cJSON_AddNullToObject(obj, key);
    else cJSON_AddBoolToObject(obj, key, cJSON_IsTrue(v));
}

static cJSON *synth_doc(const Stub *s) {
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "id", s->id);
    cJSON_AddStringToObject(d, "name", s->name);
    cJSON_AddStringToObject(d, "lib", s->lib);
    cJSON_AddStringToObject(d, "header", s->header);
    cJSON_AddStringToObject(d, "since", "unknown");
    cJSON_AddStringToObject(d, "signature", s->signature);
    char *sum = arena_printf(&g_arena, "Declared in %s. No documentation yet.", s->header);
    cJSON_AddStringToObject(d, "summary", sum);
    cJSON *params = cJSON_AddArrayToObject(d, "params");
    for (int i = 0; i < s->nparams; i++) {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "name", s->params[i]);
        cJSON_AddStringToObject(p, "dir", "in");
        cJSON_AddNullToObject(p, "nullable");
        cJSON_AddStringToObject(p, "desc", "");
        cJSON_AddItemToArray(params, p);
    }
    cJSON *ret = cJSON_AddObjectToObject(d, "returns");
    cJSON_AddStringToObject(ret, "desc", "");
    cJSON_AddStringToObject(ret, "ownership", "none");
    cJSON_AddNullToObject(ret, "on_error");
    cJSON_AddArrayToObject(d, "errno");
    cJSON *mem = cJSON_AddObjectToObject(d, "memory");
    cJSON_AddBoolToObject(mem, "allocates", 0);
    cJSON_AddBoolToObject(mem, "frees", 0);
    cJSON_AddArrayToObject(mem, "mutates");
    cJSON_AddNullToObject(mem, "hidden_state");
    cJSON_AddNullToObject(mem, "returns_ptr_into");
    cJSON_AddNullToObject(mem, "pair");
    cJSON *saf = cJSON_AddObjectToObject(d, "safety");
    cJSON_AddNullToObject(saf, "thread_safe");
    cJSON_AddNullToObject(saf, "reentrant");
    cJSON_AddNullToObject(saf, "async_signal_safe");
    cJSON_AddNullToObject(saf, "bounds_checked");
    cJSON_AddNullToObject(saf, "deprecated");
    cJSON_AddNullToObject(saf, "dangerous");
    cJSON_AddArrayToObject(saf, "alternatives");
    cJSON_AddStringToObject(d, "implementation", "");
    cJSON_AddArrayToObject(d, "pitfalls");
    cJSON_AddStringToObject(d, "example", "");
    cJSON_AddArrayToObject(d, "see_also");
    cJSON_AddArrayToObject(d, "tags");
    cJSON_AddBoolToObject(d, "reviewed", 0);
    cJSON_AddBoolToObject(d, "stub", 1);
    return d;
}

static cJSON *merged_doc(const Stub *s, const cJSON *src) {
    if (!src) return synth_doc(s);
    cJSON *d = cJSON_Duplicate(src, 1);
    jset_str(d, "id", s->id);
    jset_str(d, "name", s->name);
    jset_str(d, "lib", s->lib);
    jset_str(d, "header", s->header);
    jset_str(d, "signature", s->signature);
    jset_bool(d, "stub", false);
    if (!jget(d, "errno")) cJSON_AddArrayToObject(d, "errno");
    cJSON *ret = jget(d, "returns");
    if (ret && !jget(ret, "on_error")) cJSON_AddNullToObject(ret, "on_error");
    return d;
}

static uint32_t compute_flags(const cJSON *doc) {
    uint32_t f = 0;
    cJSON *mem = jget(doc, "memory");
    cJSON *alloc = jget(mem, "allocates");
    if (alloc && cJSON_IsObject(alloc)) f |= COOGLE_F_ALLOC;
    cJSON *frees = jget(mem, "frees");
    if (frees && cJSON_IsTrue(frees)) f |= COOGLE_F_FREES;
    cJSON *mut = jget(mem, "mutates");
    if (mut && cJSON_IsArray(mut) && cJSON_GetArraySize(mut) > 0) f |= COOGLE_F_MUTATES;
    cJSON *own = jget(jget(doc, "returns"), "ownership");
    if (own && is_str(own) && strcmp(own->valuestring, "static") == 0) f |= COOGLE_F_STATIC_BUF;
    cJSON *saf = jget(doc, "safety");
    if (saf) {
        if (cJSON_IsTrue(jget(saf, "thread_safe"))) f |= COOGLE_F_THREADSAFE;
        if (cJSON_IsTrue(jget(saf, "reentrant"))) f |= COOGLE_F_REENTRANT;
        if (cJSON_IsTrue(jget(saf, "deprecated"))) f |= COOGLE_F_DEPRECATED;
        if (cJSON_IsTrue(jget(saf, "dangerous"))) f |= COOGLE_F_DANGEROUS;
    }
    cJSON *rev = jget(doc, "reviewed");
    if (rev && cJSON_IsTrue(rev)) f |= COOGLE_F_REVIEWED;
    return f;
}

/* Build one index entry from a merged doc. */
static cJSON *build_index_entry(const cJSON *doc, const Stub *s, uint32_t flags) {
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "id", s->id);
    cJSON_AddStringToObject(e, "name", s->name);
    cJSON_AddStringToObject(e, "lib", s->lib);
    cJSON_AddStringToObject(e, "header", s->header);
    cJSON_AddStringToObject(e, "since", json_string(doc, "since") ? json_string(doc, "since") : "unknown");
    cJSON_AddStringToObject(e, "sig", s->signature);
    cJSON_AddStringToObject(e, "norm", s->norm_sig);
    cJSON_AddStringToObject(e, "summary", json_string(doc, "summary") ? json_string(doc, "summary") : "");
    cJSON_AddNumberToObject(e, "flags", (double)flags);
    cJSON_AddNumberToObject(e, "nparams", (double)s->nparams);
    cJSON_AddBoolToObject(e, "variadic", s->variadic);
    cJSON *ret = jget(doc, "returns");
    const char *own = ret ? json_string(ret, "ownership") : NULL;
    cJSON_AddNumberToObject(e, "own", ownership_code(own));

    cJSON *mem = jget(doc, "memory");
    cJSON *alloc = mem ? jget(mem, "allocates") : NULL;
    if (alloc && cJSON_IsObject(alloc)) {
        cJSON *a = cJSON_AddObjectToObject(e, "alloc");
        cJSON_AddStringToObject(a, "what", json_string(alloc, "what") ? json_string(alloc, "what") : "");
        const char *fw = json_string(alloc, "free_with");
        if (fw) cJSON_AddStringToObject(a, "free_with", fw);
        else cJSON_AddNullToObject(a, "free_with");
        if (fw) cJSON_AddStringToObject(e, "free_with", fw);
        else cJSON_AddNullToObject(e, "free_with");
    } else {
        cJSON_AddNullToObject(e, "alloc");
        cJSON_AddNullToObject(e, "free_with");
    }
    cJSON *mut = mem ? jget(mem, "mutates") : NULL;
    if (mut && cJSON_IsArray(mut)) cJSON_AddItemToObject(e, "mut", cJSON_Duplicate(mut, 1));
    else cJSON_AddArrayToObject(e, "mut");
    const char *pair = mem ? json_string(mem, "pair") : NULL;
    if (pair) cJSON_AddStringToObject(e, "pair", pair);
    else cJSON_AddNullToObject(e, "pair");
    const char *hidden = mem ? json_string(mem, "hidden_state") : NULL;
    if (hidden) cJSON_AddStringToObject(e, "hidden", hidden);
    else cJSON_AddNullToObject(e, "hidden");
    const char *rpi = mem ? json_string(mem, "returns_ptr_into") : NULL;
    if (rpi) cJSON_AddStringToObject(e, "ret_into", rpi);
    else cJSON_AddNullToObject(e, "ret_into");

    cJSON *saf = jget(doc, "safety");
    cJSON *alts = saf ? jget(saf, "alternatives") : NULL;
    if (alts && cJSON_IsArray(alts)) cJSON_AddItemToObject(e, "alts", cJSON_Duplicate(alts, 1));
    else cJSON_AddArrayToObject(e, "alts");
    const char *skeys[6] = { "thread_safe", "reentrant", "async_signal_safe", "bounds_checked", "deprecated", "dangerous" };
    const char *okeys[6] = { "thread", "reentrant", "signal", "bounds", "deprecated", "dangerous" };
    for (int k = 0; k < 6; k++) add_bool_or_null(e, okeys[k], saf ? jget(saf, skeys[k]) : NULL);
    cJSON_AddBoolToObject(e, "reviewed", (flags & COOGLE_F_REVIEWED) ? 1 : 0);
    cJSON_AddBoolToObject(e, "stub", cJSON_IsTrue(jget(doc, "stub")));
    return e;
}

/* ------------------------------------------------------------------ */
/* Main                                                               */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    const char *root = ".";
    bool check_only = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) check_only = true;
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: coogle-datacc [repo-root] [--check]\n"
                   "  --check  validate stubs, sources and cross references only; write nothing\n");
            return 0;
        } else if (argv[i][0] != '-') root = argv[i];
    }
    arena_init(&g_arena, 256 * 1024);
    SetConsoleOutputCP(CP_UTF8);

    /* aliases.json raw text (embedded) */
    char aliases_path[MAX_PATH * 2];
    snprintf(aliases_path, sizeof(aliases_path), "%s/data/aliases.json", root);
    size_t aliases_len = 0;
    char *aliases_text = json_read_file(aliases_path, &aliases_len);
    if (!aliases_text) {
        fprintf(stderr, "error: cannot read %s\n", aliases_path);
        return 1;
    }
    {
        char jerr[256];
        cJSON *aj = json_parse_string(aliases_text, jerr, sizeof(jerr));
        if (!aj || !cJSON_IsObject(aj)) {
            fprintf(stderr, "error: %s: %s\n", aliases_path, aj ? "must be an object" : jerr);
            return 1;
        }
        cJSON_Delete(aj);
    }

    /* tags.json */
    char tags_path[MAX_PATH * 2];
    snprintf(tags_path, sizeof(tags_path), "%s/data/tags.json", root);
    {
        char jerr[256];
        cJSON *tj = json_parse_file(tags_path, jerr, sizeof(jerr));
        if (!tj || !cJSON_IsObject(tj)) {
            fprintf(stderr, "error: %s: %s\n", tags_path, tj ? "must be an object" : jerr);
            return tj ? 1 : 1;
        }
        for (cJSON *t = tj->child; t; t = t->next) sv_push(&g_tags, t->string ? t->string : "");
        cJSON_Delete(tj);
    }

    load_stubs(root);
    if (g_errors) {
        fprintf(stderr, "coogle-datacc: %d error(s) in stubs; aborting\n", g_errors);
        return 1;
    }
    load_src(root);
    if (g_errors) {
        fprintf(stderr, "coogle-datacc: %d validation error(s); nothing written\n", g_errors);
        return 1;
    }
    if (check_only) {
        int ndocs = 0;
        for (int i = 0; i < g_nstubs; i++) if (g_src_docs[i]) ndocs++;
        printf("datacc check: ok (%d stubs, %d documented entries)\n", g_nstubs, ndocs);
        for (int i = 0; i < g_warn_lines.n; i++) printf("%s\n", g_warn_lines.items[i]);
        return 0;
    }

    /* Build outputs */
    cJSON *libs = cJSON_CreateArray();
    for (int i = 0; i < COOGLE_NLIBS; i++) cJSON_AddItemToArray(libs, cJSON_CreateString(COOGLE_LIBS[i]));
    cJSON *aliases_obj = cJSON_Parse(aliases_text);
    cJSON *entries_idx = cJSON_CreateArray();

    DbBuildEntry *db_entries = (DbBuildEntry *)calloc((size_t)g_nstubs, sizeof(DbBuildEntry));
    if (!db_entries) abort();
    char **doc_texts = (char **)calloc((size_t)g_nstubs, sizeof(char *));
    if (!doc_texts) abort();

    int *lib_stub = (int *)calloc(COOGLE_NLIBS, sizeof(int));
    int *lib_doc = (int *)calloc(COOGLE_NLIBS, sizeof(int));
    int *lib_rev = (int *)calloc(COOGLE_NLIBS, sizeof(int));
    int total_rev = 0;
    g_warn.stub_only = 0;

    for (int i = 0; i < g_nstubs; i++) {
        Stub *s = &g_stubs[i];
        cJSON *src = g_src_docs[i];
        cJSON *doc = merged_doc(s, src);
        uint32_t flags = compute_flags(doc);
        lib_stub[s->lib_index]++;
        if (src) {
            lib_doc[s->lib_index]++;
            if (flags & COOGLE_F_REVIEWED) { lib_rev[s->lib_index]++; total_rev++; }
        } else {
            g_warn.stub_only++;
        }
        cJSON *idx = build_index_entry(doc, s, flags);
        cJSON_AddItemToArray(entries_idx, idx);

        char *doc_text = json_print_compact(doc);
        if (!doc_text) abort();
        doc_texts[i] = doc_text;
        cJSON_Delete(doc);

        DbBuildEntry *be = &db_entries[i];
        memset(be, 0, sizeof(*be));
        be->id = s->id;
        be->name = s->name;
        be->lib = s->lib;
        be->header = s->header;
        be->since = arena_strdup(&g_arena, json_string(idx, "since") ? json_string(idx, "since") : "unknown");
        be->sig = s->signature;
        be->norm_sig = s->norm_sig;
        be->summary = arena_strdup(&g_arena, json_string(idx, "summary") ? json_string(idx, "summary") : "");
        /* lowercase name */
        size_t nl = strlen(s->name);
        char *lower = (char *)arena_alloc(&g_arena, nl + 1);
        for (size_t k = 0; k < nl; k++) lower[k] = (char)tolower((unsigned char)s->name[k]);
        lower[nl] = '\0';
        be->name_lower = lower;
        char *toks = (char *)arena_alloc(&g_arena, nl * 2 + 8);
        coogle_name_tokens(s->name, toks, nl * 2 + 8);
        be->tokens = toks;
        be->doc = doc_texts[i];
        be->doc_len = strlen(doc_texts[i]);
        be->flags = flags;
        be->lib_index = (uint32_t)s->lib_index;
        be->nparams = (uint8_t)s->nparams;
        be->variadic = s->variadic ? 1 : 0;
        {
            cJSON *ownj = jget(idx, "own");
            be->ownership = (uint8_t)(ownj ? (int)ownj->valuedouble : 0);
        }
    }

    int rc = 0;
    /* web/db/index.js - entries are stored as value arrays with a fixed key
     * list and expanded to the documented objects when the script loads, which
     * keeps the file small (under the ~1.5 MB startup budget). */
    {
        static const char *const INDEX_KEYS[] = {
            "id", "name", "lib", "header", "since", "sig", "norm", "summary",
            "flags", "nparams", "variadic", "own", "alloc", "free_with", "mut",
            "pair", "hidden", "ret_into", "alts", "thread", "reentrant",
            "signal", "bounds", "deprecated", "dangerous", "reviewed", "stub"
        };
        const int nkeys = (int)(sizeof(INDEX_KEYS) / sizeof(INDEX_KEYS[0]));
        char out[MAX_PATH * 2];
        snprintf(out, sizeof(out), "%s/web/db", root);
        ensure_dir(out);
        snprintf(out, sizeof(out), "%s/web/db/index.js", root);

        char *libs_json = json_print_compact(libs);
        char *aliases_json = json_print_compact(aliases_obj);
        cJSON_Delete(libs);
        cJSON_Delete(aliases_obj);
        if (!libs_json || !aliases_json) { fprintf(stderr, "error: out of memory\n"); return 1; }

        TextBuf tb = {0};
        tb_puts(&tb, "/* Coogle search index - generated by coogle-datacc; do not edit. */\n");
        tb_puts(&tb, "window.COOGLE_INDEX=(function(C){var K=[");
        for (int k = 0; k < nkeys; k++) {
            tb_puts(&tb, k ? ",\"" : "\"");
            tb_puts(&tb, INDEX_KEYS[k]);
            tb_puts(&tb, "\"");
        }
        tb_puts(&tb, "];var E=C.e,R=[],i,j,o;for(i=0;i<E.length;i++){o={};for(j=0;j<K.length;j++)o[K[j]]=E[i][j];R.push(o);}"
                    "return {v:1,libs:C.l,aliases:C.a,entries:R};})({\"l\":");
        tb_puts(&tb, libs_json);
        tb_puts(&tb, ",\"a\":");
        tb_puts(&tb, aliases_json);
        tb_puts(&tb, ",\"e\":[");
        int ei = 0;
        for (cJSON *ent = entries_idx->child; ent; ent = ent->next, ei++) {
            if (ei) tb_puts(&tb, ",");
            tb_puts(&tb, "[");
            for (int k = 0; k < nkeys; k++) {
                if (k) tb_puts(&tb, ",");
                cJSON *v = cJSON_GetObjectItemCaseSensitive(ent, INDEX_KEYS[k]);
                if (!v) {
                    tb_puts(&tb, "null");
                } else {
                    char *vs = json_print_compact(v);
                    if (!vs) abort();
                    tb_puts(&tb, vs);
                    free(vs);
                }
            }
            tb_puts(&tb, "]");
        }
        tb_puts(&tb, "]});\n");
        if (!write_text_file(out, tb.data, tb.len)) rc = 1;
        free(tb.data);
        free(libs_json);
        free(aliases_json);
        cJSON_Delete(entries_idx);
    }

    /* web/db/<lib>.js */
    for (int li = 0; li < COOGLE_NLIBS; li++) {
        char out[MAX_PATH * 2];
        snprintf(out, sizeof(out), "%s/web/db/%s.js", root, COOGLE_LIBS[li]);
        TextBuf tb = {0};
        tb_puts(&tb, "window.COOGLE_DOCS = window.COOGLE_DOCS || {};\nwindow.COOGLE_DOCS[\"");
        tb_puts(&tb, COOGLE_LIBS[li]);
        tb_puts(&tb, "\"] = {\n");
        bool first = true;
        for (int i = 0; i < g_nstubs; i++) {
            if (g_stubs[i].lib_index != li) continue;
            if (!first) tb_puts(&tb, ",\n");
            first = false;
            cJSON *idj = cJSON_CreateString(g_stubs[i].id);
            char *ids = json_print_compact(idj);
            cJSON_Delete(idj);
            tb_puts(&tb, "  ");
            tb_puts(&tb, ids);
            tb_puts(&tb, ": ");
            tb_puts(&tb, doc_texts[i]);
            free(ids);
        }
        tb_puts(&tb, "\n};\n");
        if (!write_text_file(out, tb.data, tb.len)) rc = 1;
        free(tb.data);
    }

    /* web/db/cases.js */
    {
        char cases_path[MAX_PATH * 2], cases_out[MAX_PATH * 2];
        snprintf(cases_path, sizeof(cases_path), "%s/tests/search_cases.json", root);
        snprintf(cases_out, sizeof(cases_out), "%s/web/db/cases.js", root);
        cJSON *cases = NULL;
        if (file_exists(cases_path)) {
            char jerr[256];
            cases = json_parse_file(cases_path, jerr, sizeof(jerr));
            if (!cases || !cJSON_IsArray(cases)) {
                errf("%s: %s", cases_path, cases ? "must be an array" : jerr);
                rc = 1;
            }
        }
        if (!cases) cases = cJSON_CreateArray();
        char *cj = json_print_compact(cases);
        cJSON_Delete(cases);
        if (cj) {
            TextBuf tb = {0};
            tb_puts(&tb, "window.COOGLE_CASES = ");
            tb_puts(&tb, cj);
            tb_puts(&tb, ";\n");
            if (!write_text_file(cases_out, tb.data, tb.len)) rc = 1;
            free(tb.data);
            free(cj);
        }
    }

    /* build/coogle.db (+ copy in dist) */
    {
        char outdb[MAX_PATH * 2];
        snprintf(outdb, sizeof(outdb), "%s/build/coogle.db", root);
        ensure_parent_dir(outdb);
        DbBuild build;
        build.aliases_json = aliases_text;
        build.entries = db_entries;
        build.nentries = g_nstubs;
        char dberr[256];
        if (!db_write_file(outdb, &build, dberr, sizeof(dberr))) {
            errf("%s", dberr);
            rc = 1;
        } else {
            char distdb[MAX_PATH * 2];
            snprintf(distdb, sizeof(distdb), "%s/dist/Coogle/share/coogle/coogle.db", root);
            ensure_parent_dir(distdb);
            if (!db_write_file(distdb, &build, dberr, sizeof(dberr))) {
                errf("%s", dberr);
                rc = 1;
            }
        }
    }

    /* build/report.txt */
    {
        TextBuf tb = {0};
        char line[512];
        tb_puts(&tb, "Coogle data report\n==================\n");
        snprintf(line, sizeof(line), "Stub entries:       %d\n", g_nstubs);
        tb_puts(&tb, line);
        int total_doc = 0;
        for (int i = 0; i < COOGLE_NLIBS; i++) total_doc += lib_doc[i];
        snprintf(line, sizeof(line), "Documented entries: %d\nReviewed entries:   %d\n\n", total_doc, total_rev);
        tb_puts(&tb, line);
        tb_puts(&tb, "Library   Stubs  Drafted  Reviewed  Coverage\n");
        for (int i = 0; i < COOGLE_NLIBS; i++) {
            double cov = lib_stub[i] ? (100.0 * lib_rev[i]) / lib_stub[i] : 0.0;
            snprintf(line, sizeof(line), "%-8s %6d %8d %9d  %6.1f%%\n",
                     COOGLE_LIBS[i], lib_stub[i], lib_doc[i], lib_rev[i], cov);
            tb_puts(&tb, line);
        }
        snprintf(line, sizeof(line), "%-8s %6d %8d %9d  %6.1f%%\n\n", "TOTAL", g_nstubs, total_doc, total_rev,
                 g_nstubs ? (100.0 * total_rev) / g_nstubs : 0.0);
        tb_puts(&tb, line);
        tb_puts(&tb, "Warnings\n--------\n");
        snprintf(line, sizeof(line), "stub-only entries without documentation: %d\n", g_warn.stub_only);
        tb_puts(&tb, line);
        snprintf(line, sizeof(line), "allocates without free_with: %d\n", g_warn.alloc_no_free);
        tb_puts(&tb, line);
        snprintf(line, sizeof(line), "returns.ownership owned without allocates: %d\n", g_warn.owned_no_alloc);
        tb_puts(&tb, line);
        if (g_warn_lines.n > 0) {
            tb_puts(&tb, "\nDetails:\n");
            for (int i = 0; i < g_warn_lines.n && i < 200; i++) {
                tb_puts(&tb, "  ");
                tb_puts(&tb, g_warn_lines.items[i]);
                tb_puts(&tb, "\n");
            }
            if (g_warn_lines.n > 200) tb_puts(&tb, "  ... (more warnings truncated)\n");
        }
        char report_path[MAX_PATH * 2];
        snprintf(report_path, sizeof(report_path), "%s/build/report.txt", root);
        if (!write_text_file(report_path, tb.data, tb.len)) rc = 1;
        fputs(tb.data, stdout);
        free(tb.data);
    }

    for (int i = 0; i < g_nstubs; i++) free(doc_texts[i]);
    free(doc_texts);
    free(db_entries);
    free(lib_stub);
    free(lib_doc);
    free(lib_rev);
    free(aliases_text);
    free(g_id_order);
    return rc ? 1 : 0;
}
