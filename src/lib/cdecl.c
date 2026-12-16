#include "cdecl.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Tokenizer                                                          */
/* ------------------------------------------------------------------ */

typedef enum {
    TK_EOF, TK_IDENT, TK_NUMBER, TK_STRING,
    TK_STAR, TK_LPAREN, TK_RPAREN, TK_LBRACKET, TK_RBRACKET,
    TK_COMMA, TK_SEMI, TK_ELLIPSIS, TK_OTHER
} TokKind;

typedef struct {
    TokKind kind;
    const char *start;
    int len;
} Tok;

typedef struct {
    Tok *items;
    int n, cap;
} TokVec;

static void tv_push(TokVec *v, Tok t) {
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 32;
        v->items = (Tok *)realloc(v->items, (size_t)v->cap * sizeof(Tok));
        if (!v->items) abort();
    }
    v->items[v->n++] = t;
}

static bool is_ident_start(char c) {
    return isalpha((unsigned char)c) || c == '_';
}
static bool is_ident_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

static void tokenize_raw(const char *s, TokVec *out) {
    const char *p = s;
    while (*p) {
        if (isspace((unsigned char)*p)) { p++; continue; }
        Tok t;
        t.start = p;
        t.len = 1;
        if (is_ident_start(*p)) {
            const char *q = p + 1;
            while (is_ident_char(*q)) q++;
            t.kind = TK_IDENT;
            t.len = (int)(q - p);
            tv_push(out, t);
            p = q;
            continue;
        }
        if (isdigit((unsigned char)*p)) {
            const char *q = p + 1;
            while (isalnum((unsigned char)*q) || *q == '.' || *q == '_') q++;
            t.kind = TK_NUMBER;
            t.len = (int)(q - p);
            tv_push(out, t);
            p = q;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            char quote = *p++;
            while (*p && *p != quote) {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            if (*p == quote) p++;
            t.kind = TK_STRING;
            t.len = (int)(p - t.start);
            tv_push(out, t);
            continue;
        }
        if (p[0] == '.' && p[1] == '.' && p[2] == '.') {
            t.kind = TK_ELLIPSIS;
            t.len = 3;
            tv_push(out, t);
            p += 3;
            continue;
        }
        switch (*p) {
            case '*': t.kind = TK_STAR; break;
            case '(': t.kind = TK_LPAREN; break;
            case ')': t.kind = TK_RPAREN; break;
            case '[': t.kind = TK_LBRACKET; break;
            case ']': t.kind = TK_RBRACKET; break;
            case ',': t.kind = TK_COMMA; break;
            case ';': t.kind = TK_SEMI; break;
            default: t.kind = TK_OTHER; break;
        }
        tv_push(out, t);
        p++;
    }
    Tok eof;
    eof.kind = TK_EOF;
    eof.start = p;
    eof.len = 0;
    tv_push(out, eof);
}

/* ------------------------------------------------------------------ */
/* Noise filtering (qualifiers, annotations, calling conventions)     */
/* ------------------------------------------------------------------ */

static bool tok_eq(const Tok *t, const char *s) {
    size_t n = strlen(s);
    return t->kind == TK_IDENT && (size_t)t->len == n && memcmp(t->start, s, n) == 0;
}

static bool is_exact_noise(const Tok *t) {
    static const char *const words[] = {
        /* qualifiers */
        "const", "volatile", "restrict", "__restrict", "__restrict__",
        "__const", "__const__", "__volatile", "__volatile__", "_Atomic",
        "_Nullable", "_Nonnull", "_Null_unspecified", "_Nullable_result",
        "__unaligned", "__ptr32", "__ptr64", "__w64", "__far", "__near",
        /* storage / function specifiers */
        "register", "auto", "static", "extern", "inline", "__inline",
        "__inline__", "_Noreturn", "__extension__", "_Thread_local", "__thread",
        "typedef", "__forceinline", "__cdecl", "__stdcall", "__fastcall",
        "__vectorcall", "__thiscall", "__clrcall", "_Pragma",
        /* calling conventions and linkage macros from target libraries */
        "WINAPI", "APIENTRY", "CALLBACK", "PASCAL", "CDECL", "STDCALL",
        "FASTCALL", "WINAPIV", "WINBASEAPI", "WINUSERAPI", "WINGDIAPI",
        "WINADVAPI", "WINCRYPTAPI", "WINCRYPT32API", "WINSCARDAPI", "WINMMAPI",
        "WINSPOOLAPI", "WINHTTPAPI", "WININETAPI", "NTAPI", "NTSYSAPI",
        "NTKERNELAPI", "DECLSPEC_IMPORT", "DECLSPEC_EXPORT", "DECLSPEC_NORETURN",
        "DECLSPEC_DEPRECATED", "DECLSPEC_NOVTABLE", "DECLSPEC_SELECTANY",
        "DECLSPEC_UUID", "STDAPI", "STDAPI_", "WSAAPI", "WSPAPI", "SNMPAPI",
        "SDLCALL", "SDLDECLSPEC", "SDLMAIN_DECLSPEC", "SDL_DECLSPEC",
        "RLAPI", "CURL_EXTERN", "CURL_EXTERN_DEPRECATED", "CURL_EXTERN_SYMBOL",
        "GLFWAPI", "GLAPI", "GLAPIENTRY", "APIENTRYP", "OSMESAAPI",
        "STDMETHODCALLTYPE", "STDMETHODIMP", "SYSCALL", "PASCAL",
        NULL
    };
    for (int i = 0; words[i]; i++) {
        if (tok_eq(t, words[i])) return true;
    }
    return false;
}

static bool is_paren_noise(const Tok *t) {
    static const char *const words[] = {
        "__attribute__", "__attribute", "__declspec", "__asm__", "__asm",
        "_Alignas", "DECLSPEC_ALIGN", "_Pragma", NULL
    };
    for (int i = 0; words[i]; i++) {
        if (tok_eq(t, words[i])) return true;
    }
    return false;
}

static bool is_sal_prefix(const char *s, int len) {
    static const char *const prefixes[] = {
        "_In", "_Out", "_Inout", "_Ret", "_Post", "_Pre", "_When", "_Success",
        "_Check", "_Must", "_Printf", "_Scanf", "_Use", "_Field", "_Frees",
        "_Analysis", "_Deref", "_COM", "_Always", "_At", "_Bound", "_Null",
        "_Not", "_Points", "_Valid", "_Readable", "_Writable", "_Interlocked",
        "_Acquires", "_Releases", "_Requires", "_Satisfies", "_Guarded",
        "_Enum", "_Reserved", "_Struct", "_IRQL", "_Kernel", "_User",
        "_Dispatch", "_Lock", "_Write", "_Read", NULL
    };
    if (len < 2 || s[0] != '_') return false;
    for (int i = 0; prefixes[i]; i++) {
        size_t pl = strlen(prefixes[i]);
        if ((size_t)len >= pl && memcmp(s, prefixes[i], pl) == 0) {
            /* avoid matching ordinary identifiers like _Integer, _OutValue:
             * SAL names start with the prefix followed by '_' or end. */
            if ((size_t)len == pl || s[pl] == '_') return true;
        }
    }
    return false;
}

static void filter_tokens(const TokVec *raw, TokVec *out) {
    int n = raw->n;
    for (int i = 0; i < n; i++) {
        Tok t = raw->items[i];
        if (t.kind == TK_EOF) break;
        if (t.kind == TK_IDENT) {
            if (is_paren_noise(&t)) {
                if (i + 1 < n && raw->items[i + 1].kind == TK_LPAREN) {
                    int depth = 0;
                    i++;
                    do {
                        TokKind k = raw->items[i].kind;
                        if (k == TK_LPAREN) depth++;
                        else if (k == TK_RPAREN) depth--;
                        i++;
                    } while (i < n && depth > 0 && raw->items[i].kind != TK_EOF);
                    i--;
                }
                continue;
            }
            if (is_exact_noise(&t)) continue;
            if (is_sal_prefix(t.start, t.len)) {
                if (i + 1 < n && raw->items[i + 1].kind == TK_LPAREN) {
                    int depth = 0;
                    i++;
                    do {
                        TokKind k = raw->items[i].kind;
                        if (k == TK_LPAREN) depth++;
                        else if (k == TK_RPAREN) depth--;
                        i++;
                    } while (i < n && depth > 0 && raw->items[i].kind != TK_EOF);
                    i--;
                }
                continue;
            }
        }
        tv_push(out, t);
    }
    Tok eof;
    eof.kind = TK_EOF;
    eof.start = raw->items[raw->n - 1].start;
    eof.len = 0;
    tv_push(out, eof);
}

/* ------------------------------------------------------------------ */
/* Parser state                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    const Tok *toks;
    int n;
    int pos;
    CParser *p;
} P;

static const Tok *cur(P *ps) { return &ps->toks[ps->pos < ps->n ? ps->pos : ps->n - 1]; }
static const Tok *peek(P *ps, int k) {
    int i = ps->pos + k;
    if (i >= ps->n) i = ps->n - 1;
    return &ps->toks[i];
}
static void advance(P *ps) { if (ps->pos < ps->n - 1) ps->pos++; }
static bool at(P *ps, TokKind k) { return cur(ps)->kind == k; }
static bool accept(P *ps, TokKind k) {
    if (at(ps, k)) { advance(ps); return true; }
    return false;
}

static bool fail(P *ps, const char *msg) {
    if (!ps->p->error) {
        const Tok *t = cur(ps);
        if (t->kind == TK_EOF)
            ps->p->error = arena_printf(ps->p->arena, "%s at end of input", msg);
        else
            ps->p->error = arena_printf(ps->p->arena, "%s near '%.*s'", msg,
                                        t->len > 24 ? 24 : t->len, t->start);
    }
    return false;
}

static CType *new_type(CParser *p, CTypeKind kind) {
    CType *t = (CType *)arena_alloc(p->arena, sizeof(CType));
    t->kind = kind;
    return t;
}

static CType *new_ptr(CParser *p, CType *inner) {
    CType *t = new_type(p, CT_PTR);
    t->inner = inner;
    return t;
}

/* ------------------------------------------------------------------ */
/* Declarator operations                                              */
/* ------------------------------------------------------------------ */

typedef enum { OP_PTR, OP_ARRAY, OP_FUNC } OpKind;

typedef struct {
    OpKind kind;
    CType **params;
    int nparams;
    bool variadic;
} Op;

typedef struct {
    Op *items;
    int n, cap;
} OpVec;

static void op_push(OpVec *v, Op op) {
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->items = (Op *)realloc(v->items, (size_t)v->cap * sizeof(Op));
        if (!v->items) abort();
    }
    v->items[v->n++] = op;
}

