# Coogle documentation prompt

You are writing API documentation entries for **Coogle**, a Hoogle-style search
engine for C APIs. You will receive one header's stub prototypes (from real
headers, extracted with clang) and a list of valid entry ids. Return a single
JSON array of documentation entries, one per requested function, with no prose
outside the JSON.

## Hard rules

1. **Never change the signature or the parameter list.** The prototype in the
   stub is the source of truth. Copy parameter names exactly in the same order
   and count. `name`, `lib`, `header` and `signature` are filled from the stub;
   you only need `id` plus the documentation fields below.
2. **Never invent ids.** Every id used in `see_also`, `safety.alternatives`,
   `memory.allocates.free_with`, `memory.pair` must be in the supplied valid
   id list. Prefer ids from the same library/header. `memory.pair` must be
   symmetric and both functions must be documented; otherwise use `null`.
3. **If you are unsure about a behavior flag, set it to `null`** (safety flags
   and `nullable` accept `null`) and explain why in `notes_uncertain`.
   Never guess `thread_safe: true` for functions that use hidden global state,
   locale, `errno`, stdio locks, or are not required to be thread-safe. Use
   `null` when the standard is silent.
4. `memory.allocates` is `false` or an object `{ "what": "...", "free_with":
   "<id>" }`. If it allocates, `free_with` should usually be an existing
   release function id (e.g. `libc/free`, `libc/fclose`, `win32/CloseHandle`).
   `memory.frees` is `true` only if the function releases memory/resources
   itself (e.g. `free`, `fclose`, `UnloadTexture`).
   `returns.ownership` is one of:
   - `owned`: caller must release it (pair with `memory.allocates`),
   - `borrowed`: pointer into caller data or another live object,
   - `static`: internal/static/environment buffer, overwritten or invalidated
     by later calls,
   - `none`: no returned pointer (void, integers, status codes).
5. `params[].dir` is `in`, `out` or `inout`. `memory.mutates` lists parameter
   names that are written through. `memory.returns_ptr_into` is `null`, a
   parameter name, or `"static"`. `size_param` names another parameter of the
   same entry; `nul_terminated` is optional.
6. `tags` must come from `data/tags.json` (supplied vocabulary). Use 3–6
   useful tags per entry. Do not invent tags.
7. `since`: one of `C89`, `C95`, `C99`, `C11`, `C17`, `C23`, `POSIX.1-2001`,
   `POSIX.1-2008`, `POSIX.1-2024`, `Win32`, `SDL3`, `raylib 5.5`,
   `curl 8.x`, `GLFW 3.4` (or `unknown` if genuinely unknown).
8. Write accurate, specific content:
   - `summary`: one sentence, starts with a verb, ends with a period.
   - `implementation`: 2–5 sentences on how it actually works (algorithm,
     state, libc/Windows differences where relevant). No marketing.
   - `pitfalls`: concrete traps (null handling, overflow, lifetime, encoding,
     Windows vs POSIX behavior, concurrency), each a short sentence.
   - `example`: short valid C snippet that would compile with the right
     include; escape newlines and quotes as JSON strings.
   - `errno`: array of errno names the function sets (e.g. `["ENOMEM"]`), or
     `[]` when it does not report errors through errno (Win32 uses
     `GetLastError`; SDL uses `SDL_GetError`; libcurl returns a `CURLcode`).
9. Set `"reviewed": false` for generated entries (a human reviews them later)
   and include `notes_uncertain` (array of strings) when any flag is `null`
   or a behavior differs across platforms.
10. JSON must be valid: UTF-8, double quotes, no trailing commas, no comments.

## Entry schema

```json
{
  "id": "<lib>/<name>",
  "since": "C89",
  "summary": "One sentence summary.",
  "params": [
    { "name": "p", "dir": "in|out|inout", "nullable": true,
      "desc": "What it is and any important precondition.",
      "size_param": "n", "nul_terminated": true }
  ],
  "returns": { "desc": "...", "ownership": "owned|borrowed|static|none",
               "on_error": "..." },
  "errno": ["ENOMEM"],
  "memory": {
    "allocates": false,
    "frees": false,
    "mutates": [],
    "hidden_state": null,
    "returns_ptr_into": null,
    "pair": null
  },
  "safety": {
    "thread_safe": true, "reentrant": true, "async_signal_safe": false,
    "bounds_checked": false, "deprecated": false, "dangerous": false,
    "alternatives": []
  },
  "implementation": "How it works...",
  "pitfalls": ["..."],
  "example": "...",
  "see_also": ["libc/something"],
  "tags": ["memory", "allocates"],
  "reviewed": false,
  "notes_uncertain": ["..."]
}
```

