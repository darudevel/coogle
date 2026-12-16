/* tui.c - terminal renderer for `coogle -tui`: search results with colored
 * signatures, behavior chips, and full entry details. */
#include "launcher.h"
#include "db.h"
#include "search.h"
#include "json.h"
#include "cJSON.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define A_RESET   "\x1b[0m"
#define A_DIM     "\x1b[90m"
#define A_PINK    "\x1b[95m"
#define A_BPINK   "\x1b[1;95m"
#define A_CYAN    "\x1b[36m"
#define A_PURPLE  "\x1b[35m"
#define A_YELLOW  "\x1b[33m"
#define A_BYELLOW "\x1b[1;33m"
#define A_BRED    "\x1b[1;91m"

/* ---- allocation helpers ------------------------------------------------- */

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fputs("error: out of memory\n", stderr);
        exit(1);
    }
    return p;
}

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fputs("error: out of memory\n", stderr);
        exit(1);
    }
    return q;
}

/* ---- growable string buffer --------------------------------------------- */

typedef struct {
    char *d;
    size_t len, cap;
} StrBuf;

static void sb_reserve(StrBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap : 128;
    while (nc < b->len + extra + 1) nc *= 2;
    b->d = (char *)xrealloc(b->d, nc);
    b->cap = nc;
}

static void sb_putn(StrBuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    if (n) memcpy(b->d + b->len, s, n);
    b->len += n;
    b->d[b->len] = '\0';
}

static void sb_puts(StrBuf *b, const char *s) {
    if (s) sb_putn(b, s, strlen(s));
}

static void sb_putc(StrBuf *b, char c) {
    sb_putn(b, &c, 1);
}

static void sb_printf(StrBuf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        sb_reserve(b, (size_t)n);
        vsnprintf(b->d + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

static void sb_free(StrBuf *b) {
    free(b->d);
    b->d = NULL;
    b->len = b->cap = 0;
}

/* ---- terminal context --------------------------------------------------- */

typedef struct {
    bool color;
    int width;
} TuiCtx;

static void tui_init(TuiCtx *ctx) {
    ctx->color = false;
    ctx->width = 80;
    SetConsoleOutputCP(CP_UTF8);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD ftype = FILE_TYPE_UNKNOWN;
    if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) ftype = GetFileType(hOut);
    bool is_console = (ftype == FILE_TYPE_CHAR);
    bool vt_ok = false;
    if (is_console) {
        DWORD mode = 0;
        if (GetConsoleMode(hOut, &mode) &&
            SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
            vt_ok = true;
        }
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(hOut, &csbi)) {
            int w = (int)(csbi.srWindow.Right - csbi.srWindow.Left + 1);
            if (w > 0) ctx->width = w;
        }
    }
    if (ctx->width < 40) ctx->width = 40;
    if (ctx->width > 160) ctx->width = 160;
    if (is_console && vt_ok && !coogle_env_present(L"NO_COLOR")) ctx->color = true;
}

static const char *ansi(const TuiCtx *ctx, const char *code) {
    return ctx->color ? code : "";
}

/* ---- cJSON helpers ------------------------------------------------------ */

static const cJSON *jget(const cJSON *obj, const char *key) {
    if (!cJSON_IsObject(obj)) return NULL;
    return cJSON_GetObjectItemCaseSensitive(obj, key);
}

static const char *jstr(const cJSON *obj, const char *key) {
    const cJSON *it = jget(obj, key);
    if (cJSON_IsString(it) && it->valuestring) return it->valuestring;
    return NULL;
}

/* 1 = true, 0 = false, -1 = null or missing */
static int jtri(const cJSON *obj, const char *key) {
    const cJSON *it = jget(obj, key);
    if (cJSON_IsTrue(it)) return 1;
    if (cJSON_IsFalse(it)) return 0;
    return -1;
}

/* ---- UTF-8 column helpers ----------------------------------------------- */

static size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int utf8_cols(const char *s, size_t n) {
    int cols = 0;
    size_t i = 0;
    while (i < n) {
        size_t cl = utf8_char_len((unsigned char)s[i]);
        if (i + cl > n) cl = 1;
        i += cl;
        cols++;
    }
    return cols;
}

static size_t utf8_chunk_bytes(const char *s, size_t n, int max_cols) {
    size_t i = 0;
    int cols = 0;
    while (i < n && cols < max_cols) {
        size_t cl = utf8_char_len((unsigned char)s[i]);
        if (i + cl > n) cl = 1;
        i += cl;
        cols++;
    }
    if (i == 0 && n > 0) i = 1;
    return i;
}

/* ---- word wrapping ------------------------------------------------------ */

typedef struct {
    const TuiCtx *ctx;
    int width;
    const char *style; /* ANSI code applied to text, or NULL */
    bool open;
    bool styled;
    int col;
} WrapOut;