static bool parse_param_list(P *ps, CType ***out_params, int *out_n, bool *out_var);

static bool tok_is_builtin_word(const Tok *t) {
    static const char *const words[] = {
        "void", "char", "short", "int", "long", "float", "double",
        "signed", "unsigned", "_Bool", "bool", "_Complex", "_Imaginary",
        "__complex__", "__int128", "__int64", "__int32", "__int16", "__int8",
        "__signed", "__signed__", "__unsigned", "__unsigned__", NULL
    };
    for (int i = 0; words[i]; i++) if (tok_eq(t, words[i])) return true;
    return false;
}

static bool tok_is_struct_kw(const Tok *t) {
    return tok_eq(t, "struct") || tok_eq(t, "union") || tok_eq(t, "enum");
}

/* Skip a balanced (...) group; current token must be '('. */
static bool skip_balanced(P *ps, TokKind open, TokKind close) {
    if (!accept(ps, open)) return fail(ps, "expected opening bracket");
    int depth = 1;
    while (depth > 0) {
        if (at(ps, TK_EOF)) return fail(ps, "unterminated bracket group");
        if (at(ps, open)) depth++;
        else if (at(ps, close)) depth--;
        advance(ps);
    }
    return true;
}

static bool parse_declarator_ops(P *ps, OpVec *ops);

