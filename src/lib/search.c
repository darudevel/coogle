#include "search.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const COOGLE_LIBS[COOGLE_NLIBS] = {
    "libc", "posix", "win32", "sdl", "raylib", "curl", "glfw"
};

static int ci_equal(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int coogle_lib_index(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < COOGLE_NLIBS; i++) {
        if (ci_equal(name, COOGLE_LIBS[i])) return i;
    }
    return -1;
}

static void lower_copy(const char *src, char *dst, size_t dst_size) {
    size_t i = 0;
    if (dst_size == 0) return;
    for (; src[i] && i + 1 < dst_size; i++) dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = '\0';
}

/* ---- since -> year -------------------------------------------------- */

static int year_from_4digits(const char *s) {
    for (const char *p = s; *p; p++) {
        if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) &&
            !isdigit((unsigned char)p[4])) {
            int y = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
            if (y >= 1980 && y <= 2100) return y;
        }
    }
    return 0;
}

int coogle_since_year(const char *since) {
    if (!since) return 0;
    char low[128];
    lower_copy(since, low, sizeof(low));

    /* C standard tokens */
    for (const char *p = low; *p; p++) {
        if (*p == 'c' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) &&
            !isalnum((unsigned char)p[3])) {
            int n = (p[1] - '0') * 10 + (p[2] - '0');
            switch (n) {
                case 89: return 1989;
                case 90: return 1990;
                case 94: case 95: return 1995;
                case 99: return 1999;
                case 11: return 2011;
                case 17: case 18: return 2017;
                case 23: return 2023;
                default: break;
            }
        }
        if (*p == 'c' && p[1] == '2' && (p[2] == 'x' || p[2] == 'y')) return 2026;
    }
    if (strstr(low, "ansi")) return 1989;
    if (strstr(low, "posix")) {
        int y = year_from_4digits(low);
        if (y) return y;
        if (strstr(low, "2024")) return 2024;
        return 2008;
    }
    if (strstr(low, "win32") || strstr(low, "windows")) return 1995;
    if (strstr(low, "sdl3")) return 2023;
    if (strstr(low, "sdl2")) return 2013;
    if (strstr(low, "raylib")) return 2023;
    if (strstr(low, "curl")) {
        if (strstr(low, "8.")) return 2023;
        if (strstr(low, "7.")) return 2019;
        return 2019;
    }
    if (strstr(low, "glfw")) {
        if (strstr(low, "3.4")) return 2024;
        if (strstr(low, "3.3")) return 2022;
        if (strstr(low, "3.2")) return 2016;
        if (strstr(low, "3.1")) return 2014;
        return 2024;
    }
    int y = year_from_4digits(low);
    if (y) return y;
    return 0;
}

/* ---- name tokens ---------------------------------------------------- */

static bool is_word_sep(char c) {
    return c == '_' || c == '-' || c == ' ' || c == '.' || c == '/' || c == ':' || c == '+';
}

void coogle_name_tokens(const char *name, char *out, size_t out_size) {
    if (out_size == 0) return;
    size_t o = 0;
    bool first = true;
    size_t n = name ? strlen(name) : 0;
    size_t i = 0;
    while (i < n) {
        while (i < n && is_word_sep(name[i])) i++;
        if (i >= n) break;
        /* scan one word */
        size_t start = i;
        size_t end = i + 1;
        while (end < n && !is_word_sep(name[end])) {
            unsigned char c = (unsigned char)name[end];
            unsigned char prev = (unsigned char)name[end - 1];
            unsigned char next = (end + 1 < n) ? (unsigned char)name[end + 1] : 0;
            if (isupper(c)) {
                if (islower(prev) || isdigit(prev)) break;
                if (isupper(prev) && islower(next)) break;
            }
            end++;
        }
        if (!first && o + 1 < out_size) out[o++] = ' ';
        for (size_t k = start; k < end && o + 1 < out_size; k++) {
            out[o++] = (char)tolower((unsigned char)name[k]);
        }
        first = false;
        i = end;
    }
    out[o] = '\0';
}

/* ---- query parsing -------------------------------------------------- */

static bool starts_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        s++;
        prefix++;
    }
    return true;
}