static void wo_begin(WrapOut *w, int indent) {
    if (indent < 0) indent = 0;
    for (int i = 0; i < indent; i++) putchar(' ');
    w->col = indent;
    w->open = true;
    w->styled = false;
    if (w->style && w->style[0] && w->ctx->color) {
        fputs(w->style, stdout);
        w->styled = true;
    }
}

static void wo_style_on(WrapOut *w) {
    if (!w->styled && w->style && w->style[0] && w->ctx->color) {
        fputs(w->style, stdout);
        w->styled = true;
    }
}

static void wo_end(WrapOut *w) {
    if (w->open && w->styled) fputs(A_RESET, stdout);
    w->open = false;
    w->styled = false;
    putchar('\n');
    w->col = 0;
}

/* Place one word (no spaces) starting at w->col, wrapping or hard-breaking
 * it across lines indented at cont_indent. */
static void wo_emit_word(WrapOut *w, const char *word, size_t len, int cont_indent,
                         bool *line_has) {
    size_t pos = 0;
    while (pos < len) {
        size_t rem = len - pos;
        int wcols = utf8_cols(word + pos, rem);
        int sep = *line_has ? 1 : 0;
        int avail = w->width - w->col - sep;
        if (wcols <= avail) {
            if (sep) {
                putchar(' ');
                w->col++;
            }
            wo_style_on(w);
            fwrite(word + pos, 1, rem, stdout);
            w->col += wcols;
            *line_has = true;
            return;
        }
        if (*line_has) {
            wo_end(w);
            wo_begin(w, cont_indent);
            *line_has = false;
            continue;
        }
        int line_avail = w->width - w->col;
        if (line_avail < 1) line_avail = 1;
        if (wcols <= line_avail) {
            wo_style_on(w);
            fwrite(word + pos, 1, rem, stdout);
            w->col += wcols;
            *line_has = true;
            return;
        }
        size_t chunk = utf8_chunk_bytes(word + pos, rem, line_avail);
        wo_style_on(w);
        fwrite(word + pos, 1, chunk, stdout);
        w->col += utf8_cols(word + pos, chunk);
        pos += chunk;
        if (pos < len) {
            wo_end(w);
            wo_begin(w, cont_indent);
            *line_has = false;
        } else {
            *line_has = true;
        }
    }
}

/* Wrap a block of text honoring explicit '\n'. The first output line uses
 * first_indent; all subsequent lines (wrapped or explicit newline) use
 * cont_indent. Leading spaces of each source line are preserved. */
static void wrap_text(const TuiCtx *ctx, const char *text, int first_indent,
                      int cont_indent, const char *style) {
    WrapOut w = { ctx, ctx->width, style, false, false, 0 };
    const char *s = text ? text : "";
    bool first_source_line = true;
    for (;;) {
        const char *nl = strchr(s, '\n');
        size_t len = nl ? (size_t)(nl - s) : strlen(s);
        if (len > 0 && s[len - 1] == '\r') len--;
        while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
        if (len == 0) {
            if (!first_source_line) {
                if (!nl) break;            /* trailing newline */
                if (nl[1] == '\0') break;  /* final empty line */
            }
            putchar('\n');
            first_source_line = false;
            if (!nl) break;
            s = nl + 1;
            continue;
        }
        int ind = first_source_line ? first_indent : cont_indent;
        wo_begin(&w, ind);
        bool line_has = false;
        size_t i = 0;
        while (i < len && (s[i] == ' ' || s[i] == '\t')) {
            int add = (s[i] == '\t') ? 4 : 1;
            for (int k = 0; k < add; k++) {
                putchar(' ');
                w.col++;
            }
            i++;
        }
        while (i < len) {
            while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
            if (i >= len) break;
            size_t ws = i;
            while (i < len && s[i] != ' ' && s[i] != '\t') i++;
            wo_emit_word(&w, s + ws, i - ws, cont_indent, &line_has);
        }
        wo_end(&w);
        first_source_line = false;
        if (!nl) break;
        s = nl + 1;
    }
}

/* Like wrap_text, but continues on an already-open line whose current column
 * is start_col (used for table description cells). */
static void wrap_after(const TuiCtx *ctx, const char *text, int start_col,
                       int cont_indent, const char *style) {
    WrapOut w = { ctx, ctx->width, style, true, false, start_col };
    const char *s = text ? text : "";
    bool first_source_line = true;
    for (;;) {
        const char *nl = strchr(s, '\n');
        size_t len = nl ? (size_t)(nl - s) : strlen(s);
        if (len > 0 && s[len - 1] == '\r') len--;
        while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
        if (len == 0) {
            if (!first_source_line) {
                if (!nl || nl[1] == '\0') break; /* trailing newline */
                putchar('\n');
            } else {
                wo_end(&w);
            }
            first_source_line = false;
            if (!nl) break;
            s = nl + 1;
            continue;
        }
        bool line_has = false;
        size_t i = 0;
        if (first_source_line) {
            w.open = true;
            w.col = start_col;
        } else {
            wo_begin(&w, cont_indent);
            while (i < len && (s[i] == ' ' || s[i] == '\t')) {
                int add = (s[i] == '\t') ? 4 : 1;
                for (int k = 0; k < add; k++) {
                    putchar(' ');
                    w.col++;
                }
                i++;
            }
        }
        while (i < len) {
            while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
            if (i >= len) break;
            size_t ws = i;
            while (i < len && s[i] != ' ' && s[i] != '\t') i++;
            wo_emit_word(&w, s + ws, i - ws, cont_indent, &line_has);
        }
        wo_end(&w);
        first_source_line = false;
        if (!nl) break;
        s = nl + 1;
    }
}

