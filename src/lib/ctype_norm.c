#include "ctype_norm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "json.h"

static const char *const INTEGER_NAMES[] = {
        "char", "signed char", "unsigned char",
        "short", "unsigned short", "int", "unsigned int",
        "long", "unsigned long", "long long", "unsigned long long",
        "bool", "__int128", "unsigned __int128",
        "size_t", "ssize_t", "rsize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
        "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t",
        "int64_t", "uint64_t", "intmax_t", "uintmax_t",
        "int_least8_t", "uint_least8_t", "int_least16_t", "uint_least16_t",
        "int_least32_t", "uint_least32_t", "int_least64_t", "uint_least64_t",
        "int_fast8_t", "uint_fast8_t", "int_fast16_t", "uint_fast16_t",
        "int_fast32_t", "uint_fast32_t", "int_fast64_t", "uint_fast64_t",
        "off_t", "time_t", "clock_t", "wchar_t", "wint_t", "sig_atomic_t",
        "char16_t", "char32_t",
        "DWORD", "WORD", "BYTE", "BOOL", "BOOLEAN", "UINT", "INT", "LONG",
        "ULONG", "LONGLONG", "ULONGLONG", "DWORD_PTR", "DWORD32", "DWORD64",
        "SIZE_T", "SSIZE_T", "UINT8", "UINT16", "UINT32", "UINT64",
        "INT8", "INT16", "INT32", "INT64", "CHAR", "UCHAR", "SHORT", "USHORT",
        "ATOM", "WPARAM", "LPARAM", "LRESULT", "HRESULT", "NTSTATUS",
        "ULONG_PTR", "LONG_PTR", "UINT_PTR", "INT_PTR", "DWORDLONG",
        "Uint8", "Uint16", "Uint32", "Uint64",
        "Sint8", "Sint16", "Sint32", "Sint64",
        "SDL_bool", "errno_t", "curl_off_t", "GLFWbool",
        NULL
};

static bool base_is_integer_name(const char *s) {
    for (int i = 0; INTEGER_NAMES[i]; i++) {
        if (strcmp(INTEGER_NAMES[i], s) == 0) return true;
    }
    return false;
}

bool ctype_type_equal(const CType *a, const CType *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case CT_BASE:
            return a->base && b->base && strcmp(a->base, b->base) == 0;
        case CT_WILDCARD:
            return true;
        case CT_PTR:
            return ctype_type_equal(a->inner, b->inner);
        case CT_FUNC:
            if (a->variadic != b->variadic || a->nparams != b->nparams) return false;
            if (!ctype_type_equal(a->inner, b->inner)) return false;
            for (int i = 0; i < a->nparams; i++) {
                if (!ctype_type_equal(a->params[i], b->params[i])) return false;
            }
            return true;
    }
    return false;
}

bool ctype_is_void_ptr(const CType *t) {
    return t && t->kind == CT_PTR && t->inner && t->inner->kind == CT_BASE &&
           t->inner->base && strcmp(t->inner->base, "void") == 0;
}

