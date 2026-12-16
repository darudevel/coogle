/* cdecl.js - C declaration and query parser for Coogle (JS port of src/lib/cdecl.c).
 *
 * Classic script (no ES modules). Attaches its API to window.Coogle (or
 * globalThis.Coogle under Node). The structure mirrors src/lib/cdecl.c
 * function by function so the two implementations are easy to compare.
 *
 * CType AST nodes:
 *   { kind: CT_BASE, base: "char" }
 *   { kind: CT_PTR, inner: CType }
 *   { kind: CT_FUNC, inner: CType (return type), params: [CType], nparams, variadic }
 *   { kind: CT_WILDCARD }
 * CSignature:
 *   { ret: CType|null, params: [CType], nparams, variadic }
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};

    /* ------------------------------------------------------------------ */
    /* Tokenizer                                                          */
    /* ------------------------------------------------------------------ */

    var TK_EOF = 0, TK_IDENT = 1, TK_NUMBER = 2, TK_STRING = 3,
        TK_STAR = 4, TK_LPAREN = 5, TK_RPAREN = 6, TK_LBRACKET = 7, TK_RBRACKET = 8,
        TK_COMMA = 9, TK_SEMI = 10, TK_ELLIPSIS = 11, TK_OTHER = 12;

    var CT_BASE = 0, CT_PTR = 1, CT_FUNC = 2, CT_WILDCARD = 3;

    /* C-locale ASCII character classes (mirror <ctype.h> in the "C" locale). */
    function is_alpha(c) {
        return (c >= 65 && c <= 90) || (c >= 97 && c <= 122);
    }
    function is_digit(c) {
        return c >= 48 && c <= 57;
    }
    function is_alnum(c) {
        return is_alpha(c) || is_digit(c);
    }
    function is_space(c) {
        return c === 32 || (c >= 9 && c <= 13);
    }
    function is_ident_start(ch) {
        return ch !== '' && (is_alpha(ch.charCodeAt(0)) || ch === '_');
    }
    function is_ident_char(ch) {
        return ch !== '' && (is_alnum(ch.charCodeAt(0)) || ch === '_');
    }

    /* tokenize_raw */
    function tokenize_raw(s) {
        var out = [];
        var p = 0;
        var n = s.length;
        while (p < n) {
            var ch = s[p];
            var cc = s.charCodeAt(p);
            if (is_space(cc)) { p++; continue; }
            var start = p, len = 1, kind;

            if (is_ident_start(ch)) {
                var q = p + 1;
                while (q < n && is_ident_char(s[q])) q++;
                len = q - p;
                out.push({ kind: TK_IDENT, text: s.slice(start, q), len: len });
                p = q;
                continue;
            }
            if (is_digit(cc)) {
                var qn = p + 1;
                while (qn < n && (is_alnum(s.charCodeAt(qn)) || s[qn] === '.' || s[qn] === '_')) qn++;
                out.push({ kind: TK_NUMBER, text: s.slice(start, qn), len: qn - start });
                p = qn;
                continue;
            }
            if (ch === '"' || ch === "'") {
                var quote = ch;
                p++;
                while (p < n && s[p] !== quote) {
                    if (s[p] === '\\' && p + 1 < n) p++;
                    p++;
                }
                if (p < n && s[p] === quote) p++;
                out.push({ kind: TK_STRING, text: s.slice(start, p), len: p - start });
                continue;
            }
            if (ch === '.' && s[p + 1] === '.' && s[p + 2] === '.') {
                out.push({ kind: TK_ELLIPSIS, text: '...', len: 3 });
                p += 3;
                continue;
            }
            switch (ch) {
                case '*': kind = TK_STAR; break;
                case '(': kind = TK_LPAREN; break;
                case ')': kind = TK_RPAREN; break;
                case '[': kind = TK_LBRACKET; break;
                case ']': kind = TK_RBRACKET; break;
                case ',': kind = TK_COMMA; break;
                case ';': kind = TK_SEMI; break;
                default: kind = TK_OTHER; break;
            }
            out.push({ kind: kind, text: ch, len: 1 });
            p++;
        }
        out.push({ kind: TK_EOF, text: '', len: 0 });
        return out;
    }

    /* ------------------------------------------------------------------ */
    /* Noise filtering (qualifiers, annotations, calling conventions)     */
    /* ------------------------------------------------------------------ */

    /* tok_eq */
    function tok_eq(t, s) {
        return t.kind === TK_IDENT && t.text === s;
    }

    var EXACT_NOISE = [
        /* qualifiers */
        'const', 'volatile', 'restrict', '__restrict', '__restrict__',
        '__const', '__const__', '__volatile', '__volatile__', '_Atomic',
        '_Nullable', '_Nonnull', '_Null_unspecified', '_Nullable_result',
        '__unaligned', '__ptr32', '__ptr64', '__w64', '__far', '__near',
        /* storage / function specifiers */
        'register', 'auto', 'static', 'extern', 'inline', '__inline',
        '__inline__', '_Noreturn', '__extension__', '_Thread_local', '__thread',
        'typedef', '__forceinline', '__cdecl', '__stdcall', '__fastcall',
        '__vectorcall', '__thiscall', '__clrcall', '_Pragma',
        /* calling conventions and linkage macros from target libraries */
        'WINAPI', 'APIENTRY', 'CALLBACK', 'PASCAL', 'CDECL', 'STDCALL',
        'FASTCALL', 'WINAPIV', 'WINBASEAPI', 'WINUSERAPI', 'WINGDIAPI',
        'WINADVAPI', 'WINCRYPTAPI', 'WINCRYPT32API', 'WINSCARDAPI', 'WINMMAPI',
        'WINSPOOLAPI', 'WINHTTPAPI', 'WININETAPI', 'NTAPI', 'NTSYSAPI',
        'NTKERNELAPI', 'DECLSPEC_IMPORT', 'DECLSPEC_EXPORT', 'DECLSPEC_NORETURN',
        'DECLSPEC_DEPRECATED', 'DECLSPEC_NOVTABLE', 'DECLSPEC_SELECTANY',
        'DECLSPEC_UUID', 'STDAPI', 'STDAPI_', 'WSAAPI', 'WSPAPI', 'SNMPAPI',
        'SDLCALL', 'SDLDECLSPEC', 'SDLMAIN_DECLSPEC', 'SDL_DECLSPEC',
        'RLAPI', 'CURL_EXTERN', 'CURL_EXTERN_DEPRECATED', 'CURL_EXTERN_SYMBOL',
        'GLFWAPI', 'GLAPI', 'GLAPIENTRY', 'APIENTRYP', 'OSMESAAPI',
        'STDMETHODCALLTYPE', 'STDMETHODIMP', 'SYSCALL', 'PASCAL'
    ];
    var PAREN_NOISE = [
        '__attribute__', '__attribute', '__declspec', '__asm__', '__asm',
        '_Alignas', 'DECLSPEC_ALIGN', '_Pragma'
    ];
    var SAL_PREFIXES = [
        '_In', '_Out', '_Inout', '_Ret', '_Post', '_Pre', '_When', '_Success',
        '_Check', '_Must', '_Printf', '_Scanf', '_Use', '_Field', '_Frees',
        '_Analysis', '_Deref', '_COM', '_Always', '_At', '_Bound', '_Null',
        '_Not', '_Points', '_Valid', '_Readable', '_Writable', '_Interlocked',
        '_Acquires', '_Releases', '_Requires', '_Satisfies', '_Guarded',
        '_Enum', '_Reserved', '_Struct', '_IRQL', '_Kernel', '_User',
        '_Dispatch', '_Lock', '_Write', '_Read'
    ];

    /* is_exact_noise */
    function is_exact_noise(t) {
        return EXACT_NOISE.indexOf(t.text) !== -1;
    }

    /* is_paren_noise */
    function is_paren_noise(t) {
        return PAREN_NOISE.indexOf(t.text) !== -1;
    }

    /* is_sal_prefix */
    function is_sal_prefix(s) {
        if (s.length < 2 || s[0] !== '_') return false;
        for (var i = 0; i < SAL_PREFIXES.length; i++) {
            var pl = SAL_PREFIXES[i].length;
            if (s.length >= pl && s.slice(0, pl) === SAL_PREFIXES[i]) {
                /* avoid matching ordinary identifiers like _Integer, _OutValue:
                 * SAL names start with the prefix followed by '_' or end. */
                if (s.length === pl || s[pl] === '_') return true;
            }
        }
        return false;
    }

    /* filter_tokens */
    function filter_tokens(raw) {
        var out = [];
        var n = raw.length;
        for (var i = 0; i < n; i++) {
            var t = raw[i];
            if (t.kind === TK_EOF) break;
            if (t.kind === TK_IDENT) {
                if (is_paren_noise(t)) {
                    if (i + 1 < n && raw[i + 1].kind === TK_LPAREN) {
                        var depth = 0;
                        i++;
                        do {
                            var k = raw[i].kind;
                            if (k === TK_LPAREN) depth++;
                            else if (k === TK_RPAREN) depth--;
                            i++;
                        } while (i < n && depth > 0 && raw[i].kind !== TK_EOF);
                        i--;
                    }
                    continue;
                }
                if (is_exact_noise(t)) continue;
                if (is_sal_prefix(t.text)) {
                    if (i + 1 < n && raw[i + 1].kind === TK_LPAREN) {
                        var depth2 = 0;
                        i++;
                        do {
                            var k2 = raw[i].kind;
                            if (k2 === TK_LPAREN) depth2++;
                            else if (k2 === TK_RPAREN) depth2--;
                            i++;
                        } while (i < n && depth2 > 0 && raw[i].kind !== TK_EOF);
                        i--;
                    }
                    continue;
                }
            }
            out.push(t);
        }
        out.push({ kind: TK_EOF, text: '', len: 0 });
        return out;
    }

    /* ------------------------------------------------------------------ */
    /* Parser state                                                       */
    /* ------------------------------------------------------------------ */

    /* P: { toks, n, pos, p }  where p = { error } is the CParser */
    function cur(ps) { return ps.toks[ps.pos < ps.n ? ps.pos : ps.n - 1]; }
    function peek(ps, k) {
        var i = ps.pos + k;
        if (i >= ps.n) i = ps.n - 1;
        return ps.toks[i];
    }
    function advance(ps) { if (ps.pos < ps.n - 1) ps.pos++; }
    function at(ps, k) { return cur(ps).kind === k; }
    function accept(ps, k) {
        if (at(ps, k)) { advance(ps); return true; }
        return false;
    }

    /* fail */
    function fail(ps, msg) {
        if (!ps.p.error) {
            var t = cur(ps);
            if (t.kind === TK_EOF) {
                ps.p.error = msg + ' at end of input';
            } else {
                ps.p.error = msg + " near '" + t.text.slice(0, t.len > 24 ? 24 : t.len) + "'";
            }
        }
        return false;
    }

    /* new_type */
    function new_type(kind) {
        return { kind: kind, base: null, inner: null, params: null, nparams: 0, variadic: false };
    }

    /* new_ptr */
    function new_ptr(inner) {
        var t = new_type(CT_PTR);
        t.inner = inner;
        return t;
    }

    /* ------------------------------------------------------------------ */
    /* Declarator operations                                              */
    /* ------------------------------------------------------------------ */

    var OP_PTR = 0, OP_ARRAY = 1, OP_FUNC = 2;

    var BUILTIN_WORDS = [
        'void', 'char', 'short', 'int', 'long', 'float', 'double',
        'signed', 'unsigned', '_Bool', 'bool', '_Complex', '_Imaginary',
        '__complex__', '__int128', '__int64', '__int32', '__int16', '__int8',
        '__signed', '__signed__', '__unsigned', '__unsigned__'
    ];

    /* tok_is_builtin_word */
    function tok_is_builtin_word(t) {
        return t.kind === TK_IDENT && BUILTIN_WORDS.indexOf(t.text) !== -1;
    }

    /* tok_is_struct_kw */
    function tok_is_struct_kw(t) {
        return tok_eq(t, 'struct') || tok_eq(t, 'union') || tok_eq(t, 'enum');
    }

    /* skip_balanced - current token must be the opening bracket. */
    function skip_balanced(ps, open, close) {
        if (!accept(ps, open)) return fail(ps, 'expected opening bracket');
        var depth = 1;
        while (depth > 0) {
            if (at(ps, TK_EOF)) return fail(ps, 'unterminated bracket group');
            if (at(ps, open)) depth++;
            else if (at(ps, close)) depth--;
            advance(ps);
        }
        return true;
    }

    /* parse_direct_and_suffixes */
    function parse_direct_and_suffixes(ps, ops) {
        /* direct-declarator */
        if (at(ps, TK_IDENT) && !tok_is_builtin_word(cur(ps)) && !tok_is_struct_kw(cur(ps)) &&
            !tok_eq(cur(ps), '_')) {
            advance(ps); /* identifier (name) - ignored */
        } else if (at(ps, TK_LPAREN) && peek(ps, 1).kind === TK_STAR) {
            advance(ps); /* ( */
            if (!parse_declarator_ops(ps, ops)) return false;
            if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after grouped declarator");
        } else if (at(ps, TK_LPAREN) && peek(ps, 1).kind === TK_LPAREN) {
            /* Nested parenthesised abstract declarator, e.g. ((*)) */
            advance(ps);
            if (!parse_declarator_ops(ps, ops)) return false;
            if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after grouped declarator");
        }

        /* suffixes */
        for (;;) {
            if (at(ps, TK_LBRACKET)) {
                if (!skip_balanced(ps, TK_LBRACKET, TK_RBRACKET)) return false;
                ops.push({ kind: OP_ARRAY });
            } else if (at(ps, TK_LPAREN)) {
                var pl = { params: [], variadic: false };
                if (!parse_param_list(ps, pl)) return false;
                ops.push({ kind: OP_FUNC, params: pl.params, nparams: pl.params.length, variadic: pl.variadic });
            } else {
                break;
            }
        }
        return true;
    }

    /* parse_declarator_ops */
    function parse_declarator_ops(ps, ops) {
        var stars = 0;
        while (accept(ps, TK_STAR)) stars++;
        if (!parse_direct_and_suffixes(ps, ops)) return false;
        for (var i = 0; i < stars; i++) ops.push({ kind: OP_PTR });
        return true;
    }

    /* fold_ops */
    function fold_ops(base, ops) {
        var ty = base;
        for (var i = ops.length - 1; i >= 0; i--) {
            var op = ops[i];
            if (op.kind === OP_PTR) {
                ty = new_ptr(ty);
            } else if (op.kind === OP_ARRAY) {
                ty = new_ptr(ty); /* T[] / T[n] normalized to T * */
            } else {
                var f = new_type(CT_FUNC);
                f.inner = ty;
                f.params = op.params;
                f.nparams = op.nparams;
                f.variadic = op.variadic;
                ty = f;
            }
        }
        return ty;
    }

    /* ------------------------------------------------------------------ */
    /* Base specifiers                                                    */
    /* ------------------------------------------------------------------ */

    /* parse_base_specifiers */
    function parse_base_specifiers(ps, b) {
        b.nvoid = 0; b.nchar = 0; b.nshort = 0; b.nint = 0; b.nlong = 0;
        b.nfloat = 0; b.ndouble = 0; b.nbool = 0; b.ncomplex = 0;
        b.nsigned = 0; b.nunsigned = 0;
        b.nint128 = 0; b.nint64 = 0; b.nint32 = 0; b.nint16 = 0; b.nint8 = 0;
        b.named = null;
        b.wildcard = false;
        b.any = false;
        for (;;) {
            var t = cur(ps);
            if (t.kind !== TK_IDENT) break;
            var tx = t.text;
            if (tok_is_struct_kw(t)) {
                if (b.any) break;
                var name = peek(ps, 1);
                if (name.kind !== TK_IDENT) {
                    advance(ps);
                    return fail(ps, 'expected tag name after struct/union/enum');
                }
                b.named = t.text + ' ' + name.text;
                b.any = true;
                advance(ps);
                advance(ps);
                break;
            }
            if (tok_is_builtin_word(t)) {
                if (b.named) break;
                if (tx === 'void') b.nvoid++;
                else if (tx === 'char') b.nchar++;
                else if (tx === 'short') b.nshort++;
                else if (tx === 'int') b.nint++;
                else if (tx === 'long') b.nlong++;
                else if (tx === 'float') b.nfloat++;
                else if (tx === 'double') b.ndouble++;
                else if (tx === '_Bool' || tx === 'bool') b.nbool++;
                else if (tx === '_Complex' || tx === '__complex__' || tx === '_Imaginary') b.ncomplex++;
                else if (tx === 'signed' || tx === '__signed' || tx === '__signed__') b.nsigned++;
                else if (tx === 'unsigned' || tx === '__unsigned' || tx === '__unsigned__') b.nunsigned++;
                else if (tx === '__int128') b.nint128++;
                else if (tx === '__int64') b.nint64++;
                else if (tx === '__int32') b.nint32++;
                else if (tx === '__int16') b.nint16++;
                else if (tx === '__int8') b.nint8++;
                b.any = true;
                advance(ps);
                continue;
            }
            if (tx === '_') {
                if (!b.any) {
                    b.wildcard = true;
                    b.any = true;
                    advance(ps);
                }
                break;
            }
            /* Ordinary identifier: typedef name (or parameter name if we already
             * have a type). */
            if (!b.any) {
                b.named = t.text;
                b.any = true;
                advance(ps);
            }
            break;
        }
        if (!b.any) return fail(ps, 'expected a type');
        return true;
    }

    /* make_base */
    function make_base(b) {
        if (b.wildcard) return new_type(CT_WILDCARD);
        var name = b.named;
        if (name === null) {
            var base = null;
            if (b.nvoid) base = 'void';
            else if (b.nbool) base = 'bool';
            else if (b.nfloat) base = b.ncomplex ? 'float _Complex' : 'float';
            else if (b.ndouble) {
                if (b.nlong) base = b.ncomplex ? 'long double _Complex' : 'long double';
                else base = b.ncomplex ? 'double _Complex' : 'double';
            } else if (b.nchar) {
                if (b.nunsigned) base = 'unsigned char';
                else if (b.nsigned) base = 'signed char';
                else base = 'char';
            } else if (b.nshort) {
                base = b.nunsigned ? 'unsigned short' : 'short';
            } else if (b.nlong >= 2 || b.nint64) {
                base = b.nunsigned ? 'unsigned long long' : 'long long';
            } else if (b.nlong === 1) {
                base = b.nunsigned ? 'unsigned long' : 'long';
            } else if (b.nint128) {
                base = b.nunsigned ? 'unsigned __int128' : '__int128';
            } else if (b.nint16) {
                base = b.nunsigned ? 'unsigned short' : 'short';
            } else if (b.nint8) {
                base = b.nunsigned ? 'unsigned char' : 'signed char';
            } else if (b.nint || b.nsigned || b.nunsigned || b.nint32) {
                if (b.nunsigned) base = 'unsigned int';
                else base = 'int';
            }
            if (!base) base = 'int';
            name = base;
        }
        var t = new_type(CT_BASE);
        t.base = name;
        return t;
    }

    /* parse_one_decl */
    function parse_one_decl(ps, out) {
        var b = {};
        if (!parse_base_specifiers(ps, b)) return false;
        var base = make_base(b);
        var ops = [];
        if (!parse_declarator_ops(ps, ops)) return false;
        out.type = fold_ops(base, ops);
        return true;
    }

    /* parse_param_list */
    function parse_param_list(ps, out) {
        if (!accept(ps, TK_LPAREN)) return fail(ps, "expected '('");
        out.params = [];
        out.variadic = false;

        if (accept(ps, TK_RPAREN)) return true;

        /* (void) means no parameters */
        if (tok_eq(cur(ps), 'void') && peek(ps, 1).kind === TK_RPAREN) {
            advance(ps);
            advance(ps);
            return true;
        }
        if (at(ps, TK_ELLIPSIS)) {
            /* (..., x) is not valid C, but tolerate a leading ... */
            advance(ps);
            out.variadic = true;
            if (!accept(ps, TK_RPAREN)) return fail(ps, "expected ')' after '...'");
            return true;
        }

        var params = [];
        for (;;) {
            if (at(ps, TK_ELLIPSIS)) {
                advance(ps);
                out.variadic = true;
                break;
            }
            var one = { type: null };
            if (!parse_one_decl(ps, one)) return false;
            var ty = one.type;
            /* Parameter of function type decays to pointer to function. */
            if (ty.kind === CT_FUNC) ty = new_ptr(ty);
            params.push(ty);

            if (accept(ps, TK_COMMA)) continue;
            break;
        }
        if (!accept(ps, TK_RPAREN)) {
            return fail(ps, "expected ')' after parameter list");
        }
        out.params = params;
        return true;
    }

    /* ------------------------------------------------------------------ */
    /* Public parse entry points                                          */
    /* ------------------------------------------------------------------ */

    /* Tokenize and filter a declaration string. */
    function tokenize_filtered(text) {
        var raw = tokenize_raw(text || '');
        return filter_tokens(raw);
    }

    /* cdecl_parse_type: parse a type/declaration; returns CType or null (p.error set). */
    function cdecl_parse_type(p, text) {
        p.error = null;
        var toks = tokenize_filtered(text);
        var ps = { toks: toks, n: toks.length, pos: 0, p: p };
        var out = { type: null };
        if (!parse_one_decl(ps, out)) return null;
        return out.type;
    }

    /* cdecl_parse_decl */
    function cdecl_parse_decl(p, text) {
        return cdecl_parse_type(p, text);
    }

    /* cdecl_parse_c_signature */
    function cdecl_parse_c_signature(p, text) {
        var ty = cdecl_parse_type(p, text);
        if (!ty) return null;
        if (ty.kind !== CT_FUNC) {
            p.error = 'declaration is not a function type';
            return null;
        }
        return { ret: ty.inner, params: ty.params || [], nparams: ty.nparams || 0, variadic: !!ty.variadic };
    }

    /* ASCII whitespace trim (mirrors isspace in the C locale). */
    function trim_ascii(s) {
        var a = 0, b = s.length;
        while (a < b && is_space(s.charCodeAt(a))) a++;
        while (b > a && is_space(s.charCodeAt(b - 1))) b--;
        return s.slice(a, b);
    }

    /* cdecl_parse_query_signature */
    function cdecl_parse_query_signature(p, text) {
        p.error = null;
        text = text == null ? '' : String(text);

        /* Trim */
        var trimmed = trim_ascii(text);
        var len = trimmed.length;
        if (len === 0) {
            p.error = 'empty signature query';
            return null;
        }

        /* 1. Hoogle style: top-level "->" separators. */
        var depth = 0;
        var arrow_pos = [];
        for (var i = 0; i + 1 < len; i++) {
            var c = trimmed[i];
            if (c === '(' || c === '[') depth++;
            else if (c === ')' || c === ']') { if (depth > 0) depth--; }
            else if (c === '-' && trimmed[i + 1] === '>' && depth === 0) {
                arrow_pos.push(i);
                i++;
            }
        }
        var n_arrows = arrow_pos.length;
        if (n_arrows > 0) {
            if (n_arrows > 30) {
                p.error = "too many '->' in signature query";
                return null;
            }
            var seg = [];
            var prev = 0;
            for (var ai = 0; ai < n_arrows; ai++) {
                seg.push(trimmed.slice(prev, arrow_pos[ai]));
                prev = arrow_pos[ai] + 2;
            }
            seg.push(trimmed.slice(prev));

            var params = [];
            for (var si = 0; si < seg.length - 1; si++) {
                var a = trim_ascii(seg[si]);
                if (a.length === 0) {
                    p.error = "empty type segment in '->' query";
                    return null;
                }
                var t = cdecl_parse_type(p, a);
                if (!t) return null;
                if (t.kind === CT_FUNC) t = new_ptr(t);
                params.push(t);
            }
            var last = trim_ascii(seg[seg.length - 1]);
            if (last.length === 0) {
                p.error = "empty return type in '->' query";
                return null;
            }
            var ret = cdecl_parse_type(p, last);
            if (!ret) return null;
            return {
                ret: ret.kind === CT_FUNC ? new_ptr(ret) : ret,
                params: params,
                nparams: params.length,
                variadic: false
            };
        }

        /* 2. C style with omitted return type: "(char *, char *)" */
        if (trimmed[0] === '(') {
            var d = 0;
            var close_at = -1;
            for (var k = 0; k < len; k++) {
                if (trimmed[k] === '(') d++;
                else if (trimmed[k] === ')') {
                    d--;
                    if (d === 0) { close_at = k; break; }
                }
            }
            if (close_at === len - 1) {
                var fake = 'void ' + trimmed;
                var fty = cdecl_parse_type(p, fake);
                if (!fty) return null;
                if (fty.kind !== CT_FUNC) {
                    p.error = 'invalid parameter list';
                    return null;
                }
                return { ret: null, params: fty.params || [], nparams: fty.nparams || 0, variadic: !!fty.variadic };
            }
        }

        /* 3. C style declaration or lone type. */
        var ty = cdecl_parse_type(p, trimmed);
        if (!ty) return null;
        if (ty.kind === CT_FUNC) {
            return { ret: ty.inner, params: ty.params || [], nparams: ty.nparams || 0, variadic: !!ty.variadic };
        }
        return { ret: ty, params: [], nparams: 0, variadic: false };
    }

    /* ------------------------------------------------------------------ */
    /* Canonical formatting                                               */
    /* ------------------------------------------------------------------ */

    /* fmt_type */
    function fmt_type(t, decl) {
        switch (t.kind) {
            case CT_BASE:
                if (!decl || !decl.length) return t.base;
                return t.base + ' ' + decl;
            case CT_WILDCARD:
                if (!decl || !decl.length) return '_';
                return '_' + decl;
            case CT_PTR: {
                var nd = '*' + (decl || '');
                if (t.inner.kind === CT_FUNC) nd = '(' + nd + ')';
                return fmt_type(t.inner, nd);
            }
            case CT_FUNC: {
                var plist = '';
                var np = t.nparams || 0;
                for (var i = 0; i < np; i++) {
                    var ps = fmt_type(t.params[i], '');
                    if (i === 0) plist = ps;
                    else plist = plist + ', ' + ps;
                }
                if (t.variadic) {
                    if (np === 0) plist = '...';
                    else plist = plist + ', ...';
                }
                var ndf = (decl || '') + '(' + plist + ')';
                return fmt_type(t.inner, ndf);
            }
        }
        return '?';
    }

    /* ctype_canon */
    function ctype_canon(t) {
        return fmt_type(t, '');
    }

    /* csig_canon */
    function csig_canon(sig) {
        if (sig.ret) {
            /* Format as an abstract function declarator so that pointer-to-function
             * return types stay valid C ("void (*(int))(int)"). */
            var f = {
                kind: CT_FUNC, base: null, inner: sig.ret,
                params: sig.params || [], nparams: sig.nparams != null ? sig.nparams : (sig.params ? sig.params.length : 0),
                variadic: !!sig.variadic
            };
            return fmt_type(f, '');
        }
        var np = sig.nparams != null ? sig.nparams : (sig.params ? sig.params.length : 0);
        var ps = '';
        for (var i = 0; i < np; i++) {
            var one = ctype_canon(sig.params[i]);
            if (i === 0) ps = one;
            else ps = ps + ', ' + one;
        }
        if (sig.variadic) {
            if (np === 0) ps = '...';
            else ps = ps + ', ...';
        }
        return '?(' + ps + ')';
    }

    /* ------------------------------------------------------------------ */
    /* Query classification helper                                        */
    /* ------------------------------------------------------------------ */

    var KNOWN_TYPES = [
        'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed',
        'unsigned', '_Bool', 'bool', '_Complex', 'struct', 'union', 'enum',
        'size_t', 'ssize_t', 'ptrdiff_t', 'wchar_t', 'FILE', 'time_t', 'off_t',
        'int8_t', 'int16_t', 'int32_t', 'int64_t', 'uint8_t', 'uint16_t',
        'uint32_t', 'uint64_t', 'intptr_t', 'uintptr_t', 'intmax_t', 'uintmax_t',
        'DWORD', 'WORD', 'BYTE', 'BOOL', 'HANDLE', 'HWND', 'HMODULE', 'HINSTANCE',
        'LPCSTR', 'LPSTR', 'LPCWSTR', 'LPWSTR', 'UINT', 'INT', 'LONG', 'ULONG',
        'SIZE_T', 'DWORD_PTR', 'SDL_Window', 'SDL_bool', 'Texture2D', 'CURL',
        'GLFWwindow', 'CURLcode', 'va_list', 'DWORD64', 'ULONG_PTR', 'LPVOID',
        'LPCVOID', 'HRESULT', 'LRESULT', 'WPARAM', 'LPARAM'
    ];

    /* cdecl_starts_with_known_type: extra is an array of extra type names (or null). */
    function cdecl_starts_with_known_type(text, extra) {
        text = text || '';
        var s = 0;
        while (s < text.length && is_space(text.charCodeAt(s))) s++;
        if (s >= text.length || !is_ident_start(text[s])) return false;
        var q = s;
        while (q < text.length && is_ident_char(text[q])) q++;
        var word = text.slice(s, q);
        if (KNOWN_TYPES.indexOf(word) !== -1) return true;
        if (extra) {
            for (var i = 0; i < extra.length; i++) {
                if (extra[i] && extra[i] === word) return true;
            }
        }
        return false;
    }

    Coogle.cdecl = {
        TK_EOF: TK_EOF, TK_IDENT: TK_IDENT, TK_NUMBER: TK_NUMBER, TK_STRING: TK_STRING,
        TK_STAR: TK_STAR, TK_LPAREN: TK_LPAREN, TK_RPAREN: TK_RPAREN,
        TK_LBRACKET: TK_LBRACKET, TK_RBRACKET: TK_RBRACKET, TK_COMMA: TK_COMMA,
        TK_SEMI: TK_SEMI, TK_ELLIPSIS: TK_ELLIPSIS, TK_OTHER: TK_OTHER,
        CT_BASE: CT_BASE, CT_PTR: CT_PTR, CT_FUNC: CT_FUNC, CT_WILDCARD: CT_WILDCARD,
        KNOWN_TYPES: KNOWN_TYPES,
        tokenize_raw: tokenize_raw,
        filter_tokens: filter_tokens,
        tok_eq: tok_eq,
        new_ptr: new_ptr,
        cdecl_parse_type: cdecl_parse_type,
        cdecl_parse_decl: cdecl_parse_decl,
        cdecl_parse_c_signature: cdecl_parse_c_signature,
        cdecl_parse_query_signature: cdecl_parse_query_signature,
        ctype_canon: ctype_canon,
        csig_canon: csig_canon,
        cdecl_starts_with_known_type: cdecl_starts_with_known_type,
        /* Convenience wrappers (return {ok, error, type/sig, canon}). */
        parseType: function (text) {
            var p = { error: null };
            var t = cdecl_parse_type(p, text);
            if (!t) return { ok: false, error: p.error || 'parse error', type: null, canon: null };
            return { ok: true, error: null, type: t, canon: ctype_canon(t) };
        },
        parseSignature: function (text) {
            var p = { error: null };
            var s = cdecl_parse_c_signature(p, text);
            if (!s) return { ok: false, error: p.error || 'parse error', sig: null, canon: null };
            return { ok: true, error: null, sig: s, canon: csig_canon(s) };
        },
        parseQuerySignature: function (text) {
            var p = { error: null };
            var s = cdecl_parse_query_signature(p, text);
            if (!s) return { ok: false, error: p.error || 'parse error', sig: null, canon: null };
            return { ok: true, error: null, sig: s, canon: csig_canon(s) };
        }
    };
})(typeof window !== 'undefined' ? window : globalThis);
