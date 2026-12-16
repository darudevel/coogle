/* main.c - coogle.exe entry point: CLI parsing, installation path lookup,
 * browser launch / TUI dispatch, and HKCU PATH helpers. */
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Disable MinGW's CRT wildcard expansion of argv so arguments such as
 * "char *" reach the program verbatim. */
int _CRT_glob = 0;

#ifndef RRF_NOEXPAND
#define RRF_NOEXPAND 0x10000000
#endif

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

static void wb_putc(WBuf *b, wchar_t c) {
    wb_putn(b, &c, 1);
}

/* ---- usage / help ------------------------------------------------------- */

static void print_usage(FILE *f) {
    fputs(
        "Coogle - Hoogle-style search for C APIs\n"
        "\n"
        "Usage:\n"
        "  coogle                       Open the Coogle web interface\n"
        "  coogle <query...>            Search in the browser (opens index.html#q=...)\n"
        "  coogle -tui [options] <query...>\n"
        "                               Search in the terminal\n"
        "  coogle -tui -e <id>          Show full documentation for an entry\n"
        "                               (for example: coogle -tui -e libc/strtok)\n"
        "  coogle -h, --help            Show this help\n"
        "  coogle --version             Show the version\n"
        "  coogle --add-to-path         Add <prefix>\\bin to the user PATH (HKCU only)\n"
        "  coogle --remove-from-path    Remove <prefix>\\bin from the user PATH\n"
        "\n"
        "TUI options:\n"
        "  -n <k>     Show the top k results (default 10, clamped to 1..100)\n"
        "  -e <id>    Show one entry directly by id (for example libc/strtok)\n"
        "  --         End of options; every remaining argument is query text\n"
        "\n"
        "Quoting queries on Windows shells:\n"
        "  PowerShell gives special meaning to ->, (, ), * and ,. Wrap such queries\n"
        "  in quotes:\n"
        "      coogle \"char * -> int\"\n"
        "      coogle -tui \"char * -> int\"\n"
        "      coogle -tui \"FILE* -> _\"\n"
        "  cmd.exe only needs quotes when the query contains > (redirection):\n"
        "      coogle \"char * -> int\"\n"
        "  Use -- to pass query words that start with '-' (library exclusion):\n"
        "      coogle -tui -- -win32 malloc\n"
        "\n"
        "Environment variables:\n"
        "  COOGLE_PREFIX          Override the installation prefix used by\n"
        "                         --add-to-path / --remove-from-path (<prefix>\\bin)\n"
        "  COOGLE_LAUNCH_DRY_RUN  If set, print the resolved URL and browser command\n"
        "                         line to stdout instead of launching the browser\n"
        "  NO_COLOR               If set, disable ANSI colors in -tui mode\n",
        f);
}

static int usage_error(const char *msg) {
    if (msg) fprintf(stderr, "coogle: %s\n", msg);
    fputc('\n', stderr);
    print_usage(stderr);
    return 2;
}

static int usage_error_wide(const char *msg, const wchar_t *arg) {
    char *a8 = coogle_wide_to_utf8(arg);
    fprintf(stderr, "coogle: %s: %s\n\n", msg, a8 ? a8 : "?");
    free(a8);
    print_usage(stderr);
    return 2;
}

/* ---- path helpers ------------------------------------------------------- */

static wchar_t *get_exe_path(void) {
    DWORD cap = 1024;
    wchar_t *buf = (wchar_t *)xmalloc((size_t)cap * sizeof(wchar_t));
    for (int tries = 0; tries < 6; tries++) {
        DWORD n = GetModuleFileNameW(NULL, buf, cap);
        if (n == 0) {
            free(buf);
            return NULL;
        }
        if (n < cap) return buf;
        if (cap >= 65536) break;
        cap *= 2;
        buf = (wchar_t *)xrealloc(buf, (size_t)cap * sizeof(wchar_t));
    }
    free(buf);
    return NULL;
}