static uint32_t flag_bit(const char *name) {
    if (ci_equal(name, "alloc")) return COOGLE_F_ALLOC;
    if (ci_equal(name, "frees")) return COOGLE_F_FREES;
    if (ci_equal(name, "mutates")) return COOGLE_F_MUTATES;
    if (ci_equal(name, "static-buf")) return COOGLE_F_STATIC_BUF;
    if (ci_equal(name, "threadsafe") || ci_equal(name, "thread-safe")) return COOGLE_F_THREADSAFE;
    if (ci_equal(name, "reentrant")) return COOGLE_F_REENTRANT;
    if (ci_equal(name, "deprecated")) return COOGLE_F_DEPRECATED;
    if (ci_equal(name, "dangerous")) return COOGLE_F_DANGEROUS;
    if (ci_equal(name, "reviewed")) return COOGLE_F_REVIEWED;
    return 0;
}

static int parse_std_value(const char *s, int *year_out) {
    char low[64];
    lower_copy(s, low, sizeof(low));
    int op = 0; /* <= */
    char *v = low;
    if (v[0] == '<' && v[1] == '=') { op = 0; v += 2; }
    else if (v[0] == '<') { op = 1; v += 1; }
    else if (v[0] == '>' && v[1] == '=') { op = 2; v += 2; }
    else if (v[0] == '>') { op = 3; v += 1; }
    else if (v[0] == '=') { op = 4; v += 1; }
    else if (v[0] == '!' && v[1] == '=') { op = 4; v += 2; }
    while (*v == ' ') v++;
    int y = 0;
    if (ci_equal(v, "c89") || ci_equal(v, "ansi")) y = 1989;
    else if (ci_equal(v, "c90")) y = 1990;
    else if (ci_equal(v, "c94") || ci_equal(v, "c95")) y = 1995;
    else if (ci_equal(v, "c99")) y = 1999;
    else if (ci_equal(v, "c11")) y = 2011;
    else if (ci_equal(v, "c17") || ci_equal(v, "c18")) y = 2017;
    else if (ci_equal(v, "c23")) y = 2023;
    else if (ci_equal(v, "c2x") || ci_equal(v, "c2y")) y = 2026;
    else if (ci_equal(v, "posix") || ci_equal(v, "posix.1-2008") || ci_equal(v, "posix2008")) y = 2008;
    else if (ci_equal(v, "posix.1-2001") || ci_equal(v, "posix2001")) y = 2001;
    else if (ci_equal(v, "posix.1-2024") || ci_equal(v, "posix2024")) y = 2024;
    else {
        int digits = 0;
        for (const char *p = v; *p; p++) if (isdigit((unsigned char)*p)) digits++;
        if (digits == 4) y = atoi(v);
        else return -1;
    }
    if (y < 1980 || y > 2100) return -1;
    *year_out = y;
    return op;
}

static bool append_text(SearchQuery *q, const char *tok) {
    size_t cur = strlen(q->text);
    size_t tl = strlen(tok);
    if (cur + (cur ? 1 : 0) + tl + 1 > sizeof(q->text)) {
        snprintf(q->error, sizeof(q->error), "query too long");
        return false;
    }
    if (cur) q->text[cur++] = ' ';
    memcpy(q->text + cur, tok, tl + 1);
    return true;
}