static bool parse_direct_and_suffixes(P *ps, OpVec *ops) {
    /* direct-declarator */
    if (at(ps, TK_IDENT) && !tok_is_builtin_word(cur(ps)) && !tok_is_struct_kw(cur(ps)) &&
        !tok_eq(cur(ps), "_")) {
        advance(ps); /* identifier (name) - ignored */
    } else if (at(ps, TK_LPAREN) && peek(ps, 1)->kind == TK_STAR) {
        advance(ps); /* ( */
        if (!parse_declarator_ops(ps, ops)) return false;
        if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after grouped declarator");
    } else if (at(ps, TK_LPAREN) && peek(ps, 1)->kind == TK_LPAREN) {
        /* Nested parenthesised abstract declarator, e.g. ((*)) */
        advance(ps);
        if (!parse_declarator_ops(ps, ops)) return false;
        if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after grouped declarator");
    }

    /* suffixes */
    for (;;) {
        if (at(ps, TK_LBRACKET)) {
            if (!skip_balanced(ps, TK_LBRACKET, TK_RBRACKET)) return false;
            Op op;
            memset(&op, 0, sizeof(op));
            op.kind = OP_ARRAY;
            op_push(ops, op);
        } else if (at(ps, TK_LPAREN)) {
            CType **params = NULL;
            int nparams = 0;
            bool variadic = false;
            if (!parse_param_list(ps, &params, &nparams, &variadic)) return false;
            Op op;
            memset(&op, 0, sizeof(op));
            op.kind = OP_FUNC;
            op.params = params;
            op.nparams = nparams;
            op.variadic = variadic;
            op_push(ops, op);
        } else {
            break;
        }
    }
    return true;
}

