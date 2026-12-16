# Coogle - Makefile (GNU make, Windows / MinGW gcc)
#
# Targets: all lib tools data web stubs launcher test dist install clean
#   all       build tools, data/web db and the launcher (default)
#   lib       build/libcoogle.a
#   tools     build/coogle-extract.exe, build/coogle-datacc.exe
#   stubs     run coogle-extract on the pinned headers -> data/stubs/ (needs clang)
#   data      run coogle-datacc -> web/db/*, build/coogle.db, build/report.txt
#   launcher  coogle.exe (dev build at repo root)
#   test      run C unit tests and the shared search-case runner
#   dist      build dist/Coogle/{bin/coogle.exe,share/coogle/...}
#   install   copy dist/Coogle to $(PREFIX) (default %LOCALAPPDATA%/Coogle)
#   clean     remove build outputs (keeps vendored headers and data/stubs)

# GNU make predefines CC=cc; replace only that built-in default so an explicit
# `make CC=clang` still wins.
ifeq ($(origin CC),default)
CC := gcc
endif
WINDRES ?= windres
CFLAGS ?= -std=c17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS := -Isrc/lib -Ithird_party/cjson
CLANG ?= clang
PREFIX ?= $(subst \,/,$(LOCALAPPDATA))/Coogle

BUILD := build
OBJ := $(BUILD)/obj
BINDIR := $(BUILD)

LIB_OBJS := \
	$(OBJ)/arena.o \
	$(OBJ)/json.o \
	$(OBJ)/cdecl.o \
	$(OBJ)/ctype_norm.o \
	$(OBJ)/search.o \
	$(OBJ)/db.o \
	$(OBJ)/cJSON.o

.PHONY: all lib tools data check-data web stubs launcher test dist install clean

all: lib tools data launcher

$(OBJ):
	sh -c 'mkdir -p $(OBJ)'

$(BUILD):
	sh -c 'mkdir -p $(BUILD)'

$(OBJ)/%.o: src/lib/%.c | $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ)/cJSON.o: third_party/cjson/cJSON.c | $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ)/datacc_main.o: src/datacc/main.c | $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ)/extract_main.o: src/extract/main.c | $(OBJ)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/libcoogle.a: $(LIB_OBJS) | $(BUILD)
	ar rcs $@ $(LIB_OBJS)

lib: $(BUILD)/libcoogle.a

$(BUILD)/coogle-datacc.exe: $(OBJ)/datacc_main.o $(BUILD)/libcoogle.a | $(BUILD)
	$(CC) $(CFLAGS) $(OBJ)/datacc_main.o $(BUILD)/libcoogle.a -o $@

# coogle-extract is standalone (does not need libcoogle).
$(BUILD)/coogle-extract.exe: src/extract/main.c | $(BUILD)
	$(CC) $(CFLAGS) src/extract/main.c -o $@

tools: $(BUILD)/coogle-datacc.exe $(BUILD)/coogle-extract.exe

data: $(BUILD)/coogle-datacc.exe
	./$(BUILD)/coogle-datacc.exe .

# validate stubs/sources/cross-references without writing outputs (safe while
# several content batches are being edited)
check-data: $(BUILD)/coogle-datacc.exe
	./$(BUILD)/coogle-datacc.exe . --check

web: data

# ---- stub extraction (Phase 3) -------------------------------------------
# Generates wrapper .c files, runs clang -ast-dump=json and coogle-extract.
# The wrapper/AST files live in build/extract/ (git-ignored). Curated lists
# are in data/allowlists/.
EXTRACT_DIR := build/extract
MUSL_PRIORITY := assert.h complex.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h locale.h math.h setjmp.h signal.h stdalign.h stdarg.h stdbool.h stddef.h stdint.h stdio.h stdlib.h stdnoreturn.h string.h strings.h tgmath.h threads.h time.h uchar.h wctype.h wchar.h unistd.h aio.h arpa/inet.h dirent.h dlfcn.h fcntl.h fnmatch.h fmtmsg.h ftw.h glob.h grp.h iconv.h ifaddrs.h langinfo.h libgen.h monetary.h mqueue.h net/if.h netdb.h nl_types.h poll.h pthread.h pwd.h regex.h sched.h search.h semaphore.h spawn.h sys/ioctl.h sys/ipc.h sys/mman.h sys/msg.h sys/resource.h sys/select.h sys/sem.h sys/shm.h sys/socket.h sys/stat.h sys/statvfs.h sys/time.h sys/times.h sys/uio.h sys/utsname.h sys/wait.h syslog.h termios.h ucontext.h utime.h utmpx.h wordexp.h

