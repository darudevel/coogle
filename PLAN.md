# Coogle — Implementation Plan

A self-hosted, Hoogle-style search engine for C APIs. You can search by name or by a rough signature, and each entry documents its parameters, return value, memory and ownership behavior, side effects and implementation notes.

## Your decisions

| Topic | Decision |
|---|---|
| Coverage | C stdlib (C89–C23), POSIX, Win32 (basics), SDL, raylib, libcurl, GLFW |
| Content source | Generated once by an LLM, then reviewed by you. Prototypes come from real headers |
| Search runtime | Pure static: HTML + CSS + JS, database embedded as `.js` files, no server |
| CLI | `coogle`, `coogle <query>`, `coogle -tui <query>` (`-tui` without a query is an error) |
| Platform | Windows only |
| Look | Hoogle-like dark theme with a C/terminal feel, syntax-highlighted signatures |
| Search features | Fuzzy types (ignore `const`/`restrict`, loose parameter order, typedef aliases, `_` wildcard) plus tag filters |
| Toolchain | All tooling in C with a Makefile. Only the frontend uses HTML/CSS/JS |

Tools on your machine: gcc (scoop), clang (scoop llvm), tcc.

---

## 1. Architecture

```mermaid
flowchart LR
    H["Pinned headers (musl, MinGW-w64, SDL3, raylib, curl, glfw)"] -->|"clang -ast-dump=json"| X["coogle-extract (C)"]
    X --> S["data/stubs/*.json (exact prototypes)"]
    S --> L["LLM fill-in (prompts in repo)"]
    L --> D["data/src/**/*.json (docs, flags, reviewed:bool)"]
    D --> C["coogle-datacc (C): validate + normalize + index"]
    C --> J["web/db/*.js (per library)"]
    C --> B["coogle.db (binary index)"]
    J --> W["index.html + app.js (search engine in JS)"]
    B --> T["coogle.exe -tui (search engine in C)"]
    U["coogle.exe"] -->|"opens file:///.../index.html#q=..."| W
```

Core idea: **one shared C library (`libcoogle`)** holds the C declaration parser, the type normalizer and the search and scoring engine. The data compiler, the extractor and the launcher's TUI mode all link it. The JS search engine is a port of it, and a shared set of test cases keeps the two implementations in sync.

---

## 2. Repository layout

```
coogle/
├─ Makefile
├─ README.md
├─ src/
│  ├─ lib/                 # libcoogle (static lib)
│  │  ├─ json.c/.h         # small JSON reader/writer (or vendored cJSON, MIT)
│  │  ├─ cdecl.c/.h        # C declaration + query parser
│  │  ├─ ctype_norm.c/.h   # type normalization and alias classes
│  │  ├─ search.c/.h       # name + signature scoring
│  │  ├─ db.c/.h           # coogle.db read/write
│  │  └─ arena.c/.h        # arena allocator
│  ├─ extract/main.c       # coogle-extract: clang AST JSON -> stub JSON
│  ├─ datacc/main.c        # coogle-datacc: src JSON -> db.js + coogle.db + report
│  ├─ launcher/
│  │  ├─ main.c            # coogle.exe
│  │  ├─ browser.c         # default-browser resolution and launch
│  │  ├─ tui.c             # terminal renderer
│  │  └─ coogle.rc         # icon + version info (windres)
│  └─ test/                # unit tests + search-case runner
├─ data/
│  ├─ schema.md            # human-readable schema spec
│  ├─ aliases.json         # typedef equivalence classes
│  ├─ tags.json            # tag vocabulary
│  ├─ stubs/<lib>/...      # generated, prototypes only
│  └─ src/<lib>/<header>.json   # the real content (LLM + review)
├─ prompts/                # LLM prompt templates + gold examples
├─ third_party/headers/    # pinned headers (extraction only, not shipped)
├─ web/
│  ├─ index.html
│  ├─ css/coogle.css
│  ├─ js/{app,search,cdecl,highlight,router,render}.js   # classic scripts, no ES modules
│  ├─ db/                  # generated: index.js + libc.js, posix.js, win32.js ...
│  └─ assets/
│     ├─ fonts/            # woff2 + OFL license files
│     ├─ logo.svg
│     └─ favicon.svg / favicon.ico
├─ tests/search_cases.json # shared JS/C search test cases
└─ dist/                   # make output (install image)
```

