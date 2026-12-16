/* cdecl.h - C declaration and query parser for libcoogle.
 *
 * Produces a small type AST. The same algorithm is ported to JS in
 * web/js/cdecl.js; keep the two implementations structurally parallel.
 *
 * Supported syntax:
 *   - full C prototypes / declarations ("char *strtok(char *restrict, ...);")
 *   - type-only declarations ("void (*)(int)", "FILE *", "T[]")
 *   - Hoogle style query "char * -> int -> char *" (last item is the return)
 *   - C style query "char *(const char *, int)", "(char *, char *)" (return
 *     omitted), "int (FILE *, const char *, ...)"
 *   - wildcard "_" in queries
 *   - function pointers, arrays (decayed to pointers), variadics, annotations
 */
#ifndef COOGLE_CDECL_H
#define COOGLE_CDECL_H

#include <stdbool.h>
#include "arena.h"

typedef enum {
    CT_BASE,
    CT_PTR,
    CT_FUNC,
    CT_WILDCARD
} CTypeKind;

typedef struct CType CType;
struct CType {
    CTypeKind kind;
    const char *base;   /* CT_BASE: canonical base type spelling */
    CType *inner;       /* CT_PTR: pointee; CT_FUNC: return type */
    CType **params;     /* CT_FUNC: parameters */
    int nparams;
    bool variadic;      /* CT_FUNC: has trailing ... */
};

typedef struct {
    CType *ret;         /* NULL means "return type omitted" (query only) */
    CType **params;
    int nparams;
    bool variadic;
} CSignature;

typedef struct {
    Arena *arena;
    const char *error;
} CParser;

/* Parse a C declaration or abstract type. Nodes are allocated in arena. */
bool cdecl_parse_type(CParser *p, const char *text, CType **out);
/* Parse a full declaration (identifier is ignored; the type remains). */
bool cdecl_parse_decl(CParser *p, const char *text, CType **out);
/* Parse a C declaration that must denote a function and return its signature. */
bool cdecl_parse_c_signature(CParser *p, const char *text, CSignature *out);
/* Parse a user query signature (C style or Hoogle style, with wildcards). */
bool cdecl_parse_query_signature(CParser *p, const char *text, CSignature *out);

/* Canonical C-like spelling of a type, allocated in arena. */
char *ctype_canon(CParser *p, const CType *t);
/* Canonical signature "ret(param, param)" allocated in arena ("?" if ret NULL). */
char *csig_canon(CParser *p, const CSignature *sig);

/* Query classification helper: does text start with a known type/keyword? */
bool cdecl_starts_with_known_type(const char *text, const char *const *extra, int nextra);

#endif