static wchar_t *path_dirname(const wchar_t *path) {
    const wchar_t *last = NULL;
    for (const wchar_t *p = path; *p; p++) {
        if (*p == L'\\' || *p == L'/') last = p;
    }
    if (!last) return coogle_wcsdup(L".");
    size_t len = (size_t)(last - path);
    if (len == 0) len = 1;
    if (len == 2 && path[1] == L':') len = 3; /* keep "C:\" */
    wchar_t *out = (wchar_t *)xmalloc((len + 1) * sizeof(wchar_t));
    memcpy(out, path, len * sizeof(wchar_t));
    out[len] = L'\0';
    return out;
}

static wchar_t *path_join(const wchar_t *a, const wchar_t *b) {
    size_t al = wcslen(a), bl = wcslen(b);
    bool need_sep = (al > 0 && a[al - 1] != L'\\' && a[al - 1] != L'/');
    wchar_t *out = (wchar_t *)xmalloc((al + (need_sep ? 1 : 0) + bl + 1) * sizeof(wchar_t));
    memcpy(out, a, al * sizeof(wchar_t));
    size_t pos = al;
    if (need_sep) out[pos++] = L'\\';
    memcpy(out + pos, b, (bl + 1) * sizeof(wchar_t));
    return out;
}

static wchar_t *path_normalize(const wchar_t *path) {
    DWORD cap = (DWORD)wcslen(path) + 64;
    if (cap < 260) cap = 260;
    wchar_t *buf = (wchar_t *)xmalloc((size_t)cap * sizeof(wchar_t));
    for (int tries = 0; tries < 4; tries++) {
        DWORD n = GetFullPathNameW(path, cap, buf, NULL);
        if (n == 0) {
            free(buf);
            return NULL;
        }
        if (n < cap) return buf;
        cap = n + 1;
        buf = (wchar_t *)xrealloc(buf, (size_t)cap * sizeof(wchar_t));
    }
    free(buf);
    return NULL;
}

static bool file_exists(const wchar_t *path) {
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static wchar_t *find_index_html(const wchar_t *exe_dir) {
    static const wchar_t *const rels[] = {
        L"..\\share\\coogle\\index.html",
        L"web\\index.html",
    };
    for (size_t i = 0; i < sizeof(rels) / sizeof(rels[0]); i++) {
        wchar_t *joined = path_join(exe_dir, rels[i]);
        wchar_t *norm = path_normalize(joined);
        free(joined);
        if (norm && file_exists(norm)) return norm;
        free(norm);
    }
    return NULL;
}

static wchar_t *find_db(const wchar_t *exe_dir) {
    static const wchar_t *const rels[] = {
        L"..\\share\\coogle\\coogle.db",
        L"build\\coogle.db",
        L"coogle.db",
    };
    for (size_t i = 0; i < sizeof(rels) / sizeof(rels[0]); i++) {
        wchar_t *joined = path_join(exe_dir, rels[i]);
        wchar_t *norm = path_normalize(joined);
        free(joined);
        if (norm && file_exists(norm)) return norm;
        free(norm);
    }
    return NULL;
}

/* ---- argument joining --------------------------------------------------- */

static char *join_wide_args(wchar_t **args, int count) {
    char **parts = (char **)xmalloc((size_t)(count > 0 ? count : 1) * sizeof(char *));
    size_t total = 1;
    for (int i = 0; i < count; i++) {
        parts[i] = coogle_wide_to_utf8(args[i]);
        total += (parts[i] ? strlen(parts[i]) : 0) + 1;
    }
    char *out = (char *)xmalloc(total);
    out[0] = '\0';
    for (int i = 0; i < count; i++) {
        if (i > 0) strcat(out, " ");
        strcat(out, parts[i] ? parts[i] : "");
        free(parts[i]);
    }
    free(parts);
    return out;
}

/* ---- HKCU PATH helpers (--add-to-path / --remove-from-path) ------------- */

static void print_win_error(const char *what, LONG rc) {
    wchar_t *msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, (DWORD)rc, 0, (LPWSTR)&msg, 0, NULL);
    char *m8 = NULL;
    if (n > 0 && msg) {
        m8 = coogle_wide_to_utf8(msg);
        if (m8) {
            size_t l = strlen(m8);
            while (l > 0 && (m8[l - 1] == '\n' || m8[l - 1] == '\r' || m8[l - 1] == ' ')) {
                m8[--l] = '\0';
            }
        }
    }
    fprintf(stderr, "coogle: %s failed: %s (error %ld)\n", what,
            (m8 && m8[0]) ? m8 : "unknown error", rc);
    if (msg) LocalFree(msg);
    free(m8);
}

