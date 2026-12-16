/* test_core - unit tests for arena, cdecl, ctype_norm, search, db. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "cdecl.h"
#include "ctype_norm.h"
#include "db.h"
#include "json.h"
#include "search.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(cond) do { \
    if (cond) g_pass++; \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)
#define CHECK_STR(a, b) do { \
    const char *a_ = (a), *b_ = (b); \
    if (a_ && b_ && strcmp(a_, b_) == 0) g_pass++; \
    else { g_fail++; printf("FAIL %s:%d: '%s' != '%s'\n", __FILE__, __LINE__, a_ ? a_ : "(null)", b_ ? b_ : "(null)"); } \
} while (0)

static CType *parse_type(CParser *p, const char *s) {
    CType *t = NULL;
    p->error = NULL;
    if (!cdecl_parse_type(p, s, &t)) {
        printf("parse failed: %s (%s)\n", s, p->error ? p->error : "?");
        return NULL;
    }
    return t;
}

static void test_arena(void) {
    Arena a;
    arena_init(&a, 128);
    for (int i = 0; i < 100; i++) {
        int *p = (int *)arena_alloc(&a, sizeof(int));
        CHECK(p && *p == 0);
    }
    char *s = arena_printf(&a, "hello %d %s", 42, "world");
    CHECK_STR(s, "hello 42 world");
    char *d = arena_strdup(&a, "copy");
    CHECK_STR(d, "copy");
    char *n = arena_strndup(&a, "abcdef", 3);
    CHECK_STR(n, "abc");
    char *m = arena_memdup0(&a, "xy\0z", 4);
    CHECK(m[0] == 'x' && m[1] == 'y' && m[2] == '\0' && m[3] == 'z' && m[4] == '\0');
    arena_free(&a);
}

static void test_ctype(const CTypeEnv *env, CParser *p) {
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "size_t")), "size");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "SIZE_T")), "size");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "unsigned long long")), "size");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "char *")), "string");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "LPSTR")), "string");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "HWND")), "handle");
    CHECK_STR(ctype_class_name(env, ctype_class_of_canon(env, "SDL_bool")), "int");
    CHECK(ctype_class_of_canon(env, "FILE *") == -1);

    CType *t_int = parse_type(p, "int");
    CType *t_uint = parse_type(p, "unsigned int");
    CType *t_long = parse_type(p, "long");
    CType *t_size = parse_type(p, "size_t");
    CType *t_SIZE = parse_type(p, "SIZE_T");
    CType *t_char = parse_type(p, "char");
    CType *t_cp = parse_type(p, "char *");
    CType *t_cpp = parse_type(p, "char **");
    CType *t_vp = parse_type(p, "void *");
    CType *t_ip = parse_type(p, "int *");
    CType *t_fp = parse_type(p, "FILE *");
    CType *t_wild = parse_type(p, "_");
    CType *t_lpstr = parse_type(p, "LPSTR");

    CHECK(ctype_cost(env, t_int, t_int) == 0);
    CHECK(ctype_cost(env, t_size, t_SIZE) == 1);
    CHECK(ctype_cost(env, t_char, t_size) == 4);
    CHECK(ctype_cost(env, t_wild, t_fp) == 1);
    CHECK(ctype_cost(env, t_vp, t_cp) == 3);
    CHECK(ctype_cost(env, t_cp, t_vp) == 3);
    CHECK(ctype_cost(env, t_int, t_uint) == 4);
    CHECK(ctype_cost(env, t_int, t_long) == 4);
    CHECK(ctype_cost(env, t_size, t_int) == 4);
    CHECK(ctype_cost(env, t_cp, t_cpp) == 5);
    CHECK(ctype_cost(env, t_cp, t_ip) == 4);
    CHECK(ctype_cost(env, t_fp, t_ip) == 10);
    CHECK(ctype_cost(env, t_lpstr, t_cp) == 1);
    CHECK(ctype_is_integer_family(env, t_int));
    CHECK(ctype_is_integer_family(env, t_size));
    CHECK(!ctype_is_integer_family(env, t_cp));
    CHECK(!ctype_is_integer_family(env, t_fp));
}

static void test_signature_score(const SearchEngine *eng) {
    CParser p;
    Arena a;
    arena_init(&a, 8192);
    p.arena = &a;
    p.error = NULL;
    CSignature q, c;
    const CTypeEnv *env = &eng->env;

    CHECK(cdecl_parse_query_signature(&p, "char * -> char * -> char *", &q));
    CHECK(cdecl_parse_c_signature(&p, "char *strcpy(char *, const char *);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 0);
    CHECK(cdecl_parse_c_signature(&p, "void f(char *, char *, size_t);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 16);
    CHECK(cdecl_parse_c_signature(&p, "int f(char *, char *);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 10);

    CHECK(cdecl_parse_query_signature(&p, "(int, char *)", &q));
    CHECK(cdecl_parse_c_signature(&p, "int f(char *, int);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 2);
    CHECK(cdecl_parse_c_signature(&p, "int f(int, int);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 9);

    CHECK(cdecl_parse_query_signature(&p, "(int, int)", &q));
    CHECK(cdecl_parse_c_signature(&p, "int f(int);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 6);
    CHECK(cdecl_parse_query_signature(&p, "int (int, int)", &q));
    CHECK(search_score_signature(eng, &q, &c) == 6);
    CHECK(cdecl_parse_query_signature(&p, "int (int, int, int)", &q));
    CHECK(search_score_signature(eng, &q, &c) == 12);
    CHECK(cdecl_parse_query_signature(&p, "int (int, int, int, int)", &q));
    CHECK(search_score_signature(eng, &q, &c) == -1);

    CHECK(cdecl_parse_query_signature(&p, "int (int, ...)", &q));
    CHECK(cdecl_parse_c_signature(&p, "int f(int);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 6);
    CHECK(cdecl_parse_query_signature(&p, "_ -> size_t", &q));
    CHECK(cdecl_parse_c_signature(&p, "size_t strlen(const char *s);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 1);
    CHECK(cdecl_parse_query_signature(&p, "FILE * -> _", &q));
    CHECK(cdecl_parse_c_signature(&p, "int fclose(FILE *stream);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 1);
    CHECK(cdecl_parse_query_signature(&p, "void * -> _", &q));
    CHECK(cdecl_parse_c_signature(&p, "void f(char *p);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 4);

    /* function pointer parameter */
    CHECK(cdecl_parse_query_signature(&p,
        "void (void *, size_t, size_t, int (*)(const void *, const void *))", &q));
    CHECK(cdecl_parse_c_signature(&p,
        "void qsort(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *));", &c));
    CHECK(search_score_signature(eng, &q, &c) == 0);

    /* alias classes in signature */
    CHECK(cdecl_parse_query_signature(&p, "size_t -> size_t", &q));
    CHECK(cdecl_parse_c_signature(&p, "SIZE_T f(SIZE_T n);", &c));
    CHECK(search_score_signature(eng, &q, &c) == 2);
    (void)env;
    arena_free(&a);
}