static bool parse_declarator_ops(P *ps, OpVec *ops) {
    int stars = 0;
    while (accept(ps, TK_STAR)) stars++;
    if (!parse_direct_and_suffixes(ps, ops)) return false;
    for (int i = 0; i < stars; i++) {
        Op op;
        memset(&op, 0, sizeof(op));
        op.kind = OP_PTR;
        op_push(ops, op);
    }
    return true;
}

static CType *fold_ops(CParser *p, CType *base, const OpVec *ops) {
    CType *ty = base;
    for (int i = ops->n - 1; i >= 0; i--) {
        const Op *op = &ops->items[i];
        if (op->kind == OP_PTR) {
            ty = new_ptr(p, ty);
        } else if (op->kind == OP_ARRAY) {
            ty = new_ptr(p, ty); /* T[] / T[n] normalized to T * */
        } else {
            CType *f = new_type(p, CT_FUNC);
            f->inner = ty;
            f->params = op->params;
            f->nparams = op->nparams;
            f->variadic = op->variadic;
            ty = f;
        }
    }
    return ty;
}

/* ------------------------------------------------------------------ */
/* Base specifiers                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int nvoid, nchar, nshort, nint, nlong, nfloat, ndouble;
    int nbool, ncomplex, nsigned, nunsigned;
    int nint128, nint64, nint32, nint16, nint8;
    const char *named;
    bool wildcard;
    bool any;
} BaseSpec;

static bool parse_base_specifiers(P *ps, BaseSpec *b) {
    memset(b, 0, sizeof(*b));
    for (;;) {
        const Tok *t = cur(ps);
        if (t->kind != TK_IDENT) break;
        if (tok_is_struct_kw(t)) {
            if (b->any) break;
            const Tok *name = peek(ps, 1);
            if (name->kind != TK_IDENT) {
                advance(ps);
                return fail(ps, "expected tag name after struct/union/enum");
            }
            b->named = arena_printf(ps->p->arena, "%.*s %.*s",
                                    t->len, t->start, name->len, name->start);
            b->any = true;
            advance(ps);
            advance(ps);
            break;
        }
        if (tok_is_builtin_word(t)) {
            if (b->named) break;
            if (tok_eq(t, "void")) b->nvoid++;
            else if (tok_eq(t, "char")) b->nchar++;
            else if (tok_eq(t, "short")) b->nshort++;
            else if (tok_eq(t, "int")) b->nint++;
            else if (tok_eq(t, "long")) b->nlong++;
            else if (tok_eq(t, "float")) b->nfloat++;
            else if (tok_eq(t, "double")) b->ndouble++;
            else if (tok_eq(t, "_Bool") || tok_eq(t, "bool")) b->nbool++;
            else if (tok_eq(t, "_Complex") || tok_eq(t, "__complex__") || tok_eq(t, "_Imaginary")) b->ncomplex++;
            else if (tok_eq(t, "signed") || tok_eq(t, "__signed") || tok_eq(t, "__signed__")) b->nsigned++;
            else if (tok_eq(t, "unsigned") || tok_eq(t, "__unsigned") || tok_eq(t, "__unsigned__")) b->nunsigned++;
            else if (tok_eq(t, "__int128")) b->nint128++;
            else if (tok_eq(t, "__int64")) b->nint64++;
            else if (tok_eq(t, "__int32")) b->nint32++;
            else if (tok_eq(t, "__int16")) b->nint16++;
            else if (tok_eq(t, "__int8")) b->nint8++;
            b->any = true;
            advance(ps);
            continue;
        }
        if (tok_eq(t, "_")) {
            if (!b->any) {
                b->wildcard = true;
                b->any = true;
                advance(ps);
            }
            break;
        }
        /* Ordinary identifier: typedef name (or parameter name if we already
         * have a type). */
        if (!b->any) {
            b->named = arena_strndup(ps->p->arena, t->start, (size_t)t->len);
            b->any = true;
            advance(ps);
        }
        break;
    }
    if (!b->any) return fail(ps, "expected a type");
    return true;
}