---

## 3. Data model

One JSON file per header (for example `data/src/libc/string.json`) holds an array of entries. Example:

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
  "implementation": "Keeps a static 'save' pointer. Skips leading delimiters (strspn), finds the end of the token (strcspn), writes '\\0' there and stores the next position. glibc/musl/UCRT behave the same; UCRT uses per-thread storage, so it is thread-safe on Windows, but that is not portable.",
  "pitfalls": ["Cannot tokenize two strings in parallel", "Fails on string literals (writes to read-only memory)"],
  "example": "char buf[] = \"a,b,,c\";\nfor (char *t = strtok(buf, \",\"); t; t = strtok(NULL, \",\"))\n    puts(t);",
  "see_also": ["libc/strtok_s", "posix/strtok_r", "libc/strspn", "libc/strcspn"],
  "tags": ["string", "mutates-input", "hidden-state", "not-thread-safe"],
  "reviewed": false
}
```

Key schema rules (written in `data/schema.md` and enforced by `datacc`):

- **`memory.allocates`** is `false` or an object `{ "what": "return", "free_with": "libc/free" }`. Examples: `strdup` → `free`, `fopen` → `fclose`, `SDL_CreateWindow` → `SDL_DestroyWindow`, `CreateFileW` → `CloseHandle`.
- **`memory.pair`** links acquire/release functions in both directions. The UI shows these as "lifetime pair" chips.
- **`returns.ownership`** is one of `owned` (caller frees), `borrowed`, `static` (internal buffer, overwritten on the next call, e.g. `asctime`, `getenv`) or `none`.
- **`params[].dir`** is `in`, `out` or `inout`. Optional fields: `size_param` (e.g. `buf` is sized by `n`) and `nul_terminated`.
- **`reviewed`** tracks your review progress. The UI shows a small "unreviewed" badge and the build reports review coverage.
- Fixed `lib` IDs: `libc`, `posix`, `win32`, `sdl`, `raylib`, `curl`, `glfw`.

`data/aliases.json` defines type equivalence classes used by the fuzzy matcher, for example:

```json
{ "size":   ["size_t", "rsize_t", "SIZE_T", "unsigned long", "unsigned long long", "Uint64", "DWORD_PTR"],
  "char":   ["char", "CHAR", "signed char"],
  "wchar":  ["wchar_t", "WCHAR", "OLECHAR"],
  "int":    ["int", "INT", "BOOL", "SDL_bool", "errno_t"],
  "u32":    ["unsigned int", "uint32_t", "DWORD", "UINT", "Uint32"],
  "handle": ["HANDLE", "HWND", "HMODULE", "HINSTANCE"],
  "string": ["char *", "LPSTR", "LPCSTR", "PSTR"] }
