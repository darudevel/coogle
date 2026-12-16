/* launcher.h - shared declarations for the Coogle launcher (coogle.exe). */
#ifndef COOGLE_LAUNCHER_H
#define COOGLE_LAUNCHER_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

#define COOGLE_VERSION "1.0.0"

/* ---- small Unicode helpers (implemented in browser.c) ------------------- */

/* Wide string -> malloc'd UTF-8 string (caller frees). NULL-safe. */
char *coogle_wide_to_utf8(const wchar_t *w);
/* UTF-8 string -> malloc'd wide string (caller frees). NULL-safe. */
wchar_t *coogle_utf8_to_wide(const char *s);
/* Duplicate a wide string (caller frees). */
wchar_t *coogle_wcsdup(const wchar_t *s);
/* True when an environment variable is present (even if empty). */
bool coogle_env_present(const wchar_t *name);

/* ---- browser.c ---------------------------------------------------------- */

/* RFC 3986 percent-encoding of the UTF-8 bytes: unreserved A-Za-z0-9-_.~
 * are kept, everything else becomes uppercase %XX. Caller frees. */
char *coogle_percent_encode(const char *s);

/* Build a file:/// URL from an absolute Windows path. Percent-encodes
 * spaces and other unsafe bytes (uses UrlCreateFromPathW, with a manual
 * fallback). Caller frees. */
wchar_t *coogle_file_url_from_path(const wchar_t *path);

/* Append "#q=<percent-encoded query>" to base_url (or return a copy of
 * base_url when query_utf8 is NULL or empty). Caller frees. */
wchar_t *coogle_make_search_url(const wchar_t *base_url, const char *query_utf8);

/* Open url in the default browser, preserving the #fragment. First tries the
 * shell "http\open" command via CreateProcessW, then falls back to a
 * %TEMP%\coogle-redirect.html page opened with ShellExecuteW.
 * When COOGLE_LAUNCH_DRY_RUN is set, prints the URL and resolved browser
 * command line to stdout instead of launching anything.
 * Returns false only when every launch path failed. */
bool coogle_launch_url(const wchar_t *url);

/* ---- tui.c -------------------------------------------------------------- */

typedef struct {
    int top_n;            /* number of results to show (clamped 1..100) */
    const char *entry_id; /* UTF-8 entry id for direct detail view, or NULL */
    const char *query;    /* UTF-8 query text (ignored when entry_id is set) */
    const wchar_t *db_path; /* path to coogle.db */
} CoogleTuiOptions;

/* Run terminal search / detail mode. Returns the process exit code. */
int coogle_run_tui(const CoogleTuiOptions *opts);

#endif