/* Read HKCU\Environment\Path without expanding REG_EXPAND_SZ variables.
 * A missing value is returned as an empty string of type REG_EXPAND_SZ. */
static LONG reg_read_user_path(wchar_t **value_out, DWORD *type_out, bool *exists_out) {
    *value_out = NULL;
    *type_out = REG_EXPAND_SZ;
    *exists_out = false;

    DWORD type = REG_EXPAND_SZ;
    DWORD cb = 0;
    LONG rc = RegGetValueW(HKEY_CURRENT_USER, L"Environment", L"Path",
                           RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                           &type, NULL, &cb);
    if (rc == ERROR_FILE_NOT_FOUND) {
        wchar_t *empty = (wchar_t *)xmalloc(sizeof(wchar_t));
        empty[0] = L'\0';
        *value_out = empty;
        *type_out = REG_EXPAND_SZ;
        *exists_out = false;
        return ERROR_SUCCESS;
    }
    if (rc != ERROR_SUCCESS) return rc;

    size_t chars = (size_t)(cb / sizeof(wchar_t)) + 2;
    wchar_t *buf = (wchar_t *)xmalloc(chars * sizeof(wchar_t));
    memset(buf, 0, chars * sizeof(wchar_t));
    DWORD cb2 = (DWORD)(chars * sizeof(wchar_t));
    type = REG_EXPAND_SZ;
    rc = RegGetValueW(HKEY_CURRENT_USER, L"Environment", L"Path",
                      RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                      &type, buf, &cb2);
    if (rc != ERROR_SUCCESS) {
        free(buf);
        return rc;
    }
    buf[chars - 1] = L'\0';
    if (type != REG_SZ && type != REG_EXPAND_SZ) type = REG_EXPAND_SZ;
    *value_out = buf;
    *type_out = type;
    *exists_out = true;
    return ERROR_SUCCESS;
}

static LONG reg_write_user_path(const wchar_t *value, DWORD type) {
    HKEY key = NULL;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, L"Environment", 0, KEY_SET_VALUE, &key);
    if (rc != ERROR_SUCCESS) return rc;
    DWORD bytes = (DWORD)((wcslen(value) + 1) * sizeof(wchar_t));
    rc = RegSetValueExW(key, L"Path", 0, type, (const BYTE *)value, bytes);
    RegCloseKey(key);
    return rc;
}

static void broadcast_environment_change(void) {
    DWORD_PTR result = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                        SMTO_ABORTIFHUNG, 5000, &result);
}

/* Trim spaces, surrounding quotes and trailing slashes (except a drive root
 * like "C:\") and normalize '/' to '\'. Caller frees. */
static wchar_t *normalize_path_entry(const wchar_t *seg, size_t len) {
    size_t a = 0, b = len;
    while (a < b && (seg[a] == L' ' || seg[a] == L'\t')) a++;
    while (b > a && (seg[b - 1] == L' ' || seg[b - 1] == L'\t')) b--;
    if (b - a >= 2 && seg[a] == L'"' && seg[b - 1] == L'"') {
        a++;
        b--;
    }
    while (b > a && (seg[b - 1] == L'\\' || seg[b - 1] == L'/')) {
        if (b - a == 3 && seg[a + 1] == L':') break; /* keep "C:\" */
        b--;
    }
    wchar_t *out = (wchar_t *)xmalloc((b - a + 1) * sizeof(wchar_t));
    for (size_t i = a; i < b; i++) {
        out[i - a] = (seg[i] == L'/') ? L'\\' : seg[i];
    }
    out[b - a] = L'\0';
    return out;
}

