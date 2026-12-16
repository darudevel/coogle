/* search.h - query parsing, filters, name + signature scoring for libcoogle. */
#ifndef COOGLE_SEARCH_H
#define COOGLE_SEARCH_H

#include <stdbool.h>
#include <stdint.h>
#include "arena.h"
#include "cdecl.h"
#include "ctype_norm.h"
#include "db.h"

#define COOGLE_NLIBS 7
#define COOGLE_MAX_COST 24
#define COOGLE_MAX_QUERY 1024

extern const char *const COOGLE_LIBS[COOGLE_NLIBS];

/* Behavior flag bits (stored in DbEntry.flags and in the JS index). */
#define COOGLE_F_ALLOC      (1u << 0)  /* memory.allocates is set */
#define COOGLE_F_FREES      (1u << 1)  /* memory.frees is true */
#define COOGLE_F_MUTATES    (1u << 2)  /* memory.mutates non-empty */
#define COOGLE_F_STATIC_BUF (1u << 3)  /* returns.ownership == "static" */
#define COOGLE_F_THREADSAFE (1u << 4)  /* safety.thread_safe == true */
#define COOGLE_F_REENTRANT  (1u << 5)  /* safety.reentrant == true */
#define COOGLE_F_DEPRECATED (1u << 6)  /* safety.deprecated == true */
#define COOGLE_F_DANGEROUS  (1u << 7)  /* safety.dangerous == true */
#define COOGLE_F_REVIEWED   (1u << 8)  /* reviewed == true */
/* Ownership codes in DbEntry.ownership */
#define COOGLE_OWN_NONE     0
#define COOGLE_OWN_OWNED    1
#define COOGLE_OWN_BORROWED 2
#define COOGLE_OWN_STATIC   3

int coogle_lib_index(const char *name); /* case-insensitive, -1 if unknown */
int coogle_since_year(const char *since);
/* Word-boundary tokens, lowercased, space separated ("sdl create window"). */
void coogle_name_tokens(const char *name, char *out, size_t out_size);

typedef struct {
    bool valid;
    char error[192];
    bool is_signature;
    bool include_mask[COOGLE_NLIBS];
    bool exclude_mask[COOGLE_NLIBS];
    bool has_include, has_exclude;
    char header[96];
    bool has_header;
    int std_op;      /* 0 <=, 1 <, 2 >=, 3 >, 4 == */
    int std_year;
    bool has_std;
    uint32_t require_flags;
    uint32_t forbid_flags;
    bool has_filters;
    char text[COOGLE_MAX_QUERY];   /* query text without filters (original case) */
    char lower[COOGLE_MAX_QUERY];  /* lowercase of text */
    CSignature sig;
    Arena arena;
} SearchQuery;

/* Parse a raw query string (filters + name/signature). */
bool search_query_parse(SearchQuery *q, const char *raw, const CTypeEnv *env);
void search_query_free(SearchQuery *q);

typedef struct {
    int entry_index;
    int cost;
} SearchHit;

typedef struct {
    CoogleDB *db;
    CTypeEnv env;
    CSignature *sigs;
    int nentries;
    Arena arena;
} SearchEngine;

bool search_engine_init(SearchEngine *eng, CoogleDB *db, char *err, size_t err_size);
void search_engine_free(SearchEngine *eng);

/* Score a precompiled entry against a parsed query's signature. -1 = no match. */
int search_score_signature(const SearchEngine *eng, const CSignature *q, const CSignature *c);

/* Run a query. Returns number of hits (>=0) or -1 on invalid query
 * (err receives the message). */
int search_run(SearchEngine *eng, const char *raw_query, SearchHit *out, int max_out,
               char *err, size_t err_size);

#endif