/* ---- generic section helpers -------------------------------------------- */

static void print_section(const TuiCtx *ctx, const char *title) {
    putchar('\n');
    if (ctx->color) fputs(A_BPINK, stdout);
    fputs(title, stdout);
    if (ctx->color) fputs(A_RESET, stdout);
    putchar('\n');
    if (ctx->color) fputs(A_PINK, stdout);
    for (size_t i = 0; title[i]; i++) putchar('-');
    if (ctx->color) fputs(A_RESET, stdout);
    putchar('\n');
}

static void print_kv(const TuiCtx *ctx, const char *label, const char *value) {
    char prefix[96];
    int n = snprintf(prefix, sizeof(prefix), "  %s:", label);
    if (n < 0) n = 0;
    if (n > (int)sizeof(prefix) - 2) n = (int)sizeof(prefix) - 2;
    while (n < 22) prefix[n++] = ' ';
    prefix[n] = '\0';
    if (!value || !value[0]) value = "none";
    StrBuf b = {0};
    sb_puts(&b, prefix);
    sb_puts(&b, value);
    wrap_text(ctx, b.d ? b.d : "", 0, n, NULL);
    sb_free(&b);
}

static char *join_string_array(const cJSON *arr, const char *sep) {
    StrBuf b = {0};
    if (cJSON_IsArray(arr)) {
        bool first = true;
        for (const cJSON *it = arr->child; it; it = it->next) {
            if (!cJSON_IsString(it) || !it->valuestring) continue;
            if (!first) sb_puts(&b, sep);
            sb_puts(&b, it->valuestring);
            first = false;
        }
    }
    if (!b.d) {
        b.d = (char *)xmalloc(1);
        b.d[0] = '\0';
    }
    return b.d;
}

static void print_bullets(const TuiCtx *ctx, const cJSON *arr) {
    bool any = false;
    if (cJSON_IsArray(arr)) {
        for (const cJSON *it = arr->child; it; it = it->next) {
            if (!cJSON_IsString(it) || !it->valuestring) continue;
            StrBuf b = {0};
            sb_puts(&b, "- ");
            sb_puts(&b, it->valuestring);
            wrap_text(ctx, b.d ? b.d : "", 2, 4, NULL);
            sb_free(&b);
            any = true;
        }
    }
    if (!any) wrap_text(ctx, "  (none)", 0, 0, NULL);
}

static const char *tri_str(int v) {
    return v == 1 ? "true" : (v == 0 ? "false" : "unknown");
}

/* ---- signature syntax coloring ------------------------------------------ */

static bool ident_start(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool ident_char(unsigned char c) {
    return ident_start(c) || (c >= '0' && c <= '9');
}

static bool ident_in_list(const char *s, size_t n, const char *const *list) {
    for (size_t i = 0; list[i]; i++) {
        if (strlen(list[i]) == n && memcmp(s, list[i], n) == 0) return true;
    }
    return false;
}

static const char *const c_keywords[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else",
    "enum", "extern", "for", "goto", "if", "inline", "register", "restrict",
    "return", "sizeof", "static", "struct", "switch", "typedef", "union",
    "volatile", "while", "_Alignas", "_Alignof", "_Atomic", "_Generic",
    "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local",
    "NULL", "true", "false", "WINAPI", "APIENTRY", "CALLBACK", "SDLCALL",
    "RLAPI", "CURL_EXTERN", "GLFWAPI", "__restrict", "__restrict__",
    "__inline", "__inline__", "__stdcall", "__cdecl", "__fastcall",
    "__declspec", "__attribute__", NULL
};

static const char *const c_types[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed",
    "unsigned", "bool", "_Bool", "_Complex", "size_t", "ssize_t", "ptrdiff_t",
    "wchar_t", "char16_t", "char32_t", "int8_t", "int16_t", "int32_t",
    "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "intptr_t",
    "uintptr_t", "FILE", "DIR", "HANDLE", "HWND", "HMODULE", "HINSTANCE",
    "DWORD", "WORD", "BYTE", "BOOL", "UINT", "INT", "ULONG", "LONG",
    "SIZE_T", "LPCSTR", "LPSTR", "LPCWSTR", "LPWSTR", "LPVOID",
    "uint8", "uint16", "uint32", "uint64", "int8", "int16", "int32", "int64",
    NULL
};

static bool is_c_keyword(const char *s, size_t n) {
    return ident_in_list(s, n, c_keywords);
}

static bool is_c_type(const char *s, size_t n) {
    if (ident_in_list(s, n, c_types)) return true;
    if (n > 2 && s[n - 2] == '_' && s[n - 1] == 't') return true;
    if (s[0] >= 'A' && s[0] <= 'Z') return true; /* typedef-style names */
    return false;
}

static const char *find_fn_in_signature(const char *sig, size_t *fn_len) {
    size_t n = strlen(sig);
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)sig[i];
        if (ident_start(c)) {
            size_t st = i++;
            while (i < n && ident_char((unsigned char)sig[i])) i++;
            size_t len = i - st;
            size_t j = i;
            while (j < n && (sig[j] == ' ' || sig[j] == '\t')) j++;
            if (j < n && sig[j] == '(' && !is_c_keyword(sig + st, len) &&
                !is_c_type(sig + st, len)) {
                *fn_len = len;
                return sig + st;
            }
        } else {
            i++;
        }
    }
    return NULL;
}