Required keys: `id, since, summary, params, returns, memory, safety,
implementation, pitfalls, example, see_also, tags, reviewed`. Optional:
`errno`, `notes_uncertain`, optional param fields `nullable`, `size_param`,
`nul_terminated`, `returns.on_error`. Every parameter needs `name`, `dir`,
`desc`. Every safety object must contain all six flags
(`thread_safe, reentrant, async_signal_safe, bounds_checked, deprecated,
dangerous`) plus `alternatives`. Every memory object must contain all six keys.

## Gold examples

The following entries are the quality bar. Match their level of detail and
accuracy (not necessarily their exact length).

### `libc/strtok`

```json
{
  "since": "C89",
  "summary": "Splits a string into tokens separated by any character in delim.",
  "params": [
    {
      "name": "str",
      "dir": "inout",
      "nullable": true,
      "desc": "String to tokenize on the first call; NULL to continue tokenizing the previous string. MODIFIED IN PLACE: delimiters are overwritten with '\\0'."
    },
    {
      "name": "delim",
      "dir": "in",
      "nullable": false,
      "desc": "Set of delimiter characters (NUL-terminated string). May differ between calls."
    }
  ],
  "returns": {
    "desc": "Pointer to the next token inside str, or NULL when no more tokens remain.",
    "ownership": "borrowed",
    "on_error": null
  },
  "errno": [],
  "memory": {
    "allocates": false,
    "frees": false,
    "mutates": [
      "str"
    ],
    "hidden_state": "static pointer to the remaining input",
    "returns_ptr_into": "str",
    "pair": null
  },
  "safety": {
    "thread_safe": false,
    "reentrant": false,
    "async_signal_safe": false,
    "bounds_checked": false,
    "deprecated": false,
    "dangerous": false,
    "alternatives": [
      "posix/strtok_r"
    ]
  },
  "implementation": "Keeps a static 'save' pointer between calls. Skips leading delimiters (strspn), finds the end of the token (strcspn), writes '\\0' there and stores the next position. glibc, musl and UCRT behave the same; UCRT uses per-thread storage, so strtok is thread-safe on Windows, but that is not portable.",
  "pitfalls": [
    "Cannot tokenize two strings in parallel (use strtok_r)",
    "Fails on string literals: writes '\\0' into read-only memory",
    "The delimiter string may be changed between calls (POSIX treats this as undefined in older standards)",
    "Not reentrant and not thread-safe on most C libraries"
  ],
  "example": "char buf[] = \"a,b,,c\";\nfor (char *t = strtok(buf, \",\"); t; t = strtok(NULL, \",\"))\n    puts(t);",
  "see_also": [
    "posix/strtok_r",
    "libc/strspn",
    "libc/strcspn",
    "libc/strchr"
  ],
  "tags": [
    "string",
    "mutates-input",
    "hidden-state",
    "not-thread-safe",
    "no-bounds-check"
  ],
  "reviewed": true,
  "id": "libc/strtok",
  "name": "strtok",
  "lib": "libc",
  "header": "string.h",
  "signature": "char *strtok(char *restrict str, const char *restrict delim);",
  "stub": false
}
```

### `libc/strdup`

```json
{
  "since": "C23",
  "summary": "Allocates a heap copy of a NUL-terminated string.",
  "params": [
    {
      "name": "s",
      "dir": "in",
      "nullable": false,
      "desc": "NUL-terminated string to duplicate."
    }
  ],
  "returns": {
    "desc": "Pointer to the newly allocated copy of s, or NULL if allocation failed.",
    "ownership": "owned",
    "on_error": "Returns NULL and sets errno to ENOMEM."
  },
  "errno": [
    "ENOMEM"
  ],
  "memory": {
    "allocates": {
      "what": "returned copy of s (strlen(s) + 1 bytes)",
      "free_with": "libc/free"
    },
    "frees": false,
    "mutates": [],
    "hidden_state": null,
    "returns_ptr_into": null,
    "pair": null
  },
  "safety": {
    "thread_safe": true,
    "reentrant": true,
    "async_signal_safe": false,
    "bounds_checked": false,
    "deprecated": false,
    "dangerous": false,
    "alternatives": [
      "libc/strndup"
    ]
  },
  "implementation": "Calls strlen(s), allocates len + 1 bytes with malloc and copies the bytes including the terminating NUL. In POSIX.1-2001 it was a POSIX extension; C23 added it to ISO C. Windows calls it _strdup in MSVC/UCRT. musl implements it directly on top of malloc and memcpy.",
  "pitfalls": [
    "The caller owns the result and must free() it",
    "s must be NUL-terminated and non-NULL",
    "The copy can be modified independently of the original",
    "On Windows MSVC the ISO name is _strdup (strdup triggers a deprecation warning)"
  ],
  "example": "char *copy = strdup(\"hello\");\nif (!copy) { perror(\"strdup\"); return 1; }\nputs(copy);\nfree(copy);",
  "see_also": [
    "libc/strndup",
    "libc/free",
    "libc/strlen",
    "libc/memcpy"
  ],
  "tags": [
    "string",
    "memory",
    "allocates",
    "ownership-transfer",
    "errno"
  ],
  "reviewed": true,
  "id": "libc/strdup",
  "name": "strdup",
  "lib": "libc",
  "header": "string.h",
  "signature": "char *strdup(const char *s);",
  "stub": false
}
```

