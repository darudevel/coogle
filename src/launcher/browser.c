/* browser.c - URL encoding, default-browser resolution and fragment-safe
 * launching for coogle.exe. */
#include "launcher.h"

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
#include <shellapi.h>
#include <shlwapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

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

wchar_t *coogle_wcsdup(const wchar_t *s) {
    if (!s) s = L"";
    size_t n = wcslen(s) + 1;
    wchar_t *p = (wchar_t *)xmalloc(n * sizeof(wchar_t));
    memcpy(p, s, n * sizeof(wchar_t));
    return p;
}

/* ---- UTF-8 / wide conversion -------------------------------------------- */

char *coogle_wide_to_utf8(const wchar_t *w) {
    if (!w) return NULL;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) {
        char *empty = (char *)xmalloc(1);
        empty[0] = '\0';
        return empty;
    }
    char *out = (char *)xmalloc((size_t)n);
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL) <= 0) out[0] = '\0';
    return out;
}

wchar_t *coogle_utf8_to_wide(const char *s) {
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) {
        wchar_t *empty = (wchar_t *)xmalloc(sizeof(wchar_t));
        empty[0] = L'\0';
        return empty;
    }
    wchar_t *out = (wchar_t *)xmalloc((size_t)n * sizeof(wchar_t));
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n) <= 0) out[0] = L'\0';
    return out;
}

bool coogle_env_present(const wchar_t *name) {
    SetLastError(ERROR_SUCCESS);
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    if (n > 0) return true;
    /* A variable that exists but is empty returns 0 without ERROR_ENVVAR_NOT_FOUND. */
    return GetLastError() != ERROR_ENVVAR_NOT_FOUND;
}

/* ---- percent encoding and URLs ------------------------------------------ */

static bool is_unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
}

char *coogle_percent_encode(const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    size_t len = s ? strlen(s) : 0;
    char *out = (char *)xmalloc(len * 3 + 1);
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (is_unreserved(c)) {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hex[c >> 4];
            out[j++] = hex[c & 15];
        }
    }
    out[j] = '\0';
    return out;
}

/* Manual file:/// URL builder used only if UrlCreateFromPathW fails. */
static wchar_t *manual_file_url(const wchar_t *path) {
    static const char hex[] = "0123456789ABCDEF";
    char *u8 = coogle_wide_to_utf8(path);
    if (!u8) {
        u8 = (char *)xmalloc(1);
        u8[0] = '\0';
    }
    size_t len = strlen(u8);
    char *enc = (char *)xmalloc(len * 3 + 2);
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)u8[i];
        if (c == '\\') c = '/';
        if (is_unreserved(c) || c == '/' || c == ':') {
            enc[j++] = (char)c;
        } else {
            enc[j++] = '%';
            enc[j++] = hex[c >> 4];
            enc[j++] = hex[c & 15];
        }
    }
    enc[j] = '\0';
    enc[j + 1] = '\0';

    const char *prefix;
    if (enc[0] == '/' && enc[1] == '/') {
        prefix = "file:";       /* UNC \\server\share -> file://server/share */
    } else if (enc[0] == '/') {
        prefix = "file://";     /* /C:/... -> file:///C:/... */
    } else {
        prefix = "file:///";    /* C:/... -> file:///C:/... */
    }
    size_t plen = strlen(prefix), elen = strlen(enc);
    wchar_t *out = (wchar_t *)xmalloc((plen + elen + 1) * sizeof(wchar_t));
    for (size_t k = 0; k < plen; k++) out[k] = (wchar_t)(unsigned char)prefix[k];
    for (size_t k = 0; k < elen; k++) out[plen + k] = (wchar_t)(unsigned char)enc[k];
    out[plen + elen] = L'\0';
    free(u8);
    free(enc);
    return out;
}

