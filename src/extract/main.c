/*
 * coogle-extract - clang AST JSON -> Coogle stub JSON
 *
 * Reads the output of:
 *     clang ... -Xclang -ast-dump=json -fsyntax-only wrapper.c > ast.json
 * in a single streaming pass (the JSON can be several hundred MB), walks
 * FunctionDecl nodes whose effective source location is inside --root, and
 * writes one JSON array of stub entries per header:
 *
 *     <out-dir>/<lib>/<sanitized-header>.json
 *
 * Each stub entry:
 *     {
 *       "id":        "libc/strtok",
 *       "name":      "strtok",
 *       "lib":       "libc",
 *       "header":    "string.h",
 *       "signature": "char *strtok(char *restrict str, const char *restrict delim);",
 *       "params":    ["str", "delim"],
 *       "variadic":  false
 *     }
 *
 * Usage:
 *   coogle-extract <ast.json> --root <dir-prefix> --out-dir <dir>
 *                  ( --lib <lib> [--allowlist <file>]
 *                    | --iso-allowlist <file> [--posix-allowlist <file>] )
 *                  [--param-names <file>] [--name-prefix <pfx>]
 *                  [--header-prefix <pfx>] [--header-basename]
 *                  [--no-static] [--verbose]
 *
 * Options:
 *   --lib <lib>              Library id for every emitted stub (sdl, raylib,
 *                            curl, glfw, win32, ...). Mutually exclusive with
 *                            --iso-allowlist/--posix-allowlist.
 *   --root <dir>             Only declarations whose effective file starts
 *                            with this directory prefix are considered.
 *                            Comparison is case-insensitive and accepts '/'
 *                            or '\' (Windows paths).
 *   --out-dir <dir>          Writes <dir>/<lib>/<file>.json. Files with zero
 *                            stubs are not written.
 *   --allowlist <file>       Keep only function names listed in <file> (one
 *                            name per line, '#' comments and blank lines
 *                            ignored).
 *   --iso-allowlist <file>   ISO C function names -> lib "libc".
 *   --posix-allowlist <file> POSIX function names -> lib "posix" (names in
 *                            the ISO list take precedence).
 *   --param-names <file>     Optional curated parameter names for functions
 *                            whose headers declare unnamed parameters (musl).
 *                            Lines: "funcname: name1, name2, ...". Names are
 *                            only used for parameters that have no name in
 *                            the AST.
 *   --name-prefix <pfx>      Keep only function names starting with <pfx>.
 *   --header-prefix <pfx>    Prefix added to the header field, e.g. "SDL3/"
 *                            (not used in the output file name).
 *   --header-basename        Use only the basename of the declaration file
 *                            in the header field (Win32).
 *   --no-static              Skip static and inline functions.
 *   --verbose                Print statistics to stderr.
 *
 * Notes on clang's AST JSON:
 *   - "loc" omits "file" (and "line") when unchanged from the previously
 *     printed location anywhere in the dump. We track the last printed file
 *     in document order across every node's "loc" and "range".
 *   - A macro-expanded location is { spellingLoc, expansionLoc }; the
 *     effective location is expansionLoc (or spellingLoc if no expansion).
 *   - includedFrom.file is the includer, never the declaration's file, and
 *     does not affect the last-printed-file state.
 *   - Function type "qualType" may carry trailing __attribute__((...)) and
 *     clang-internal spelling such as __size_t; these are normalized away.
 *     Parameter types come from ParmVarDecl qualTypes (which preserve
 *     restrict and typedefs lost by the function type).
 *   - Function types returning a pointer to function use clang's abstract
 *     declarator spelling, e.g. "void (*(int, void (*)(int)))(int)" for
 *     signal(); these are reassembled as "void (*signal(int, ...))(int);".
 */

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "coogle-extract: out of memory\n");
        exit(1);
    }
    return p;
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fprintf(stderr, "coogle-extract: out of memory\n");
        exit(1);
    }
    return q;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = (char *)xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static void fatal(const char *msg, const char *arg)
{
    if (arg)
        fprintf(stderr, "coogle-extract: %s: %s\n", msg, arg);
    else
        fprintf(stderr, "coogle-extract: %s\n", msg);
    exit(1);
}

