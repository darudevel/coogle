# Coogle data schema

This document is the human-readable specification for Coogle's data files.
`coogle-datacc` enforces the rules marked **validation**; rules marked
**warning** are reported in `build/report.txt` but do not fail the build.

## 1. Files and layers

| Path | Written by | Purpose |
|---|---|---|
| `data/stubs/<lib>/<header>.json` | `coogle-extract` (clang AST) | Prototypes only. Generated, git-ignored. |
| `data/src/<lib>/<header>.json` | LLM + human review | Documentation entries. Committed. |
| `data/aliases.json` | hand-written | Type alias equivalence classes. |
| `data/tags.json` | hand-written | Allowed tag vocabulary (tag → description). |
| `data/allowlists/` | hand-written | ISO C, POSIX and Win32 name allowlists for the extractor. |
| `web/db/index.js` | `coogle-datacc` | Compact search index (`window.COOGLE_INDEX`). Generated. |
| `web/db/<lib>.js` | `coogle-datacc` | Full docs for one library (`window.COOGLE_DOCS`). Generated. |
| `web/db/cases.js` | `coogle-datacc` | `tests/search_cases.json` embedded as `window.COOGLE_CASES`. Generated. |
| `coogle.db` (`build/coogle.db`, `dist/Coogle/share/coogle/coogle.db`) | `coogle-datacc` | Binary index for the TUI. Generated. |
| `build/report.txt` | `coogle-datacc` | Coverage and warnings report. Generated. |

Libraries have fixed IDs, in priority order:
`libc`, `posix`, `win32`, `sdl`, `raylib`, `curl`, `glfw`.

Every entry has a globally unique `id` of the form `<lib>/<name>`.

### Stub entries

A stub file is a JSON array of objects:

```json
{
  "id": "libc/strtok",
  "name": "strtok",
  "lib": "libc",
  "header": "string.h",
  "signature": "char *strtok(char *restrict str, const char *restrict delim);",
  "params": ["str", "delim"],
  "variadic": false
}
```