wchar_t *coogle_file_url_from_path(const wchar_t *path) {
    if (!path) return coogle_wcsdup(L"");
    DWORD cap = 2048;
    wchar_t *buf = (wchar_t *)xmalloc((size_t)cap * sizeof(wchar_t));
    for (int attempt = 0; attempt < 6; attempt++) {
        DWORD sz = cap;
        HRESULT hr = UrlCreateFromPathW(path, buf, &sz, 0);
        if (SUCCEEDED(hr) && buf[0] != L'\0') return buf;
        if ((hr == E_POINTER || hr == S_FALSE || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) &&
            sz > cap && sz < (1u << 20)) {
            cap = sz + 1;
            buf = (wchar_t *)xrealloc(buf, (size_t)cap * sizeof(wchar_t));
            continue;
        }
        break;
    }
    free(buf);
    return manual_file_url(path);
}

wchar_t *coogle_make_search_url(const wchar_t *base_url, const char *query_utf8) {
    if (!base_url) base_url = L"";
    if (!query_utf8 || !query_utf8[0]) return coogle_wcsdup(base_url);
    char *enc = coogle_percent_encode(query_utf8);
    wchar_t *wenc = coogle_utf8_to_wide(enc);
    if (!wenc) wenc = coogle_wcsdup(L"");
    size_t bl = wcslen(base_url);
    size_t el = wcslen(wenc);
    wchar_t *url = (wchar_t *)xmalloc((bl + 3 + el + 1) * sizeof(wchar_t));
    memcpy(url, base_url, bl * sizeof(wchar_t));
    memcpy(url + bl, L"#q=", 3 * sizeof(wchar_t));
    memcpy(url + bl + 3, wenc, (el + 1) * sizeof(wchar_t));
    free(enc);
    free(wenc);
    return url;
}

/* ---- wide string buffer ------------------------------------------------- */

typedef struct {
    wchar_t *d;
    size_t len, cap;
} WBuf;

static void wb_reserve(WBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap : 128;
    while (nc < b->len + extra + 1) nc *= 2;
    b->d = (wchar_t *)xrealloc(b->d, nc * sizeof(wchar_t));
    b->cap = nc;
}

static void wb_putn(WBuf *b, const wchar_t *s, size_t n) {
    wb_reserve(b, n);
    if (n) memcpy(b->d + b->len, s, n * sizeof(wchar_t));
    b->len += n;
    b->d[b->len] = L'\0';
}

static void wb_puts(WBuf *b, const wchar_t *s) {
    wb_putn(b, s, wcslen(s));
}

static void wb_putc(WBuf *b, wchar_t c) {
    wb_putn(b, &c, 1);
}

/* ---- default browser command -------------------------------------------- */

static wchar_t *assoc_browser_command(void) {
    DWORD cap = 1024;
    for (int attempt = 0; attempt < 6; attempt++) {
        wchar_t *buf = (wchar_t *)xmalloc((size_t)cap * sizeof(wchar_t));
        buf[0] = L'\0';
        DWORD sz = cap;
        HRESULT hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_COMMAND, L"http", L"open", buf, &sz);
        if (SUCCEEDED(hr) && buf[0] != L'\0' && sz <= cap) return buf;
        free(buf);
        if ((hr == E_POINTER || hr == S_FALSE || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) &&
            sz > cap && sz < (1u << 20)) {
            cap = sz + 1;
            continue;
        }
        /* Some shells report the required size without a recognizable HRESULT. */
        if (sz > cap && sz < (1u << 20)) {
            cap = sz + 1;
            continue;
        }
        break;
    }
    return NULL;
}

/* Chromium's browser launch command on Windows is
 *   "...\msedge.exe" --single-argument %1
 * Chromium treats the raw command-line tail after --single-argument as the
 * URL, so surrounding %1 with quotes would pass the quote characters through
 * as part of the URL ("file:///..." -> http://"file///... ERR_INVALID_URL).
 * Our URLs are percent-encoded and contain no whitespace/quotes, so they can
 * be substituted raw for that switch. */