static CType *make_base(CParser *p, const BaseSpec *b) {
    if (b->wildcard) return new_type(p, CT_WILDCARD);
    const char *name = b->named;
    if (!name) {
        const char *base = NULL;
        if (b->nvoid) base = "void";
        else if (b->nbool) base = "bool";
        else if (b->nfloat) base = b->ncomplex ? "float _Complex" : "float";
        else if (b->ndouble) {
            if (b->nlong) base = b->ncomplex ? "long double _Complex" : "long double";
            else base = b->ncomplex ? "double _Complex" : "double";
        } else if (b->nchar) {
            if (b->nunsigned) base = "unsigned char";
            else if (b->nsigned) base = "signed char";
            else base = "char";
        } else if (b->nshort) {
            base = b->nunsigned ? "unsigned short" : "short";
        } else if (b->nlong >= 2 || b->nint64) {
            base = b->nunsigned ? "unsigned long long" : "long long";
        } else if (b->nlong == 1) {
            base = b->nunsigned ? "unsigned long" : "long";
        } else if (b->nint128) {
            base = b->nunsigned ? "unsigned __int128" : "__int128";
        } else if (b->nint16) {
            base = b->nunsigned ? "unsigned short" : "short";
        } else if (b->nint8) {
            base = b->nunsigned ? "unsigned char" : "signed char";
        } else if (b->nint || b->nsigned || b->nunsigned || b->nint32) {
            if (b->nunsigned) base = "unsigned int";
            else base = "int";
        }
        if (!base) base = "int";
        name = base;
    }
    CType *t = new_type(p, CT_BASE);
    t->base = name;
    return t;
}

/* Parse one declaration (base specifiers + declarator) into a type. */
static bool parse_one_decl(P *ps, CType **out) {
    BaseSpec b;
    if (!parse_base_specifiers(ps, &b)) return false;
    CType *base = make_base(ps->p, &b);
    OpVec ops;
    memset(&ops, 0, sizeof(ops));
    if (!parse_declarator_ops(ps, &ops)) {
        free(ops.items);
        return false;
    }
    *out = fold_ops(ps->p, base, &ops);
    free(ops.items);
    return true;
}

