/* search.js - query parsing, filters, name + signature scoring for Coogle.
 *
 * Classic script (no ES modules). Attaches its API to window.Coogle (or
 * globalThis.Coogle under Node). This is a 1:1 port of src/lib/ctype_norm.c
 * and src/lib/search.c; the function names below mirror the C functions.
 *
 * Public API (also see Coogle.* at the bottom of this file):
 *   Coogle.createEngine(index)             -> compiled engine
 *   Coogle.engineFor(index)                -> cached compiled engine
 *   Coogle.search(query, index?, maxOut?)  -> { ok, error, hits:[{entry,cost,rank,idx}], query }
 *   Coogle.parseQuery(raw, index?)         -> SearchQuery object ({ valid, ok, error, text, lower, is_signature, sig, ... })
 *   Coogle.scoreSignature(engineOrIndex, qsig, csig)  (or (qsig, csig, index?)) -> cost or -1
 *   Coogle.typeCost(engineOrIndex, qtype, ctype)      (or (qtype, ctype, index?)) -> cost
 *   Coogle.libIndex(name), Coogle.sinceYear(since), Coogle.nameTokens(name)
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};
    var CD = Coogle.cdecl;

    /* ------------------------------------------------------------------ */
    /* Constants                                                          */
    /* ------------------------------------------------------------------ */

    var COOGLE_NLIBS = 7;
    var COOGLE_LIBS = ['libc', 'posix', 'win32', 'sdl', 'raylib', 'curl', 'glfw'];
    var COOGLE_MAX_COST = 24;
    var COOGLE_MAX_QUERY = 1024;

    /* Behavior flag bits (COOGLE_F_* in search.h). */
    var COOGLE_F_ALLOC = 1 << 0;
    var COOGLE_F_FREES = 1 << 1;
    var COOGLE_F_MUTATES = 1 << 2;
    var COOGLE_F_STATIC_BUF = 1 << 3;
    var COOGLE_F_THREADSAFE = 1 << 4;
    var COOGLE_F_REENTRANT = 1 << 5;
    var COOGLE_F_DEPRECATED = 1 << 6;
    var COOGLE_F_DANGEROUS = 1 << 7;
    var COOGLE_F_REVIEWED = 1 << 8;

    /* Ownership codes in the index. */
    var COOGLE_OWN_NONE = 0;
    var COOGLE_OWN_OWNED = 1;
    var COOGLE_OWN_BORROWED = 2;
    var COOGLE_OWN_STATIC = 3;

    var CT_BASE = CD.CT_BASE, CT_PTR = CD.CT_PTR, CT_FUNC = CD.CT_FUNC, CT_WILDCARD = CD.CT_WILDCARD;

    /* ------------------------------------------------------------------ */
    /* Small ASCII helpers (C-locale tolower/tolower/strstr equivalents)  */
    /* ------------------------------------------------------------------ */

    function is_digit(c) { return c >= 48 && c <= 57; }
    function is_upper(c) { return c >= 65 && c <= 90; }
    function is_lower(c) { return c >= 97 && c <= 122; }
    function is_alpha(c) { return is_upper(c) || is_lower(c); }
    function is_alnum(c) { return is_alpha(c) || is_digit(c); }
    function is_space_char(ch) {
        return ch === ' ' || ch === '\t' || ch === '\n' || ch === '\v' || ch === '\f' || ch === '\r';
    }
    function to_lower_code(c) {
        return (c >= 65 && c <= 90) ? c + 32 : c;
    }

    function lower_ascii(s) {
        var out = '';
        for (var i = 0; i < s.length; i++) {
            out += String.fromCharCode(to_lower_code(s.charCodeAt(i)));
        }
        return out;
    }

    /* lower_copy: lowercase and truncate to dst_size - 1 characters (NUL slot). */
    function lower_copy(src, dst_size) {
        var s = src == null ? '' : String(src);
        var out = '';
        var max = dst_size - 1;
        for (var i = 0; i < s.length && i < max; i++) {
            out += String.fromCharCode(to_lower_code(s.charCodeAt(i)));
        }
        return out;
    }

    function ci_equal(a, b) {
        if (a == null) a = '';
        if (b == null) b = '';
        if (a.length !== b.length) return false;
        for (var i = 0; i < a.length; i++) {
            if (to_lower_code(a.charCodeAt(i)) !== to_lower_code(b.charCodeAt(i))) return false;
        }
        return true;
    }

    function starts_ci(s, prefix) {
        if (s.length < prefix.length) return false;
        for (var i = 0; i < prefix.length; i++) {
            if (to_lower_code(s.charCodeAt(i)) !== to_lower_code(prefix.charCodeAt(i))) return false;
        }
        return true;
    }

    /* coogle_lib_index */
    function coogle_lib_index(name) {
        if (name == null) return -1;
        for (var i = 0; i < COOGLE_NLIBS; i++) {
            if (ci_equal(name, COOGLE_LIBS[i])) return i;
        }
        return -1;
    }

    /* ---- since -> year -------------------------------------------------- */

    /* year_from_4digits */
    function year_from_4digits(s) {
        for (var i = 0; i < s.length; i++) {
            if (is_digit(s.charCodeAt(i)) && is_digit(s.charCodeAt(i + 1)) &&
                is_digit(s.charCodeAt(i + 2)) && is_digit(s.charCodeAt(i + 3)) &&
                !is_digit(s.charCodeAt(i + 4))) {
                var y = (s.charCodeAt(i) - 48) * 1000 + (s.charCodeAt(i + 1) - 48) * 100 +
                        (s.charCodeAt(i + 2) - 48) * 10 + (s.charCodeAt(i + 3) - 48);
                if (y >= 1980 && y <= 2100) return y;
            }
        }
        return 0;
    }

    /* coogle_since_year */
    function coogle_since_year(since) {
        if (!since) return 0;
        var low = lower_copy(since, 128);

        /* C standard tokens */
        for (var i = 0; i < low.length; i++) {
            var c = low.charCodeAt(i);
            if (c === 99 && is_digit(low.charCodeAt(i + 1)) && is_digit(low.charCodeAt(i + 2)) &&
                !is_alnum(low.charCodeAt(i + 3))) {
                var n = (low.charCodeAt(i + 1) - 48) * 10 + (low.charCodeAt(i + 2) - 48);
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
            if (c === 99 && low[i + 1] === '2' && (low[i + 2] === 'x' || low[i + 2] === 'y')) return 2026;
        }
        if (low.indexOf('ansi') !== -1) return 1989;
        if (low.indexOf('posix') !== -1) {
            var y = year_from_4digits(low);
            if (y) return y;
            if (low.indexOf('2024') !== -1) return 2024;
            return 2008;
        }
        if (low.indexOf('win32') !== -1 || low.indexOf('windows') !== -1) return 1995;
        if (low.indexOf('sdl3') !== -1) return 2023;
        if (low.indexOf('sdl2') !== -1) return 2013;
        if (low.indexOf('raylib') !== -1) return 2023;
        if (low.indexOf('curl') !== -1) {
            if (low.indexOf('8.') !== -1) return 2023;
            if (low.indexOf('7.') !== -1) return 2019;
            return 2019;
        }
        if (low.indexOf('glfw') !== -1) {
            if (low.indexOf('3.4') !== -1) return 2024;
            if (low.indexOf('3.3') !== -1) return 2022;
            if (low.indexOf('3.2') !== -1) return 2016;
            if (low.indexOf('3.1') !== -1) return 2014;
            return 2024;
        }
        var y4 = year_from_4digits(low);
        if (y4) return y4;
        return 0;
    }

    /* ---- name tokens ---------------------------------------------------- */

    /* is_word_sep */
    function is_word_sep(ch) {
        return ch === '_' || ch === '-' || ch === ' ' || ch === '.' || ch === '/' || ch === ':' || ch === '+';
    }

    /* coogle_name_tokens: word-boundary tokens, lowercased, space separated. */
    function coogle_name_tokens(name) {
        var s = name == null ? '' : String(name);
        var n = s.length;
        var parts = [];
        var i = 0;
        while (i < n) {
            while (i < n && is_word_sep(s[i])) i++;
            if (i >= n) break;
            /* scan one word */
            var start = i;
            var end = i + 1;
            while (end < n && !is_word_sep(s[end])) {
                var c = s.charCodeAt(end);
                var prev = s.charCodeAt(end - 1);
                var next = (end + 1 < n) ? s.charCodeAt(end + 1) : 0;
                if (is_upper(c)) {
                    if (is_lower(prev) || is_digit(prev)) break;
                    if (is_upper(prev) && is_lower(next)) break;
                }
                end++;
            }
            parts.push(lower_ascii(s.slice(start, end)));
            i = end;
        }
        return parts.join(' ');
    }

    /* ---- ctype_norm.c: alias classes and type cost ---------------------- */

    var INTEGER_NAMES = [
        'char', 'signed char', 'unsigned char',
        'short', 'unsigned short', 'int', 'unsigned int',
        'long', 'unsigned long', 'long long', 'unsigned long long',
        'bool', '__int128', 'unsigned __int128',
        'size_t', 'ssize_t', 'rsize_t', 'ptrdiff_t', 'intptr_t', 'uintptr_t',
        'int8_t', 'uint8_t', 'int16_t', 'uint16_t', 'int32_t', 'uint32_t',
        'int64_t', 'uint64_t', 'intmax_t', 'uintmax_t',
        'int_least8_t', 'uint_least8_t', 'int_least16_t', 'uint_least16_t',
        'int_least32_t', 'uint_least32_t', 'int_least64_t', 'uint_least64_t',
        'int_fast8_t', 'uint_fast8_t', 'int_fast16_t', 'uint_fast16_t',
        'int_fast32_t', 'uint_fast32_t', 'int_fast64_t', 'uint_fast64_t',
        'off_t', 'time_t', 'clock_t', 'wchar_t', 'wint_t', 'sig_atomic_t',
        'char16_t', 'char32_t',
        'DWORD', 'WORD', 'BYTE', 'BOOL', 'BOOLEAN', 'UINT', 'INT', 'LONG',
        'ULONG', 'LONGLONG', 'ULONGLONG', 'DWORD_PTR', 'DWORD32', 'DWORD64',
        'SIZE_T', 'SSIZE_T', 'UINT8', 'UINT16', 'UINT32', 'UINT64',
        'INT8', 'INT16', 'INT32', 'INT64', 'CHAR', 'UCHAR', 'SHORT', 'USHORT',
        'ATOM', 'WPARAM', 'LPARAM', 'LRESULT', 'HRESULT', 'NTSTATUS',
        'ULONG_PTR', 'LONG_PTR', 'UINT_PTR', 'INT_PTR', 'DWORDLONG',
        'Uint8', 'Uint16', 'Uint32', 'Uint64',
        'Sint8', 'Sint16', 'Sint32', 'Sint64',
        'SDL_bool', 'errno_t', 'curl_off_t', 'GLFWbool'
    ];

    /* base_is_integer_name */
    function base_is_integer_name(s) {
        return INTEGER_NAMES.indexOf(s) !== -1;
    }

    /* ctype_type_equal */
    function ctype_type_equal(a, b) {
        if (a === b) return true;
        if (!a || !b) return false;
        if (a.kind !== b.kind) return false;
        switch (a.kind) {
            case CT_BASE:
                return !!(a.base && b.base && a.base === b.base);
            case CT_WILDCARD:
                return true;
            case CT_PTR:
                return ctype_type_equal(a.inner, b.inner);
            case CT_FUNC: {
                if (!!a.variadic !== !!b.variadic || a.nparams !== b.nparams) return false;
                if (!ctype_type_equal(a.inner, b.inner)) return false;
                for (var i = 0; i < a.nparams; i++) {
                    if (!ctype_type_equal(a.params[i], b.params[i])) return false;
                }
                return true;
            }
        }
        return false;
    }

    /* ctype_is_void_ptr */
    function ctype_is_void_ptr(t) {
        return !!(t && t.kind === CT_PTR && t.inner && t.inner.kind === CT_BASE &&
                  t.inner.base && t.inner.base === 'void');
    }

    /* ctype_env_load_json (from an already-parsed aliases object: index.aliases) */
    function ctype_env_from_aliases(aliases) {
        if (aliases && aliases.classes && aliases.flat && aliases.type_names) return aliases;
        var env = { classes: [], nclasses: 0, flat: [], nflat: 0, type_names: [] };
        var p = { error: null };
        var keys = Object.keys(aliases || {});
        for (var ci = 0; ci < keys.length; ci++) {
            var name = keys[ci];
            var members = aliases[name];
            if (!Array.isArray(members)) {
                throw new Error("aliases: class '" + name + "' must be an array");
            }
            var ac = { name: name, canon: [], types: [], is_integer: false, nmembers: 0 };
            for (var mi = 0; mi < members.length; mi++) {
                if (typeof members[mi] !== 'string') {
                    throw new Error("aliases: class '" + name + "' contains a non-string");
                }
                p.error = null;
                var t = CD.cdecl_parse_type(p, members[mi]);
                if (!t) {
                    throw new Error("aliases: class '" + name + "': bad type '" + members[mi] +
                                    "' (" + (p.error || 'parse error') + ")");
                }
                ac.types.push(t);
                ac.canon.push(CD.ctype_canon(t));
                ac.nmembers++;
            }
            env.classes.push(ac);
            env.nclasses++;
        }
        /* flat table */
        for (var i = 0; i < env.nclasses; i++) {
            var cls = env.classes[i];
            var is_int = false;
            for (var j = 0; j < cls.nmembers; j++) {
                var mt = cls.types[j];
                if (mt.kind === CT_BASE && base_is_integer_name(mt.base)) is_int = true;
                env.flat.push({ canon: cls.canon[j], type: mt, class_id: i });
                env.nflat++;
            }
            cls.is_integer = is_int;
        }
        env.type_names = [];
        for (var k = 0; k < env.nflat; k++) env.type_names.push(env.flat[k].canon);
        return env;
    }

    /* ctype_class_of_canon */
    function ctype_class_of_canon(env, canon) {
        if (!env || canon == null) return -1;
        for (var i = 0; i < env.nflat; i++) {
            if (env.flat[i].canon === canon) return env.flat[i].class_id;
        }
        return -1;
    }

    /* ctype_class_of_type */
    function ctype_class_of_type(env, t) {
        if (!env || !t) return -1;
        if (t.kind === CT_BASE) {
            for (var i = 0; i < env.nflat; i++) {
                var m = env.flat[i].type;
                if (m.kind === CT_BASE && m.base === t.base) return env.flat[i].class_id;
            }
            return -1;
        }
        if (t.kind === CT_PTR || t.kind === CT_FUNC) {
            for (var k = 0; k < env.nflat; k++) {
                var m2 = env.flat[k].type;
                if (m2.kind === t.kind && ctype_type_equal(m2, t)) return env.flat[k].class_id;
            }
        }
        return -1;
    }

    /* ctype_class_name */
    function ctype_class_name(env, class_id) {
        if (!env || class_id < 0 || class_id >= env.nclasses) return null;
        return env.classes[class_id].name;
    }

    /* ctype_is_integer_family */
    function ctype_is_integer_family(env, t) {
        if (!t || t.kind !== CT_BASE || !t.base) return false;
        if (base_is_integer_name(t.base)) return true;
        var cid = ctype_class_of_type(env, t);
        if (cid >= 0) return env.classes[cid].is_integer;
        return false;
    }

    /* cost_rec */
    function cost_rec(env, q, c, depth) {
        if (depth > 24) return 10;
        if (!q || !c) return 10;
        if (q.kind === CT_WILDCARD || c.kind === CT_WILDCARD) return 1;
        if (ctype_type_equal(q, c)) return 0;
        var qc = ctype_class_of_type(env, q);
        var cc = ctype_class_of_type(env, c);
        if (qc >= 0 && qc === cc) return 1;

        if (q.kind === CT_FUNC && c.kind === CT_FUNC) {
            var cost = cost_rec(env, q.inner, c.inner, depth + 1);
            var common = q.nparams < c.nparams ? q.nparams : c.nparams;
            for (var i = 0; i < common; i++) {
                cost += cost_rec(env, q.params[i], c.params[i], depth + 1);
            }
            var diff = q.nparams - c.nparams;
            if (diff < 0) diff = -diff;
            cost += 6 * diff;
            if (!!q.variadic !== !!c.variadic) cost += 6;
            return cost > 10 ? 10 : cost;
        }
        if (q.kind === CT_PTR && c.kind === CT_PTR) {
            var qv = ctype_is_void_ptr(q);
            var cv = ctype_is_void_ptr(c);
            if (qv && !cv) return 3;
            if (cv && !qv) return 3;
            return cost_rec(env, q.inner, c.inner, depth + 1);
        }
        if (q.kind === CT_PTR || c.kind === CT_PTR) {
            var qp = q.kind === CT_PTR ? q.inner : q;
            var cp = c.kind === CT_PTR ? c.inner : c;
            return 5 + cost_rec(env, qp, cp, depth + 1);
        }
        if (q.kind === CT_BASE && c.kind === CT_BASE &&
            ctype_is_integer_family(env, q) && ctype_is_integer_family(env, c)) {
            return 4;
        }
        return 10;
    }

    /* ctype_cost */
    function ctype_cost(env, q, c) {
        return cost_rec(env, q, c, 0);
    }

    /* ---- query parsing -------------------------------------------------- */

    /* flag_bit */
    function flag_bit(name) {
        if (ci_equal(name, 'alloc')) return COOGLE_F_ALLOC;
        if (ci_equal(name, 'frees')) return COOGLE_F_FREES;
        if (ci_equal(name, 'mutates')) return COOGLE_F_MUTATES;
        if (ci_equal(name, 'static-buf')) return COOGLE_F_STATIC_BUF;
        if (ci_equal(name, 'threadsafe') || ci_equal(name, 'thread-safe')) return COOGLE_F_THREADSAFE;
        if (ci_equal(name, 'reentrant')) return COOGLE_F_REENTRANT;
        if (ci_equal(name, 'deprecated')) return COOGLE_F_DEPRECATED;
        if (ci_equal(name, 'dangerous')) return COOGLE_F_DANGEROUS;
        if (ci_equal(name, 'reviewed')) return COOGLE_F_REVIEWED;
        return 0;
    }

    /* atoi equivalent for the std: year fallback. */
    function atoi_c(s) {
        var i = 0;
        while (i < s.length && is_space_char(s[i])) i++;
        var sign = 1;
        if (s[i] === '+' || s[i] === '-') {
            if (s[i] === '-') sign = -1;
            i++;
        }
        var val = 0, any = false;
        while (i < s.length && is_digit(s.charCodeAt(i))) {
            val = val * 10 + (s.charCodeAt(i) - 48);
            i++;
            any = true;
        }
        return any ? sign * val : 0;
    }

    /* parse_std_value: returns { op, year } or null on error. */
    function parse_std_value(s) {
        var low = lower_copy(s, 64);
        var op = 0; /* <= */
        var v = low;
        if (v.slice(0, 2) === '<=') { op = 0; v = v.slice(2); }
        else if (v[0] === '<') { op = 1; v = v.slice(1); }
        else if (v.slice(0, 2) === '>=') { op = 2; v = v.slice(2); }
        else if (v[0] === '>') { op = 3; v = v.slice(1); }
        else if (v[0] === '=') { op = 4; v = v.slice(1); }
        else if (v.slice(0, 2) === '!=') { op = 4; v = v.slice(2); }
        while (v[0] === ' ') v = v.slice(1);
        var y = 0;
        if (ci_equal(v, 'c89') || ci_equal(v, 'ansi')) y = 1989;
        else if (ci_equal(v, 'c90')) y = 1990;
        else if (ci_equal(v, 'c94') || ci_equal(v, 'c95')) y = 1995;
        else if (ci_equal(v, 'c99')) y = 1999;
        else if (ci_equal(v, 'c11')) y = 2011;
        else if (ci_equal(v, 'c17') || ci_equal(v, 'c18')) y = 2017;
        else if (ci_equal(v, 'c23')) y = 2023;
        else if (ci_equal(v, 'c2x') || ci_equal(v, 'c2y')) y = 2026;
        else if (ci_equal(v, 'posix') || ci_equal(v, 'posix.1-2008') || ci_equal(v, 'posix2008')) y = 2008;
        else if (ci_equal(v, 'posix.1-2001') || ci_equal(v, 'posix2001')) y = 2001;
        else if (ci_equal(v, 'posix.1-2024') || ci_equal(v, 'posix2024')) y = 2024;
        else {
            var digits = 0;
            for (var i = 0; i < v.length; i++) if (is_digit(v.charCodeAt(i))) digits++;
            if (digits === 4) y = atoi_c(v);
            else return null;
        }
        if (y < 1980 || y > 2100) return null;
        return { op: op, year: y };
    }

    /* append_text: returns true or sets "query too long". */
    function append_text(q, tok) {
        var cur = q.text.length;
        var tl = tok.length;
        if (cur + (cur ? 1 : 0) + tl + 1 > COOGLE_MAX_QUERY) {
            q.error = 'query too long';
            return false;
        }
        if (cur) q.text += ' ';
        q.text += tok;
        return true;
    }

    function new_query() {
        var inc = [], exc = [];
        for (var i = 0; i < COOGLE_NLIBS; i++) { inc.push(false); exc.push(false); }
        return {
            valid: false,
            error: '',
            is_signature: false,
            include_mask: inc,
            exclude_mask: exc,
            has_include: false,
            has_exclude: false,
            header: '',
            has_header: false,
            std_op: 0,
            std_year: 0,
            has_std: false,
            require_flags: 0,
            forbid_flags: 0,
            has_filters: false,
            text: '',
            lower: '',
            sig: null
        };
    }

    function reset_query(q) {
        var inc = [], exc = [];
        for (var i = 0; i < COOGLE_NLIBS; i++) { inc.push(false); exc.push(false); }
        q.valid = false;
        q.error = '';
        q.is_signature = false;
        q.include_mask = inc;
        q.exclude_mask = exc;
        q.has_include = false;
        q.has_exclude = false;
        q.header = '';
        q.has_header = false;
        q.std_op = 0;
        q.std_year = 0;
        q.has_std = false;
        q.require_flags = 0;
        q.forbid_flags = 0;
        q.has_filters = false;
        q.text = '';
        q.lower = '';
        q.sig = null;
    }

    /* search_query_parse */
    function search_query_parse(q, raw, env) {
        reset_query(q);
        if (raw == null) raw = '';
        raw = String(raw);

        var p = 0;
        var n = raw.length;
        while (p < n) {
            while (p < n && is_space_char(raw[p])) p++;
            if (p >= n) break;
            var start = p;
            while (p < n && !is_space_char(raw[p])) p++;
            var tok = raw.slice(start, p);
            if (tok.length >= 512) {
                q.error = 'query token too long';
                return false;
            }

            var is_filter = false;
            if ((tok[0] === '+' || tok[0] === '-') && is_alpha(tok.charCodeAt(1))) {
                var li = coogle_lib_index(tok.slice(1));
                if (li < 0) {
                    q.error = "unknown library filter '" + tok + "'";
                    return false;
                }
                if (tok[0] === '+') {
                    q.include_mask[li] = true;
                    q.has_include = true;
                } else {
                    q.exclude_mask[li] = true;
                    q.has_exclude = true;
                }
                is_filter = true;
                q.has_filters = true;
            } else if (starts_ci(tok, 'h:')) {
                var v = tok.slice(2);
                if (!v.length) {
                    q.error = 'empty header filter';
                    return false;
                }
                q.header = lower_copy(v, 96);
                q.has_header = true;
                is_filter = true;
                q.has_filters = true;
            } else if (starts_ci(tok, 'std:')) {
                var std = parse_std_value(tok.slice(4));
                if (!std) {
                    q.error = "unknown standard version '" + tok.slice(4) + "'";
                    return false;
                }
                q.std_op = std.op;
                q.std_year = std.year;
                q.has_std = true;
                is_filter = true;
                q.has_filters = true;
            } else if (starts_ci(tok, 'is:') || starts_ci(tok, 'not:')) {
                var neg = starts_ci(tok, 'not:');
                var fname = tok.slice(neg ? 4 : 3);
                var bit = flag_bit(fname);
                if (!bit) {
                    q.error = "unknown filter flag '" + fname + "'";
                    return false;
                }
                if (neg) q.forbid_flags |= bit;
                else q.require_flags |= bit;
                is_filter = true;
                q.has_filters = true;
            }
            if (!is_filter) {
                if (!append_text(q, tok)) return false;
            }
        }

        if (q.text === '') {
            if (!q.has_filters) {
                q.error = 'empty query';
                return false;
            }
            q.is_signature = false;
            q.lower = '';
            q.valid = true;
            return true;
        }

        /* Classification */
        var sig = false;
        for (var c = 0; c < q.text.length; c++) {
            var ch = q.text[c];
            if (ch === '(' || ch === ')' || ch === '*' || ch === ',') { sig = true; break; }
        }
        if (!sig && q.text.indexOf('->') !== -1) sig = true;
        if (!sig && env) {
            if (CD.cdecl_starts_with_known_type(q.text, env.type_names)) sig = true;
        }
        q.is_signature = sig;

        if (sig) {
            var parser = { error: null };
            var parsed = CD.cdecl_parse_query_signature(parser, q.text);
            if (!parsed) {
                q.error = parser.error || 'invalid signature query';
                q.valid = false;
                return false;
            }
            q.sig = parsed;
        } else {
            q.lower = lower_copy(q.text, COOGLE_MAX_QUERY);
        }
        q.valid = true;
        return true;
    }

    /* ---- signature scoring ---------------------------------------------- */

    /* popcount32 */
    function popcount32(x) {
        var c = 0;
        x = x >>> 0;
        while (x) { x &= x - 1; c++; }
        return c;
    }

    var SIG_MAX_QUERY_PARAMS = 32;

    /* search_score_signature */
    function search_score_signature(eng, q, c) {
        var m = q.nparams, n = c.nparams;
        var diff = m - n;
        if (diff < 0) diff = -diff;
        if (diff > 2) return -1;
        if (n > 16 || m > SIG_MAX_QUERY_PARAMS) return -1;

        /* Return and variadic costs, plus the unavoidable arity penalty, give a
         * cheap lower bound that rejects clearly-too-expensive candidates before
         * touching the DP. */
        var ret_cost = 0;
        if (q.ret) {
            var rc0 = ctype_cost(eng.env, q.ret, c.ret);
            if (rc0 === 4) rc0 = 6;        /* return same-family mismatch */
            else if (rc0 >= 9) rc0 = 10;   /* incompatible return type */
            ret_cost = rc0;
        }
        var var_cost = (!!q.variadic !== !!c.variadic) ? 6 : 0;
        if (ret_cost + var_cost + 6 * diff > COOGLE_MAX_COST) return -1;

        /* Precompute the query x candidate parameter cost matrix once. */
        var pc = new Array(m);
        for (var pi = 0; pi < m; pi++) {
            var row = new Int32Array(n);
            for (var pj = 0; pj < n; pj++) {
                row[pj] = ctype_cost(eng.env, q.params[pi], c.params[pj]);
            }
            pc[pi] = row;
        }

        var states = 1 << n;
        var INF = 1 << 28;
        var dp = new Int32Array(states);
        var nd = new Int32Array(states);
        for (var s = 0; s < states; s++) dp[s] = INF;
        dp[0] = 0;
        for (var i = 0; i < m; i++) {
            for (var z = 0; z < states; z++) nd[z] = INF;
            var prow = pc[i];
            for (var mask = 0; mask < states; mask++) {
                var base = dp[mask];
                if (base >= INF) continue;
                /* leave query parameter unmatched (missing param) */
                if (base + 6 < nd[mask]) nd[mask] = base + 6;
                for (var j = 0; j < n; j++) {
                    if (mask & (1 << j)) continue;
                    var above = mask & ~((1 << (j + 1)) - 1);
                    var inv = popcount32(above);
                    var nc = base + prow[j] + 2 * inv;
                    var nm = mask | (1 << j);
                    if (nc < nd[nm]) nd[nm] = nc;
                }
            }
            var tmp = dp; dp = nd; nd = tmp;
        }
        var best = INF;
        for (var mk = 0; mk < states; mk++) {
            if (dp[mk] >= INF) continue;
            var total = dp[mk] + 6 * (n - popcount32(mk));
            if (total < best) best = total;
        }
        if (best >= INF) return -1;
        var tot = best + ret_cost + var_cost;
        if (tot > COOGLE_MAX_COST) return -1;
        return tot;
    }

    /* ---- name scoring ---------------------------------------------------- */

    /* ci_contains: case-insensitive substring, needle already lowercase. */
    function ci_contains(hay, needle_lower) {
        var nl = needle_lower.length;
        if (nl === 0) return true;
        for (var h = 0; h + nl <= hay.length; h++) {
            var k = 0;
            while (k < nl && h + k < hay.length &&
                   to_lower_code(hay.charCodeAt(h + k)) === needle_lower.charCodeAt(k)) k++;
            if (k === nl) return true;
        }
        return false;
    }

    /* score_name */
    function score_name(eng, q, e, compiled) {
        if (q.lower === '') return 0;
        var name = e.name;
        var name_lower = compiled.name_lower;
        var ql = q.lower;
        var ql_len = ql.length;

        if (q.text === name) return 0;
        if (ql === name_lower) return 1;
        if (name_lower.slice(0, ql_len) === ql) return 2;

        /* word-boundary match: query is a prefix of the concatenated word tokens
         * starting at a later word boundary (SDL_CreateWindow for createwin). */
        var toks = compiled.tokens;
        var key = '';
        var boundaries = [];
        var nb = 0, pos = 0;
        var tp = 0;
        while (tp < toks.length) {
            while (tp < toks.length && toks[tp] === ' ') tp++;
            if (tp >= toks.length) break;
            if (pos > 0 && nb < 64) boundaries[nb++] = pos;
            while (tp < toks.length && toks[tp] !== ' ') {
                key += toks[tp++];
                pos++;
            }
        }
        for (var i = 0; i < nb; i++) {
            var b = boundaries[i];
            if (key.slice(b, b + ql_len) === ql) return 3;
        }

        if (name_lower.indexOf(ql) !== -1) return 4;

        /* subsequence fuzzy */
        var ni = 0;
        var all = true;
        for (var ci = 0; ci < ql_len; ci++) {
            var ch = ql[ci];
            while (ni < name_lower.length && name_lower[ni] !== ch) ni++;
            if (ni >= name_lower.length) { all = false; break; }
            ni++;
        }
        if (all && ql_len >= 2) return 5;

        /* summary text match (low weight) */
        if (ql_len >= 2) {
            if (ci_contains(e.summary || '', ql)) return 6;
        }
        return -1;
    }

    /* ---- engine ---------------------------------------------------------- */

    /* search_engine_init: compiles a COOGLE_INDEX object (or returns an existing engine). */
    function createEngine(index) {
        if (index && index.env && index.sigs && index.entries) return index;
        if (!index) throw new Error('search_engine_init: missing index');
        var entries = index.entries || [];
        var env = ctype_env_from_aliases(index.aliases || {});
        var n = entries.length;
        var eng = {
            index: index,
            env: env,
            entries: entries,
            nentries: n,
            sigs: new Array(n),
            name_lower: new Array(n),
            tokens: new Array(n),
            lib_index: new Int32Array(n),
            name_len: new Uint32Array(n)
        };
        var p = { error: null };
        for (var i = 0; i < n; i++) {
            var e = entries[i];
            var norm = e.norm;
            p.error = null;
            var sig = CD.cdecl_parse_c_signature(p, norm);
            if (!sig) {
                throw new Error('entry ' + e.id + ": invalid normalized signature '" + norm +
                                "' (" + (p.error || 'parse error') + ")");
            }
            eng.sigs[i] = sig;
            eng.name_lower[i] = lower_ascii(e.name || '');
            eng.tokens[i] = coogle_name_tokens(e.name || '');
            eng.lib_index[i] = coogle_lib_index(e.lib || '');
            eng.name_len[i] = (e.name || '').length;
        }
        return eng;
    }

    /* passes_filters */
    function passes_filters(eng, q, e, compiled) {
        var lib_index = compiled.lib_index;
        if (lib_index < 0 || lib_index >= COOGLE_NLIBS) return false;
        if (q.has_include && !q.include_mask[lib_index]) return false;
        if (q.exclude_mask[lib_index]) return false;
        if (q.has_header) {
            var hlow = lower_copy(e.header || '', 160);
            var ok = false;
            if (hlow === q.header) ok = true;
            var slash = hlow.lastIndexOf('/');
            if (!ok && slash !== -1 && hlow.slice(slash + 1) === q.header) ok = true;
            if (!ok) {
                var el = hlow.length, ql = q.header.length;
                if (el > ql && hlow[el - ql - 1] === '/' && hlow.slice(el - ql) === q.header) ok = true;
            }
            if (!ok) return false;
        }
        if (q.has_std) {
            var y = coogle_since_year(e.since);
            if (!y) return false;
            var okstd = false;
            switch (q.std_op) {
                case 0: okstd = y <= q.std_year; break;
                case 1: okstd = y < q.std_year; break;
                case 2: okstd = y >= q.std_year; break;
                case 3: okstd = y > q.std_year; break;
                case 4: okstd = y === q.std_year; break;
            }
            if (!okstd) return false;
        }
        if ((e.flags & q.require_flags) !== q.require_flags) return false;
        if ((e.flags & q.forbid_flags) !== 0) return false;
        return true;
    }

    /* cmp_match */
    function cmp_match(a, b) {
        if (a.cost !== b.cost) return a.cost < b.cost ? -1 : 1;
        if (a.unreviewed !== b.unreviewed) return a.unreviewed < b.unreviewed ? -1 : 1;
        if (a.lib_index !== b.lib_index) return a.lib_index < b.lib_index ? -1 : 1;
        if (a.name_len !== b.name_len) return a.name_len < b.name_len ? -1 : 1;
        if (a.id < b.id) return -1;
        if (a.id > b.id) return 1;
        return 0;
    }

    /* search_run: returns { ok, error, hits:[{idx,cost}], query }. */
    function search_run(eng, raw_query, max_out) {
        var q = new_query();
        if (!search_query_parse(q, raw_query, eng.env)) {
            return { ok: false, error: q.error || 'invalid query', hits: [], query: q };
        }
        var nentries = eng.nentries;
        var matches = [];
        for (var i = 0; i < nentries; i++) {
            var e = eng.entries[i];
            var compiled = {
                lib_index: eng.lib_index[i],
                name_lower: eng.name_lower[i],
                tokens: eng.tokens[i]
            };
            if (!passes_filters(eng, q, e, compiled)) continue;
            var cost;
            if (q.is_signature) {
                cost = search_score_signature(eng, q.sig, eng.sigs[i]);
            } else {
                cost = score_name(eng, q, e, compiled);
            }
            if (cost < 0) continue;
            matches.push({
                idx: i,
                cost: cost,
                unreviewed: (e.flags & COOGLE_F_REVIEWED) ? 0 : 1,
                lib_index: eng.lib_index[i],
                name_len: eng.name_len[i],
                id: e.id
            });
        }
        matches.sort(cmp_match);
        var lim = (max_out === undefined || max_out === null) ? nentries : max_out;
        var count = matches.length < lim ? matches.length : lim;
        if (count < 0) count = 0;
        var hits = [];
        for (var k = 0; k < count; k++) {
            hits.push({ idx: matches[k].idx, cost: matches[k].cost });
        }
        return { ok: true, error: '', hits: hits, query: q };
    }

    /* ------------------------------------------------------------------ */
    /* Public API                                                         */
    /* ------------------------------------------------------------------ */

    var engineCache = typeof WeakMap !== 'undefined' ? new WeakMap() : null;

    function isEngine(x) { return !!(x && x.env && x.sigs && x.entries && typeof x.nentries === 'number'); }
    function isEnv(x) { return !!(x && x.classes && x.flat && x.type_names); }
    function isIndex(x) { return !!(x && x.aliases && x.entries && !x.env); }

    /* engineFor: compile (once) and cache an engine for a COOGLE_INDEX object. */
    function engineFor(index) {
        if (isEngine(index)) return index;
        if (!index) {
            if (root.COOGLE_INDEX) return engineFor(root.COOGLE_INDEX);
            throw new Error('Coogle.search: no index given and window.COOGLE_INDEX is not loaded');
        }
        if (engineCache && engineCache.has(index)) return engineCache.get(index);
        var eng = createEngine(index);
        if (engineCache) engineCache.set(index, eng);
        return eng;
    }

    function resolveEngine(x) {
        if (x === undefined || x === null) {
            if (root.COOGLE_INDEX) return engineFor(root.COOGLE_INDEX);
            throw new Error('Coogle: no index given and window.COOGLE_INDEX is not loaded');
        }
        if (isEngine(x)) return x;
        if (isIndex(x)) return engineFor(x);
        return x; /* assume engine-shaped */
    }

    function resolveEnv(x, allowNull) {
        if (x === undefined || x === null) {
            if (root.COOGLE_INDEX) return engineFor(root.COOGLE_INDEX).env;
            return null;
        }
        if (isEngine(x)) return x.env;
        if (isEnv(x)) return x;
        if (isIndex(x)) return engineFor(x).env;
        if (x.env && isEnv(x.env)) return x.env;
        if (x.aliases) return ctype_env_from_aliases(x.aliases);
        return null;
    }

    /* Coogle.search(query, index?, maxOut?) ->
     *   { ok, error, hits:[{entry, cost, rank, idx}], query } */
    function search(query, index, maxOut) {
        var eng = resolveEngine(index);
        var res = search_run(eng, query, maxOut);
        var hits = new Array(res.hits.length);
        for (var i = 0; i < res.hits.length; i++) {
            var h = res.hits[i];
            hits[i] = { entry: eng.entries[h.idx], cost: h.cost, rank: i + 1, idx: h.idx };
        }
        return { ok: res.ok, error: res.error, hits: hits, query: res.query };
    }

    /* Coogle.parseQuery(raw, index?) -> SearchQuery with .ok mirroring .valid */
    function parseQuery(raw, index) {
        var env = resolveEnv(index, true);
        var q = new_query();
        search_query_parse(q, raw, env);
        q.ok = q.valid;
        return q;
    }

    /* Coogle.scoreSignature: accepts (engineOrIndex, qsig, csig) or (qsig, csig, index?) */
    function scoreSignature(a, b, c) {
        if (isEngine(a) || isEnv(a) || isIndex(a)) {
            var env = resolveEnv(a, false);
            return search_score_signature({ env: env }, b, c);
        }
        var eng = resolveEngine(c);
        return search_score_signature(eng, a, b);
    }

    /* Coogle.typeCost: accepts (engineOrIndex, qtype, ctype) or (qtype, ctype, index?) */
    function typeCost(a, b, c) {
        if (isEngine(a) || isEnv(a) || isIndex(a)) {
            return ctype_cost(resolveEnv(a, false), b, c);
        }
        return ctype_cost(resolveEnv(c, true), a, b);
    }

    Coogle.NLIBS = COOGLE_NLIBS;
    Coogle.LIBS = COOGLE_LIBS;
    Coogle.MAX_COST = COOGLE_MAX_COST;
    Coogle.MAX_QUERY = COOGLE_MAX_QUERY;
    Coogle.F = {
        ALLOC: COOGLE_F_ALLOC, FREES: COOGLE_F_FREES, MUTATES: COOGLE_F_MUTATES,
        STATIC_BUF: COOGLE_F_STATIC_BUF, THREADSAFE: COOGLE_F_THREADSAFE,
        REENTRANT: COOGLE_F_REENTRANT, DEPRECATED: COOGLE_F_DEPRECATED,
        DANGEROUS: COOGLE_F_DANGEROUS, REVIEWED: COOGLE_F_REVIEWED
    };
    Coogle.OWN = {
        NONE: COOGLE_OWN_NONE, OWNED: COOGLE_OWN_OWNED,
        BORROWED: COOGLE_OWN_BORROWED, STATIC: COOGLE_OWN_STATIC
    };
    Coogle.FLAG_NAMES = ['alloc', 'frees', 'mutates', 'static-buf', 'threadsafe',
                         'reentrant', 'deprecated', 'dangerous', 'reviewed'];
    Coogle.OWN_NAMES = ['none', 'owned', 'borrowed', 'static'];

    /* search.c helpers */
    Coogle.libIndex = coogle_lib_index;
    Coogle.sinceYear = coogle_since_year;
    Coogle.nameTokens = coogle_name_tokens;
    Coogle.flagBit = flag_bit;
    Coogle.parseStdValue = parse_std_value;

    /* ctype_norm.c helpers */
    Coogle.aliasEnvFromAliases = ctype_env_from_aliases;
    Coogle.ctypeTypeEqual = ctype_type_equal;
    Coogle.ctypeIsVoidPtr = ctype_is_void_ptr;
    Coogle.ctypeClassOfCanon = ctype_class_of_canon;
    Coogle.ctypeClassOfType = ctype_class_of_type;
    Coogle.ctypeClassName = ctype_class_name;
    Coogle.ctypeIsIntegerFamily = ctype_is_integer_family;

    /* Lower-level parallel API (mirrors the C function names). */
    Coogle.ctype_cost = ctype_cost;
    Coogle.search_score_signature = search_score_signature;
    Coogle.search_query_parse = search_query_parse;
    Coogle.search_run = search_run;
    Coogle.newQuery = new_query;
    Coogle._resolveEnv = resolveEnv;

    /* High-level API */
    Coogle.createEngine = createEngine;
    Coogle.engineFor = engineFor;
    Coogle.search = search;
    Coogle.parseQuery = parseQuery;
    Coogle.scoreSignature = scoreSignature;
    Coogle.typeCost = typeCost;
})(typeof window !== 'undefined' ? window : globalThis);