static bool has_switch_ci(const wchar_t *cmd, const wchar_t *sw) {
    size_t sl = wcslen(sw);
    for (const wchar_t *p = cmd; *p; p++) {
        bool eq = true;
        for (size_t k = 0; k < sl; k++) {
            wchar_t a = p[k], b = sw[k];
            if (a >= L'A' && a <= L'Z') a = (wchar_t)(a - L'A' + L'a');
            if (b >= L'A' && b <= L'Z') b = (wchar_t)(b - L'A' + L'a');
            if (a != b) { eq = false; break; }
        }
        if (eq) return true;
    }
    return false;
}

/* Substitute %1 / %L (case-insensitive) with url, quoting it unless the
 * placeholder already sits inside double quotes OR the command uses
 * Chromium's --single-argument switch. If there is no placeholder, append
 * the URL. */
static wchar_t *browser_command_for_url(const wchar_t *cmd, const wchar_t *url) {
    WBuf out = {0};
    bool in_quotes = false;
    bool replaced = false;
    bool raw_single = has_switch_ci(cmd, L"--single-argument");
    for (size_t i = 0; cmd[i];) {
        wchar_t c = cmd[i];
        if (c == L'%' && cmd[i + 1] &&
            (cmd[i + 1] == L'1' || cmd[i + 1] == L'L' || cmd[i + 1] == L'l')) {
            if (in_quotes || raw_single) {
                wb_puts(&out, url);
            } else {
                wb_putc(&out, L'"');
                wb_puts(&out, url);
                wb_putc(&out, L'"');
            }
            replaced = true;
            i += 2;
            continue;
        }
        if (c == L'"') in_quotes = !in_quotes;
        wb_putc(&out, c);
        i++;
    }
    if (!replaced) {
        wb_putc(&out, L' ');
        if (!raw_single) wb_putc(&out, L'"');
        wb_puts(&out, url);
        if (!raw_single) wb_putc(&out, L'"');
    }
    return out.d;
}

/* ---- redirect-file fallback --------------------------------------------- */

typedef struct {
    char *d;
    size_t len, cap;
} Buf;

static void buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap : 256;
    while (nc < b->len + extra + 1) nc *= 2;
    b->d = (char *)xrealloc(b->d, nc);
    b->cap = nc;
}

static void buf_putn(Buf *b, const char *s, size_t n) {
    buf_reserve(b, n);
    if (n) memcpy(b->d + b->len, s, n);
    b->len += n;
    b->d[b->len] = '\0';
}

static void buf_puts(Buf *b, const char *s) {
    buf_putn(b, s, strlen(s));
}

static void buf_putc(Buf *b, char c) {
    buf_putn(b, &c, 1);
}

/* HTML attribute escaping: & < > " ' */
static void append_html_escaped(Buf *b, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '&': buf_puts(b, "&amp;"); break;
        case '<': buf_puts(b, "&lt;"); break;
        case '>': buf_puts(b, "&gt;"); break;
        case '"': buf_puts(b, "&quot;"); break;
        case '\'': buf_puts(b, "&#39;"); break;
        default: buf_putc(b, (char)*p); break;
        }
    }
}

/* JavaScript double-quoted string escaping; <, >, &, ' become \uXXXX so the
 * result is safe inside <script> and in HTML. */
static void append_js_escaped(Buf *b, const char *s) {
    static const char hex[] = "0123456789abcdef";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        switch (c) {
        case '\\': buf_puts(b, "\\\\"); break;
        case '"': buf_puts(b, "\\\""); break;
        case '<': buf_puts(b, "\\u003c"); break;
        case '>': buf_puts(b, "\\u003e"); break;
        case '&': buf_puts(b, "\\u0026"); break;
        case '\'': buf_puts(b, "\\u0027"); break;
        default:
            if (c < 0x20) {
                buf_puts(b, "\\u00");
                buf_putc(b, hex[c >> 4]);
                buf_putc(b, hex[c & 15]);
            } else {
                buf_putc(b, (char)c);
            }
            break;
        }
    }
}