static void print_signature(const TuiCtx *ctx, const char *sig, const char *fn_name) {
    if (!sig) return;
    if (!ctx->color) {
        fputs(sig, stdout);
        return;
    }
    size_t fn_len = 0;
    const char *fn = NULL;
    if (fn_name && fn_name[0]) {
        fn = fn_name;
        fn_len = strlen(fn_name);
    } else {
        fn = find_fn_in_signature(sig, &fn_len);
    }
    size_t n = strlen(sig);
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)sig[i];
        if (ident_start(c)) {
            size_t st = i;
            while (i < n && ident_char((unsigned char)sig[i])) i++;
            size_t len = i - st;
            const char *code;
            if (fn && len == fn_len && memcmp(sig + st, fn, len) == 0) {
                code = A_YELLOW;
            } else if (is_c_keyword(sig + st, len)) {
                code = A_PURPLE;
            } else if (is_c_type(sig + st, len)) {
                code = A_CYAN;
            } else {
                code = A_DIM;
            }
            fputs(code, stdout);
            fwrite(sig + st, 1, len, stdout);
            fputs(A_RESET, stdout);
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t st = i;
            while (i < n && (ident_char((unsigned char)sig[i]) || sig[i] == '.')) i++;
            fputs(A_CYAN, stdout);
            fwrite(sig + st, 1, i - st, stdout);
            fputs(A_RESET, stdout);
            continue;
        }
        if (c != 0 && strchr("*&(),;[]{}", (int)c) != NULL) {
            fputs(A_PINK, stdout);
            putchar((int)c);
            fputs(A_RESET, stdout);
            i++;
            continue;
        }
        putchar((int)c);
        i++;
    }
}

/* ---- behavior chips ----------------------------------------------------- */

static void add_chip(StrBuf *plain, StrBuf *colored, bool color, const char *code,
                     const char *text) {
    if (!text || !text[0]) return;
    if (plain) {
        if (plain->len > 0) sb_putc(plain, ' ');
        sb_puts(plain, text);
    }
    if (colored) {
        if (colored->len > 0) sb_putc(colored, ' ');
        if (color) {
            sb_puts(colored, code);
            sb_puts(colored, text);
            sb_puts(colored, A_RESET);
        } else {
            sb_puts(colored, text);
        }
    }
}

static void append_mutates_chip(const cJSON *mut, StrBuf *plain, StrBuf *colored,
                                bool color) {
    if (!cJSON_IsArray(mut)) return;
    StrBuf names = {0};
    for (const cJSON *it = mut->child; it; it = it->next) {
        if (!cJSON_IsString(it) || !it->valuestring) continue;
        if (names.len > 0) sb_puts(&names, ", ");
        sb_puts(&names, it->valuestring);
    }
    if (names.len > 0) {
        StrBuf chip = {0};
        sb_puts(&chip, "[mutates ");
        sb_puts(&chip, names.d);
        sb_putc(&chip, ']');
        add_chip(plain, colored, color, A_YELLOW, chip.d);
        sb_free(&chip);
    }
    sb_free(&names);
}

static void build_chips(const TuiCtx *ctx, const cJSON *doc, bool color,
                        StrBuf *plain, StrBuf *colored) {
    bool use_color = color && ctx->color;
    const cJSON *mem = jget(doc, "memory");
    const cJSON *ret = jget(doc, "returns");
    const cJSON *saf = jget(doc, "safety");

    const cJSON *alloc = jget(mem, "allocates");
    if (cJSON_IsObject(alloc)) {
        const char *fw = jstr(alloc, "free_with");
        StrBuf chip = {0};
        if (fw && fw[0]) {
            const char *slash = strrchr(fw, '/');
            sb_printf(&chip, "[allocates -> %s()]", slash ? slash + 1 : fw);
        } else {
            sb_puts(&chip, "[allocates]");
        }
        add_chip(plain, colored, use_color, A_BRED, chip.d);
        sb_free(&chip);
    }
    if (jtri(mem, "frees") == 1) {
        add_chip(plain, colored, use_color, A_YELLOW, "[frees]");
    }
    append_mutates_chip(jget(mem, "mutates"), plain, colored, use_color);

    const char *own = jstr(ret, "ownership");
    if (own && strcmp(own, "static") == 0) {
        add_chip(plain, colored, use_color, A_YELLOW, "[static buffer]");
    }
    if (jtri(saf, "thread_safe") == 0) {
        add_chip(plain, colored, use_color, A_YELLOW, "[not thread-safe]");
    }
    if (jtri(saf, "deprecated") == 1) {
        add_chip(plain, colored, use_color, A_YELLOW, "[deprecated]");
    }
    if (jtri(saf, "dangerous") == 1) {
        add_chip(plain, colored, use_color, A_BRED, "[dangerous]");
    }
    if (jtri(doc, "reviewed") == 0) {
        add_chip(plain, colored, use_color, A_DIM, "[unreviewed]");
    }
    if (jtri(doc, "stub") == 1) {
        add_chip(plain, colored, use_color, A_DIM, "[stub]");
    }
}