static bool path_has_entry(const wchar_t *path, const wchar_t *entry_norm) {
    const wchar_t *p = path;
    for (;;) {
        const wchar_t *semi = wcschr(p, L';');
        size_t len = semi ? (size_t)(semi - p) : wcslen(p);
        wchar_t *seg = normalize_path_entry(p, len);
        bool eq = (seg[0] != L'\0' && lstrcmpiW(seg, entry_norm) == 0);
        free(seg);
        if (eq) return true;
        if (!semi) break;
        p = semi + 1;
    }
    return false;
}

static wchar_t *append_path_entry(const wchar_t *path, const wchar_t *entry) {
    size_t plen = wcslen(path), elen = wcslen(entry);
    if (plen == 0) return coogle_wcsdup(entry);
    wchar_t *out = (wchar_t *)xmalloc((plen + 1 + elen + 1) * sizeof(wchar_t));
    memcpy(out, path, plen * sizeof(wchar_t));
    out[plen] = L';';
    memcpy(out + plen + 1, entry, (elen + 1) * sizeof(wchar_t));
    return out;
}

/* Remove matching segments, preserving the order and every other segment
 * (including empty ones) with ';'. */
static wchar_t *remove_path_entry(const wchar_t *path, const wchar_t *entry_norm,
                                  int *removed_count) {
    WBuf out = {0};
    int removed = 0;
    bool first_kept = true;
    const wchar_t *p = path;
    for (;;) {
        const wchar_t *semi = wcschr(p, L';');
        size_t len = semi ? (size_t)(semi - p) : wcslen(p);
        wchar_t *seg = normalize_path_entry(p, len);
        bool eq = (seg[0] != L'\0' && lstrcmpiW(seg, entry_norm) == 0);
        free(seg);
        if (eq) {
            removed++;
        } else {
            if (!first_kept) wb_putc(&out, L';');
            wb_putn(&out, p, len);
            first_kept = false;
        }
        if (!semi) break;
        p = semi + 1;
    }
    *removed_count = removed;
    if (!out.d) return coogle_wcsdup(L"");
    return out.d;
}

/* Installation prefix: COOGLE_PREFIX if set (for testing / custom layouts),
 * otherwise the parent directory of the directory containing coogle.exe.
 * Returned normalized with backslashes and no trailing slash (except roots). */
static wchar_t *get_install_prefix(const wchar_t *exe_dir) {
    wchar_t *raw = NULL;
    SetLastError(ERROR_SUCCESS);
    DWORD n = GetEnvironmentVariableW(L"COOGLE_PREFIX", NULL, 0);
    if (n > 0) {
        wchar_t *tmp = (wchar_t *)xmalloc(((size_t)n + 1) * sizeof(wchar_t));
        DWORD n2 = GetEnvironmentVariableW(L"COOGLE_PREFIX", tmp, n + 1);
        if (n2 > 0 && n2 <= n) {
            raw = tmp;
        } else {
            free(tmp);
        }
    }
    if (!raw) raw = path_dirname(exe_dir);
    for (wchar_t *p = raw; *p; p++) {
        if (*p == L'/') *p = L'\\';
    }
    wchar_t *norm = path_normalize(raw);
    free(raw);
    if (!norm) return NULL;
    size_t len = wcslen(norm);
    while (len > 1 && norm[len - 1] == L'\\') {
        if (len == 3 && norm[1] == L':') break;
        norm[--len] = L'\0';
    }
    return norm;
}

