/* test_cdecl - runs src/test/cdecl_cases.txt against libcoogle's parser. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "cdecl.h"

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    return s;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "src/test/cdecl_cases.txt";
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return 2;
    }
    char line[2048];
    int lineno = 0, pass = 0, fail = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *s = trim(line);
        if (*s == '\0' || *s == '#') continue;
        char *arrow = strstr(s, "=>");
        if (!arrow) {
            printf("line %d: missing =>\n", lineno);
            fail++;
            continue;
        }
        *arrow = '\0';
        char *input = trim(s);
        char *expected = trim(arrow + 2);
        bool query = false;
        if (input[0] == 'Q' && input[1] == ' ') {
            query = true;
            input = trim(input + 2);
        }
        Arena arena;
        arena_init(&arena, 8192);
        CParser p;
        p.arena = &arena;
        p.error = NULL;
        char *got = NULL;
        bool ok;
        if (query) {
            CSignature sig;
            ok = cdecl_parse_query_signature(&p, input, &sig);
            if (ok) got = csig_canon(&p, &sig);
        } else {
            CType *t = NULL;
            ok = cdecl_parse_type(&p, input, &t);
            if (ok) got = ctype_canon(&p, t);
        }
        if (!ok) {
            printf("FAIL line %d: %s\n   parse error: %s\n", lineno, input, p.error ? p.error : "?");
            fail++;
        } else if (strcmp(got, expected) != 0) {
            printf("FAIL line %d: %s\n   expected: %s\n   got:      %s\n", lineno, input, expected, got);
            fail++;
        } else {
            pass++;
        }
        arena_free(&arena);
    }
    fclose(f);
    printf("cdecl: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