static void build_chips_from_db(const TuiCtx *ctx, const DbEntry *e, StrBuf *plain,
                                StrBuf *colored) {
    bool color = ctx->color;
    if (e->flags & COOGLE_F_ALLOC) add_chip(plain, colored, color, A_BRED, "[allocates]");
    if (e->flags & COOGLE_F_MUTATES) add_chip(plain, colored, color, A_YELLOW, "[mutates]");
    if ((e->flags & COOGLE_F_STATIC_BUF) || e->ownership == COOGLE_OWN_STATIC) {
        add_chip(plain, colored, color, A_YELLOW, "[static buffer]");
    }
    if (e->flags & COOGLE_F_DEPRECATED) add_chip(plain, colored, color, A_YELLOW, "[deprecated]");
    if (e->flags & COOGLE_F_DANGEROUS) add_chip(plain, colored, color, A_BRED, "[dangerous]");
    if (!(e->flags & COOGLE_F_REVIEWED)) add_chip(plain, colored, color, A_DIM, "[unreviewed]");
}

/* ---- detail renderer ---------------------------------------------------- */

static void print_cell(const TuiCtx *ctx, const char *s, int width, const char *code) {
    if (!s) s = "";
    int len = (int)strlen(s);
    if (ctx->color && code && code[0]) {
        fputs(code, stdout);
        fputs(s, stdout);
        fputs(A_RESET, stdout);
    } else {
        fputs(s, stdout);
    }
    for (int i = len; i < width; i++) putchar(' ');
}

/* Build the Description cell text for one parameter (desc plus optional
 * size_param / nul_terminated notes). Caller frees the returned buffer. */
static char *param_desc_text(const cJSON *p) {
    StrBuf d = {0};
    const char *desc = jstr(p, "desc");
    if (desc && desc[0]) sb_puts(&d, desc);
    const char *sp = jstr(p, "size_param");
    if (sp && sp[0]) {
        if (d.len > 0) sb_putc(&d, ' ');
        sb_printf(&d, "(size given by %s)", sp);
    }
    if (jtri(p, "nul_terminated") == 1) {
        if (d.len > 0) sb_putc(&d, ' ');
        sb_puts(&d, "(NUL-terminated)");
    }
    if (!d.d) {
        d.d = (char *)xmalloc(1);
        d.d[0] = '\0';
    }
    return d.d;
}

static void print_spaces(int n) {
    for (int i = 0; i < n; i++) putchar(' ');
}