The stub signature is generated from the real header (via clang's AST) and is
**always the source of truth** for `name`, `lib`, `header` and `signature`.
`params` lists the parameter names in order; `variadic` is true when the
signature ends in `...`.

### Source entries

`data/src/<lib>/<header>.json` is a JSON array of documentation objects. Only
`id` and the documentation fields are needed; if `name`, `lib`, `header` or
`signature` are present they must match the stub exactly (validation).

```json
{
  "id": "libc/strtok",
  "name": "strtok",
  "lib": "libc",
  "header": "string.h",
  "since": "C89",
  "signature": "char *strtok(char *restrict str, const char *restrict delim);",
  "summary": "Splits a string into tokens separated by any character in delim.",
  "params": [
    { "name": "str", "dir": "inout", "nullable": true,
      "desc": "String to tokenize on the first call; NULL to continue the previous one. MODIFIED IN PLACE: delimiters are overwritten with '\\0'." },
    { "name": "delim", "dir": "in", "nullable": false,
      "desc": "Set of delimiter characters (NUL-terminated)." }
  ],
  "returns": { "desc": "Pointer to the next token inside str, or NULL when no tokens remain.",
               "ownership": "borrowed", "on_error": null },
  "errno": [],
  "memory": {
    "allocates": false,
    "frees": false,
    "mutates": ["str"],
    "hidden_state": "static pointer to the remaining input",
    "returns_ptr_into": "str",
    "pair": null
  },
  "safety": {
    "thread_safe": false, "reentrant": false, "async_signal_safe": false,
    "bounds_checked": false, "deprecated": false, "dangerous": false,
    "alternatives": ["libc/strtok_s", "posix/strtok_r"]
  },
  "implementation": "Keeps a static 'save' pointer...",
  "pitfalls": ["Cannot tokenize two strings in parallel", "Fails on string literals (writes to read-only memory)"],
  "example": "char buf[] = \"a,b,,c\";\nfor (char *t = strtok(buf, \",\"); t; t = strtok(NULL, \",\"))\n    puts(t);",
  "see_also": ["libc/strtok_s", "posix/strtok_r", "libc/strspn", "libc/strcspn"],
  "tags": ["string", "mutates-input", "hidden-state", "not-thread-safe"],
  "reviewed": false
}
```

#### Required fields (validation)

- `id`: string, must exist in the stub set. No duplicate source entries for one id.
- `since`: non-empty string. Conventions: `"C89"`, `"C99"`, `"C11"`, `"C17"`,
  `"C23"`, `"POSIX.1-2001"`, `"POSIX.1-2008"`, `"POSIX.1-2024"`, `"Win32"`,
  `"SDL3"`, `"raylib 5.5"`, `"curl 8.x"`, `"GLFW 3.4"`. Unknown versions may
  be written as `"unknown"` (excluded from `std:` filters).
- `summary`: non-empty one-sentence string.
- `params`: array with exactly as many entries as the prototype has parameters
  (after parsing the stub signature), in the same order, with the same names as
  the stub `params` list. Each parameter object has:
  - `name` (string, matches stub),
  - `dir`: `"in"`, `"out"` or `"inout"`,
  - `desc`: non-empty string,
  - optional `nullable`: `true`, `false` or `null`,
  - optional `size_param`: name of another parameter of the same entry,
  - optional `nul_terminated`: `true` or `false`.
- `returns`: object with `desc` (non-empty string), `ownership`:
  `"owned"` | `"borrowed"` | `"static"` | `"none"`, and optional `on_error`
  (string or `null`; default `null`).
- `memory`: object with:
  - `allocates`: `false`, or `{ "what": "<non-empty string>", "free_with": "<entry id>" | null }`.
    `free_with`, when non-null, must reference an existing entry. (**warning**
    if the object omits `free_with` or sets it to `null`.)
  - `frees`: boolean.
  - `mutates`: array of parameter names (must exist in `params`).
  - `hidden_state`: string or `null`.
  - `returns_ptr_into`: `null`, a parameter name, or `"static"`.
  - `pair`: `null` or an entry id. **Pair links must be symmetric**: if A's
    `pair` is B then B's `pair` must be A (validation).
- `safety`: object with keys `thread_safe`, `reentrant`, `async_signal_safe`,
  `bounds_checked`, `deprecated`, `dangerous` — each `true`, `false` or `null`
  (use `null` when unsure, and explain in `notes_uncertain`) — plus
  `alternatives`: array of entry ids (each must exist).
- `errno`: optional array of strings (default `[]`).
- `implementation`: non-empty string ("How it works").
- `pitfalls`: array of strings (may be empty).
- `example`: string (may be empty).
- `see_also`: array of entry ids; every id must exist (validation).
- `tags`: array of strings; every tag must be a key in `data/tags.json` (validation).
- `reviewed`: boolean.
- `notes_uncertain`: optional array of strings.
- **warning**: `returns.ownership` is `"owned"` but `memory.allocates` is `false`.

Cross-reference checks (`see_also`, `memory.pair`, `memory.allocates.free_with`,
`safety.alternatives`) run after stubs and sources are merged, so they may
reference stub-only entries. A broken id fails the build.

### Merged entry (emitted docs)

For every stub, `coogle-datacc` emits one merged entry. If there is no source
entry, a stub-only placeholder is synthesized: `stub: true`, `reviewed: false`,
empty descriptions, `since: "unknown"`, neutral defaults, and the summary
`"Declared in <header>. No documentation yet."`. Source entries get
`stub: false`.

#### Search flags (`flags` bitmask)

| Bit | Value | Set when |
|---|---|---|
| 0 | 1 | `memory.allocates` is an object |
| 1 | 2 | `memory.frees` is true |
| 2 | 4 | `memory.mutates` is non-empty |
| 3 | 8 | `returns.ownership == "static"` |
| 4 | 16 | `safety.thread_safe == true` |
| 5 | 32 | `safety.reentrant == true` |
| 6 | 64 | `safety.deprecated == true` |
| 7 | 128 | `safety.dangerous == true` |
| 8 | 256 | `reviewed == true` |

Ownership code in `coogle.db`: `0` none, `1` owned, `2` borrowed, `3` static.

## 2. `data/aliases.json`

Object mapping class name → array of C type spellings. Each spelling is parsed
and normalized with the same declaration parser used for signatures (so
`"char *"` matches pointer-to-char types and `"unsigned"` canonicalizes to
`"unsigned int"`). `size`, `char`, `uchar`, `short`, `ushort`, `wchar`, `int`
and `u32` members count as the integer family for the signed/unsigned/width
mismatch cost.

## 3. `web/db/index.js`

```js
window.COOGLE_INDEX = {
  "v": 1,
  "libs": ["libc","posix","win32","sdl","raylib","curl","glfw"],
  "aliases": { "size": ["size_t", ...], ... },
  "entries": [
    {
      "id": "libc/strtok", "name": "strtok", "lib": "libc", "header": "string.h",
      "since": "C89", "sig": "char *strtok(...);", "norm": "char *(char *, char *)",
      "summary": "Splits a string into tokens...",
      "flags": 4, "nparams": 2, "variadic": false, "own": 2,
      "alloc": null,                       // or {"what": "...", "free_with": "libc/free"|null}
      "free_with": null, "mut": ["str"], "pair": null,
      "hidden": "static pointer to the remaining input", "ret_into": "str",
      "alts": ["libc/strtok_s", "posix/strtok_r"],
      "thread": false, "reentrant": false, "signal": false, "bounds": false,
      "deprecated": false, "dangerous": false, "reviewed": false, "stub": false
    }
  ]
};
```

On disk `index.js` stores entries as value arrays with a fixed key list
(in the key order shown above) inside a tiny unpacker that expands them into
the documented objects at script load, so `window.COOGLE_INDEX.entries` always
has the full objects. This keeps the file around 1 MB for 3,500 entries.

Fields: `id,name,lib,header,since,sig,norm,summary` (strings), `flags`
(bitmask above), `nparams` (number), `variadic` (bool), `own` (ownership
code), `alloc` (`null` or `{what, free_with}`), `free_with` (id or null, also
present for stub-only when null), `mut` (array of param names), `pair`,
`hidden`, `ret_into`, `alts`, `thread`, `reentrant`, `signal`, `bounds`,
`deprecated`, `dangerous` (booleans or null), `reviewed`, `stub` (booleans).
`norm` is the canonical normalized signature in C declarator form:
`ret(param, param, ...)`, e.g. `char *(char *, char *)`; `void (int, ...)`.

## 4. `web/db/<lib>.js`

Classic script, loaded lazily by the frontend:

```js
window.COOGLE_DOCS = window.COOGLE_DOCS || {};
window.COOGLE_DOCS["libc"] = {
  "libc/strtok": { /* full merged entry */ }
};
```

The full entry is the merged object: `id, name, lib, header, since, signature,
summary, params, returns, errno, memory, safety, implementation, pitfalls,
example, see_also, tags, reviewed, stub`, plus `notes_uncertain` when present.

## 5. `coogle.db` binary format (little-endian, Windows x64)

```
offset 0    DbHeader (72 bytes)
            char     magic[8] = "COOGLEDB"
            uint32   version = 1
            uint32   nentries
            uint32   header_size = 72
            uint32   strtab_off, strtab_size
            uint32   entries_off
            uint32   docs_off, docs_size
            uint32   aliases_off, aliases_size   (relative to strtab)
            uint32   reserved[6]
            then string table (NUL-terminated strings, referenced by offsets)
            then DbEntry[nentries] (60 bytes each)
            then docs blob (each entry's full JSON doc + trailing NUL)
```

`DbEntry` (60 bytes): `uint32 id_off, name_off, lib_off, header_off, since_off,
sig_off, norm_sig_off, summary_off, name_lower_off, tokens_off, doc_off,
doc_len; uint32 flags, lib_index; uint8 nparams, variadic, ownership,
reserved`. `tokens` is the lowercased space-separated word-boundary token
string (`"sdl create window"`). `aliases_off` points to a copy of
`aliases.json` inside the string table. The file is read in one `fread`.

## 6. `since` → year mapping and `std:` filter

`coogle_since_year` maps the `since` string to a year: C89→1989, C90→1990,
C95→1995, C99→1999, C11→2011, C17/C18→2017, C23→2023, C2x/C2y→2026,
POSIX.1-YYYY→YYYY, Win32→1995, SDL3→2023, SDL2→2013, raylib→2023,
curl 8.x→2023, curl 7.x→2019, GLFW 3.4→2024, 3.3→2022, 3.2→2016, 3.1→2014,
any other 4-digit year in the string; `"unknown"`→0 (never matches `std:`).
`std:c11` means `year <= 2011`; operators `<=`, `<`, `>=`, `>`, `=` are
accepted after `std:`.

## 7. Query language and scoring (shared by C and JS)

Classification: after removing filters, a query is a **signature query** if the
remaining text contains `(`, `)`, `*`, `,` or `->`, or starts with a known type
name or keyword; otherwise it is a **name query**.

Filters (whitespace separated, anywhere): `+lib` / `-lib` (library include /
exclude), `h:<header>` (case-insensitive, matches full header or basename),
`std:<op><version>`, `is:<flag>`, `not:<flag>` with flags `alloc`, `frees`,
`mutates`, `static-buf`, `threadsafe`, `reentrant`, `deprecated`, `dangerous`,
`reviewed`. Unknown libraries, flags or versions are query errors.

Signature parsing: C style `char *(const char *, int)`, return-omitted
`(char *, char *)`, Hoogle style `char * -> int -> char *` (last item is the
return type), `_` wildcard, `...` variadic, function pointers.

Normalization: drop `const`, `volatile`, `restrict`, `_Atomic`, `_Nonnull`,
`_Nullable`, SAL annotations, calling-convention and export macros
(`WINAPI`, `SDLCALL`, `RLAPI`, `CURL_EXTERN`, `GLFWAPI`, ...), attributes and
storage classes; arrays `T[]`/`T[n]` become `T *`; drop parameter names;
canonicalize multiword builtin specifiers (`unsigned` → `unsigned int`,
`long int` → `long`, ...); function-type parameters decay to pointer-to-function.

Type match cost: identical normalized type 0; same alias class 1; wildcard 1;
`void *` ↔ `T *` 3; integer-family mismatch 4; pointer depth differs by one 5
(recursively plus the nested base cost); incompatible 10. Function types
compare return + parameters positionally (missing/extra 6 each, variadic
mismatch 6, capped at 10).

Signature score: prefilter drops candidates whose fixed arity differs by more
than 2 (and nparams > 16). DP over bitmasks of candidate parameters (query
params in order): leaving a query param unmatched costs 6; assigning query
param `i` to candidate param `j` costs the type cost plus 2 for every already
assigned candidate index greater than `j` (inversion count). Each unused
candidate param costs 6. Then add return type cost when the query gives one
(exact 0, alias/wildcard 1, void* generic 3, pointer-depth cost, integer-family
mismatch raised to 6, incompatible 10) and 6 if variadic flags differ. Total
must be ≤ 24 (`COOGLE_MAX_COST`).

Name score: exact (case-sensitive) 0; case-insensitive exact 1; prefix 2;
word-boundary 3 (query is a prefix of the concatenated lowercased tokens
starting at a later word boundary — `createwin` finds `SDL_CreateWindow`);
substring 4; subsequence fuzzy (length ≥ 2) 5; case-insensitive summary
substring (length ≥ 2) 6; otherwise no match. An empty text with filters
matches everything with cost 0. Tokens split on `_ - space . / : +` and at
camelCase boundaries (`SDL_CreateWindow` → `sdl create window`).

Sort order: `(cost, unreviewed last i.e. reviewed first, library priority
order libc,posix,win32,sdl,raylib,curl,glfw, name length, id)`.