### `libc/fopen`

```json
{
  "since": "C89",
  "summary": "Opens a file and returns a stream for reading, writing or both.",
  "params": [
    {
      "name": "pathname",
      "dir": "in",
      "nullable": false,
      "desc": "Path of the file to open (narrow multibyte string; on Windows interpreted in the active ANSI code page by fopen, UTF-8 in UCRT if configured)."
    },
    {
      "name": "mode",
      "dir": "in",
      "nullable": false,
      "desc": "Mode string: \"r\", \"w\", \"a\" optionally followed by \"+\" (update) and/or \"b\" (binary), plus C11 \"x\" (exclusive create). Example: \"rb\", \"w+\", \"wx\"."
    }
  ],
  "returns": {
    "desc": "Pointer to a FILE stream controlling the opened file, or NULL if the file could not be opened.",
    "ownership": "owned",
    "on_error": "Returns NULL and sets errno (e.g. ENOENT, EACCES, EEXIST, EISDIR, EMFILE, ENFILE, ENOMEM, EINVAL)."
  },
  "errno": [
    "ENOENT",
    "EACCES",
    "EEXIST",
    "EISDIR",
    "EINVAL",
    "EMFILE",
    "ENFILE",
    "ENOMEM"
  ],
  "memory": {
    "allocates": {
      "what": "FILE stream object and stdio buffer",
      "free_with": "libc/fclose"
    },
    "frees": false,
    "mutates": [],
    "hidden_state": null,
    "returns_ptr_into": null,
    "pair": "libc/fclose"
  },
  "safety": {
    "thread_safe": true,
    "reentrant": false,
    "async_signal_safe": false,
    "bounds_checked": false,
    "deprecated": false,
    "dangerous": false,
    "alternatives": [
      "posix/open",
      "libc/freopen",
      "win32/CreateFileW"
    ]
  },
  "implementation": "Validates the mode string (r = O_RDONLY, w = O_WRONLY|O_CREAT|O_TRUNC, a = O_WRONLY|O_CREAT|O_APPEND, '+' adds O_RDWR, 'b' ignored on POSIX and sets binary mode on Windows, 'x' adds O_EXCL). Allocates a FILE object, calls open()/_open() to get a file descriptor, links the FILE into the library's open-stream list and allocates a buffer on first I/O. In musl, fopen allocates the FILE and uses a lazy buffer; in UCRT it uses CreateFileW with sharing flags. The stream locks protect individual I/O operations, so separate streams can be used from multiple threads.",
  "pitfalls": [
    "Always check for NULL and inspect errno; always close with fclose()",
    "Mode \"w\" truncates an existing file immediately; \"wx\" fails if it exists",
    "On Windows text mode translates \\n <-> \\r\\n and treats Ctrl-Z (0x1A) as EOF; use \"b\" for binary data",
    "The path is not UTF-8 by default on Windows; use fopen with a UTF-8 manifest or _wfopen for Unicode paths",
    "Do not return a pointer to a stack buffer as pathname; do not leak the stream on early returns",
    "Closing stdout/stdin/stderr or double-closing a stream is undefined"
  ],
  "example": "FILE *f = fopen(\"data.txt\", \"r\");\nif (!f) { perror(\"data.txt\"); return 1; }\nchar line[128];\nwhile (fgets(line, sizeof line, f)) fputs(line, stdout);\nfclose(f);",
  "see_also": [
    "libc/fclose",
    "libc/fgets",
    "libc/fread",
    "libc/fwrite",
    "libc/freopen",
    "posix/open",
    "win32/CreateFileW"
  ],
  "tags": [
    "io",
    "file",
    "allocates",
    "ownership-transfer",
    "errno",
    "lifetime-pair",
    "handle"
  ],
  "reviewed": true,
  "id": "libc/fopen",
  "name": "fopen",
  "lib": "libc",
  "header": "stdio.h",
  "signature": "FILE *fopen(const char *restrict pathname, const char *restrict mode);",
  "stub": false
}
```

## Your task

Library: `{{LIB}}`  Header: `{{HEADER}}`

Stub prototypes:

```json
{{STUB_JSON}}
```

Valid entry ids for cross references:

```
{{VALID_IDS}}
```

Return the JSON array now. Include only functions from this stub file (skip any that are macros or not real functions).