static void render_params(const TuiCtx *ctx, const cJSON *doc) {
    print_section(ctx, "Parameters");
    const cJSON *params = jget(doc, "params");
    if (!cJSON_IsArray(params) || !params->child) {
        wrap_text(ctx, "  (none)", 0, 0, NULL);
        return;
    }

    int name_w = 4; /* "Name" */
    for (const cJSON *p = params->child; p; p = p->next) {
        const char *pn = jstr(p, "name");
        int l = pn ? (int)strlen(pn) : 0;
        if (l > name_w) name_w = l;
    }
    const int dir_w = 5; /* "inout" */
    int indent = 2, gap = 2, null_w = 8; /* "Nullable" */
    const char *null_hdr = "Nullable";
    int desc_col = indent + name_w + gap + dir_w + gap + null_w + gap;
    bool table = true;

    /* Shrink to a compact table, then to a stacked layout on narrow consoles. */
    if (desc_col + 12 > ctx->width) {
        indent = 1;
        gap = 1;
        null_w = 4; /* "Null" */
        null_hdr = "Null";
        desc_col = indent + name_w + gap + dir_w + gap + null_w + gap;
        if (desc_col + 12 > ctx->width) table = false;
    }

    if (!table) {
        for (const cJSON *p = params->child; p; p = p->next) {
            const char *pn = jstr(p, "name");
            const char *dir = jstr(p, "dir");
            int nullable = jtri(p, "nullable");
            const char *nstr = nullable == 1 ? "yes" : (nullable == 0 ? "no" : "?");
            char *desc = param_desc_text(p);
            fputs("  ", stdout);
            print_cell(ctx, pn ? pn : "", 0, A_YELLOW);
            fputs("  ", stdout);
            print_cell(ctx, (dir && dir[0]) ? dir : "-", 0, A_CYAN);
            fputs("  ", stdout);
            print_cell(ctx, nstr, 0, A_PURPLE);
            putchar('\n');
            if (desc[0]) wrap_text(ctx, desc, 4, 4, NULL);
            free(desc);
        }
        return;
    }

    /* header row */
    print_spaces(indent);
    print_cell(ctx, "Name", name_w, A_BPINK);
    print_spaces(gap);
    print_cell(ctx, "Dir", dir_w, A_BPINK);
    print_spaces(gap);
    print_cell(ctx, null_hdr, null_w, A_BPINK);
    print_spaces(gap);
    print_cell(ctx, "Description", 0, A_BPINK);
    putchar('\n');

    for (const cJSON *p = params->child; p; p = p->next) {
        const char *pn = jstr(p, "name");
        const char *dir = jstr(p, "dir");
        int nullable = jtri(p, "nullable");
        const char *nstr = nullable == 1 ? "yes" : (nullable == 0 ? "no" : "?");
        char *desc = param_desc_text(p);

        print_spaces(indent);
        print_cell(ctx, pn ? pn : "", name_w, A_YELLOW);
        print_spaces(gap);
        print_cell(ctx, (dir && dir[0]) ? dir : "-", dir_w, A_CYAN);
        print_spaces(gap);
        print_cell(ctx, nstr, null_w, A_PURPLE);
        if (desc[0]) {
            print_spaces(gap);
            wrap_after(ctx, desc, desc_col, desc_col, NULL);
        } else {
            putchar('\n');
        }
        free(desc);
    }
}