bool search_query_parse(SearchQuery *q, const char *raw, const CTypeEnv *env) {
    memset(q, 0, sizeof(*q));
    arena_init(&q->arena, 4096);
    q->valid = false;
    if (!raw) raw = "";

    const char *p = raw;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t tl = (size_t)(p - start);
        if (tl >= 512) {
            snprintf(q->error, sizeof(q->error), "query token too long");
            search_query_free(q);
            return false;
        }
        char tok[512];
        memcpy(tok, start, tl);
        tok[tl] = '\0';

        bool is_filter = false;
        if ((tok[0] == '+' || tok[0] == '-') && isalpha((unsigned char)tok[1])) {
            int li = coogle_lib_index(tok + 1);
            if (li < 0) {
                snprintf(q->error, sizeof(q->error), "unknown library filter '%s'", tok);
                search_query_free(q);
                return false;
            }
            if (tok[0] == '+') {
                q->include_mask[li] = true;
                q->has_include = true;
            } else {
                q->exclude_mask[li] = true;
                q->has_exclude = true;
            }
            is_filter = true;
            q->has_filters = true;
        } else if (starts_ci(tok, "h:")) {
            const char *v = tok + 2;
            if (!*v) {
                snprintf(q->error, sizeof(q->error), "empty header filter");
                search_query_free(q);
                return false;
            }
            lower_copy(v, q->header, sizeof(q->header));
            q->has_header = true;
            is_filter = true;
            q->has_filters = true;
        } else if (starts_ci(tok, "std:")) {
            int year = 0;
            int op = parse_std_value(tok + 4, &year);
            if (op < 0) {
                snprintf(q->error, sizeof(q->error), "unknown standard version '%s'", tok + 4);
                search_query_free(q);
                return false;
            }
            q->std_op = op;
            q->std_year = year;
            q->has_std = true;
            is_filter = true;
            q->has_filters = true;
        } else if (starts_ci(tok, "is:") || starts_ci(tok, "not:")) {
            bool neg = starts_ci(tok, "not:");
            uint32_t bit = flag_bit(tok + (neg ? 4 : 3));
            if (!bit) {
                snprintf(q->error, sizeof(q->error), "unknown filter flag '%s'", tok + (neg ? 4 : 3));
                search_query_free(q);
                return false;
            }
            if (neg) q->forbid_flags |= bit;
            else q->require_flags |= bit;
            is_filter = true;
            q->has_filters = true;
        }
        if (!is_filter) {
            if (!append_text(q, tok)) {
                search_query_free(q);
                return false;
            }
        }
    }

    if (q->text[0] == '\0') {
        if (!q->has_filters) {
            snprintf(q->error, sizeof(q->error), "empty query");
            search_query_free(q);
            return false;
        }
        q->is_signature = false;
        q->lower[0] = '\0';
        q->valid = true;
        return true;
    }

    /* Classification */
    bool sig = false;
    for (const char *c = q->text; *c; c++) {
        if (*c == '(' || *c == ')' || *c == '*' || *c == ',') { sig = true; break; }
    }
    if (!sig && strstr(q->text, "->")) sig = true;
    if (!sig && env) {
        int ntypes = 0;
        char **names = ctype_env_type_names(env, &ntypes);
        if (cdecl_starts_with_known_type(q->text, (const char *const *)names, ntypes)) sig = true;
        for (int i = 0; i < ntypes; i++) free(names[i]);
        free(names);
    }
    q->is_signature = sig;

    if (sig) {
        CParser parser;
        parser.arena = &q->arena;
        parser.error = NULL;
        if (!cdecl_parse_query_signature(&parser, q->text, &q->sig)) {
            snprintf(q->error, sizeof(q->error), "%s", parser.error ? parser.error : "invalid signature query");
            search_query_free(q);
            return false;
        }
    } else {
        lower_copy(q->text, q->lower, sizeof(q->lower));
    }
    q->valid = true;
    return true;
}

void search_query_free(SearchQuery *q) {
    if (!q) return;
    arena_free(&q->arena);
    memset(&q->arena, 0, sizeof(q->arena));
    q->valid = false;
}

/* ---- signature scoring ---------------------------------------------- */

static int popcount32(unsigned int x) {
    int c = 0;
    while (x) { x &= x - 1; c++; }
    return c;
}

#define SIG_MAX_QUERY_PARAMS 32

int search_score_signature(const SearchEngine *eng, const CSignature *q, const CSignature *c) {
    int m = q->nparams, n = c->nparams;
    int diff = m - n;
    if (diff < 0) diff = -diff;
    if (diff > 2) return -1;
    if (n > 16 || m > SIG_MAX_QUERY_PARAMS) return -1;

    /* Return and variadic costs, plus the unavoidable arity penalty, give a
     * cheap lower bound that rejects clearly-too-expensive candidates before
     * touching the DP. */
    int ret_cost = 0;
    if (q->ret) {
        int rc = ctype_cost(&eng->env, q->ret, c->ret);
        if (rc == 4) rc = 6;        /* return same-family mismatch */
        else if (rc >= 9) rc = 10;  /* incompatible return type */
        ret_cost = rc;
    }
    int var_cost = (q->variadic != c->variadic) ? 6 : 0;
    if (ret_cost + var_cost + 6 * diff > COOGLE_MAX_COST) return -1;

    /* Precompute the query x candidate parameter cost matrix once. */
    int pc[SIG_MAX_QUERY_PARAMS][16];
    for (int i = 0; i < m; i++) {
        for (int j = 0; j < n; j++) {
            pc[i][j] = ctype_cost(&eng->env, q->params[i], c->params[j]);
        }
    }

    int states = 1 << n;
    const int INF = 1 << 28;
    int stack_dp[1024], stack_nd[1024];
    int *dp, *nd;
    bool heap_dp = false;
    if (states <= 1024) {
        dp = stack_dp;
        nd = stack_nd;
    } else {
        dp = (int *)malloc((size_t)states * sizeof(int));
        nd = (int *)malloc((size_t)states * sizeof(int));
        if (!dp || !nd) abort();
        heap_dp = true;
    }
    for (int i = 0; i < states; i++) dp[i] = INF;
    dp[0] = 0;
    for (int i = 0; i < m; i++) {
        for (int mask = 0; mask < states; mask++) nd[mask] = INF;
        const int *row = pc[i];
        for (int mask = 0; mask < states; mask++) {
            int base = dp[mask];
            if (base >= INF) continue;
            /* leave query parameter unmatched (missing param) */
            if (base + 6 < nd[mask]) nd[mask] = base + 6;
            for (int j = 0; j < n; j++) {
                if (mask & (1 << j)) continue;
                unsigned int above = (unsigned int)mask & ~((1u << (j + 1)) - 1u);
                int inv = popcount32(above);
                int nc = base + row[j] + 2 * inv;
                int nm = mask | (1 << j);
                if (nc < nd[nm]) nd[nm] = nc;
            }
        }
        int *tmp = dp; dp = nd; nd = tmp;
    }
    int best = INF;
    for (int mask = 0; mask < states; mask++) {
        if (dp[mask] >= INF) continue;
        int total = dp[mask] + 6 * (n - popcount32((unsigned int)mask));
        if (total < best) best = total;
    }
    if (heap_dp) {
        free(dp);
        free(nd);
    }
    if (best >= INF) return -1;
    int total = best + ret_cost + var_cost;
    if (total > COOGLE_MAX_COST) return -1;
    return total;
}

