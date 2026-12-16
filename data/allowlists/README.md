# Extraction allowlists and parameter-name overrides

These files drive `coogle-extract` (`src/extract/main.c`). They are curated by
hand; the extractor never guesses which framework functions belong to Coogle.
One name per line, blank lines and `#` comments are ignored.

| File | Used for | Contents |
|---|---|---|
| `iso_c.txt` | musl -> lib `libc` | ISO C (C89–C23) library function names, grouped by standard header: `<complex.h>`, `<ctype.h>`, `<fenv.h>`, `<inttypes.h>`, `<locale.h>`, `<math.h>` (all `f`/`l` variants), `<setjmp.h>`, `<signal.h>`, `<stdio.h>`, `<stdlib.h>`, `<string.h>`, `<threads.h>`, `<time.h>`, `<uchar.h>`, `<wchar.h>`, `<wctype.h>`. Includes C23 additions declared by musl (`strdup`, `strndup`, `memccpy`, `wcsdup`, `reallocarray`). |
| `posix.txt` | musl -> lib `posix` | Curated POSIX function names declared by musl: POSIX.1-2008 base + threads + the XSI/legacy functions musl still declares (e.g. SysV IPC, `ucontext`, `utmpx`, Bessel `j0`/`y0`, locale `_l` variants, `_setjmp`/`_longjmp`, `getifaddrs`). GNU/BSD/Linux-only extras (`epoll_*`, `inotify_*`, `signalfd`, `memmem`, `asprintf`, `strlcpy`, `qsort_r`, `*_np` pthread/spawn functions, etc.) are intentionally excluded. |
| `win32.txt` | MinGW-w64 -> lib `win32` | 399 curated Win32 API functions covering files/directories/pipes, memory/heaps, processes/threads, synchronization, console, DLL/module loading, system/error/time/diagnostics, basic windowing/messaging/input/GDI/dialogs, and the registry. CRT functions and macros/intrinsics (e.g. `InterlockedIncrement` is a macro to `_InterlockedIncrement`) are excluded. Both `A` and `W` variants are listed for the most common entry points. |
| `param_names.txt` | all libs | Curated parameter names for functions whose AST parameters are unnamed. musl headers declare almost all C/POSIX prototypes without parameter names, so the names for the hand-written gold entries in `data/src` are supplied here (the extractor falls back to synthesized `arg1`, `arg2`, ... for any other unnamed parameter). Also aligns `curl_easy_cleanup`'s parameter name (`handle`) with `data/src/curl/easy.json` (the header names it `curl`). |

Classification precedence for musl: if a name is in `iso_c.txt` it becomes
`libc` even if it also appears in `posix.txt` (the lists are currently
disjoint). Names in neither list are dropped.

## Notes on sources

- ISO list: the C standard library names for C89, C95, C99, C11, C17 and C23
  as declared by the pinned musl headers under `-D_GNU_SOURCE` (C23 names not
  yet implemented by musl, e.g. `free_sized`, remain in the list for
  completeness but produce no stub).
- POSIX list: checked name-by-name against the function declarations musl
  actually exposes from its public headers; no name is listed that musl does
  not declare.
- Win32 list: checked against the pinned MinGW-w64 headers; every listed name
  resolves to a real non-static declaration in the generated AST.
- `param_names.txt` is kept in sync with the canonical parameter names in
  `data/src`. When new hand-written entries are added to `data/src`, add their
  parameter names here if the real header leaves them unnamed.