static void render_detail(const TuiCtx *ctx, const cJSON *doc) {
    const char *name = jstr(doc, "name");
    const char *id = jstr(doc, "id");
    const char *lib = jstr(doc, "lib");
    const char *header = jstr(doc, "header");
    const char *since = jstr(doc, "since");
    const char *sig = jstr(doc, "signature");
    const char *summary = jstr(doc, "summary");
    if (!name) name = id ? id : "?";
    if (!id) id = "";
    if (!lib) lib = "";
    if (!header) header = "";
    if (!since) since = "";
    if (!sig) sig = "";
    if (!summary) summary = "";

    int rule_w = ctx->width;
    if (rule_w > 80) rule_w = 80;
    if (rule_w < 20) rule_w = 20;

    /* Title */
    if (ctx->color) fputs(A_BYELLOW, stdout);
    fputs(name, stdout);
    if (ctx->color) fputs(A_RESET, stdout);
    if (id[0]) {
        printf("  %s(%s)%s", ansi(ctx, A_DIM), id, ansi(ctx, A_RESET));
    }
    putchar('\n');
    if (ctx->color) fputs(A_PINK, stdout);
    for (int i = 0; i < rule_w; i++) putchar('=');
    if (ctx->color) fputs(A_RESET, stdout);
    putchar('\n');

    /* #include + signature */
    if (header[0]) {
        printf("%s#include%s %s<%s>%s\n", ansi(ctx, A_PURPLE), ansi(ctx, A_RESET),
               ansi(ctx, A_CYAN), header, ansi(ctx, A_RESET));
    }
    print_signature(ctx, sig, name);
    putchar('\n');

    /* lib . header . since + chips (wrapped) */
    StrBuf badges = {0};
    StrBuf plain = {0}, colored = {0};
    sb_puts(&badges, lib);
    sb_puts(&badges, " \xc2\xb7 ");
    sb_puts(&badges, header);
    sb_puts(&badges, " \xc2\xb7 ");
    sb_puts(&badges, since);
    build_chips(ctx, doc, false, &plain, &colored);
    if (plain.len > 0) {
        sb_puts(&badges, "   ");
        sb_puts(&badges, plain.d);
    }
    putchar('\n');
    wrap_text(ctx, badges.d ? badges.d : "", 0, 0, NULL);
    sb_free(&badges);
    sb_free(&plain);
    sb_free(&colored);

    if (summary[0]) {
        putchar('\n');
        wrap_text(ctx, summary, 0, 0, NULL);
    }
    if (jtri(doc, "stub") == 1) {
        putchar('\n');
        wrap_text(ctx, "[stub] No documentation has been written for this entry yet.",
                  0, 0, A_BYELLOW);
    }

    /* Parameters */
    render_params(ctx, doc);

    /* Returns */
    print_section(ctx, "Returns");
    const cJSON *ret = jget(doc, "returns");
    const char *rdesc = jstr(ret, "desc");
    if (rdesc && rdesc[0]) {
        wrap_text(ctx, rdesc, 2, 2, NULL);
    } else {
        wrap_text(ctx, "  (not documented)", 0, 0, NULL);
    }
    putchar('\n');
    const char *own = jstr(ret, "ownership");
    print_kv(ctx, "Ownership", (own && own[0]) ? own : "unknown");
    const char *onerr = jstr(ret, "on_error");
    print_kv(ctx, "On error", (onerr && onerr[0]) ? onerr : "none");

    /* Errors / errno */
    print_section(ctx, "Errors (errno)");
    print_bullets(ctx, jget(doc, "errno"));

    /* Memory & ownership */
    print_section(ctx, "Memory & Ownership");
    const cJSON *mem = jget(doc, "memory");
    const cJSON *alloc = jget(mem, "allocates");
    StrBuf av = {0};
    if (cJSON_IsObject(alloc)) {
        const char *what = jstr(alloc, "what");
        const char *fw = jstr(alloc, "free_with");
        if (!what || !what[0]) what = "memory";
        if (fw && fw[0]) {
            sb_printf(&av, "%s (free with %s)", what, fw);
        } else {
            sb_printf(&av, "%s (free function not recorded)", what);
        }
    } else if (cJSON_IsFalse(alloc)) {
        sb_puts(&av, "no");
    } else {
        sb_puts(&av, "unknown");
    }
    print_kv(ctx, "Allocates", av.d ? av.d : "none");
    sb_free(&av);
    print_kv(ctx, "Frees", tri_str(jtri(mem, "frees")));
    char *mut = join_string_array(jget(mem, "mutates"), ", ");
    print_kv(ctx, "Mutates", mut[0] ? mut : "none");
    free(mut);
    const char *hs = jstr(mem, "hidden_state");
    print_kv(ctx, "Hidden state", (hs && hs[0]) ? hs : "none");
    const char *rpi = jstr(mem, "returns_ptr_into");
    print_kv(ctx, "Returns ptr into", (rpi && rpi[0]) ? rpi : "none");
    const char *pair = jstr(mem, "pair");
    print_kv(ctx, "Lifetime pair", (pair && pair[0]) ? pair : "none");

    /* Thread & signal safety */
    print_section(ctx, "Thread & Signal Safety");
    const cJSON *saf = jget(doc, "safety");
    print_kv(ctx, "Thread-safe", tri_str(jtri(saf, "thread_safe")));
    print_kv(ctx, "Reentrant", tri_str(jtri(saf, "reentrant")));
    print_kv(ctx, "Async-signal-safe", tri_str(jtri(saf, "async_signal_safe")));
    print_kv(ctx, "Bounds-checked", tri_str(jtri(saf, "bounds_checked")));
    print_kv(ctx, "Deprecated", tri_str(jtri(saf, "deprecated")));
    print_kv(ctx, "Dangerous", tri_str(jtri(saf, "dangerous")));
    char *alts = join_string_array(jget(saf, "alternatives"), ", ");
    print_kv(ctx, "Alternatives", alts[0] ? alts : "none");
    free(alts);

    /* How it works */
    print_section(ctx, "How It Works");
    const char *impl = jstr(doc, "implementation");
    if (impl && impl[0]) {
        wrap_text(ctx, impl, 2, 2, NULL);
    } else {
        wrap_text(ctx, "  (not documented)", 0, 0, NULL);
    }

    /* Pitfalls */
    print_section(ctx, "Pitfalls");
    print_bullets(ctx, jget(doc, "pitfalls"));

    /* Example */
    print_section(ctx, "Example");
    const char *ex = jstr(doc, "example");
    if (ex && ex[0]) {
        wrap_text(ctx, ex, 2, 2, NULL);
    } else {
        wrap_text(ctx, "  (none)", 0, 0, NULL);
    }

    /* See also */
    print_section(ctx, "See Also");
    char *see = join_string_array(jget(doc, "see_also"), ", ");
    if (see[0]) {
        wrap_text(ctx, see, 2, 4, NULL);
    } else {
        wrap_text(ctx, "  (none)", 0, 0, NULL);
    }
    free(see);

    /* Tags */
    print_section(ctx, "Tags");
    char *tags = join_string_array(jget(doc, "tags"), ", ");
    if (tags[0]) {
        wrap_text(ctx, tags, 2, 4, NULL);
    } else {
        wrap_text(ctx, "  (none)", 0, 0, NULL);
    }
    free(tags);

    /* Optional uncertain notes */
    const cJSON *nu = jget(doc, "notes_uncertain");
    if (cJSON_IsArray(nu) && nu->child) {
        print_section(ctx, "Uncertain Notes");
        print_bullets(ctx, nu);
    }
}

/* ---- result list renderer ----------------------------------------------- */