```

The size of each library's type list grows as you go. Struct and handle types (`FILE *`, `SDL_Window *`, `CURL *`, `GLFWwindow *`, `Texture2D`) match only themselves, or `void *` / `_` with a penalty.

---

## 4. Query language

Classification: a query is a **signature query** if it contains any of `(` `)` `*` `->` `,` or starts with a known type or keyword. Otherwise it is a **name query**. Filters can appear anywhere in either kind.

### Signature syntax (both forms accepted)

| Form | Example |
|---|---|
| C style | `char *(const char *, int)` |
| Hoogle style | `char* -> int -> char*` (last item is the return type) |
| Partial / wildcard | `_ -> size_t`, `FILE* -> _`, `(void *, _, size_t)` |
| Return type omitted | `(char *, char *)` matches any return type |
| Variadic | `int (FILE *, const char *, ...)` |
| Function pointer | `void (void *, size_t, size_t, int (*)(const void *, const void *))` |

### Filters

| Filter | Meaning |
|---|---|
| `+sdl`, `-win32` | include/exclude a library (Hoogle's `+pkg`) |
| `h:string.h` | header |
| `std:c11` / `std:<=c99` | standard version |
| `is:alloc`, `is:frees`, `is:mutates`, `is:static-buf`, `is:threadsafe`, `is:reentrant`, `is:deprecated`, `is:dangerous`, `is:reviewed` | behavior flags |
| `not:…` | negated flag, e.g. `not:alloc` |

Examples for the home page: `strtok`, `char * -> char * -> char *`, `_ -> size_t is:alloc`, `FILE* -> _ +libc`, `void *(size_t)`, `SDL_Window* -> _`.

### Normalization (applied to the query and to every entry at build time)

1. Remove `const`, `volatile`, `restrict`, `_Nonnull`/`_Nullable`, SAL annotations (`_In_`, `_Out_opt_`…), `WINAPI`/`SDLCALL`/`RLAPI`/`CURL_EXTERN`/`GLFWAPI`.
2. Treat `T[]` and `T[n]` as `T *`. Treat the `LPxxx`/`PxXX` Win32 pointer typedefs as `xxx *` through the alias table.
3. Map each base type to its alias class.
4. Drop parameter names.
5. Keep the pointer depth. `void *` is a "generic pointer" that matches any `T *` at a cost.

### Scoring (cost-based, lower is better)

| Event | Cost |
|---|---|
| Identical normalized type | 0 |
| Same alias class, different spelling | 1 |
| `void *` ↔ `T *` | 3 |
| `_` wildcard | 1 |
| Signed/unsigned or width mismatch inside the integer family | 4 |
| Each parameter inversion (relative to query order) | 2 |
| Missing or extra parameter | 6 each |
| Return type mismatch (when given) | 6 (same family) / 10 |
| Pointer depth differs by 1 | 5 |

Parameter assignment uses **DP over bitmasks**, O(2ⁿ·n²) with n ≤ ~10, to find the cheapest mapping of query parameters to candidate parameters, then adds the inversion count. A prefilter drops candidates whose arity differs by more than 2 or whose costs are clearly too high. Results are capped at a maximum cost, sorted by (cost, reviewed first, library priority, name length).

**Name scoring:** exact match > case-insensitive exact > prefix > word-boundary match (`SDL_CreateWindow` for `createwin`) > substring > subsequence fuzzy > match in summary text (weighted low).

---

## 5. Implementation phases

Each phase ends with checks you can verify. Work through them in order.

### Phase 0: Scaffolding (½ day)
- [ ] `git init`, create the folder layout, `.gitignore` (`dist/`, `web/db/`, `data/stubs/`).
- [ ] Makefile skeleton with `CC ?= gcc`, `CFLAGS = -std=c17 -O2 -Wall -Wextra -Wpedantic`. Targets: `lib`, `tools`, `data`, `web`, `launcher`, `test`, `dist`, `install`, `clean`. Confirm which make is available (`mingw32-make` from scoop gcc, or `scoop install make`).
- [ ] Decide JSON handling: vendor **cJSON** (MIT, 2 files) to save time, or write a ~600-line reader. Recommendation: vendor it.
- **Check:** `make` builds an empty `coogle.exe` that prints its version.

### Phase 1: Schema + gold-standard data (1–2 days)
- [ ] Write `data/schema.md` (section 3), `aliases.json` and `tags.json`.
- [ ] **Write 15–20 entries by hand**, covering every schema feature: `strtok`, `strdup`, `strncpy`, `memcpy`, `malloc`, `realloc`, `free`, `fopen`, `fgets`, `qsort`, `getenv`, `asctime`, `strtol`, `printf`, `CreateFileW`, `SDL_CreateWindow`, `LoadTexture`, `curl_easy_init`, `glfwCreateWindow`. These serve as LLM few-shot examples and test fixtures.
- **Check:** you are happy with how these entries read. This is the quality bar for all later content.

### Phase 2: libcoogle core (3–4 days)
- [ ] `arena.c`: bump allocator so tools never need to free individual nodes.
- [ ] `cdecl.c`: a recursive-descent parser for C declarations (spiral rule): base specifiers, qualifiers, pointers, arrays, function pointers, variadics, and the calling-convention and annotation macros from step 1 of the normalization. It also parses Hoogle-style `a -> b -> c` and partial queries with `_`. Output is a small type AST.
- [ ] `ctype_norm.c`: AST → normalized canonical string + alias class IDs.
- [ ] Unit tests: ~100 declaration strings → expected normalized forms (`src/test/cdecl_cases.txt`).
- **Check:** `make test` passes. The parser correctly handles `void (*signal(int, void (*)(int)))(int)`.

### Phase 3: Extractor + stubs (2 days)
- [ ] Vendor pinned headers into `third_party/headers/` (pick versions, see open questions):
  - **libc + POSIX:** musl `include/` + `arch/x86_64` + `arch/generic`. `alltypes.h` is generated once from `alltypes.h.in` and committed. musl headers contain both ISO C and POSIX prototypes.
  - **Win32:** MinGW-w64 headers (already in your scoop gcc), restricted to a **curated name list** (~300–400 functions: files, processes, threads, sync, memory, console, DLL loading, basic windowing, registry).
  - **SDL3, raylib, libcurl, GLFW:** their public headers.
- [ ] `coogle-extract`: runs on the output of `clang -Xclang -ast-dump=json -fsyntax-only <wrapper.c>`. It walks `FunctionDecl` nodes whose source location is inside the target header and writes stub entries (`id`, `name`, `lib`, `header`, exact `signature`, parameter names) to `data/stubs/`.
  - Uses a name allowlist for POSIX (to drop GNU/BSD extras) and for Win32.
  - Splits libc and POSIX using a list of ISO C function names per standard.
- **Check:** stub counts per library look right (rough targets: libc ~300, POSIX ~500 common, Win32 ~350, SDL3 ~900, raylib ~550, curl ~90, GLFW ~130, about 2,800 total).

### Phase 4: Data compiler `coogle-datacc` (2–3 days)
- [ ] Merge `data/src` over `data/stubs`. The header prototype is always the source of truth for `signature`.
- [ ] **Validation, which fails the build:** required fields; param names and count match the parsed signature; `see_also`/`pair`/`free_with`/`alternatives` IDs exist; tags are in `tags.json`; `pair` links go both ways.
- [ ] **Warnings:** an entry has no content (stub only); `allocates` is set but `free_with` is missing; `returns.ownership: owned` but nothing allocates.
- [ ] Normalize every signature and precompute the search index (lowercase name, word-boundary tokens, normalized parameter and return types, alias class IDs, flag bitmask).
- [ ] Emit:
  - `web/db/index.js`: compact search index for all entries (`window.COOGLE_INDEX = {...}`), small enough to load at startup.
  - `web/db/<lib>.js`: full docs per library, loaded on demand.
  - `dist/.../coogle.db`: binary file for the TUI (header, string table, entry table, docs blob). Read in one go with `fread`.
  - `build/report.txt`: coverage per library (stub / drafted / reviewed).
- **Check:** `make data` produces all files. Breaking a `see_also` ID makes the build fail.

### Phase 5: Search engine in C + shared tests (2–3 days)
- [ ] `search.c`: query classification, filter parsing, name scoring, signature scoring with DP assignment (section 4).
- [ ] `tests/search_cases.json`: ~80 cases of the form `{ "q": "char* -> char* -> char*", "top3_contains": ["libc/strcpy", "libc/strcat"] }`, including filter cases and "must not match" cases.
- [ ] `src/test/search_runner.c` runs the cases against `coogle.db`.
- **Check:** all cases pass. A search over about 3k entries takes under 5 ms.

### Phase 6: Frontend (5–7 days)

**Technical constraints of `file://`. Design for these from the start:**
- No `fetch()` or XHR to local files (Chrome blocks them). Load all data through `<script>` tags. Per-library docs are lazy-loaded by injecting a `<script src="db/sdl.js">` tag and waiting for its `onload`.
- No ES modules (blocked on `file://`). Use classic scripts that share one `Coogle` namespace object.
- Fonts in a **subfolder of the page** (`assets/fonts/`) so they load under Firefox's file-origin policy. Use only relative URLs.
- Store state in the **hash** (`#q=...`, `#e=libc/strtok`). The launcher uses this too.