static unsigned int str_hash(const char *s) {
    unsigned int h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static int base_slot_lookup(const CTypeEnv *env, const char *name) {
    if (!env->base_slots || env->base_slot_cap == 0) return -1;
    unsigned int mask = (unsigned int)env->base_slot_cap - 1u;
    unsigned int h = str_hash(name) & mask;
    for (;;) {
        const CTypeSlot *s = &env->base_slots[h];
        if (!s->key) return -1;
        if (strcmp(s->key, name) == 0) return s->value;
        h = (h + 1) & mask;
    }
}

int ctype_class_of_canon(const CTypeEnv *env, const char *canon) {
    if (!env || !canon) return -1;
    int cid = base_slot_lookup(env, canon);
    if (cid >= 0) return cid;
    for (int i = 0; i < env->nflat; i++) {
        if (strcmp(env->flat[i].canon, canon) == 0) return env->flat[i].class_id;
    }
    return -1;
}

int ctype_class_of_type(const CTypeEnv *env, const CType *t) {
    if (!env || !t) return -1;
    if (t->kind == CT_BASE) {
        if (!t->base) return -1;
        return base_slot_lookup(env, t->base);
    }
    if (t->kind == CT_PTR || t->kind == CT_FUNC) {
        for (int i = 0; i < env->nnonbase; i++) {
            CType *m = env->nonbase[i].type;
            if (m->kind == t->kind && ctype_type_equal(m, t)) return env->nonbase[i].class_id;
        }
    }
    return -1;
}

static bool int_name_lookup(const CTypeEnv *env, const char *name) {
    if (!env->int_slots || env->int_slot_cap == 0) return base_is_integer_name(name);
    unsigned int mask = (unsigned int)env->int_slot_cap - 1u;
    unsigned int h = str_hash(name) & mask;
    for (;;) {
        const char *k = env->int_slots[h];
        if (!k) return false;
        if (strcmp(k, name) == 0) return true;
        h = (h + 1) & mask;
    }
}

const char *ctype_class_name(const CTypeEnv *env, int class_id) {
    if (!env || class_id < 0 || class_id >= env->nclasses) return NULL;
    return env->classes[class_id].name;
}

bool ctype_is_integer_family(const CTypeEnv *env, const CType *t) {
    if (!t || t->kind != CT_BASE || !t->base) return false;
    if (int_name_lookup(env, t->base)) return true;
    if (!env) return false;
    int cid = ctype_class_of_type(env, t);
    if (cid >= 0) return env->classes[cid].is_integer;
    return false;
}

static int cost_rec(const CTypeEnv *env, const CType *q, const CType *c, int depth) {
    if (depth > 24) return 10;
    if (!q || !c) return 10;
    if (q->kind == CT_WILDCARD || c->kind == CT_WILDCARD) return 1;
    if (ctype_type_equal(q, c)) return 0;
    int qc = ctype_class_of_type(env, q);
    int cc = ctype_class_of_type(env, c);
    if (qc >= 0 && qc == cc) return 1;

    if (q->kind == CT_FUNC && c->kind == CT_FUNC) {
        int cost = cost_rec(env, q->inner, c->inner, depth + 1);
        int common = q->nparams < c->nparams ? q->nparams : c->nparams;
        for (int i = 0; i < common; i++) {
            cost += cost_rec(env, q->params[i], c->params[i], depth + 1);
        }
        int diff = q->nparams - c->nparams;
        if (diff < 0) diff = -diff;
        cost += 6 * diff;
        if (q->variadic != c->variadic) cost += 6;
        return cost > 10 ? 10 : cost;
    }
    if (q->kind == CT_PTR && c->kind == CT_PTR) {
        bool qv = ctype_is_void_ptr(q);
        bool cv = ctype_is_void_ptr(c);
        if (qv && !cv) return 3;
        if (cv && !qv) return 3;
        return cost_rec(env, q->inner, c->inner, depth + 1);
    }
    if (q->kind == CT_PTR || c->kind == CT_PTR) {
        const CType *qp = q->kind == CT_PTR ? q->inner : q;
        const CType *cp = c->kind == CT_PTR ? c->inner : c;
        return 5 + cost_rec(env, qp, cp, depth + 1);
    }
    if (q->kind == CT_BASE && c->kind == CT_BASE &&
        ctype_is_integer_family(env, q) && ctype_is_integer_family(env, c)) {
        return 4;
    }
    return 10;
}

int ctype_cost(const CTypeEnv *env, const CType *q, const CType *c) {
    return cost_rec(env, q, c, 0);
}

/* ------------------------------------------------------------------ */

bool ctype_parse_type(CParser *p, const char *text, CType **out) {
    return cdecl_parse_type(p, text, out);
}

bool ctype_env_load_json(CTypeEnv *env, const char *json_text, char *err, size_t err_size) {
    memset(env, 0, sizeof(*env));
    arena_init(&env->arena, 64 * 1024);
    char jerr[256];
    cJSON *root = json_parse_string(json_text, jerr, sizeof(jerr));
    if (!root) {
        if (err) snprintf(err, err_size, "aliases: %s", jerr);
        return false;
    }
    if (!cJSON_IsObject(root)) {
        if (err) snprintf(err, err_size, "aliases: top-level value must be an object");
        cJSON_Delete(root);
        return false;
    }
    int nc = cJSON_GetArraySize(root);
    env->classes = (AliasClass *)arena_calloc(&env->arena, (size_t)(nc > 0 ? nc : 1), sizeof(AliasClass));
    env->nclasses = 0;
    CParser p;
    p.arena = &env->arena;
    p.error = NULL;

    for (cJSON *cls = root->child; cls; cls = cls->next) {
        if (!cJSON_IsArray(cls)) {
            if (err) snprintf(err, err_size, "aliases: class '%s' must be an array", cls->string ? cls->string : "?");
            cJSON_Delete(root);
            return false;
        }
        int nm = cJSON_GetArraySize(cls);
        AliasClass *ac = &env->classes[env->nclasses];
        ac->name = arena_strdup(&env->arena, cls->string ? cls->string : "");
        ac->nmembers = 0;
        ac->canon = (char **)arena_calloc(&env->arena, (size_t)(nm > 0 ? nm : 1), sizeof(char *));
        ac->types = (CType **)arena_calloc(&env->arena, (size_t)(nm > 0 ? nm : 1), sizeof(CType *));
        for (cJSON *item = cls->child; item; item = item->next) {
            if (!cJSON_IsString(item)) {
                if (err) snprintf(err, err_size, "aliases: class '%s' contains a non-string", ac->name);
                cJSON_Delete(root);
                return false;
            }
            CType *t = NULL;
            p.error = NULL;
            if (!cdecl_parse_type(&p, item->valuestring, &t)) {
                if (err) snprintf(err, err_size, "aliases: class '%s': bad type '%s' (%s)",
                                  ac->name, item->valuestring, p.error ? p.error : "parse error");
                cJSON_Delete(root);
                return false;
            }
            /* normalize array decay etc. already in parser */
            ac->types[ac->nmembers] = t;
            ac->canon[ac->nmembers] = ctype_canon(&p, t);
            ac->nmembers++;
        }
        env->nclasses++;
    }
    cJSON_Delete(root);

    /* flat table */
    int total = 0;
    for (int i = 0; i < env->nclasses; i++) total += env->classes[i].nmembers;
    env->flat = (AliasMember *)arena_calloc(&env->arena, (size_t)(total > 0 ? total : 1),
                                            sizeof(AliasMember));
    env->nflat = 0;
    for (int i = 0; i < env->nclasses; i++) {
        AliasClass *ac = &env->classes[i];
        bool is_int = false;
        for (int j = 0; j < ac->nmembers; j++) {
            CType *t = ac->types[j];
            if (t->kind == CT_BASE && base_is_integer_name(t->base)) is_int = true;
            env->flat[env->nflat].canon = ac->canon[j];
            env->flat[env->nflat].type = t;
            env->flat[env->nflat].class_id = i;
            env->nflat++;
        }
        ac->is_integer = is_int;
    }

    /* hash table for base type names -> class id (first member wins) */
    int cap = 16;
    while (cap < env->nflat * 2 + 16) cap *= 2;
    env->base_slot_cap = cap;
    env->base_slots = (CTypeSlot *)arena_calloc(&env->arena, (size_t)cap, sizeof(CTypeSlot));
    int nnon = 0;
    for (int i = 0; i < env->nflat; i++) {
        CType *m = env->flat[i].type;
        if (m->kind == CT_BASE) {
            unsigned int mask = (unsigned int)cap - 1u;
            unsigned int h = str_hash(m->base) & mask;
            for (;;) {
                if (!env->base_slots[h].key) {
                    env->base_slots[h].key = m->base;
                    env->base_slots[h].value = env->flat[i].class_id;
                    break;
                }
                if (strcmp(env->base_slots[h].key, m->base) == 0) break; /* first wins */
                h = (h + 1) & mask;
            }
        } else {
            nnon++;
        }
    }
    env->nnonbase = nnon;
    env->nonbase = (AliasMember *)arena_calloc(&env->arena, (size_t)(nnon > 0 ? nnon : 1), sizeof(AliasMember));
    int k = 0;
    for (int i = 0; i < env->nflat; i++) {
        if (env->flat[i].type->kind != CT_BASE) env->nonbase[k++] = env->flat[i];
    }

    /* hash set of integer-family base names */
    int icap = 256;
    env->int_slot_cap = icap;
    env->int_slots = (const char **)arena_calloc(&env->arena, (size_t)icap, sizeof(const char *));
    for (int i = 0; INTEGER_NAMES[i]; i++) {
        unsigned int mask = (unsigned int)icap - 1u;
        unsigned int h = str_hash(INTEGER_NAMES[i]) & mask;
        while (env->int_slots[h]) h = (h + 1) & mask;
        env->int_slots[h] = INTEGER_NAMES[i];
    }
    return true;
}

bool ctype_env_load_file(CTypeEnv *env, const char *path, char *err, size_t err_size) {
    size_t len = 0;
    char *text = json_read_file(path, &len);
    (void)len;
    if (!text) {
        if (err) snprintf(err, err_size, "aliases: cannot read %s", path);
        return false;
    }
    bool ok = ctype_env_load_json(env, text, err, err_size);
    free(text);
    return ok;
}

void ctype_env_free(CTypeEnv *env) {
    if (!env) return;
    arena_free(&env->arena);
    memset(env, 0, sizeof(*env));
}

char **ctype_env_type_names(const CTypeEnv *env, int *count_out) {
    int n = env ? env->nflat : 0;
    char **names = (char **)calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
    if (!names) abort();
    for (int i = 0; i < n; i++) {
        names[i] = (char *)malloc(strlen(env->flat[i].canon) + 1);
        if (!names[i]) abort();
        strcpy(names[i], env->flat[i].canon);
    }
    if (count_out) *count_out = n;
    return names;
}