static void test_query_parse(const CTypeEnv *env) {
    SearchQuery q;
    CHECK(search_query_parse(&q, "char * -> char * -> char *", env));
    CHECK(q.is_signature);
    CHECK(q.sig.nparams == 2 && q.sig.ret != NULL);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "strtok +sdl", env));
    CHECK(!q.is_signature);
    CHECK_STR(q.text, "strtok");
    CHECK_STR(q.lower, "strtok");
    CHECK(q.has_include && q.include_mask[3] && !q.exclude_mask[3]);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "strtok -win32", env));
    CHECK(q.exclude_mask[2] && !q.has_include);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "FILE* -> _ +libc h:stdio.h", env));
    CHECK(q.is_signature);
    CHECK(q.include_mask[0] && q.has_include);
    CHECK(q.has_header);
    CHECK_STR(q.header, "stdio.h");
    CHECK(q.sig.nparams == 1 && q.sig.ret != NULL);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "_ -> size_t is:alloc not:dangerous std:<=c11", env));
    CHECK(q.is_signature);
    CHECK((q.require_flags & COOGLE_F_ALLOC) != 0);
    CHECK((q.forbid_flags & COOGLE_F_DANGEROUS) != 0);
    CHECK(q.has_std && q.std_year == 2011 && q.std_op == 0);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "std:c23", env));
    CHECK(q.has_std && q.std_year == 2023 && q.std_op == 0);
    CHECK(q.text[0] == '\0');
    search_query_free(&q);

    CHECK(search_query_parse(&q, "std:>=posix.1-2008", env));
    CHECK(q.has_std && q.std_year == 2008 && q.std_op == 2);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "std:c11 +libc", env));
    CHECK(q.has_std && q.std_year == 2011 && q.include_mask[0]);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "size_t", env));
    CHECK(q.is_signature);
    search_query_free(&q);

    CHECK(search_query_parse(&q, "SDL_CreateWindow", env));
    CHECK(!q.is_signature);
    CHECK_STR(q.lower, "sdl_createwindow");
    search_query_free(&q);

    CHECK(!search_query_parse(&q, "+nope", env));
    CHECK(strstr(q.error, "unknown library") != NULL);
    search_query_free(&q);
    CHECK(!search_query_parse(&q, "is:bogus", env));
    CHECK(strstr(q.error, "unknown filter flag") != NULL);
    search_query_free(&q);
    CHECK(!search_query_parse(&q, "strtok std:c42", env));
    CHECK(strstr(q.error, "unknown standard") != NULL);
    search_query_free(&q);
    CHECK(!search_query_parse(&q, "   ", env));
    CHECK(strstr(q.error, "empty query") != NULL);
    search_query_free(&q);
    CHECK(!search_query_parse(&q, "char *(", env));
    CHECK(q.error[0] != '\0');
    search_query_free(&q);
}