$(EXTRACT_DIR):
	sh -c 'mkdir -p $(EXTRACT_DIR)'

$(EXTRACT_DIR)/w_sdl.c: | $(EXTRACT_DIR)
	printf '#include <SDL3/SDL.h>\n' > $@
$(EXTRACT_DIR)/w_glfw.c: | $(EXTRACT_DIR)
	printf '#include <GLFW/glfw3.h>\n' > $@
$(EXTRACT_DIR)/w_curl.c: | $(EXTRACT_DIR)
	printf '#include <curl/curl.h>\n' > $@
$(EXTRACT_DIR)/w_raylib.c: | $(EXTRACT_DIR)
	printf '#include "raylib.h"\n' > $@

$(EXTRACT_DIR)/w_win32.c: Makefile | $(EXTRACT_DIR)
	@{ \
	  echo '#ifndef _WIN32_WINNT'; echo '#define _WIN32_WINNT 0x0A00'; echo '#endif'; \
	  echo '#define WIN32_LEAN_AND_MEAN'; \
	  for h in windows.h winbase.h wincon.h winuser.h winreg.h winnt.h winerror.h \
	           synchapi.h processthreadsapi.h fileapi.h handleapi.h libloaderapi.h \
	           memoryapi.h processenv.h sysinfoapi.h stringapiset.h errhandlingapi.h \
	           profileapi.h interlockedapi.h namedpipeapi.h io.h fcntl.h sys/stat.h malloc.h; do \
	    echo "#include <$$h>"; \
	  done; \
	} > $@

$(EXTRACT_DIR)/w_musl.c: Makefile | $(EXTRACT_DIR)
	@{ \
	  echo '#ifndef _GNU_SOURCE'; echo '#define _GNU_SOURCE'; echo '#endif'; \
	  for h in $(MUSL_PRIORITY); do \
	    if [ -f third_party/headers/musl/$$h ]; then echo "#include <$$h>"; fi; \
	  done; \
	  (cd third_party/headers/musl && { ls *.h; for d in arpa net netinet netpacket scsi sys; do [ -d "$$d" ] && find "$$d" -maxdepth 1 -name '*.h'; done; } | LC_ALL=C sort) | while read h; do \
	    case "$$h" in sys/kd.h|sys/soundcard.h|sys/vt.h) continue;; esac; \
	    case " $(MUSL_PRIORITY) " in *" $$h "*) continue;; esac; \
	    echo "#include <$$h>"; \
	  done; \
	} > $@

$(EXTRACT_DIR)/musl.ast.json: $(EXTRACT_DIR)/w_musl.c
	clang --target=x86_64-linux-musl -nostdinc -isystem third_party/headers/musl -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }
$(EXTRACT_DIR)/win32.ast.json: $(EXTRACT_DIR)/w_win32.c
	clang --target=x86_64-w64-mingw32 -isystem third_party/headers/win32 -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }
$(EXTRACT_DIR)/sdl.ast.json: $(EXTRACT_DIR)/w_sdl.c
	clang --target=x86_64-w64-mingw32 -I third_party/headers -isystem third_party/headers/win32 -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }
$(EXTRACT_DIR)/raylib.ast.json: $(EXTRACT_DIR)/w_raylib.c
	clang --target=x86_64-w64-mingw32 -I third_party/headers/raylib -isystem third_party/headers/win32 -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }
$(EXTRACT_DIR)/curl.ast.json: $(EXTRACT_DIR)/w_curl.c
	clang --target=x86_64-w64-mingw32 -isystem third_party/headers/win32 -I third_party/headers -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }
$(EXTRACT_DIR)/glfw.ast.json: $(EXTRACT_DIR)/w_glfw.c
	clang --target=x86_64-w64-mingw32 -I third_party/headers -isystem third_party/headers/win32 -Xclang -ast-dump=json -fsyntax-only $< > $@ 2> $@.err || { cat $@.err; exit 1; }

