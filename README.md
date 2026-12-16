# Coogle

Coogle is a self-hosted, Hoogle-style search engine for C APIs. Search by name
or by a rough signature and get cppreference-style documentation for every
function: parameters, return value, memory and ownership behavior, side
effects, safety notes, how it works, pitfalls and examples.

- **Coverage:** ISO C (C89–C23), POSIX, basic Win32, SDL3, raylib, libcurl,
  GLFW.
- **Runtime:** pure static frontend (HTML + CSS + JS, database embedded as
  `.js` files, works offline from `file://`), plus a native `coogle.exe`
  launcher and terminal UI.
- **One engine:** `libcoogle` (C) implements the declaration parser, type
  normalizer and search/scoring engine. `web/js/cdecl.js` and
  `web/js/search.js` are a close port of it and both are tested against the
  same `tests/search_cases.json`.

## Layout

```
coogle/
├─ Makefile
├─ README.md
├─ src/
│  ├─ lib/            libcoogle: arena, json, cdecl, ctype_norm, search, db
│  ├─ extract/        coogle-extract: clang AST JSON -> data/stubs
│  ├─ datacc/         coogle-datacc: validate + normalize + emit web/db, coogle.db, report
│  ├─ launcher/       coogle.exe: browser launcher + TUI (main, browser, tui, coogle.rc)
│  └─ test/           unit tests, cdecl_cases.txt, search_runner.c
├─ data/
│  ├─ schema.md       data schema and search specification
│  ├─ aliases.json    typedef equivalence classes
│  ├─ tags.json       tag vocabulary
│  ├─ allowlists/     ISO C, POSIX and Win32 name allowlists
│  ├─ stubs/<lib>/    generated prototypes (git-ignored)
│  └─ src/<lib>/      documentation entries (committed)
├─ prompts/           LLM prompt template + gold examples
├─ third_party/       cJSON (MIT), pinned headers (extraction only, not shipped)
├─ web/               index.html, test.html, css/, js/, assets/, db/ (generated)
├─ tests/             search_cases.json (shared C/JS cases)
├─ build/             objects, tools, coogle.db, report.txt
└─ dist/Coogle/       install image (bin/coogle.exe + share/coogle/...)
```

## Requirements (Windows)