static bool build_redirect_path(wchar_t *path, size_t path_cap) {
    wchar_t tmp[32768];
    DWORD n = GetTempPathW((DWORD)(sizeof(tmp) / sizeof(tmp[0])), tmp);
    if (n == 0 || n >= (DWORD)(sizeof(tmp) / sizeof(tmp[0]))) return false;
    size_t pos = (size_t)n;
    const wchar_t *name = L"coogle-redirect.html";
    size_t nl = wcslen(name);
    if (pos + 1 + nl + 1 > path_cap) return false;
    memcpy(path, tmp, pos * sizeof(wchar_t));
    if (pos == 0 || (path[pos - 1] != L'\\' && path[pos - 1] != L'/')) path[pos++] = L'\\';
    memcpy(path + pos, name, (nl + 1) * sizeof(wchar_t));
    return true;
}

static bool launch_via_redirect(const wchar_t *url) {
    wchar_t path[32768];
    if (!build_redirect_path(path, sizeof(path) / sizeof(path[0]))) return false;

    char *url_u8 = coogle_wide_to_utf8(url);
    if (!url_u8) return false;

    Buf html = {0};
    buf_puts(&html, "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n");
    buf_puts(&html, "<meta http-equiv=\"refresh\" content=\"0; url=");
    append_html_escaped(&html, url_u8);
    buf_puts(&html, "\">\n<title>Opening Coogle...</title>\n</head>\n<body>\n");
    buf_puts(&html, "<p>Opening <a href=\"");
    append_html_escaped(&html, url_u8);
    buf_puts(&html, "\">Coogle</a>...</p>\n<script>location.replace(\"");
    append_js_escaped(&html, url_u8);
    buf_puts(&html, "\");</script>\n</body>\n</html>\n");

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    bool wrote = false;
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        if (WriteFile(h, html.d, (DWORD)html.len, &written, NULL) &&
            written == (DWORD)html.len) {
            wrote = true;
        }
        CloseHandle(h);
    }
    free(html.d);
    free(url_u8);
    if (!wrote) return false;

    HINSTANCE hi = ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)hi > 32;
}

/* ---- launch ------------------------------------------------------------- */

bool coogle_launch_url(const wchar_t *url) {
    if (!url) return false;

    wchar_t *assoc = assoc_browser_command();
    wchar_t *cmd = assoc ? browser_command_for_url(assoc, url) : NULL;

    /* Testing hook: print what would happen, launch nothing. */
    if (coogle_env_present(L"COOGLE_LAUNCH_DRY_RUN")) {
        char *u8 = coogle_wide_to_utf8(url);
        printf("%s\n", u8 ? u8 : "");
        free(u8);
        if (cmd) {
            char *c8 = coogle_wide_to_utf8(cmd);
            printf("browser command: %s\n", c8 ? c8 : "");
            free(c8);
        } else {
            wchar_t fallback[32768];
            if (build_redirect_path(fallback, sizeof(fallback) / sizeof(fallback[0]))) {
                char *f8 = coogle_wide_to_utf8(fallback);
                printf("browser command: (unavailable; would use redirect fallback %s)\n", f8 ? f8 : "");
                free(f8);
            } else {
                puts("browser command: (unavailable; redirect fallback would be used)");
            }
        }
        free(assoc);
        free(cmd);
        return true;
    }

    bool launched = false;
    if (cmd) {
        size_t n = wcslen(cmd) + 1;
        wchar_t *cmdbuf = (wchar_t *)xmalloc(n * sizeof(wchar_t));
        memcpy(cmdbuf, cmd, n * sizeof(wchar_t));
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        if (CreateProcessW(NULL, cmdbuf, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            launched = true;
        }
        free(cmdbuf);
    }
    free(assoc);
    free(cmd);
    if (launched) return true;

    return launch_via_redirect(url);
}