stubs: $(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/musl.ast.json $(EXTRACT_DIR)/win32.ast.json $(EXTRACT_DIR)/sdl.ast.json $(EXTRACT_DIR)/raylib.ast.json $(EXTRACT_DIR)/curl.ast.json $(EXTRACT_DIR)/glfw.ast.json
	rm -rf data/stubs && mkdir -p data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/musl.ast.json --root third_party/headers/musl --iso-allowlist data/allowlists/iso_c.txt --posix-allowlist data/allowlists/posix.txt --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/win32.ast.json --lib win32 --root third_party/headers/win32 --allowlist data/allowlists/win32.txt --header-basename --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/sdl.ast.json --lib sdl --root third_party/headers/sdl3 --name-prefix SDL_ --header-prefix SDL3/ --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/raylib.ast.json --lib raylib --root third_party/headers/raylib --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/curl.ast.json --lib curl --root third_party/headers/curl --name-prefix curl_ --header-prefix curl/ --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	./$(BUILD)/coogle-extract.exe $(EXTRACT_DIR)/glfw.ast.json --lib glfw --root third_party/headers/glfw --name-prefix glfw --header-prefix GLFW/ --param-names data/allowlists/param_names.txt --no-static --out-dir data/stubs
	@sh -c 'echo "stubs written to data/stubs/"'

# ---- launcher (Phase 7) --------------------------------------------------
build/coogle.res: src/launcher/coogle.rc web/assets/favicon.ico | $(BUILD)
	$(WINDRES) -I. src/launcher/coogle.rc -O coff -o $@

coogle.exe: src/launcher/main.c src/launcher/browser.c src/launcher/tui.c src/launcher/launcher.h build/coogle.res $(BUILD)/libcoogle.a
	$(CC) $(CFLAGS) $(CPPFLAGS) -municode src/launcher/main.c src/launcher/browser.c src/launcher/tui.c build/coogle.res $(BUILD)/libcoogle.a -o $@ -ladvapi32 -lshell32 -lshlwapi -lole32 -luser32

launcher: coogle.exe

# ---- tests (Phases 2, 4, 5) ----------------------------------------------
$(BUILD)/test_cdecl.exe: src/test/test_cdecl.c $(BUILD)/libcoogle.a | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) src/test/test_cdecl.c $(BUILD)/libcoogle.a -o $@

$(BUILD)/test_core.exe: src/test/test_core.c $(BUILD)/libcoogle.a | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) src/test/test_core.c $(BUILD)/libcoogle.a -o $@

$(BUILD)/test_search.exe: src/test/search_runner.c $(BUILD)/libcoogle.a | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) src/test/search_runner.c $(BUILD)/libcoogle.a -o $@

test: $(BUILD)/test_cdecl.exe $(BUILD)/test_core.exe $(BUILD)/test_search.exe data
	./$(BUILD)/test_cdecl.exe src/test/cdecl_cases.txt
	./$(BUILD)/test_core.exe
	./$(BUILD)/test_search.exe build/coogle.db tests/search_cases.json
	@if command -v node >/dev/null 2>&1 && [ -f src/test/test_js_engine.js ]; then node src/test/test_js_engine.js; fi

# ---- dist / install (Phase 8) --------------------------------------------
dist: all
	sh -c 'mkdir -p dist/Coogle/bin dist/Coogle/share/coogle'
	sh -c 'cp -f coogle.exe dist/Coogle/bin/coogle.exe'
	sh -c 'cp -f web/index.html dist/Coogle/share/coogle/index.html'
	sh -c 'if [ -f web/test.html ]; then cp -f web/test.html dist/Coogle/share/coogle/test.html; fi'
	sh -c 'cp -rf web/css web/js web/db web/assets dist/Coogle/share/coogle/'
	sh -c 'cp -f build/coogle.db dist/Coogle/share/coogle/coogle.db'
	@sh -c 'echo "dist/Coogle ready"'

install: dist
	sh -c 'mkdir -p "$(PREFIX)" && cp -rf dist/Coogle/. "$(PREFIX)/"'
	@sh -c 'echo "Installed to $(PREFIX)"'

clean:
	sh -c 'rm -rf build web/db dist/Coogle coogle.exe'