/* ---- name scoring ---------------------------------------------------- */

static bool ci_contains(const char *hay, const char *needle_lower) {
    size_t nl = strlen(needle_lower);
    if (nl == 0) return true;
    for (const char *h = hay; *h; h++) {
        size_t k = 0;
        while (k < nl && h[k] &&
               tolower((unsigned char)h[k]) == (unsigned char)needle_lower[k]) k++;
        if (k == nl) return true;
    }
    return false;
}

static int score_name(const CoogleDB *db, const SearchQuery *q, const DbEntry *e) {
    if (q->lower[0] == '\0') return 0;
    const char *name = db_str(db, e->name_off);
    const char *name_lower = db_str(db, e->name_lower_off);
    const char *ql = q->lower;
    size_t ql_len = strlen(ql);

    if (strcmp(q->text, name) == 0) return 0;
    if (strcmp(ql, name_lower) == 0) return 1;
    if (strncmp(name_lower, ql, ql_len) == 0) return 2;

    /* word-boundary match: query is a prefix of the concatenated word tokens
     * starting at a later word boundary (SDL_CreateWindow for createwin). */
    const char *toks = db_str(db, e->tokens_off);
    char key[512];
    int boundaries[64];
    int nb = 0, pos = 0;
    const char *tp = toks;
    while (*tp) {
        while (*tp == ' ') tp++;
        if (!*tp) break;
        if (pos > 0 && nb < 64) boundaries[nb++] = pos;
        while (*tp && *tp != ' ' && pos + 1 < (int)sizeof(key)) key[pos++] = *tp++;
    }
    key[pos] = '\0';
    for (int i = 0; i < nb; i++) {
        if (strncmp(key + boundaries[i], ql, ql_len) == 0) return 3;
    }

    if (strstr(name_lower, ql) != NULL) return 4;

    /* subsequence fuzzy */
    {
        const char *n = name_lower;
        bool all = true;
        for (const char *c = ql; *c; c++) {
            while (*n && *n != *c) n++;
            if (!*n) { all = false; break; }
            n++;
        }
        if (all && ql_len >= 2) return 5;
    }

    /* summary text match (low weight) */
    if (ql_len >= 2) {
        const char *summary = db_str(db, e->summary_off);
        if (ci_contains(summary, ql)) return 6;
    }
    return -1;
}

/* ---- engine ---------------------------------------------------------- */

bool search_engine_init(SearchEngine *eng, CoogleDB *db, char *err, size_t err_size) {
    memset(eng, 0, sizeof(*eng));
    eng->db = db;
    eng->nentries = (int)db->hdr.nentries;
    if (!ctype_env_load_json(&eng->env, db_aliases_text(db), err, err_size)) return false;
    arena_init(&eng->arena, 64 * 1024);
    eng->sigs = (CSignature *)calloc((size_t)(eng->nentries > 0 ? eng->nentries : 1), sizeof(CSignature));
    if (!eng->sigs) abort();
    CParser p;
    p.arena = &eng->arena;
    p.error = NULL;
    for (int i = 0; i < eng->nentries; i++) {
        const DbEntry *e = &db->entries[i];
        const char *norm = db_str(db, e->norm_sig_off);
        p.error = NULL;
        if (!cdecl_parse_c_signature(&p, norm, &eng->sigs[i])) {
            if (err) {
                snprintf(err, err_size, "entry %s: invalid normalized signature '%s' (%s)",
                         db_str(db, e->id_off), norm, p.error ? p.error : "parse error");
            }
            search_engine_free(eng);
            return false;
        }
    }
    return true;
}