static void test_helpers(void) {
    CHECK(coogle_lib_index("libc") == 0);
    CHECK(coogle_lib_index("SDL") == 3);
    CHECK(coogle_lib_index("nope") == -1);
    CHECK(coogle_since_year("C89") == 1989);
    CHECK(coogle_since_year("C99") == 1999);
    CHECK(coogle_since_year("C11") == 2011);
    CHECK(coogle_since_year("C17") == 2017);
    CHECK(coogle_since_year("C23") == 2023);
    CHECK(coogle_since_year("POSIX.1-2008") == 2008);
    CHECK(coogle_since_year("POSIX.1-2024") == 2024);
    CHECK(coogle_since_year("Win32") == 1995);
    CHECK(coogle_since_year("SDL3") == 2023);
    CHECK(coogle_since_year("raylib 5.5") == 2023);
    CHECK(coogle_since_year("curl 8.x") == 2023);
    CHECK(coogle_since_year("GLFW 3.4") == 2024);
    CHECK(coogle_since_year("unknown") == 0);
    char buf[128];
    coogle_name_tokens("SDL_CreateWindow", buf, sizeof(buf));
    CHECK_STR(buf, "sdl create window");
    coogle_name_tokens("glfwCreateWindow", buf, sizeof(buf));
    CHECK_STR(buf, "glfw create window");
    coogle_name_tokens("curl_easy_init", buf, sizeof(buf));
    CHECK_STR(buf, "curl easy init");
    coogle_name_tokens("strtok", buf, sizeof(buf));
    CHECK_STR(buf, "strtok");
    coogle_name_tokens("XMLHttpRequest", buf, sizeof(buf));
    CHECK_STR(buf, "xml http request");
    coogle_name_tokens("SDL_GetRendererOutputSize", buf, sizeof(buf));
    CHECK_STR(buf, "sdl get renderer output size");
}