static int ci_equal_n(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (tolower(ca) != tolower(cb))
            return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Growable string buffer                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb)
{
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static void sb_free(StrBuf *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = sb->cap = 0;
}

static void sb_reserve(StrBuf *sb, size_t extra)
{
    size_t need = sb->len + extra + 1;
    if (need > sb->cap) {
        size_t nc = sb->cap ? sb->cap : 64;
        while (nc < need)
            nc *= 2;
        sb->data = (char *)xrealloc(sb->data, nc);
        sb->cap = nc;
    }
}

static void sb_putc(StrBuf *sb, char c)
{
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

static void sb_puts(StrBuf *sb, const char *s)
{
    size_t n = strlen(s);
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_putn(StrBuf *sb, const char *s, size_t n)
{
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static char *sb_take(StrBuf *sb)
{
    if (!sb->data)
        return xstrdup("");
    char *p = sb->data;
    sb->data = NULL;
    sb->len = sb->cap = 0;
    return p;
}

/* ------------------------------------------------------------------ */
/* String hash set (allowlists, seen ids)                              */
/* ------------------------------------------------------------------ */

typedef struct {
    char **slots; /* NULL = empty */
    size_t cap;   /* power of two */
    size_t count;
} StrSet;

static uint64_t fnv1a(const char *s, size_t n)
{
    uint64_t h = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= (unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void set_init(StrSet *st)
{
    st->cap = 64;
    st->count = 0;
    st->slots = (char **)calloc(st->cap, sizeof(char *));
    if (!st->slots)
        fatal("out of memory", NULL);
}

static void set_free(StrSet *st)
{
    size_t i;
    for (i = 0; i < st->cap; i++)
        free(st->slots[i]);
    free(st->slots);
    st->slots = NULL;
    st->cap = st->count = 0;
}

static void set_grow(StrSet *st)
{
    size_t ncap = st->cap * 2;
    char **ns = (char **)calloc(ncap, sizeof(char *));
    size_t i;
    if (!ns)
        fatal("out of memory", NULL);
    for (i = 0; i < st->cap; i++) {
        char *s = st->slots[i];
        if (s) {
            size_t j = (size_t)fnv1a(s, strlen(s)) & (ncap - 1);
            while (ns[j])
                j = (j + 1) & (ncap - 1);
            ns[j] = s;
        }
    }
    free(st->slots);
    st->slots = ns;
    st->cap = ncap;
}

static int set_contains(const StrSet *st, const char *s)
{
    size_t j;
    if (!st->slots || st->cap == 0)
        return 0;
    j = (size_t)fnv1a(s, strlen(s)) & (st->cap - 1);
    while (st->slots[j]) {
        if (strcmp(st->slots[j], s) == 0)
            return 1;
        j = (j + 1) & (st->cap - 1);
    }
    return 0;
}

/* Adds s (copying it). Returns 1 if newly added, 0 if already present. */
static int set_add(StrSet *st, const char *s)
{
    size_t j;
    if ((st->count + 1) * 10 >= st->cap * 7)
        set_grow(st);
    j = (size_t)fnv1a(s, strlen(s)) & (st->cap - 1);
    while (st->slots[j]) {
        if (strcmp(st->slots[j], s) == 0)
            return 0;
        j = (j + 1) & (st->cap - 1);
    }
    st->slots[j] = xstrdup(s);
    st->count++;
    return 1;
}

/* ------------------------------------------------------------------ */
/* File path intern table (string -> int id, 1-based; 0 = none)        */
/* ------------------------------------------------------------------ */

typedef struct {
    char **strs; /* strs[id-1] */
    size_t count;
    size_t cap;
    int *table; /* open addressing, ids, 0 = empty */
    size_t tcap;
} Intern;

static void intern_init(Intern *in)
{
    in->strs = NULL;
    in->count = 0;
    in->cap = 0;
    in->tcap = 1024;
    in->table = (int *)calloc(in->tcap, sizeof(int));
    if (!in->table)
        fatal("out of memory", NULL);
}

static void intern_free(Intern *in)
{
    size_t i;
    for (i = 0; i < in->count; i++)
        free(in->strs[i]);
    free(in->strs);
    free(in->table);
    memset(in, 0, sizeof(*in));
}

static void intern_rehash(Intern *in, size_t ntcap)
{
    int *nt = (int *)calloc(ntcap, sizeof(int));
    size_t i;
    if (!nt)
        fatal("out of memory", NULL);
    for (i = 0; i < in->count; i++) {
        const char *s = in->strs[i];
        size_t j = (size_t)fnv1a(s, strlen(s)) & (ntcap - 1);
        while (nt[j])
            j = (j + 1) & (ntcap - 1);
        nt[j] = (int)(i + 1);
    }
    free(in->table);
    in->table = nt;
    in->tcap = ntcap;
}

static int intern_add(Intern *in, const char *s)
{
    size_t j;
    if ((in->count + 1) * 10 >= in->tcap * 7)
        intern_rehash(in, in->tcap * 2);
    j = (size_t)fnv1a(s, strlen(s)) & (in->tcap - 1);
    while (in->table[j]) {
        int id = in->table[j];
        if (strcmp(in->strs[id - 1], s) == 0)
            return id;
        j = (j + 1) & (in->tcap - 1);
    }
    if (in->count == in->cap) {
        in->cap = in->cap ? in->cap * 2 : 64;
        in->strs = (char **)xrealloc(in->strs, in->cap * sizeof(char *));
    }
    in->strs[in->count] = xstrdup(s);
    in->count++;
    in->table[j] = (int)in->count;
    return (int)in->count;
}

static const char *intern_get(const Intern *in, int id)
{
    if (id <= 0 || (size_t)id > in->count)
        return NULL;
    return in->strs[id - 1];
}

/* ------------------------------------------------------------------ */
/* Buffered JSON reader                                                */
/* ------------------------------------------------------------------ */

#define READ_BUF_SIZE (1u << 20)

typedef struct {
    FILE *f;
    unsigned char buf[READ_BUF_SIZE];
    size_t len;
    size_t pos;
    size_t line;
    const char *path;
    int error;
} Reader;

static void reader_init(Reader *r, FILE *f, const char *path)
{
    r->f = f;
    r->len = 0;
    r->pos = 0;
    r->line = 1;
    r->path = path;
    r->error = 0;
}

static int r_fill(Reader *r)
{
    if (r->pos < r->len)
        return 0;
    r->len = fread(r->buf, 1, READ_BUF_SIZE, r->f);
    r->pos = 0;
    if (r->len == 0) {
        if (ferror(r->f)) {
            fprintf(stderr, "coogle-extract: read error on %s\n", r->path);
            r->error = 1;
        }
        return -1;
    }
    return 0;
}

static int r_peek(Reader *r)
{
    if (r->pos >= r->len && r_fill(r) != 0)
        return -1;
    return r->buf[r->pos];
}

static int r_get(Reader *r)
{
    int c = r_peek(r);
    if (c < 0)
        return -1;
    r->pos++;
    if (c == '\n')
        r->line++;
    return c;
}

static void r_ws(Reader *r)
{
    for (;;) {
        int c = r_peek(r);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v')
            r_get(r);
        else
            break;
    }
}

static void r_expect(Reader *r, char ch)
{
    int c;
    r_ws(r);
    c = r_get(r);
    if (c != (unsigned char)ch) {
        fprintf(stderr, "coogle-extract: %s:%zu: expected '%c'%s\n",
                r->path, r->line, ch,
                c < 0 ? " (unexpected end of file)" : "");
        exit(1);
    }
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static unsigned r_hex4(Reader *r)
{
    unsigned v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        int c = r_get(r);
        int h = hexval(c);
        if (h < 0) {
            fprintf(stderr, "coogle-extract: %s:%zu: bad \\u escape\n", r->path, r->line);
            exit(1);
        }
        v = (v << 4) | (unsigned)h;
    }
    return v;
}

static void sb_put_utf8(StrBuf *sb, unsigned cp)
{
    if (cp < 0x80) {
        sb_putc(sb, (char)cp);
    } else if (cp < 0x800) {
        sb_putc(sb, (char)(0xC0 | (cp >> 6)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        sb_putc(sb, (char)(0xE0 | (cp >> 12)));
        sb_putc(sb, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    } else {
        sb_putc(sb, (char)(0xF0 | (cp >> 18)));
        sb_putc(sb, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_putc(sb, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    }
}

/* Reads a JSON string (cursor on '"') appending decoded content to sb. */
static void r_string_sb(Reader *r, StrBuf *sb)
{
    int c;
    r_ws(r);
    c = r_get(r);
    if (c != '"') {
        fprintf(stderr, "coogle-extract: %s:%zu: expected string\n", r->path, r->line);
        exit(1);
    }
    for (;;) {
        c = r_get(r);
        if (c < 0) {
            fprintf(stderr, "coogle-extract: %s: unterminated string\n", r->path);
            exit(1);
        }
        if (c == '"')
            break;
        if (c == '\\') {
            int e = r_get(r);
            switch (e) {
            case '"': sb_putc(sb, '"'); break;
            case '\\': sb_putc(sb, '\\'); break;
            case '/': sb_putc(sb, '/'); break;
            case 'b': sb_putc(sb, '\b'); break;
            case 'f': sb_putc(sb, '\f'); break;
            case 'n': sb_putc(sb, '\n'); break;
            case 'r': sb_putc(sb, '\r'); break;
            case 't': sb_putc(sb, '\t'); break;
            case 'u': {
                unsigned cp = r_hex4(r);
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    int c1 = r_get(r);
                    int c2 = r_get(r);
                    if (c1 == '\\' && c2 == 'u') {
                        unsigned lo = r_hex4(r);
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else
                            cp = 0xFFFD;
                    } else {
                        cp = 0xFFFD;
                    }
                }
                sb_put_utf8(sb, cp);
                break;
            }
            case -1:
                fprintf(stderr, "coogle-extract: %s: unterminated escape\n", r->path);
                exit(1);
            default:
                fprintf(stderr, "coogle-extract: %s:%zu: bad escape\n", r->path, r->line);
                exit(1);
            }
        } else {
            sb_putc(sb, (char)c);
        }
    }
}

static char *r_string_alloc(Reader *r)
{
    StrBuf sb;
    sb_init(&sb);
    r_string_sb(r, &sb);
    return sb_take(&sb);
}

/* Reads a JSON string into a fixed buffer, truncating if needed. */
static void r_string_buf(Reader *r, char *out, size_t cap)
{
    StrBuf sb;
    sb_init(&sb);
    r_string_sb(r, &sb);
    if (cap > 0) {
        size_t n = sb.len < cap - 1 ? sb.len : cap - 1;
        if (n)
            memcpy(out, sb.data, n);
        out[n] = '\0';
    }
    sb_free(&sb);
}

static void r_skip_string(Reader *r)
{
    int c;
    r_ws(r);
    c = r_get(r);
    if (c != '"') {
        fprintf(stderr, "coogle-extract: %s:%zu: expected string\n", r->path, r->line);
        exit(1);
    }
    for (;;) {
        c = r_get(r);
        if (c < 0) {
            fprintf(stderr, "coogle-extract: %s: unterminated string\n", r->path);
            exit(1);
        }
        if (c == '"')
            break;
        if (c == '\\') {
            int e = r_get(r);
            if (e == 'u') {
                int i;
                for (i = 0; i < 4; i++)
                    r_get(r);
            } else if (e < 0) {
                fprintf(stderr, "coogle-extract: %s: unterminated escape\n", r->path);
                exit(1);
            }
        }
    }
}

static void r_skip_value(Reader *r)
{
    int c;
    r_ws(r);
    c = r_peek(r);
    if (c == '"') {
        r_skip_string(r);
    } else if (c == '{') {
        r_get(r);
        r_ws(r);
        if (r_peek(r) == '}') {
            r_get(r);
            return;
        }
        for (;;) {
            r_skip_string(r);
            r_expect(r, ':');
            r_skip_value(r);
            r_ws(r);
            c = r_get(r);
            if (c == ',')
                continue;
            if (c == '}')
                break;
            fprintf(stderr, "coogle-extract: %s:%zu: malformed object\n", r->path, r->line);
            exit(1);
        }
    } else if (c == '[') {
        r_get(r);
        r_ws(r);
        if (r_peek(r) == ']') {
            r_get(r);
            return;
        }
        for (;;) {
            r_skip_value(r);
            r_ws(r);
            c = r_get(r);
            if (c == ',')
                continue;
            if (c == ']')
                break;
            fprintf(stderr, "coogle-extract: %s:%zu: malformed array\n", r->path, r->line);
            exit(1);
        }
    } else {
        /* number, true, false, null */
        if (c < 0) {
            fprintf(stderr, "coogle-extract: %s: unexpected end of file\n", r->path);
            exit(1);
        }
        while (c >= 0 && c != ',' && c != ']' && c != '}' &&
               c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            r_get(r);
            c = r_peek(r);
        }
    }
}

static int r_bool(Reader *r)
{
    int c;
    r_ws(r);
    c = r_peek(r);
    if (c == 't') {
        r_get(r); r_get(r); r_get(r); r_get(r);
        return 1;
    }
    if (c == 'f') {
        r_get(r); r_get(r); r_get(r); r_get(r); r_get(r);
        return 0;
    }
    fprintf(stderr, "coogle-extract: %s:%zu: expected boolean\n", r->path, r->line);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* Extractor state                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    char *name;      /* may be NULL (unnamed param) */
    char *qual_type; /* may be NULL */
} Param;

typedef struct {
    char *id;
    char *name;
    char *lib;
    char *header;
    char *filename; /* output file name without directory */
    char *signature;
    char **params;
    size_t nparams;
    int variadic;
} Entry;

typedef struct {
    char *lib;
    char *filename;
    char *header;
    Entry *entries;
    size_t count;
    size_t cap;
} Group;

typedef struct {
    char *func;
    char **names;
    size_t count;
} ParamOverride;

typedef struct {
    Reader rd;
    const char *ast_path;
    const char *lib;
    const char *root;      /* normalized forward slashes, no trailing '/' */
    const char *out_dir;
    const char *name_prefix;
    const char *header_prefix;
    int header_basename;
    int no_static;
    int verbose;
    int classify_mode; /* iso/posix allowlists decide lib */
    StrSet allowlist;
    int has_allowlist;
    StrSet iso_set;
    StrSet posix_set;
    int has_iso;
    int has_posix;
    ParamOverride *overrides;
    size_t noverrides;
    Intern intern;
    int last_file; /* intern id; 0 = none */
    StrSet seen_ids;
    Group *groups;
    size_t ngroups;
    size_t capgroups;
    size_t stat_tu_funcs;
    size_t stat_target_funcs;
    size_t stat_emitted;
    size_t stat_dup;
    size_t stat_filtered;
} Extractor;

/* ------------------------------------------------------------------ */
/* Location parsing (tracks clang's last-printed-file state)           */
/* ------------------------------------------------------------------ */

static int intern_path(Extractor *ex, const char *s)
{
    char *norm = xstrdup(s);
    char *p;
    for (p = norm; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
    int id = intern_add(&ex->intern, norm);
    free(norm);
    return id;
}

/*
 * Parses one location object ({...}) at the current reader position and
 * returns the effective file id. May update ex->last_file.
 */
static int parse_location(Extractor *ex, Reader *r)
{
    int is_nested = 0;
    int has_expansion = 0;
    int direct_file = 0;
    int spelling_file = 0;
    int expansion_file = 0;
    int c;

    r_expect(r, '{');
    r_ws(r);
    if (r_peek(r) == '}') {
        r_get(r);
        return ex->last_file;
    }
    for (;;) {
        char key[64];
        r_string_buf(r, key, sizeof(key));
        r_expect(r, ':');
        if (strcmp(key, "file") == 0) {
            char *s = r_string_alloc(r);
            int id = intern_path(ex, s);
            free(s);
            ex->last_file = id;
            direct_file = id;
        } else if (strcmp(key, "spellingLoc") == 0) {
            is_nested = 1;
            spelling_file = parse_location(ex, r);
        } else if (strcmp(key, "expansionLoc") == 0) {
            is_nested = 1;
            has_expansion = 1;
            expansion_file = parse_location(ex, r);
        } else {
            r_skip_value(r);
        }
        r_ws(r);
        c = r_get(r);
        if (c == ',')
            continue;
        if (c == '}')
            break;
        fprintf(stderr, "coogle-extract: %s:%zu: malformed location\n", r->path, r->line);
        exit(1);
    }
    if (is_nested)
        return has_expansion ? expansion_file : spelling_file;
    return direct_file ? direct_file : ex->last_file;
}

static void parse_range(Extractor *ex, Reader *r)
{
    int c;
    r_expect(r, '{');
    r_ws(r);
    if (r_peek(r) == '}') {
        r_get(r);
        return;
    }
    for (;;) {
        char key[64];
        r_string_buf(r, key, sizeof(key));
        r_expect(r, ':');
        if (strcmp(key, "begin") == 0 || strcmp(key, "end") == 0) {
            (void)parse_location(ex, r);
        } else {
            r_skip_value(r);
        }
        r_ws(r);
        c = r_get(r);
        if (c == ',')
            continue;
        if (c == '}')
            break;
        fprintf(stderr, "coogle-extract: %s:%zu: malformed range\n", r->path, r->line);
        exit(1);
    }
}

/* ------------------------------------------------------------------ */
/* Type string cleanup and signature building                          */
/* ------------------------------------------------------------------ */

static int is_ident_char(int c)
{
    return isalnum((unsigned char)c) || c == '_';
}

/* Remove all __attribute__((...)) groups from s. */
static char *strip_attributes(const char *s)
{
    StrBuf out;
    const char *p = s;
    sb_init(&out);
    while (*p) {
        if (strncmp(p, "__attribute__", 13) == 0) {
            const char *q = p + 13;
            while (*q == ' ' || *q == '\t')
                q++;
            if (*q == '(') {
                int depth = 0;
                const char *r = q;
                while (*r) {
                    if (*r == '(')
                        depth++;
                    else if (*r == ')') {
                        depth--;
                        if (depth == 0) {
                            r++;
                            break;
                        }
                    }
                    r++;
                }
                p = r;
                sb_putc(&out, ' ');
                continue;
            }
        }
        sb_putc(&out, *p++);
    }
    return sb_take(&out);
}

/* Collapse runs of whitespace to single spaces and trim. */
static char *normalize_spaces(const char *s)
{
    StrBuf out;
    int pending_space = 0;
    sb_init(&out);
    while (*s) {
        if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f' || *s == '\v') {
            if (out.len > 0)
                pending_space = 1;
            s++;
        } else {
            if (pending_space) {
                sb_putc(&out, ' ');
                pending_space = 0;
            }
            sb_putc(&out, *s++);
        }
    }
    return sb_take(&out);
}

/* Remove clang nullability tokens and internal spellings from a type. */
static char *clean_type_basic(const char *src)
{
    char *noattr = strip_attributes(src);
    StrBuf out;
    const char *p = noattr;
    sb_init(&out);
    while (*p) {
        if (is_ident_char((unsigned char)*p)) {
            const char *start = p;
            size_t n;
            while (is_ident_char((unsigned char)*p))
                p++;
            n = (size_t)(p - start);
            /* Skip nullability qualifiers. */
            if ((n == 8 && strncmp(start, "_Nonnull", 8) == 0) ||
                (n == 9 && strncmp(start, "_Nullable", 9) == 0) ||
                (n == 17 && strncmp(start, "_Null_unspecified", 17) == 0) ||
                (n == 16 && strncmp(start, "_Nullable_result", 16) == 0)) {
                sb_putc(&out, ' ');
                continue;
            }
            /* Normalize clang-internal typo names to public typedefs. */
            if (n == 8 && strncmp(start, "__size_t", 8) == 0) {
                sb_puts(&out, "size_t");
                continue;
            }
            if (n == 9 && strncmp(start, "__ssize_t", 9) == 0) {
                sb_puts(&out, "ssize_t");
                continue;
            }
            sb_putn(&out, start, n);
        } else {
            sb_putc(&out, *p++);
        }
    }
    char *tmp = sb_take(&out);
    char *norm = normalize_spaces(tmp);
    free(tmp);
    free(noattr);
    return norm;
}

/* Like clean_type_basic but also maps musl's __va_list_tag * to va_list. */
static char *clean_type(const char *src)
{
    char *t = clean_type_basic(src);
    if (strstr(t, "struct __va_list_tag *")) {
        /* Replace simple occurrences (rare, parameter types only). */
        StrBuf out;
        const char *p = t;
        const char *needle = "struct __va_list_tag *";
        size_t nl = strlen(needle);
        sb_init(&out);
        while (*p) {
            const char *hit = strstr(p, needle);
            if (!hit) {
                sb_puts(&out, p);
                break;
            }
            sb_putn(&out, p, (size_t)(hit - p));
            sb_puts(&out, "va_list");
            p = hit + nl;
        }
        free(t);
        t = sb_take(&out);
        char *n2 = normalize_spaces(t);
        free(t);
        return n2;
    }
    return t;
}

static void trim_inplace(char *s)
{
    size_t len = strlen(s);
    size_t a = 0, b = len;
    while (a < b && isspace((unsigned char)s[a]))
        a++;
    while (b > a && isspace((unsigned char)s[b - 1]))
        b--;
    if (a > 0)
        memmove(s, s + a, b - a);
    s[b - a] = '\0';
}

/* Insert name into an abstract C type declarator. */
static char *format_param_decl(const char *type_in, const char *name)
{
    char *type = clean_type(type_in);
    StrBuf out;
    size_t len = strlen(type);
    size_t i;
    int depth = 0;
    long insert_at = -1;

    /* Function pointer / pointer-to-function-pointer / array pointer:
     * find a '(' at depth 0 followed by one or more '*' and a ')' / '['
     * and insert the name after the stars. */
    for (i = 0; i < len; i++) {
        if (type[i] == '(') {
            if (depth == 0 && i + 1 < len && type[i + 1] == '*') {
                size_t j = i + 1;
                while (j < len && type[j] == '*')
                    j++;
                /* skip qualifiers between stars and declarator end? none in
                 * clang output for our headers; handle ')' or '[' directly */
                if (j < len && (type[j] == ')' || type[j] == '[')) {
                    insert_at = (long)j;
                    break;
                }
            }
            depth++;
        } else if (type[i] == ')') {
            if (depth > 0)
                depth--;
        }
    }

    sb_init(&out);
    if (insert_at >= 0) {
        sb_putn(&out, type, (size_t)insert_at);
        sb_puts(&out, name);
        sb_puts(&out, type + insert_at);
    } else if (len > 0 && type[len - 1] == '*') {
        sb_puts(&out, type);
        sb_puts(&out, name);
    } else if (len > 0 && type[len - 1] == ']') {
        /* Unusual array declarator, not produced for adjusted params. */
        sb_puts(&out, type);
        sb_putc(&out, ' ');
        sb_puts(&out, name);
    } else {
        sb_puts(&out, type);
        sb_putc(&out, ' ');
        sb_puts(&out, name);
    }
    free(type);
    return sb_take(&out);
}

/* Find matching ')' for '(' at index open. Returns -1 if unbalanced. */
static long match_paren(const char *s, size_t open)
{
    int depth = 0;
    size_t i;
    for (i = open; s[i]; i++) {
        if (s[i] == '(')
            depth++;
        else if (s[i] == ')') {
            depth--;
            if (depth == 0)
                return (long)i;
        }
    }
    return -1;
}

/*
 * Build the signature string from the function type and named parameters.
 * Returns NULL if the function type cannot be handled.
 */
static char *build_signature(const char *name, const char *func_qual_type,
                             char **param_decls, size_t nparams, int variadic)
{
    char *ft = clean_type(func_qual_type);
    char *clean = xstrdup(ft);
    free(ft);
    trim_inplace(clean);

    size_t len = strlen(clean);
    long open1 = -1;
    int depth = 0;
    size_t i;
    for (i = 0; i < len; i++) {
        if (clean[i] == '(') {
            if (depth == 0) {
                open1 = (long)i;
                break;
            }
            depth++;
        }
    }
    if (open1 < 0) {
        free(clean);
        return NULL;
    }
    long close1 = match_paren(clean, (size_t)open1);
    if (close1 < 0) {
        free(clean);
        return NULL;
    }

    StrBuf sig;
    StrBuf plist;
    sb_init(&sig);
    sb_init(&plist);

    /* Build parameter list text. */
    if (nparams == 0) {
        if (variadic)
            sb_puts(&plist, "...");
        else
            sb_puts(&plist, "void");
    } else {
        for (i = 0; i < nparams; i++) {
            if (i)
                sb_puts(&plist, ", ");
            sb_puts(&plist, param_decls[i]);
        }
        if (variadic)
            sb_puts(&plist, ", ...");
    }

    /* Check for trailing tokens after close1. */
    const char *after = clean + close1 + 1;
    while (*after && isspace((unsigned char)*after))
        after++;
    if (*after == '\0') {
        /* Standard: return_type name(params) */
        char *ret = xstrndup(clean, (size_t)open1);
        trim_inplace(ret);
        sb_puts(&sig, ret);
        size_t rl = strlen(ret);
        if (rl > 0 && ret[rl - 1] != '*')
            sb_putc(&sig, ' ');
        free(ret);
        sb_puts(&sig, name);
        sb_putc(&sig, '(');
        sb_puts(&sig, plist.data ? plist.data : "");
        sb_puts(&sig, ");");
        sb_free(&plist);
        free(clean);
        return sb_take(&sig);
    }

    /*
     * Function returning pointer to function:
     *   base (*(params))(rest)
     * e.g. void (*(int, void (*)(int)))(int)
     */
    size_t j = (size_t)open1 + 1;
    while (j < (size_t)close1 && isspace((unsigned char)clean[j]))
        j++;
    if (j < (size_t)close1 && clean[j] == '*') {
        size_t k = j;
        while (k < (size_t)close1 && (clean[k] == '*' || isspace((unsigned char)clean[k])))
            k++;
        if (k < (size_t)close1 && clean[k] == '(') {
            long close2 = match_paren(clean, k);
            if (close2 >= 0 && close2 < close1) {
                /* Skip inner parens; remainder after close1 is e.g. (int). */
                size_t m = (size_t)close2 + 1;
                while (m < (size_t)close1 && isspace((unsigned char)clean[m]))
                    m++;
                if (m == (size_t)close1) {
                    char *base = xstrndup(clean, (size_t)open1);
                    trim_inplace(base);
                    sb_puts(&sig, base);
                    size_t bl = strlen(base);
                    if (bl > 0 && base[bl - 1] != '*')
                        sb_putc(&sig, ' ');
                    sb_puts(&sig, "(*");
                    sb_puts(&sig, name);
                    sb_putc(&sig, '(');
                    sb_puts(&sig, plist.data ? plist.data : "");
                    sb_puts(&sig, "))");
                    sb_puts(&sig, after);
                    sb_putc(&sig, ';');
                    free(base);
                    sb_free(&plist);
                    free(clean);
                    return sb_take(&sig);
                }
            }
        }
    }

    sb_free(&plist);
    free(clean);
    sb_free(&sig);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Helpers: sets, overrides, output                                    */
/* ------------------------------------------------------------------ */

static void load_name_list(const char *path, StrSet *set)
{
    FILE *f = fopen(path, "rb");
    char line[1024];
    if (!f)
        fatal("cannot open allowlist", path);
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        char *hash = strchr(s, '#');
        if (hash)
            *hash = '\0';
        trim_inplace(s);
        if (*s)
            set_add(set, s);
    }
    fclose(f);
}

static void add_override(Extractor *ex, const char *func, const char *rest)
{
    ParamOverride *ov;
    const char *p = rest;
    size_t cap = 8;
    ex->overrides = (ParamOverride *)xrealloc(ex->overrides,
                                               (ex->noverrides + 1) * sizeof(ParamOverride));
    ov = &ex->overrides[ex->noverrides++];
    ov->func = xstrdup(func);
    ov->names = (char **)xmalloc(cap * sizeof(char *));
    ov->count = 0;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        char *piece = xstrndup(p, n);
        trim_inplace(piece);
        if (*piece) {
            if (ov->count == cap) {
                cap *= 2;
                ov->names = (char **)xrealloc(ov->names, cap * sizeof(char *));
            }
            ov->names[ov->count++] = piece;
        } else {
            free(piece);
        }
        if (!comma)
            break;
        p = comma + 1;
    }
}

static void load_param_names(const char *path, Extractor *ex)
{
    FILE *f = fopen(path, "rb");
    char line[2048];
    if (!f)
        fatal("cannot open param names file", path);
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        char *colon;
        char *end;
        size_t len = strlen(s);
        while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r'))
            s[--len] = '\0';
        trim_inplace(s);
        if (*s == '\0' || *s == '#')
            continue;
        colon = strchr(s, ':');
        if (!colon)
            fatal("bad param names line (missing ':')", path);
        *colon = '\0';
        end = s;
        trim_inplace(end);
        if (*end == '\0')
            fatal("bad param names line (empty function name)", path);
        add_override(ex, end, colon + 1);
    }
    fclose(f);
}

static const ParamOverride *find_override(const Extractor *ex, const char *func)
{
    size_t i;
    for (i = 0; i < ex->noverrides; i++) {
        if (strcmp(ex->overrides[i].func, func) == 0)
            return &ex->overrides[i];
    }
    return NULL;
}

static void free_override(ParamOverride *ov)
{
    size_t i;
    free(ov->func);
    for (i = 0; i < ov->count; i++)
        free(ov->names[i]);
    free(ov->names);
}

/* Sanitize header base path into output file name. */
static char *sanitize_filename(const char *rel)
{
    const char *dot;
    char *stem;
    size_t n, i;
    StrBuf out;

    /* Remove the final extension of the basename only. */
    dot = strrchr(rel, '.');
    if (dot && dot != rel && strchr(dot, '/') == NULL)
        n = (size_t)(dot - rel);
    else
        n = strlen(rel);
    stem = xstrndup(rel, n);
    sb_init(&out);
    for (i = 0; i < n; i++) {
        char c = stem[i];
        if (c == '/' || c == '\\' || c == '.')
            c = '_';
        sb_putc(&out, c);
    }
    sb_puts(&out, ".json");
    free(stem);
    return sb_take(&out);
}

static int ensure_dir(const char *path)
{
#ifdef _WIN32
    int rc = _mkdir(path);
#else
    int rc = mkdir(path, 0777);
#endif
    if (rc != 0 && errno != EEXIST) {
        fprintf(stderr, "coogle-extract: cannot create directory %s: %s\n",
                path, strerror(errno));
        return -1;
    }
    return 0;
}

static void json_write_string(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"': fputs("\\\"", f); break;
        case '\\': fputs("\\\\", f); break;
        case '\b': fputs("\\b", f); break;
        case '\f': fputs("\\f", f); break;
        case '\n': fputs("\\n", f); break;
        case '\r': fputs("\\r", f); break;
        case '\t': fputs("\\t", f); break;
        default:
            if (c < 0x20)
                fprintf(f, "\\u%04x", c);
            else
                fputc(c, f);
            break;
        }
    }
    fputc('"', f);
}

static Group *get_group(Extractor *ex, const char *lib, const char *filename,
                        const char *header)
{
    size_t i;
    for (i = 0; i < ex->ngroups; i++) {
        Group *g = &ex->groups[i];
        if (strcmp(g->lib, lib) == 0 && strcmp(g->filename, filename) == 0)
            return g;
    }
    if (ex->ngroups == ex->capgroups) {
        ex->capgroups = ex->capgroups ? ex->capgroups * 2 : 16;
        ex->groups = (Group *)xrealloc(ex->groups,
                                       ex->capgroups * sizeof(Group));
    }
    Group *g = &ex->groups[ex->ngroups++];
    memset(g, 0, sizeof(*g));
    g->lib = xstrdup(lib);
    g->filename = xstrdup(filename);
    g->header = xstrdup(header);
    return g;
}

static void group_add_entry(Group *g, Entry *e)
{
    if (g->count == g->cap) {
        g->cap = g->cap ? g->cap * 2 : 16;
        g->entries = (Entry *)xrealloc(g->entries, g->cap * sizeof(Entry));
    }
    g->entries[g->count++] = *e;
}

static int write_output(Extractor *ex)
{
    size_t gi;
    if (ensure_dir(ex->out_dir) != 0)
        return -1;
    for (gi = 0; gi < ex->ngroups; gi++) {
        Group *g = &ex->groups[gi];
        StrBuf dir;
        StrBuf path;
        FILE *f;
        size_t ei;

        sb_init(&dir);
        sb_puts(&dir, ex->out_dir);
        sb_putc(&dir, '/');
        sb_puts(&dir, g->lib);
        if (ensure_dir(dir.data) != 0) {
            sb_free(&dir);
            return -1;
        }
        sb_init(&path);
        sb_puts(&path, dir.data);
        sb_putc(&path, '/');
        sb_puts(&path, g->filename);
        sb_free(&dir);

        f = fopen(path.data, "wb");
        if (!f) {
            fprintf(stderr, "coogle-extract: cannot write %s: %s\n",
                    path.data, strerror(errno));
            sb_free(&path);
            return -1;
        }
        fputs("[\n", f);
        for (ei = 0; ei < g->count; ei++) {
            Entry *e = &g->entries[ei];
            size_t pi;
            fputs("  {\"id\": ", f);
            json_write_string(f, e->id);
            fputs(", \"name\": ", f);
            json_write_string(f, e->name);
            fputs(", \"lib\": ", f);
            json_write_string(f, e->lib);
            fputs(", \"header\": ", f);
            json_write_string(f, e->header);
            fputs(", \"signature\": ", f);
            json_write_string(f, e->signature);
            fputs(", \"params\": [", f);
            for (pi = 0; pi < e->nparams; pi++) {
                if (pi)
                    fputs(", ", f);
                json_write_string(f, e->params[pi]);
            }
            fputs("], \"variadic\": ", f);
            fputs(e->variadic ? "true" : "false", f);
            fputs(ei + 1 < g->count ? "},\n" : "}\n", f);
        }
        fputs("]\n", f);
        if (ferror(f) || fclose(f) != 0) {
            fprintf(stderr, "coogle-extract: write error on %s\n", path.data);
            sb_free(&path);
            return -1;
        }
        sb_free(&path);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Function processing                                                 */
/* ------------------------------------------------------------------ */

static int name_is_in(const ParamOverride *ov, size_t idx)
{
    return ov && idx < ov->count && ov->names[idx][0] != '\0';
}

static void process_function(Extractor *ex, const char *name,
                             const char *qual_type, int is_implicit,
                             int variadic, int is_inline, int is_static,
                             int has_loc, int loc_file,
                             Param *params, size_t nparams)
{
    const char *file;
    const char *rel;
    size_t rootlen;
    char *header_base;
    char *header_field;
    char *filename;
    const char *lib;
    const ParamOverride *ov = NULL;
    char *signature;
    char **pnames = NULL;
    char **pdecls = NULL;
    size_t i;
    StrBuf idbuf;

    if (is_implicit)
        return;
    if (!name || !*name)
        return;
    if (!has_loc)
        return;
    if (ex->no_static && (is_static || is_inline))
        return;
    if (!qual_type || !*qual_type)
        return;

    file = intern_get(&ex->intern, loc_file);
    if (!file)
        return;

    rootlen = strlen(ex->root);
    if (!ci_equal_n(file, ex->root, rootlen))
        return;
    if (file[rootlen] != '/')
        return;
    rel = file + rootlen + 1;
    if (*rel == '\0')
        return;
    ex->stat_target_funcs++;

    if (ex->name_prefix && ex->name_prefix[0]) {
        size_t pl = strlen(ex->name_prefix);
        if (strncmp(name, ex->name_prefix, pl) != 0)
            return;
    }
    if (ex->has_allowlist && !set_contains(&ex->allowlist, name))
        return;

    if (ex->classify_mode) {
        if (ex->has_iso && set_contains(&ex->iso_set, name))
            lib = "libc";
        else if (ex->has_posix && set_contains(&ex->posix_set, name))
            lib = "posix";
        else
            return;
    } else {
        lib = ex->lib;
    }

    /* Check whether we already emitted this id. */
    sb_init(&idbuf);
    sb_puts(&idbuf, lib);
    sb_putc(&idbuf, '/');
    sb_puts(&idbuf, name);
    if (!set_add(&ex->seen_ids, idbuf.data)) {
        ex->stat_dup++;
        sb_free(&idbuf);
        return;
    }

    if (ex->header_basename) {
        const char *slash = strrchr(rel, '/');
        header_base = xstrdup(slash ? slash + 1 : rel);
    } else {
        header_base = xstrdup(rel);
    }
    {
        StrBuf hbuf;
        sb_init(&hbuf);
        if (ex->header_prefix)
            sb_puts(&hbuf, ex->header_prefix);
        sb_puts(&hbuf, header_base);
        header_field = sb_take(&hbuf);
    }
    filename = sanitize_filename(header_base);
    free(header_base);

    ov = find_override(ex, name);
    pnames = (char **)xmalloc((nparams ? nparams : 1) * sizeof(char *));
    pdecls = (char **)xmalloc((nparams ? nparams : 1) * sizeof(char *));
    StrSet used_names;
    set_init(&used_names);
    for (i = 0; i < nparams; i++) {
        const char *raw = params[i].name;
        char cand[512];
        if (name_is_in(ov, i)) {
            snprintf(cand, sizeof(cand), "%s", ov->names[i]);
        } else if (raw && *raw) {
            snprintf(cand, sizeof(cand), "%s", raw);
        } else {
            snprintf(cand, sizeof(cand), "arg%zu", i + 1);
        }
        /* Ensure unique parameter names. */
        if (set_contains(&used_names, cand)) {
            char uniq[600];
            int k = 2;
            for (;;) {
                snprintf(uniq, sizeof(uniq), "%s_%d", cand, k);
                if (!set_contains(&used_names, uniq)) {
                    snprintf(cand, sizeof(cand), "%s", uniq);
                    break;
                }
                k++;
            }
        }
        set_add(&used_names, cand);
        pnames[i] = xstrdup(cand);
        {
            const char *pt = params[i].qual_type ? params[i].qual_type : "int";
            pdecls[i] = format_param_decl(pt, pnames[i]);
        }
    }
    set_free(&used_names);

    signature = build_signature(name, qual_type, pdecls, nparams, variadic);
    for (i = 0; i < nparams; i++)
        free(pdecls[i]);
    free(pdecls);

    if (!signature) {
        fprintf(stderr, "coogle-extract: warning: unsupported function type for %s: %s\n",
                name, qual_type);
        for (i = 0; i < nparams; i++)
            free(pnames[i]);
        free(pnames);
        free(header_field);
        free(filename);
        sb_free(&idbuf);
        return;
    }

    Entry e;
    memset(&e, 0, sizeof(e));
    e.id = sb_take(&idbuf);
    e.name = xstrdup(name);
    e.lib = xstrdup(lib);
    e.header = header_field;
    e.filename = filename;
    e.signature = signature;
    e.params = pnames;
    e.nparams = nparams;
    e.variadic = variadic;

    Group *g = get_group(ex, e.lib, e.filename, e.header);
    group_add_entry(g, &e);
    ex->stat_emitted++;
}

/* ------------------------------------------------------------------ */
/* AST node parsing                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    char kind[64];
    char *name;
    char *qual_type;
    int has_loc;
    int loc_file;
    int is_implicit;
    int variadic;
    int is_inline;
    int is_static;
} Node;

typedef struct {
    Param *items;
    size_t count;
    size_t cap;
} ParamVec;

static void paramvec_push(ParamVec *pv, char *name, char *qual_type)
{
    if (pv->count == pv->cap) {
        pv->cap = pv->cap ? pv->cap * 2 : 8;
        pv->items = (Param *)xrealloc(pv->items, pv->cap * sizeof(Param));
    }
    pv->items[pv->count].name = name;
    pv->items[pv->count].qual_type = qual_type;
    pv->count++;
}

static void parse_type_object(Extractor *ex, Reader *r, int want, char **out_qt);

static void parse_node(Extractor *ex, Reader *r, int allow_function, Node *out)
{
    int c;
    int is_fn = 0;
    int is_parm = 0;
    ParamVec params;
    memset(out, 0, sizeof(*out));
    memset(&params, 0, sizeof(params));

    r_expect(r, '{');
    r_ws(r);
    if (r_peek(r) == '}') {
        r_get(r);
        return;
    }
    for (;;) {
        char key[64];
        r_string_buf(r, key, sizeof(key));
        r_expect(r, ':');
        if (strcmp(key, "kind") == 0) {
            r_string_buf(r, out->kind, sizeof(out->kind));
            is_fn = strcmp(out->kind, "FunctionDecl") == 0;
            is_parm = strcmp(out->kind, "ParmVarDecl") == 0;
        } else if (strcmp(key, "loc") == 0) {
            out->loc_file = parse_location(ex, r);
            out->has_loc = 1;
        } else if (strcmp(key, "range") == 0) {
            parse_range(ex, r);
        } else if (strcmp(key, "isImplicit") == 0) {
            out->is_implicit = r_bool(r);
        } else if (strcmp(key, "variadic") == 0) {
            out->variadic = r_bool(r);
        } else if (strcmp(key, "inline") == 0) {
            out->is_inline = r_bool(r);
        } else if (strcmp(key, "storageClass") == 0) {
            char sc[32];
            r_string_buf(r, sc, sizeof(sc));
            if (strcmp(sc, "static") == 0)
                out->is_static = 1;
        } else if (strcmp(key, "name") == 0) {
            if (is_fn || is_parm)
                out->name = r_string_alloc(r);
            else
                r_skip_string(r);
        } else if (strcmp(key, "type") == 0) {
            parse_type_object(ex, r, is_fn || is_parm, &out->qual_type);
        } else if (strcmp(key, "inner") == 0) {
            r_ws(r);
            if (r_get(r) != '[') {
                fprintf(stderr, "coogle-extract: %s:%zu: expected '['\n", r->path, r->line);
                exit(1);
            }
            r_ws(r);
            if (r_peek(r) == ']') {
                r_get(r);
            } else {
                int child_allow = (strcmp(out->kind, "TranslationUnitDecl") == 0 ||
                                   strcmp(out->kind, "LinkageSpecDecl") == 0 ||
                                   strcmp(out->kind, "NamespaceDecl") == 0);
                for (;;) {
                    Node child;
                    parse_node(ex, r, child_allow, &child);
                    if (is_fn && strcmp(child.kind, "ParmVarDecl") == 0) {
                        paramvec_push(&params, child.name, child.qual_type);
                        child.name = NULL;
                        child.qual_type = NULL;
                    }
                    free(child.name);
                    free(child.qual_type);
                    r_ws(r);
                    c = r_get(r);
                    if (c == ',')
                        continue;
                    if (c == ']')
                        break;
                    fprintf(stderr, "coogle-extract: %s:%zu: malformed inner array (got '%c')\n",
                            r->path, r->line, c >= 32 && c < 127 ? c : '?');
                    exit(1);
                }
            }
        } else {
            r_skip_value(r);
        }
        r_ws(r);
        c = r_get(r);
        if (c == ',')
            continue;
        if (c == '}')
            break;
        fprintf(stderr, "coogle-extract: %s:%zu: malformed object (in %s)\n",
                r->path, r->line, out->kind);
        exit(1);
    }

    if (strcmp(out->kind, "FunctionDecl") == 0)
        ex->stat_tu_funcs++;

    if (allow_function && is_fn) {
        process_function(ex, out->name, out->qual_type, out->is_implicit,
                         out->variadic, out->is_inline, out->is_static,
                         out->has_loc, out->loc_file, params.items, params.count);
        {
            size_t i;
            for (i = 0; i < params.count; i++) {
                free(params.items[i].name);
                free(params.items[i].qual_type);
            }
            free(params.items);
        }
    } else {
        size_t i;
        for (i = 0; i < params.count; i++) {
            free(params.items[i].name);
            free(params.items[i].qual_type);
        }
        free(params.items);
    }
}

static void parse_type_object(Extractor *ex, Reader *r, int want, char **out_qt)
{
    int c;
    (void)ex;
    *out_qt = NULL;
    r_expect(r, '{');
    r_ws(r);
    if (r_peek(r) == '}') {
        r_get(r);
        return;
    }
    for (;;) {
        char key[64];
        r_string_buf(r, key, sizeof(key));
        r_expect(r, ':');
        if (strcmp(key, "qualType") == 0) {
            if (want)
                *out_qt = r_string_alloc(r);
            else
                r_skip_string(r);
        } else {
            r_skip_value(r);
        }
        r_ws(r);
        c = r_get(r);
        if (c == ',')
            continue;
        if (c == '}')
            break;
        fprintf(stderr, "coogle-extract: %s:%zu: malformed type object\n",
                r->path, r->line);
        exit(1);
    }
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void usage(FILE *f)
{
    fputs(
        "Usage: coogle-extract <ast.json> --root <dir> --out-dir <dir>\n"
        "       ( --lib <lib> [--allowlist <file>]\n"
        "         | --iso-allowlist <file> [--posix-allowlist <file>] )\n"
        "       [--param-names <file>] [--name-prefix <pfx>]\n"
        "       [--header-prefix <pfx>] [--header-basename] [--no-static] [--verbose]\n"
        "\n"
        "Reads clang's -ast-dump=json output and writes stub JSON files to\n"
        "<out-dir>/<lib>/<sanitized-header>.json. See the comment at the top of\n"
        "src/extract/main.c for the full description of every option.\n",
        f);
}

static void normalize_root(char *root)
{
    char *p;
    size_t n;
    for (p = root; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
    n = strlen(root);
    while (n > 0 && root[n - 1] == '/')
        root[--n] = '\0';
}

int main(int argc, char **argv)
{
    Extractor ex;
    const char *ast_path = NULL;
    const char *lib = NULL;
    const char *root_arg = NULL;
    const char *out_dir = NULL;
    const char *allowlist_path = NULL;
    const char *iso_path = NULL;
    const char *posix_path = NULL;
    const char *param_names_path = NULL;
    const char *name_prefix = NULL;
    const char *header_prefix = NULL;
    int header_basename = 0;
    int no_static = 0;
    int verbose = 0;
    int i;
    FILE *f;
    char *root_norm;

    memset(&ex, 0, sizeof(ex));
    memset(&ex.allowlist, 0, sizeof(ex.allowlist));
    memset(&ex.iso_set, 0, sizeof(ex.iso_set));
    memset(&ex.posix_set, 0, sizeof(ex.posix_set));
    memset(&ex.seen_ids, 0, sizeof(ex.seen_ids));

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(a, "--lib") == 0 && i + 1 < argc) {
            lib = argv[++i];
        } else if (strcmp(a, "--root") == 0 && i + 1 < argc) {
            root_arg = argv[++i];
        } else if (strcmp(a, "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (strcmp(a, "--allowlist") == 0 && i + 1 < argc) {
            allowlist_path = argv[++i];
        } else if (strcmp(a, "--iso-allowlist") == 0 && i + 1 < argc) {
            iso_path = argv[++i];
        } else if (strcmp(a, "--posix-allowlist") == 0 && i + 1 < argc) {
            posix_path = argv[++i];
        } else if (strcmp(a, "--param-names") == 0 && i + 1 < argc) {
            param_names_path = argv[++i];
        } else if (strcmp(a, "--name-prefix") == 0 && i + 1 < argc) {
            name_prefix = argv[++i];
        } else if (strcmp(a, "--header-prefix") == 0 && i + 1 < argc) {
            header_prefix = argv[++i];
        } else if (strcmp(a, "--header-basename") == 0) {
            header_basename = 1;
        } else if (strcmp(a, "--no-static") == 0) {
            no_static = 1;
        } else if (strcmp(a, "--verbose") == 0) {
            verbose = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "coogle-extract: unknown option: %s\n", a);
            usage(stderr);
            return 2;
        } else if (!ast_path) {
            ast_path = a;
        } else {
            fprintf(stderr, "coogle-extract: unexpected argument: %s\n", a);
            usage(stderr);
            return 2;
        }
    }

    if (!ast_path || !root_arg || !out_dir) {
        usage(stderr);
        return 2;
    }
    ex.classify_mode = (iso_path != NULL || posix_path != NULL);
    if (ex.classify_mode) {
        if (lib) {
            fprintf(stderr, "coogle-extract: --lib cannot be combined with --iso-allowlist/--posix-allowlist\n");
            return 2;
        }
    } else if (!lib) {
        fprintf(stderr, "coogle-extract: --lib is required unless --iso-allowlist/--posix-allowlist is given\n");
        return 2;
    }
    ex.ast_path = ast_path;
    ex.lib = lib;
    ex.out_dir = out_dir;
    ex.name_prefix = name_prefix;
    ex.header_prefix = header_prefix ? header_prefix : "";
    ex.header_basename = header_basename;
    ex.no_static = no_static;
    ex.verbose = verbose;

    root_norm = xstrdup(root_arg);
    normalize_root(root_norm);
    ex.root = root_norm;
    if (ex.root[0] == '\0') {
        fprintf(stderr, "coogle-extract: --root must not be empty\n");
        return 2;
    }

    set_init(&ex.allowlist);
    set_init(&ex.iso_set);
    set_init(&ex.posix_set);
    set_init(&ex.seen_ids);
    intern_init(&ex.intern);

    if (allowlist_path) {
        load_name_list(allowlist_path, &ex.allowlist);
        ex.has_allowlist = 1;
    }
    if (iso_path) {
        load_name_list(iso_path, &ex.iso_set);
        ex.has_iso = 1;
    }
    if (posix_path) {
        load_name_list(posix_path, &ex.posix_set);
        ex.has_posix = 1;
    }
    if (param_names_path)
        load_param_names(param_names_path, &ex);

    f = fopen(ast_path, "rb");
    if (!f)
        fatal("cannot open AST JSON", ast_path);
    reader_init(&ex.rd, f, ast_path);

    Node root;
    parse_node(&ex, &ex.rd, 0, &root);
    free(root.name);
    free(root.qual_type);
    fclose(f);

    if (write_output(&ex) != 0)
        return 1;

    if (verbose) {
        size_t gi;
        fprintf(stderr,
                "coogle-extract: %s -> %zu stubs (%zu groups), %zu functions scanned, "
                "%zu in target files, %zu duplicates\n",
                ast_path, ex.stat_emitted, ex.ngroups, ex.stat_tu_funcs,
                ex.stat_target_funcs, ex.stat_dup);
        for (gi = 0; gi < ex.ngroups; gi++) {
            Group *g = &ex.groups[gi];
            fprintf(stderr, "  %s/%s: %zu entries (header %s)\n",
                    g->lib, g->filename, g->count, g->header);
        }
    }

    /* Free everything (not strictly required at process exit). */
    for (i = 0; i < (int)ex.ngroups; i++) {
        Group *g = &ex.groups[i];
        size_t ei, pi;
        for (ei = 0; ei < g->count; ei++) {
            Entry *e = &g->entries[ei];
            free(e->id);
            free(e->name);
            free(e->lib);
            free(e->header);
            free(e->filename);
            free(e->signature);
            for (pi = 0; pi < e->nparams; pi++)
                free(e->params[pi]);
            free(e->params);
        }
        free(g->entries);
        free(g->lib);
        free(g->filename);
        free(g->header);
    }
    free(ex.groups);
    for (i = 0; i < (int)ex.noverrides; i++)
        free_override(&ex.overrides[i]);
    free(ex.overrides);
    set_free(&ex.allowlist);
    set_free(&ex.iso_set);
    set_free(&ex.posix_set);
    set_free(&ex.seen_ids);
    intern_free(&ex.intern);
    free(root_norm);
    return 0;
}
