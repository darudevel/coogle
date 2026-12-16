/* ctype_norm.h - type normalization, alias classes and type matching cost. */
#ifndef COOGLE_CTYPE_NORM_H
#define COOGLE_CTYPE_NORM_H

#include <stdbool.h>
#include <stddef.h>
#include "arena.h"
#include "cdecl.h"

typedef struct {
    char *name;         /* class name from aliases.json (e.g. "size") */
    char **canon;       /* canonical member spelling */
    CType **types;      /* parsed member types */
    bool is_integer;
    int nmembers;
} AliasClass;

typedef struct {
    const char *canon;
    CType *type;
    int class_id;
} AliasMember;

typedef struct {
    const char *key;
    int value;
} CTypeSlot;

typedef struct {
    Arena arena;
    AliasClass *classes;
    int nclasses;
    AliasMember *flat;
    int nflat;
    /* hash table of base type canonical name -> class id */
    CTypeSlot *base_slots;
    int base_slot_cap;
    /* pointer/function alias members (e.g. "char *") for non-base lookups */
    AliasMember *nonbase;
    int nnonbase;
    /* hash set of builtin/typedef integer-family base names */
    const char **int_slots;
    int int_slot_cap;
} CTypeEnv;

/* Load alias classes from data/aliases.json (or JSON text). */
bool ctype_env_load_json(CTypeEnv *env, const char *json_text, char *err, size_t err_size);
bool ctype_env_load_file(CTypeEnv *env, const char *path, char *err, size_t err_size);
void ctype_env_free(CTypeEnv *env);

/* Validate one type spelling against the alias table (helper for datacc). */
bool ctype_parse_type(CParser *p, const char *text, CType **out);

/* Alias class of a normalized type, or -1. */
int ctype_class_of_type(const CTypeEnv *env, const CType *t);
int ctype_class_of_canon(const CTypeEnv *env, const char *canon);
const char *ctype_class_name(const CTypeEnv *env, int class_id);

bool ctype_type_equal(const CType *a, const CType *b);
bool ctype_is_void_ptr(const CType *t);
bool ctype_is_integer_family(const CTypeEnv *env, const CType *t);

/* Cost of matching query type q against candidate type c (lower is better).
 *   0 identical normalized type (structure + canonical base)
 *   1 same alias class / wildcard
 *   3 void* <-> T*
 *   4 integer family mismatch (sign/width)
 *   5 per pointer depth mismatch (+ nested base cost)
 *  10 incompatible
 */
int ctype_cost(const CTypeEnv *env, const CType *q, const CType *c);

/* Collect all known type spellings (for query classification). Caller frees. */
char **ctype_env_type_names(const CTypeEnv *env, int *count_out);

#endif