static int path_add_or_remove(bool add) {
    wchar_t *exe_path = get_exe_path();
    if (!exe_path) {
        fputs("coogle: could not determine the location of coogle.exe\n", stderr);
        return 1;
    }
    wchar_t *exe_dir = path_dirname(exe_path);
    free(exe_path);

    wchar_t *prefix = get_install_prefix(exe_dir);
    free(exe_dir);
    if (!prefix) {
        fputs("coogle: could not resolve the installation prefix\n", stderr);
        return 1;
    }
    size_t plen = wcslen(prefix);
    bool root_with_sep = (plen > 0 && prefix[plen - 1] == L'\\');
    wchar_t *entry = (wchar_t *)xmalloc((plen + 5) * sizeof(wchar_t));
    memcpy(entry, prefix, plen * sizeof(wchar_t));
    if (root_with_sep) {
        memcpy(entry + plen, L"bin", 4 * sizeof(wchar_t));
    } else {
        memcpy(entry + plen, L"\\bin", 5 * sizeof(wchar_t));
    }
    free(prefix);

    wchar_t *entry_norm = normalize_path_entry(entry, wcslen(entry));

    wchar_t *existing = NULL;
    DWORD type = REG_EXPAND_SZ;
    bool exists = false;
    LONG rc = reg_read_user_path(&existing, &type, &exists);
    if (rc != ERROR_SUCCESS) {
        print_win_error("reading HKCU\\Environment\\Path", rc);
        free(entry);
        free(entry_norm);
        return 1;
    }

    char *entry_u8 = coogle_wide_to_utf8(entry);

    if (add) {
        if (path_has_entry(existing, entry_norm)) {
            printf("coogle: %s is already in the user PATH.\n", entry_u8 ? entry_u8 : "");
            free(entry_u8);
            free(existing);
            free(entry);
            free(entry_norm);
            return 0;
        }
        wchar_t *newval = append_path_entry(existing, entry);
        rc = reg_write_user_path(newval, type);
        if (rc != ERROR_SUCCESS) {
            print_win_error("updating HKCU\\Environment\\Path", rc);
            free(newval);
            free(entry_u8);
            free(existing);
            free(entry);
            free(entry_norm);
            return 1;
        }
        free(newval);
        broadcast_environment_change();
        printf("coogle: added %s to the user PATH (HKCU\\Environment\\Path).\n",
               entry_u8 ? entry_u8 : "");
        puts("Open a new terminal for the change to take effect.");
        free(entry_u8);
        free(existing);
        free(entry);
        free(entry_norm);
        return 0;
    }

    /* remove */
    int removed = 0;
    wchar_t *newval = remove_path_entry(existing, entry_norm, &removed);
    if (removed == 0) {
        printf("coogle: %s is not in the user PATH; nothing to remove.\n",
               entry_u8 ? entry_u8 : "");
        free(newval);
        free(entry_u8);
        free(existing);
        free(entry);
        free(entry_norm);
        return 0;
    }
    (void)exists;
    rc = reg_write_user_path(newval, type);
    if (rc != ERROR_SUCCESS) {
        print_win_error("updating HKCU\\Environment\\Path", rc);
        free(newval);
        free(entry_u8);
        free(existing);
        free(entry);
        free(entry_norm);
        return 1;
    }
    free(newval);
    broadcast_environment_change();
    printf("coogle: removed %s from the user PATH (HKCU\\Environment\\Path).\n",
           entry_u8 ? entry_u8 : "");
    puts("Open a new terminal for the change to take effect.");
    free(entry_u8);
    free(existing);
    free(entry);
    free(entry_norm);
    return 0;
}

/* ---- modes -------------------------------------------------------------- */

static int run_browser_mode(const char *query_utf8) {
    wchar_t *exe_path = get_exe_path();
    if (!exe_path) {
        fputs("error: could not determine the location of coogle.exe\n", stderr);
        return 1;
    }
    wchar_t *exe_dir = path_dirname(exe_path);
    free(exe_path);

    wchar_t *index_path = find_index_html(exe_dir);
    free(exe_dir);
    if (!index_path) {
        fputs("error: Coogle web UI not found (looked for ..\\share\\coogle\\index.html "
              "and web\\index.html next to coogle.exe)\n",
              stderr);
        return 1;
    }

    wchar_t *base_url = coogle_file_url_from_path(index_path);
    free(index_path);
    if (!base_url) {
        fputs("error: could not build the Coogle URL\n", stderr);
        return 1;
    }
    wchar_t *url = coogle_make_search_url(base_url, query_utf8);
    free(base_url);
    if (!url) {
        fputs("error: could not build the Coogle URL\n", stderr);
        return 1;
    }

    bool ok = coogle_launch_url(url);
    free(url);
    if (!ok) {
        fputs("error: could not open the default browser\n", stderr);
        return 1;
    }
    return 0;
}