static bool parse_param_list(P *ps, CType ***out_params, int *out_n, bool *out_var) {
    if (!accept(ps, TK_LPAREN)) return fail(ps, "expected '('");
    *out_params = NULL;
    *out_n = 0;
    *out_var = false;

    if (accept(ps, TK_RPAREN)) return true;

    /* (void) means no parameters */
    if (tok_eq(cur(ps), "void") && peek(ps, 1)->kind == TK_RPAREN) {
        advance(ps);
        advance(ps);
        return true;
    }
    if (at(ps, TK_ELLIPSIS)) {
        /* (..., x) is not valid C, but tolerate a leading ... */
        advance(ps);
        *out_var = true;
        if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after '...'");
        return true;
    }

    CType **params = NULL;
    int n = 0, cap = 0;
    Arena *ar = ps->p->arena;
    for (;;) {
        if (at(ps, TK_ELLIPSIS)) {
            advance(ps);
            *out_var = true;
            break;
        }
        CType *ty = NULL;
        if (!parse_one_decl(ps, &ty)) {
            return false;
        }
        /* Parameter of function type decays to pointer to function. */
        if (ty->kind == CT_FUNC) ty = new_ptr(ps->p, ty);
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            CType **tmp = (CType **)arena_alloc(ar, (size_t)cap * sizeof(CType *));
            if (params) memcpy(tmp, params, (size_t)n * sizeof(CType *));
            params = tmp;
        }
        params[n++] = ty;

        if (accept(ps, TK_COMMA)) continue;
        break;
    }
    if (!accept(ps, TK_RPAREN)) {
        return fail(ps, "expected ')' after parameter list");
    }
    /* Single unnamed (void) already handled; also normalize "void" params. */
    *out_params = params;
    *out_n = n;
    return true;
}

/* ------------------------------------------------------------------ */
/* Public parse entry points                                          */
/* ------------------------------------------------------------------ */

static bool tokenize_filtered(CParser *p, const char *text, Tok **out_toks, int *out_n) {
    TokVec raw, filt;
    memset(&raw, 0, sizeof(raw));
    memset(&filt, 0, sizeof(filt));
    tokenize_raw(text ? text : "", &raw);
    filter_tokens(&raw, &filt);
    Tok *copy = (Tok *)arena_alloc(p->arena, (size_t)filt.n * sizeof(Tok));
    memcpy(copy, filt.items, (size_t)filt.n * sizeof(Tok));
    *out_toks = copy;
    *out_n = filt.n;
    free(raw.items);
    free(filt.items);
    return true;
}

bool cdecl_parse_type(CParser *p, const char *text, CType **out) {
    p->error = NULL;
    *out = NULL;
    Tok *toks;
    int n;
    tokenize_filtered(p, text, &toks, &n);
    P ps = { toks, n, 0, p };
    CType *ty = NULL;
    if (!parse_one_decl(&ps, &ty)) return false;
    /* tolerate a trailing array/attribute/semicolon/extra declarators */
    *out = ty;
    return true;
}

bool cdecl_parse_decl(CParser *p, const char *text, CType **out) {
    return cdecl_parse_type(p, text, out);
}

bool cdecl_parse_c_signature(CParser *p, const char *text, CSignature *out) {
    memset(out, 0, sizeof(*out));
    CType *ty = NULL;
    if (!cdecl_parse_type(p, text, &ty)) return false;
    if (ty->kind != CT_FUNC) {
        p->error = arena_strdup(p->arena, "declaration is not a function type");
        return false;
    }
    out->ret = ty->inner;
    out->params = ty->params;
    out->nparams = ty->nparams;
    out->variadic = ty->variadic;
    return true;
}

