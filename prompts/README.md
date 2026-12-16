# Content generation prompts

Phase 9 of the plan: filling in the documentation for stub entries with an LLM,
then reviewing it by hand.

- `entry.md` is the system/user prompt template. It contains the schema, the
  hard rules and a set of gold entries extracted from `data/src/`.
- Batch by header: one header stub file = one prompt run = one output file
  `data/src/<lib>/<header>.json`.
- The model receives the header's stub file (prototypes only) plus the list of
  valid entry ids for `see_also`, `memory.pair`, `free_with` and `alternatives`.
- After every batch run `make check-data` (validation only, writes nothing)
  or `make data` to regenerate outputs. Validation errors catch hallucinated
  parameters, unknown ids, tags outside `data/tags.json`, asymmetric `pair`
  links and malformed JSON.
- Merge the produced entries into `data/src/<lib>/<header>.json` (or replace
  the placeholder entries created by the bootstrap pass), run `make data`
  again and check `build/report.txt`.

## Review workflow

1. Open `web/index.html` (or `dist/Coogle/share/coogle/index.html`) and search
   with `not:reviewed` to list entries still awaiting review, or `is:reviewed`
   to see the current coverage.
2. Read each entry in the detail view, starting with the high-risk fields:
   `memory.allocates`, `memory.frees`, `memory.mutates`,
   `memory.returns_ptr_into`, `returns.ownership`, `safety.thread_safe`,
   `safety.reentrant` and `safety.dangerous`.
3. Fix the source JSON in `data/src/...`, set `"reviewed": true`, and for
   anything uncertain set the flag to `null` and add a line to
   `notes_uncertain`.
4. Re-run `make data`; `build/report.txt` shows the stub / drafted / reviewed
   counts per library.

Suggested order (most value first): libc `string.h`, `stdlib.h`, `stdio.h`,
the rest of libc, POSIX (`unistd.h`, `pthread.h`, `fcntl.h`, `dirent.h`,
sockets), raylib, SDL3, GLFW, curl, Win32.