**Steps:**
- [ ] **Assets** (all local, licenses copied to `assets/fonts/LICENSES/`):
  - **JetBrains Mono** (OFL) for signatures, code and the search box.
  - **Inter** or **IBM Plex Sans** (OFL) for UI text.
  - The logo is a hand-made **SVG**: "Coogle" in a pink bold display font (converted to paths so it needs no extra font). One "o" becomes a `*` or `{}` glyph, echoing Hoogle's λ. Make an SVG favicon and a `.ico` for the exe.
- [ ] **Theme** (`coogle.css`) with CSS custom properties: background `#1d1f21`/`#232527`, panels `#2a2c2e`, text `#d8d8d8`, accent pink `#f39fd0` (logo), link orange `#f0703c` (like Hoogle). Syntax colors: types cyan, keywords purple, function names yellow, parameter names grey-italic, pointers/punctuation pink.
- [ ] **Layout** (follows your Hoogle screenshot):
  - Top bar: logo, search input (monospace), a library select (`set:all`, `libc`, `posix`, `win32`, `sdl`, `raylib`, `curl`, `glfw`), a Search button.
  - Left sidebar: links (C standard drafts, POSIX spec, each library's official docs; all external and optional), library list with entry counts, a filter cheat sheet.
  - **Home:** welcome text and an "Example searches" box with clickable queries, same as Hoogle.
  - **Results:** per item, a highlighted signature, `lib · header · since` badges, a one-line summary, behavior chips (🟥 `allocates → free()`, 🟧 `mutates str`, 🟨 `static buffer`, ⚠ `not thread-safe`, ☠ `dangerous`, `unreviewed`).
  - **Detail view** (cppreference style): Synopsis (`#include` + signature), Parameters table (name, dir, nullable, description), Return value, Errors/errno, **Memory & ownership** panel (allocates / frees / mutates / returns pointer into / lifetime pair), Thread & signal safety, **How it works** (implementation notes), Pitfalls, Example (highlighted, copy button), See also.
- [ ] `cdecl.js` + `search.js`: port of the C engine, kept close to the C code for easy comparison.
- [ ] `highlight.js`: tiny C tokenizer (keywords, types from the alias table and known struct names, identifiers, punctuation). No external highlighter needed.
- [ ] UX: search as you type (debounced ~80 ms); `/` focuses the search box, ↑/↓ move through results, Enter opens one, Esc goes back; history works through the hash; "unreviewed" toggle; responsive down to ~900 px.
- [ ] **JS test page** `web/test.html` runs `tests/search_cases.json` (embedded as `.js` by datacc) in the browser and shows pass/fail.
- **Check:** opening `dist/.../index.html` by double-click works fully offline in Chrome, Edge and Firefox (try with Wi-Fi off), and `test.html` passes all cases.

### Phase 7: Launcher `coogle.exe` (2–3 days)
- [ ] Use `wmain` / `GetCommandLineW` + `CommandLineToArgvW` (Unicode-safe). Add `int _CRT_glob = 0;` to **disable MinGW's argv wildcard expansion**, otherwise `char*` gets glob-expanded.
- [ ] Find the installation: `GetModuleFileNameW` → exe dir → `..\share\coogle\index.html` (with a fallback to `.\web\index.html` for dev builds).
- [ ] Modes:
  - `coogle`: opens `index.html`.
  - `coogle <query...>`: joins the args with spaces, UTF-8 percent-encodes them, opens `index.html#q=<encoded>`.
  - `coogle -tui <query...>`: prints results in the terminal. **`coogle -tui` with no query** prints usage to stderr and exits with code 2.
  - `coogle -h/--help`, `coogle --version`.
- [ ] **Opening URLs with a fragment (important):** `ShellExecute` on a `file://` URL often **drops the `#fragment`/`?query`**. Strategy:
  1. Resolve the default browser command with `AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_COMMAND, L"http", L"open", ...)`, substitute `%1` with the full URL, and run it with `CreateProcessW`.
  2. Fallback: write `%TEMP%\coogle-redirect.html` containing `location.replace("file:///…/index.html#q=…")` and `ShellExecuteW` that file.
- [ ] **TUI mode:**
  - Calls `SetConsoleOutputCP(CP_UTF8)` and enables `ENABLE_VIRTUAL_TERMINAL_PROCESSING` for ANSI colors. Respects `NO_COLOR` and plain output when stdout is redirected (`GetFileType`).
  - Loads `coogle.db` and runs `search.c`. Prints the top N results (default 10, `-n <k>`) as colored signature, `lib · header`, summary and chips.
  - If the top result is an exact name match, also prints its full detail (params, returns, memory, pitfalls), word-wrapped to the console width (`GetConsoleScreenBufferInfo`).
- [ ] `coogle.rc`: icon + VERSIONINFO, compiled with `windres`.
- [ ] Shell quoting note for the README: in PowerShell, `->`, `(`, `)` need quotes (`coogle "char* -> int"`). cmd only needs quotes for `>`.
- **Check:** `coogle "strtok"` opens the browser on the result page, `coogle -tui malloc` prints colored output, `coogle -tui` returns exit code 2.

### Phase 8: Install (½ day)
- [ ] `make dist` builds:
  ```
  dist/Coogle/
  ├─ bin/coogle.exe
  └─ share/coogle/{index.html, css/, js/, db/, assets/, coogle.db}
  ```
- [ ] `make install` (default `PREFIX=%LOCALAPPDATA%\Coogle`) copies `dist/Coogle` there.
- [ ] `coogle --add-to-path`: appends `<prefix>\bin` to **HKCU\Environment\Path** (user PATH only, no admin needed, skips duplicates, keeps `REG_EXPAND_SZ`), then broadcasts `WM_SETTINGCHANGE`. Add `--remove-from-path` as its reverse.
- **Check:** in a new terminal, `coogle` works from any directory.

### Phase 9: Content generation with the LLM (spread over 2–4 weeks; can run alongside phases 5–8)
- [ ] `prompts/entry.md`: system prompt with the schema, the rules ("never change the signature; if unsure, set the flag to null and write it in `notes_uncertain`") and 3–4 gold entries from phase 1.
- [ ] Batch by header (one header = one prompt run = one output file). Give the model the stub file and ask for the filled JSON array.
- [ ] Run `make data` after every batch. Validation errors catch hallucinated parameters, unknown `see_also` IDs and malformed JSON.
- [ ] **Review workflow:** for each file, read it in the browser (the "unreviewed" filter lists pending entries), fix the source JSON, and set `"reviewed": true`. `build/report.txt` tracks progress. Prioritize high-risk fields: `memory.*`, `thread_safe`, `returns.ownership`.
- [ ] Suggested order (most value first): libc `string.h`, `stdlib.h`, `stdio.h` → rest of libc → POSIX (`unistd`, `pthread`, `fcntl`, `dirent`, sockets) → raylib → SDL3 → GLFW → curl → Win32.

### Phase 10: Polish (ongoing)
- [ ] Startup performance: keep `index.js` under ~1.5 MB (short keys, string table). Measure the time from opening to the first search.
- [ ] Optional features to add later: "pairs" page (all acquire/release pairs), "dangerous functions" page, `coogle -tui -e libc/strtok` for a direct detail view, a dark/darker theme toggle.

---

## 6. Rough timeline

| Week | Work |
|---|---|
| 1 | Phases 0–2 (scaffold, schema, gold data, parser) |
| 2 | Phases 3–5 (extractor, datacc, C search + tests) |
| 3 | Phase 6 (frontend) |
| 4 | Phases 7–8 (launcher, TUI, install); start phase 9 |
| 5+ | Phase 9 content + review, phase 10 polish |

## 7. Risks & mitigations

| Risk | Mitigation |
|---|---|
| LLM makes up behavior (e.g. wrong "thread-safe") | Prototypes come from headers; `null` + `notes_uncertain` rule; `reviewed` flag shown in the UI; review high-risk fields first |
| JS and C search engines drift apart | Shared `search_cases.json` run by both; keep the code structure parallel |
| `file://` restrictions | No fetch, no modules, relative assets in subfolders, hash routing (designed in from phase 6) |
| Fragment dropped when launching the browser | `AssocQueryString` + `CreateProcess`, with the redirect-file fallback |
| MinGW globbing / PowerShell parsing of `*`, `>`, `()` | `_CRT_glob = 0`; quoting documented in the README |
| clang can't parse musl headers on Windows | Use `--target=x86_64-linux-musl -nostdinc -I…`; generate `alltypes.h` once and commit it |
| Header licenses | Headers are used only at build time, never shipped; generated docs are your own text |