static void test_db_roundtrip(void) {
    const char *path = "build/test_roundtrip.db";
    DbBuildEntry e[2];
    memset(e, 0, sizeof(e));
    e[0].id = "sdl/SDL_Foo";
    e[0].name = "SDL_Foo";
    e[0].lib = "sdl";
    e[0].header = "SDL_foo.h";
    e[0].since = "SDL3";
    e[0].sig = "void SDL_Foo(int x);";
    e[0].norm_sig = "void (int)";
    e[0].summary = "Does foo things";
    e[0].name_lower = "sdl_foo";
    e[0].tokens = "sdl foo";
    e[0].doc = "{\"id\":\"sdl/SDL_Foo\"}";
    e[0].doc_len = strlen(e[0].doc);
    e[0].flags = 0;
    e[0].lib_index = 3;
    e[0].nparams = 1;
    e[1].id = "libc/strbar";
    e[1].name = "strbar";
    e[1].lib = "libc";
    e[1].header = "string.h";
    e[1].since = "C89";
    e[1].sig = "char *strbar(const char *s);";
    e[1].norm_sig = "char *(char *)";
    e[1].summary = "bar helper";
    e[1].name_lower = "strbar";
    e[1].tokens = "strbar";
    e[1].doc = "{\"id\":\"libc/strbar\"}";
    e[1].doc_len = strlen(e[1].doc);
    e[1].flags = COOGLE_F_ALLOC | COOGLE_F_REVIEWED;
    e[1].lib_index = 0;
    e[1].nparams = 1;
    DbBuild b;
    b.aliases_json = "{\"size\":[\"size_t\",\"SIZE_T\"]}";
    b.entries = e;
    b.nentries = 2;
    char err[256];
    CHECK(db_write_file(path, &b, err, sizeof(err)));

    CoogleDB db;
    CHECK(db_load(path, &db, err, sizeof(err)));
    CHECK(db.hdr.nentries == 2);
    CHECK_STR(db_str(&db, db.entries[0].id_off), "sdl/SDL_Foo");
    CHECK_STR(db_entry_doc(&db, 1, NULL), "{\"id\":\"libc/strbar\"}");
    CHECK_STR(db_aliases_text(&db), "{\"size\":[\"size_t\",\"SIZE_T\"]}");
    CHECK(db_find_id(&db, "libc/strbar") != NULL);
    CHECK(db_find_id(&db, "nope") == NULL);

    SearchEngine eng;
    CHECK(search_engine_init(&eng, &db, err, sizeof(err)));
    SearchHit hits[8];
    CHECK(search_run(&eng, "SDL_Foo", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 0 && hits[0].cost == 0);
    CHECK(search_run(&eng, "foo", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 0 && hits[0].cost == 3);
    CHECK(search_run(&eng, "void (int)", hits, 8, err, sizeof(err)) >= 1);
    CHECK(hits[0].entry_index == 0 && hits[0].cost == 0);
    CHECK(search_run(&eng, "+libc", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 1 && hits[0].cost == 0);
    CHECK(search_run(&eng, "h:SDL_foo.h", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 0);
    CHECK(search_run(&eng, "is:alloc", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 1);
    CHECK(search_run(&eng, "not:alloc", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 0);
    CHECK(search_run(&eng, "std:<=c89", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 1);
    CHECK(search_run(&eng, "std:c11", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 1);
    CHECK(search_run(&eng, "is:reviewed", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 1);
    CHECK(search_run(&eng, "is:zzz", hits, 8, err, sizeof(err)) == -1);
    CHECK(strstr(err, "unknown filter flag") != NULL);
    CHECK(search_run(&eng, "summary", hits, 8, err, sizeof(err)) == 0);
    CHECK(search_run(&eng, "things", hits, 8, err, sizeof(err)) == 1);
    CHECK(hits[0].entry_index == 0 && hits[0].cost == 6);
    search_engine_free(&eng);
    db_free(&db);
    remove(path);
}

int main(void) {
    test_arena();
    test_helpers();
    CTypeEnv env;
    char err[256];
    if (!ctype_env_load_file(&env, "data/aliases.json", err, sizeof(err))) {
        fprintf(stderr, "aliases: %s\n", err);
        return 2;
    }
    Arena a;
    arena_init(&a, 16384);
    CParser p;
    p.arena = &a;
    p.error = NULL;
    test_ctype(&env, &p);
    test_query_parse(&env);
    SearchEngine eng;
    memset(&eng, 0, sizeof(eng));
    eng.env = env;
    test_signature_score(&eng);
    /* eng.env is a shallow copy; do not free it via engine */
    ctype_env_free(&env);
    arena_free(&a);
    test_db_roundtrip();
    printf("core: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