static void render_result(const TuiCtx *ctx, const CoogleDB *db, const SearchHit *hit,
                          int rank) {
    const DbEntry *e = &db->entries[hit->entry_index];
    const char *name = db_str(db, e->name_off);
    const char *lib = db_str(db, e->lib_off);
    const char *header = db_str(db, e->header_off);
    const char *since = db_str(db, e->since_off);
    const char *sig = db_str(db, e->sig_off);
    const char *summary = db_str(db, e->summary_off);

    cJSON *doc = cJSON_Parse(db_entry_doc(db, hit->entry_index, NULL));

    /* rank + signature */
    printf("%s[%d]%s ", ansi(ctx, A_BPINK), rank, ansi(ctx, A_RESET));
    print_signature(ctx, sig, name);
    putchar('\n');

    /* lib . header . since   chips */
    fputs("    ", stdout);
    printf("%s%s%s", ansi(ctx, A_CYAN), lib, ansi(ctx, A_RESET));
    printf("%s \xc2\xb7 %s", ansi(ctx, A_DIM), ansi(ctx, A_RESET));
    fputs(header, stdout);
    printf("%s \xc2\xb7 %s", ansi(ctx, A_DIM), ansi(ctx, A_RESET));
    printf("%s%s%s", ansi(ctx, A_PURPLE), since, ansi(ctx, A_RESET));

    StrBuf plain = {0}, colored = {0};
    if (doc) {
        build_chips(ctx, doc, true, &plain, &colored);
    } else {
        build_chips_from_db(ctx, e, &plain, &colored);
    }
    if (colored.len > 0) {
        fputs("  ", stdout);
        fputs(colored.d, stdout);
    }
    putchar('\n');
    sb_free(&plain);
    sb_free(&colored);

    /* summary */
    const char *sum = summary;
    if (doc) {
        const char *ds = jstr(doc, "summary");
        if (ds && ds[0]) sum = ds;
    }
    if (sum && sum[0]) {
        wrap_text(ctx, sum, 4, 4, NULL);
    }
    if (doc) cJSON_Delete(doc);
}

/* ---- entry point -------------------------------------------------------- */

static bool query_matches_name_exact(const char *query, const char *name) {
    if (!query || !name) return false;
    const char *a = query;
    while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n') a++;
    const char *b = query + strlen(query);
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) b--;
    size_t len = (size_t)(b - a);
    if (len == 0 || len != strlen(name)) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)name[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

int coogle_run_tui(const CoogleTuiOptions *opts) {
    if (!opts || !opts->db_path) {
        fputs("error: invalid TUI options\n", stderr);
        return 1;
    }
    TuiCtx ctx;
    tui_init(&ctx);

    char *db_path = coogle_wide_to_utf8(opts->db_path);
    if (!db_path) {
        fputs("error: out of memory\n", stderr);
        return 1;
    }
    CoogleDB db;
    char err[256];
    err[0] = '\0';
    if (!db_load(db_path, &db, err, sizeof(err))) {
        fprintf(stderr, "error: %s\n", err[0] ? err : "could not load coogle.db");
        free(db_path);
        return 1;
    }
    free(db_path);

    /* Direct detail view (-e <id>) */
    if (opts->entry_id) {
        const char *doc_text = db_find_id(&db, opts->entry_id);
        if (!doc_text) {
            fprintf(stderr, "error: no entry with id '%s'\n", opts->entry_id);
            db_free(&db);
            return 1;
        }
        cJSON *doc = cJSON_Parse(doc_text);
        if (!doc) {
            fprintf(stderr, "error: could not parse entry JSON for '%s'\n", opts->entry_id);
            db_free(&db);
            return 1;
        }
        render_detail(&ctx, doc);
        cJSON_Delete(doc);
        db_free(&db);
        return 0;
    }

    SearchEngine eng;
    if (!search_engine_init(&eng, &db, err, sizeof(err))) {
        fprintf(stderr, "error: %s\n", err[0] ? err : "could not initialize the search engine");
        db_free(&db);
        return 1;
    }

    int top_n = opts->top_n;
    if (top_n < 1) top_n = 1;
    if (top_n > 100) top_n = 100;
    SearchHit *hits = (SearchHit *)xmalloc((size_t)top_n * sizeof(SearchHit));
    int n = search_run(&eng, opts->query ? opts->query : "", hits, top_n, err, sizeof(err));
    if (n < 0) {
        fprintf(stderr, "error: %s\n", err[0] ? err : "invalid query");
        free(hits);
        search_engine_free(&eng);
        db_free(&db);
        return 1;
    }
    if (n == 0) {
        fputs("No matches.\n", stdout);
        free(hits);
        search_engine_free(&eng);
        db_free(&db);
        return 0;
    }

    for (int i = 0; i < n; i++) {
        render_result(&ctx, &db, &hits[i], i + 1);
        if (i + 1 < n) putchar('\n');
    }

    /* Exact name match on the top hit: also print its full detail. */
    const DbEntry *top = &db.entries[hits[0].entry_index];
    const char *top_name = db_str(&db, top->name_off);
    if (query_matches_name_exact(opts->query, top_name)) {
        cJSON *doc = cJSON_Parse(db_entry_doc(&db, hits[0].entry_index, NULL));
        if (doc) {
            putchar('\n');
            render_detail(&ctx, doc);
            cJSON_Delete(doc);
        }
    }

    free(hits);
    search_engine_free(&eng);
    db_free(&db);
    return 0;
}