static int run_tui_mode(int argc, wchar_t **argv) {
    int top_n = 10;
    const wchar_t *entry_wide = NULL;
    wchar_t **qtokens = (wchar_t **)xmalloc((size_t)(argc > 1 ? argc : 1) * sizeof(wchar_t *));
    int nq = 0;
    bool end_opts = false;

    for (int i = 2; i < argc; i++) {
        wchar_t *a = argv[i];
        if (!end_opts && wcscmp(a, L"--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && a[0] == L'-' && a[1] != L'\0') {
            if (wcscmp(a, L"-n") == 0 || (a[1] == L'n' && a[2] != L'\0')) {
                const wchar_t *val;
                if (a[2] != L'\0') {
                    val = a + 2;
                } else {
                    if (i + 1 >= argc) {
                        free(qtokens);
                        return usage_error("option -n requires a value");
                    }
                    val = argv[++i];
                }
                wchar_t *endp = NULL;
                long v = wcstol(val, &endp, 10);
                if (endp == val || *endp != L'\0') {
                    free(qtokens);
                    return usage_error_wide("option -n requires an integer", val);
                }
                if (v < 1) v = 1;
                if (v > 100) v = 100;
                top_n = (int)v;
                continue;
            }
            if (wcscmp(a, L"-e") == 0) {
                if (i + 1 >= argc) {
                    free(qtokens);
                    return usage_error("option -e requires an entry id");
                }
                entry_wide = argv[++i];
                continue;
            }
            free(qtokens);
            return usage_error_wide("unknown option", a);
        }
        qtokens[nq++] = a;
    }

    if (entry_wide && entry_wide[0] == L'\0') {
        free(qtokens);
        return usage_error("option -e requires an entry id");
    }
    if (!entry_wide && nq == 0) {
        free(qtokens);
        return usage_error("missing search query for -tui");
    }

    char *entry_id = entry_wide ? coogle_wide_to_utf8(entry_wide) : NULL;
    char *query = (!entry_wide) ? join_wide_args(qtokens, nq) : NULL;
    free(qtokens);

    wchar_t *exe_path = get_exe_path();
    if (!exe_path) {
        fputs("error: could not determine the location of coogle.exe\n", stderr);
        free(entry_id);
        free(query);
        return 1;
    }
    wchar_t *exe_dir = path_dirname(exe_path);
    free(exe_path);
    wchar_t *db_path = find_db(exe_dir);
    free(exe_dir);
    if (!db_path) {
        fputs("error: coogle.db not found (looked for ..\\share\\coogle\\coogle.db, "
              "build\\coogle.db and coogle.db next to coogle.exe)\n",
              stderr);
        free(entry_id);
        free(query);
        return 1;
    }

    CoogleTuiOptions opts;
    opts.top_n = top_n;
    opts.entry_id = entry_id;
    opts.query = query;
    opts.db_path = db_path;
    int rc = coogle_run_tui(&opts);

    free(db_path);
    free(entry_id);
    free(query);
    return rc;
}

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) return run_browser_mode(NULL);

    const wchar_t *first = argv[1];

    if (wcscmp(first, L"-h") == 0 || wcscmp(first, L"--help") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (wcscmp(first, L"--version") == 0) {
        printf("coogle %s\n", COOGLE_VERSION);
        return 0;
    }
    if (wcscmp(first, L"--add-to-path") == 0) {
        if (argc > 2) return usage_error("--add-to-path takes no arguments");
        return path_add_or_remove(true);
    }
    if (wcscmp(first, L"--remove-from-path") == 0) {
        if (argc > 2) return usage_error("--remove-from-path takes no arguments");
        return path_add_or_remove(false);
    }
    if (wcscmp(first, L"-tui") == 0) {
        return run_tui_mode(argc, argv);
    }

    int query_start = 1;
    if (wcscmp(first, L"--") == 0) {
        query_start = 2;
    } else if (first[0] == L'-' && first[1] != L'\0') {
        return usage_error_wide("unknown option (use -- to search for text starting with '-')",
                                first);
    }

    char *query = NULL;
    if (query_start < argc) {
        query = join_wide_args(argv + query_start, argc - query_start);
    }
    int rc = run_browser_mode(query);
    free(query);
    return rc;
}