bool cdecl_parse_query_signature(CParser *p, const char *text, CSignature *out) {
    memset(out, 0, sizeof(*out));
    p->error = NULL;

    /* Trim */
    const char *s = text;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    if (len == 0) {
        p->error = arena_strdup(p->arena, "empty signature query");
        return false;
    }
    char *trimmed = arena_strndup(p->arena, s, len);

    /* 1. Hoogle style: top-level "->" separators. */
    int depth = 0;
    int arrow_pos[64];
    int n_arrows = 0;
    for (size_t i = 0; i + 1 < len; i++) {
        char c = trimmed[i];
        if (c == '(' || c == '[') depth++;
        else if (c == ')' || c == ']') { if (depth > 0) depth--; }
        else if (c == '-' && trimmed[i + 1] == '>' && depth == 0) {
            if (n_arrows < 64) arrow_pos[n_arrows++] = (int)i;
            i++;
        }
    }
    if (n_arrows > 0) {
        if (n_arrows > 30) {
            p->error = arena_strdup(p->arena, "too many '->' in signature query");
            return false;
        }
        const char **seg = (const char **)arena_alloc(p->arena, (size_t)(n_arrows + 1) * sizeof(char *));
        int nseg = 0;
        int prev = 0;
        for (int i = 0; i < n_arrows; i++) {
            seg[nseg++] = arena_strndup(p->arena, trimmed + prev, (size_t)(arrow_pos[i] - prev));
            prev = arrow_pos[i] + 2;
        }
        seg[nseg++] = arena_strdup(p->arena, trimmed + prev);

        CType **params = (CType **)arena_alloc(p->arena, (size_t)(nseg - 1 > 0 ? nseg - 1 : 1) * sizeof(CType *));
        for (int i = 0; i < nseg - 1; i++) {
            char *part = arena_strdup(p->arena, seg[i]);
            /* trim part */
            char *a = part;
            while (*a && isspace((unsigned char)*a)) a++;
            size_t pl = strlen(a);
            while (pl > 0 && isspace((unsigned char)a[pl - 1])) a[--pl] = '\0';
            if (pl == 0) {
                p->error = arena_strdup(p->arena, "empty type segment in '->' query");
                return false;
            }
            CType *t = NULL;
            if (!cdecl_parse_type(p, a, &t)) return false;
            if (t->kind == CT_FUNC) t = new_ptr(p, t);
            params[i] = t;
        }
        char *last = arena_strdup(p->arena, seg[nseg - 1]);
        char *a = last;
        while (*a && isspace((unsigned char)*a)) a++;
        size_t pl = strlen(a);
        while (pl > 0 && isspace((unsigned char)a[pl - 1])) a[--pl] = '\0';
        if (pl == 0) {
            p->error = arena_strdup(p->arena, "empty return type in '->' query");
            return false;
        }
        CType *ret = NULL;
        if (!cdecl_parse_type(p, a, &ret)) return false;
        out->ret = (ret->kind == CT_FUNC) ? new_ptr(p, ret) : ret;
        out->params = params;
        out->nparams = nseg - 1;
        out->variadic = false;
        return true;
    }

    /* 2. C style with omitted return type: "(char *, char *)" */
    if (trimmed[0] == '(') {
        int d = 0;
        int close_at = -1;
        for (size_t i = 0; i < len; i++) {
            if (trimmed[i] == '(') d++;
            else if (trimmed[i] == ')') {
                d--;
                if (d == 0) { close_at = (int)i; break; }
            }
        }
        if (close_at == (int)len - 1) {
            char *fake = arena_printf(p->arena, "void %s", trimmed);
            CType *ty = NULL;
            if (!cdecl_parse_type(p, fake, &ty)) return false;
            if (ty->kind != CT_FUNC) {
                p->error = arena_strdup(p->arena, "invalid parameter list");
                return false;
            }
            out->ret = NULL;
            out->params = ty->params;
            out->nparams = ty->nparams;
            out->variadic = ty->variadic;
            return true;
        }
    }

    /* 3. C style declaration or lone type. */
    CType *ty = NULL;
    if (!cdecl_parse_type(p, trimmed, &ty)) return false;
    if (ty->kind == CT_FUNC) {
        out->ret = ty->inner;
        out->params = ty->params;
        out->nparams = ty->nparams;
        out->variadic = ty->variadic;
    } else {
        out->ret = ty;
        out->params = NULL;
        out->nparams = 0;
        out->variadic = false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Canonical formatting                                               */
/* ------------------------------------------------------------------ */

static char *fmt_type(CParser *p, const CType *t, const char *decl) {
    Arena *a = p->arena;
    switch (t->kind) {
        case CT_BASE:
            if (!decl || !decl[0]) return arena_strdup(a, t->base);
            return arena_printf(a, "%s %s", t->base, decl);
        case CT_WILDCARD:
            if (!decl || !decl[0]) return arena_strdup(a, "_");
            return arena_printf(a, "_%s", decl);
        case CT_PTR: {
            char *nd = arena_printf(a, "*%s", decl ? decl : "");
            if (t->inner->kind == CT_FUNC) {
                nd = arena_printf(a, "(%s)", nd);
            }
            return fmt_type(p, t->inner, nd);
        }
        case CT_FUNC: {
            /* Build parameter list */
            char *plist = arena_strdup(a, "");
            for (int i = 0; i < t->nparams; i++) {
                char *ps = fmt_type(p, t->params[i], "");
                if (i == 0) plist = arena_printf(a, "%s", ps);
                else plist = arena_printf(a, "%s, %s", plist, ps);
            }
            if (t->variadic) {
                if (t->nparams == 0) plist = arena_strdup(a, "...");
                else plist = arena_printf(a, "%s, ...", plist);
            }
            char *nd = arena_printf(a, "%s(%s)", decl ? decl : "", plist);
            return fmt_type(p, t->inner, nd);
        }
    }
    return arena_strdup(a, "?");
}

char *ctype_canon(CParser *p, const CType *t) {
    return fmt_type(p, t, "");
}

char *csig_canon(CParser *p, const CSignature *sig) {
    Arena *a = p->arena;
    if (sig->ret) {
        /* Format as an abstract function declarator so that pointer-to-function
         * return types stay valid C ("void (*(int))(int)"). */
        CType f = {0};
        f.kind = CT_FUNC;
        f.inner = sig->ret;
        f.params = sig->params;
        f.nparams = sig->nparams;
        f.variadic = sig->variadic;
        return fmt_type(p, &f, "");
    }
    char *ps = arena_strdup(a, "");
    for (int i = 0; i < sig->nparams; i++) {
        char *one = ctype_canon(p, sig->params[i]);
        if (i == 0) ps = arena_printf(a, "%s", one);
        else ps = arena_printf(a, "%s, %s", ps, one);
    }
    if (sig->variadic) {
        if (sig->nparams == 0) ps = arena_strdup(a, "...");
        else ps = arena_printf(a, "%s, ...", ps);
    }
    return arena_printf(a, "?(%s)", ps);
}

/* ------------------------------------------------------------------ */
/* Query classification helper                                        */
/* ------------------------------------------------------------------ */

bool cdecl_starts_with_known_type(const char *text, const char *const *extra, int nextra) {
    while (*text && isspace((unsigned char)*text)) text++;
    if (!is_ident_start(*text)) return false;
    const char *q = text;
    while (is_ident_char(*q)) q++;
    size_t len = (size_t)(q - text);
    static const char *const known[] = {
        "void", "char", "short", "int", "long", "float", "double", "signed",
        "unsigned", "_Bool", "bool", "_Complex", "struct", "union", "enum",
        "size_t", "ssize_t", "ptrdiff_t", "wchar_t", "FILE", "time_t", "off_t",
        "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t",
        "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "intmax_t", "uintmax_t",
        "DWORD", "WORD", "BYTE", "BOOL", "HANDLE", "HWND", "HMODULE", "HINSTANCE",
        "LPCSTR", "LPSTR", "LPCWSTR", "LPWSTR", "UINT", "INT", "LONG", "ULONG",
        "SIZE_T", "DWORD_PTR", "SDL_Window", "SDL_bool", "Texture2D", "CURL",
        "GLFWwindow", "CURLcode", "va_list", "DWORD64", "ULONG_PTR", "LPVOID",
        "LPCVOID", "HRESULT", "LRESULT", "WPARAM", "LPARAM", NULL
    };
    for (int i = 0; known[i]; i++) {
        size_t kl = strlen(known[i]);
        if (kl == len && memcmp(known[i], text, len) == 0) return true;
    }
    for (int i = 0; i < nextra; i++) {
        if (!extra[i]) continue;
        size_t kl = strlen(extra[i]);
        if (kl == len && memcmp(extra[i], text, len) == 0) return true;
    }
    return false;
}