void search_engine_free(SearchEngine *eng) {
    if (!eng) return;
    free(eng->sigs);
    arena_free(&eng->arena);
    ctype_env_free(&eng->env);
    memset(eng, 0, sizeof(*eng));
}

static bool passes_filters(const SearchEngine *eng, const SearchQuery *q, const DbEntry *e) {
    const CoogleDB *db = eng->db;
    if (e->lib_index >= COOGLE_NLIBS) return false;
    if (q->has_include && !q->include_mask[e->lib_index]) return false;
    if (q->exclude_mask[e->lib_index]) return false;
    if (q->has_header) {
        char hlow[160];
        lower_copy(db_str(db, e->header_off), hlow, sizeof(hlow));
        bool ok = false;
        if (strcmp(hlow, q->header) == 0) ok = true;
        const char *slash = strrchr(hlow, '/');
        if (!ok && slash && strcmp(slash + 1, q->header) == 0) ok = true;
        if (!ok) {
            size_t el = strlen(hlow), ql = strlen(q->header);
            if (el > ql && hlow[el - ql - 1] == '/' && strcmp(hlow + el - ql, q->header) == 0) ok = true;
        }
        if (!ok) return false;
    }
    if (q->has_std) {
        int y = coogle_since_year(db_str(db, e->since_off));
        if (!y) return false;
        bool ok = false;
        switch (q->std_op) {
            case 0: ok = y <= q->std_year; break;
            case 1: ok = y < q->std_year; break;
            case 2: ok = y >= q->std_year; break;
            case 3: ok = y > q->std_year; break;
            case 4: ok = y == q->std_year; break;
        }
        if (!ok) return false;
    }
    if ((e->flags & q->require_flags) != q->require_flags) return false;
    if ((e->flags & q->forbid_flags) != 0) return false;
    return true;
}

typedef struct {
    int idx;
    int cost;
    int unreviewed;
    uint32_t lib_index;
    uint32_t name_len;
    const char *id;
} Match;

static int cmp_match(const void *pa, const void *pb) {
    const Match *a = (const Match *)pa;
    const Match *b = (const Match *)pb;
    if (a->cost != b->cost) return a->cost < b->cost ? -1 : 1;
    if (a->unreviewed != b->unreviewed) return a->unreviewed < b->unreviewed ? -1 : 1;
    if (a->lib_index != b->lib_index) return a->lib_index < b->lib_index ? -1 : 1;
    if (a->name_len != b->name_len) return a->name_len < b->name_len ? -1 : 1;
    return strcmp(a->id, b->id);
}

int search_run(SearchEngine *eng, const char *raw_query, SearchHit *out, int max_out,
               char *err, size_t err_size) {
    SearchQuery q;
    if (!search_query_parse(&q, raw_query, &eng->env)) {
        if (err) snprintf(err, err_size, "%s", q.error[0] ? q.error : "invalid query");
        return -1;
    }
    int nentries = eng->nentries;
    Match *matches = (Match *)malloc((size_t)(nentries > 0 ? nentries : 1) * sizeof(Match));
    if (!matches) abort();
    int nm = 0;
    const CoogleDB *db = eng->db;
    for (int i = 0; i < nentries; i++) {
        const DbEntry *e = &db->entries[i];
        if (!passes_filters(eng, &q, e)) continue;
        int cost;
        if (q.is_signature) {
            cost = search_score_signature(eng, &q.sig, &eng->sigs[i]);
        } else {
            cost = score_name(db, &q, e);
        }
        if (cost < 0) continue;
        Match *m = &matches[nm++];
        m->idx = i;
        m->cost = cost;
        m->unreviewed = (e->flags & COOGLE_F_REVIEWED) ? 0 : 1;
        m->lib_index = e->lib_index;
        m->name_len = (uint32_t)strlen(db_str(db, e->name_off));
        m->id = db_str(db, e->id_off);
    }
    qsort(matches, (size_t)nm, sizeof(Match), cmp_match);
    int count = nm < max_out ? nm : max_out;
    if (count < 0) count = 0;
    for (int i = 0; i < count; i++) {
        out[i].entry_index = matches[i].idx;
        out[i].cost = matches[i].cost;
    }
    free(matches);
    search_query_free(&q);
    if (err && err_size) err[0] = '\0';
    return count;
}