- GCC (MinGW-w64, tested with scoop `gcc` 15.2), GNU make, `windres` (binutils)
- Clang (scoop `llvm`) only to regenerate stubs (`make stubs`)
- Node.js only for the optional JS engine test in `make test`
- The pinned headers are vendored in `third_party/headers/` (musl from Zig's
  `generic-musl` + `x86_64-linux-musl`, MinGW-w64 headers from scoop gcc,
  SDL3 3.2.28 / GLFW 3.4.0 / raylib 5.5 from vcpkg, and curl's public headers).
  They are used only at build time and are not shipped.

## Build

```sh
make            # lib + tools + data/web db + coogle.exe (dev build at repo root)
make test       # cdecl cases, core unit tests, shared search cases (C + JS if node)
make stubs      # optional: regenerate data/stubs from headers with clang + coogle-extract
make data       # re-run coogle-datacc (web/db/*, build/coogle.db, build/report.txt)
make check-data # validate data + cross-references only, writing nothing
make dist       # dist/Coogle/{bin/coogle.exe, share/coogle/{index.html,css,js,db,assets,coogle.db}}
make install    # copy dist/Coogle to %LOCALAPPDATA%\Coogle (override with PREFIX=...)
make clean      # remove build outputs (keeps data/stubs and vendored headers)
```

`data/stubs/` and `web/db/` are generated and git-ignored. A fresh checkout
runs `make stubs` once (or restores the generated stubs), then `make`.

## Usage

```sh
coogle                      # open the home page in the default browser
coogle strtok               # open index.html#q=strtok
coogle "char * -> int"      # signature query (quoted)
coogle -tui malloc          # top 10 results in the terminal, plus full detail for an exact match
coogle -tui -n 3 "FILE* -> _"   # top 3
coogle -tui -e libc/strtok  # direct detail view for one entry
coogle -h | --help
coogle --version
coogle --add-to-path        # add <prefix>\bin to user PATH (HKCU\Environment, no admin)
coogle --remove-from-path   # remove it again
```

`coogle -tui` without a query prints usage to stderr and exits with code 2.

### Shell quoting on Windows

PowerShell treats `->`, `(`, `)`, `*`, `,` and `<` specially, so quote the
query: `coogle "char * -> int"`, `coogle "void *(size_t)"`.
In `cmd.exe` only `>` (and `&`, `|`, `<`) need quotes; `coogle "FILE* -> _"`.

A query whose first token starts with `-` (e.g. a filter-only query like
`-win32`) is parsed as an option; put `--` before it:
`coogle -- -win32 malloc`, `coogle -tui -- -win32 malloc`.

### Browser launch and fragments

`ShellExecute` on `file://` URLs can drop the `#fragment`. Coogle therefore
resolves the default browser command with
`AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_COMMAND, L"http", L"open", ...)`,
substitutes `%1` with the full URL and starts it with `CreateProcessW`. If
that fails it writes `%TEMP%\coogle-redirect.html` with a `location.replace`
redirect and opens that file.

Chromium/Edge register `msedge.exe --single-argument %1`, where the browser
treats the raw command-line tail after `--single-argument` as the URL. Quoting
`%1` would include the quotes in the URL and produce Chromium's
`ERR_INVALID_URL` page (`http://"file///…`), so Coogle substitutes the already
percent-encoded URL unquoted for that switch; Firefox's `-url "%1"` and other
commands keep normal quoting.

Set `COOGLE_LAUNCH_DRY_RUN=1` to print the resolved URL and browser command
without launching anything (useful for tests). `COOGLE_PREFIX` overrides the
installation prefix used by `--add-to-path` / `--remove-from-path`.

## Query language

A query is a **signature query** if it contains `(`, `)`, `*`, `,` or `->`,
or starts with a known type name/keyword; otherwise it is a **name query**.
Filters can appear anywhere in either kind.

Signature syntax (both forms accepted):

| Form | Example |
|---|---|
| C style | `char *(const char *, int)` |
| Hoogle style | `char * -> int -> char *` (last item is the return type) |
| Partial / wildcard | `_ -> size_t`, `FILE* -> _`, `(void *, _, size_t)` |
| Return type omitted | `(char *, char *)` |
| Variadic | `int (FILE *, const char *, ...)` |
| Function pointer | `void (void *, size_t, size_t, int (*)(const void *, const void *))` |

Filters:

| Filter | Meaning |
|---|---|
| `+sdl`, `-win32` | include / exclude a library |
| `h:string.h` | header (full path or basename) |
| `std:c11`, `std:<=c99` | standard version (`<=`, `<`, `>=`, `>`, `=` accepted) |
| `is:alloc`, `is:frees`, `is:mutates`, `is:static-buf`, `is:threadsafe`, `is:reentrant`, `is:deprecated`, `is:dangerous`, `is:reviewed` | behavior flags |
| `not:…` | negated flag, e.g. `not:alloc` |

Example searches: `strtok`, `char * -> char * -> char *`,
`_ -> size_t is:alloc`, `FILE* -> _ +libc`, `void *(size_t)`,
`SDL_Window* -> _`, `createwin`, `not:reviewed +sdl`.

Scoring is cost-based (lower is better): identical normalized type 0, alias
class 1, wildcard 1, `void *` ↔ `T *` 3, integer family mismatch 4, pointer
depth difference 5, incompatible 10; missing/extra parameter 6, inversion 2,
variadic mismatch 6, return mismatch 6 (same family) / 10; total must be
≤ 24. Parameters are assigned with a DP over bitmasks of candidate
parameters. Name queries rank exact > case-insensitive exact > prefix >
word-boundary (`createwin` finds `SDL_CreateWindow`) > substring > subsequence
> summary text. Ties prefer reviewed entries, then library priority
(`libc, posix, win32, sdl, raylib, curl, glfw`), shorter names and id.
The full specification (including normalization, alias classes, tokenization,
`since` year mapping and emitted data formats) is in `data/schema.md`.

## Frontend pages

- `index.html#q=<query>` — results (search as you type, ↑/↓/Enter/Esc,
  library select, unreviewed-only toggle, chips, lazy-loaded docs).
- `index.html#e=<lib>/<name>` — cppreference-style detail view.
- `index.html#pairs` — **Lifetime pairs**: every acquire → release
  relationship derived from `memory.allocates.free_with` / `memory.pair`,
  grouped with the allocation description and links to both functions.
- `index.html#dangerous` — **Dangerous functions**: every entry marked
  `safety.dangerous = true`, with signatures, summaries and chips.
- The top-bar theme button switches between the default dark theme and a
  darker palette (`<html data-theme="darker">`), persisted in
  `localStorage["coogle-theme"]` when storage is available.
- `test.html` runs the shared search cases in the browser against the JS
  engine (`window.COOGLE_CASES`, generated from `tests/search_cases.json`).

## Data pipeline

1. `coogle-extract` reads clang `-Xclang -ast-dump=json` output and writes
   prototypes to `data/stubs/<lib>/*.json`. ISO C names go to `libc`, the
   POSIX allowlist to `posix`, Win32 is restricted to a curated allowlist;
   SDL3/raylib/curl/GLFW use their public headers.
2. Documentation lives in `data/src/<lib>/*.json` (one file per header, an
   array of merged-ready entries). The stub prototype is always the source of
   truth for `signature`; `coogle-datacc` validates required fields, parameter
   names/counts, tag vocabulary, cross references and symmetric `pair` links.
   Invalid data fails the build and nothing is written.
3. `coogle-datacc` normalizes every signature, computes the search flags and
   name tokens, and emits `web/db/index.js`, `web/db/<lib>.js`,
   `web/db/cases.js`, `build/coogle.db` (copied to
   `dist/Coogle/share/coogle/coogle.db`), and `build/report.txt` (coverage per
   library, warnings). Stub-only entries would be emitted as `stub: true`
   placeholders with an `unreviewed` badge; the current snapshot has no
   stub-only entries left.

### Current coverage

All **3,531** stub entries are documented (100% drafted). **2,058** entries are
marked `reviewed` after the review pass (all libc, POSIX, Win32, curl and GLFW
entries plus the hand-written SDL/raylib entries); the remaining 1,473 drafts
were derived from the official SDL3 and raylib header comments/flags by
generators and are deliberately left `reviewed: false` so the unreviewed
filter still lists them for a final human pass. `build/report.txt` currently
reports one expected warning: `win32/LoadImageW` allocates a GDI image resource
whose release APIs (`DestroyIcon`/`DestroyCursor`/`DeleteObject`) are outside
the curated Win32 stub allowlist, so `memory.allocates.free_with` is `null`.

The content workflow is described in `prompts/README.md`; the prompt template
and gold entries are in `prompts/entry.md`. Use `make check-data` to validate
data and cross-references without rewriting generated files.

## Tests

- `src/test/cdecl_cases.txt` — 100+ declaration/query parsing and
  normalization cases.
- `src/test/test_core.c` — arena, parser, alias classes, type costs,
  signature DP, filters, query parsing, name tokens, `since` mapping and a
  `coogle.db` round trip/search.
- `tests/search_cases.json` — 94 shared search cases (`top3_contains`,
  `must_contain`, `must_not_match`, `error`) run by
  `src/test/search_runner.c` against `build/coogle.db` and by
  `src/test/test_js_engine.js` (Node) / `web/test.html` (browser) against the
  JS engine. Both runners also report average/max query time over all
  entries (C engine: ~0.6 ms average, ~3 ms max over the 3,531 entries;
  JS engine: ~4 ms average in Node/Edge).
- `src/extract/main.c` also has `--verbose`/allowlist tooling; the generated
  stubs are checked by `coogle-datacc` (signature parsing, parameter counts).

## Licenses and credits

- cJSON (MIT) — `third_party/cjson/`.
- Fonts: JetBrains Mono and Inter (SIL Open Font License), licenses in
  `web/assets/fonts/LICENSES/`.
- Header files in `third_party/headers/` are used at build time and are not
  redistributed in `dist/`; their licenses remain with their projects (musl
  MIT, MinGW-w64 public domain/ZPL, SDL3 zlib, raylib zlib, libcurl curl, GLFW
  zlib/libpng).
- Documentation text in `data/src/` was generated and reviewed for this
  project; the unreviewed SDL3/raylib draft entries summarize the zlib-licensed
  public header comments from those projects.
