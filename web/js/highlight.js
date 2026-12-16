/* highlight.js - tiny C tokenizer for Coogle signatures and example code.
 *
 * Classic script; attaches to window.Coogle.highlight.
 * Syntax colors (see css/coogle.css):
 *   .tok-type    cyan      types (builtins + aliases + known type names)
 *   .tok-kw      purple    C keywords / qualifiers / attributes
 *   .tok-fn      yellow    function names (and calls in code)
 *   .tok-param   grey italic  parameter names in signatures
 *   .tok-ptr / .tok-punct  pink  pointers and punctuation
 *   .tok-str / .tok-num / .tok-comment / .tok-pre
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};

    function esc(s) {
        if (s === null || s === undefined) return '';
        return String(s)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#39;');
    }

    function is_digit(c) { return c >= 48 && c <= 57; }
    function is_upper(c) { return c >= 65 && c <= 90; }
    function is_lower(c) { return c >= 97 && c <= 122; }
    function is_alpha(c) { return is_upper(c) || is_lower(c); }
    function is_alnum(c) { return is_alpha(c) || is_digit(c); }

    var BUILTIN_TYPES = [
        'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed', 'unsigned',
        '_Bool', 'bool', '_Complex', '_Imaginary', '__complex__',
        '__int128', '__int64', '__int32', '__int16', '__int8',
        '__signed', '__signed__', '__unsigned', '__unsigned__'
    ];

    var KEYWORDS = [
        'auto', 'break', 'case', 'const', 'continue', 'default', 'do', 'else', 'enum',
        'extern', 'for', 'goto', 'if', 'inline', 'register', 'restrict', 'return',
        'sizeof', 'static', 'struct', 'switch', 'typedef', 'union', 'volatile', 'while',
        '_Alignas', '_Alignof', '_Atomic', '_Generic', '_Noreturn', '_Static_assert',
        '_Thread_local', '__attribute__', '__attribute', '__declspec', '__asm__', '__asm',
        '__restrict', '__restrict__', '__inline', '__inline__', '__extension__',
        '__cdecl', '__stdcall', '__fastcall', '__vectorcall',
        'NULL', 'true', 'false', 'nullptr',
        'WINAPI', 'SDLCALL', 'RLAPI', 'CURL_EXTERN', 'GLFWAPI', 'WINAPIV', 'CALLBACK',
        'APIENTRY', 'DECLSPEC_IMPORT', 'DECLSPEC_EXPORT', 'DECLSPEC_NORETURN'
    ];

    var STRUCT_KEYWORDS = ['struct', 'union', 'enum', 'const', 'volatile', 'restrict', 'static', 'extern', 'inline', 'typedef', 'register', 'auto'];

    /* Build the type/keyword lookup tables used by the tokenizer. */
    function buildTypeSet(index) {
        var types = Object.create(null);
        var keywords = Object.create(null);
        var i;
        for (i = 0; i < BUILTIN_TYPES.length; i++) types[BUILTIN_TYPES[i]] = true;
        for (i = 0; i < KEYWORDS.length; i++) keywords[KEYWORDS[i]] = true;

        /* Known C / Win32 / library type names from the parser. */
        if (Coogle.cdecl && Coogle.cdecl.KNOWN_TYPES) {
            var kt = Coogle.cdecl.KNOWN_TYPES;
            for (i = 0; i < kt.length; i++) {
                if (STRUCT_KEYWORDS.indexOf(kt[i]) === -1) types[kt[i]] = true;
            }
        }

        /* Every base type spelling from the alias table (parsed/canonicalized). */
        var aliases = index && index.aliases;
        if (aliases && Coogle.cdecl) {
            var p = { error: null };
            var keys = Object.keys(aliases);
            for (var ci = 0; ci < keys.length; ci++) {
                var members = aliases[keys[ci]];
                if (!Array.isArray(members)) continue;
                for (var mi = 0; mi < members.length; mi++) {
                    if (typeof members[mi] !== 'string') continue;
                    p.error = null;
                    var t = Coogle.cdecl.cdecl_parse_type(p, members[mi]);
                    if (!t) continue;
                    var canon = Coogle.cdecl.ctype_canon(t);
                    if (/^[A-Za-z_][A-Za-z0-9_]*$/.test(canon) && !keywords[canon]) types[canon] = true;
                }
            }
        }

        /* Base type names appearing in every normalized signature (covers struct
         * and handle types such as FILE, SDL_WindowFlags, curl_slist, ...). */
        var entries = (index && index.entries) || [];
        for (var ei = 0; ei < entries.length; ei++) {
            var norm = entries[ei].norm;
            if (!norm) continue;
            var re = /[A-Za-z_][A-Za-z0-9_]*/g;
            var m;
            while ((m = re.exec(norm)) !== null) {
                var w = m[0];
                if (w !== '_' && !keywords[w]) types[w] = true;
            }
        }
        return { types: types, keywords: keywords };
    }

    function collectTypes(typeInfo) {
        if (!typeInfo) return { types: Object.create(null), keywords: Object.create(null) };
        return typeInfo;
    }

    /* Tokenize C-ish text (mode 'sig' or 'code') into escaped, highlighted HTML. */
    function highlight(text, typeInfo, mode) {
        text = text == null ? '' : String(text);
        var info = collectTypes(typeInfo);
        var types = info.types, kws = info.keywords;
        var out = [];
        var i = 0, n = text.length;
        var depth = 0, seenFn = false, atLineStart = true;

        function span(cls, s) {
            out.push('<span class="' + cls + '">' + esc(s) + '</span>');
        }

        while (i < n) {
            var ch = text[i];

            /* whitespace */
            if (ch === ' ' || ch === '\t' || ch === '\r' || ch === '\n') {
                var j = i + 1;
                while (j < n && (text[j] === ' ' || text[j] === '\t' || text[j] === '\r' || text[j] === '\n')) j++;
                var ws = text.slice(i, j);
                out.push(esc(ws));
                if (ws.indexOf('\n') !== -1) atLineStart = true;
                i = j;
                continue;
            }

            /* comments */
            if (ch === '/' && text[i + 1] === '/') {
                var jl = i + 2;
                while (jl < n && text[jl] !== '\n') jl++;
                span('tok-comment', text.slice(i, jl));
                i = jl;
                atLineStart = false;
                continue;
            }
            if (ch === '/' && text[i + 1] === '*') {
                var jb = i + 2;
                while (jb < n && !(text[jb] === '*' && text[jb + 1] === '/')) jb++;
                jb = jb < n ? jb + 2 : n;
                span('tok-comment', text.slice(i, jb));
                i = jb;
                atLineStart = false;
                continue;
            }

            /* preprocessor directive (code mode, '#' at line start) */
            if (mode === 'code' && ch === '#' && atLineStart) {
                var jd = i + 1;
                while (jd < n && (is_alnum(text.charCodeAt(jd)) || text[jd] === '_')) jd++;
                span('tok-pre', text.slice(i, jd));
                i = jd;
                var ks = i;
                while (ks < n && (text[ks] === ' ' || text[ks] === '\t')) ks++;
                if (ks > i) { out.push(esc(text.slice(i, ks))); i = ks; }
                if (i < n && text[i] === '<') {
                    var ke = i + 1;
                    while (ke < n && text[ke] !== '>' && text[ke] !== '\n') ke++;
                    if (ke < n && text[ke] === '>') ke++;
                    span('tok-str', text.slice(i, ke));
                    i = ke;
                }
                atLineStart = false;
                continue;
            }
            atLineStart = false;

            /* string / char literals */
            if (ch === '"' || ch === "'") {
                var quote = ch;
                var js = i + 1;
                while (js < n && text[js] !== quote && text[js] !== '\n') {
                    if (text[js] === '\\' && js + 1 < n) js++;
                    js++;
                }
                if (js < n && text[js] === quote) js++;
                span('tok-str', text.slice(i, js));
                i = js;
                continue;
            }

            /* numbers */
            if (is_digit(text.charCodeAt(i)) ||
                (ch === '.' && is_digit(text.charCodeAt(i + 1)))) {
                var jn = i + 1;
                while (jn < n && (is_alnum(text.charCodeAt(jn)) || text[jn] === '.' || text[jn] === '_')) jn++;
                span('tok-num', text.slice(i, jn));
                i = jn;
                continue;
            }

            /* identifiers */
            if (is_alpha(text.charCodeAt(i)) || ch === '_') {
                var ji = i + 1;
                while (ji < n && (is_alnum(text.charCodeAt(ji)) || text[ji] === '_')) ji++;
                var word = text.slice(i, ji);
                var cls;
                if (kws[word]) {
                    cls = 'tok-kw';
                } else if (types[word]) {
                    cls = 'tok-type';
                } else {
                    var ka = ji;
                    while (ka < n && (text[ka] === ' ' || text[ka] === '\t')) ka++;
                    var nextCh = ka < n ? text[ka] : '';
                    if (mode === 'sig') {
                        if (depth === 0 && !seenFn && nextCh === '(') {
                            cls = 'tok-fn';
                            seenFn = true;
                        } else if (depth >= 1 && !seenFn) {
                            cls = 'tok-param';
                        } else if (depth >= 1 && nextCh !== '(') {
                            cls = 'tok-param';
                        } else {
                            cls = 'tok-id';
                        }
                    } else {
                        cls = nextCh === '(' ? 'tok-fn' : 'tok-id';
                    }
                }
                span(cls, word);
                i = ji;
                continue;
            }

            /* punctuation */
            if (ch === '.') {
                if (text[i + 1] === '.' && text[i + 2] === '.') {
                    span('tok-punct', '...');
                    i += 3;
                    continue;
                }
                span('tok-op', '.');
                i++;
                continue;
            }
            if (ch === '*') {
                span('tok-ptr', '*');
                i++;
                continue;
            }
            if (ch === '(' || ch === ')' || ch === ',' || ch === ';' ||
                ch === '[' || ch === ']' || ch === '{' || ch === '}') {
                if (ch === '(') depth++;
                else if (ch === ')') { if (depth > 0) depth--; }
                span('tok-punct', ch);
                i++;
                continue;
            }
            if ('+-/%=!<>&|^~?:'.indexOf(ch) !== -1) {
                span('tok-op', ch);
                i++;
                continue;
            }
            out.push(esc(ch));
            i++;
        }
        return out.join('');
    }

    /* Highlight a C signature (function name yellow, params grey-italic). */
    function highlightSignature(sig, typeInfo) {
        return highlight(sig, typeInfo, 'sig');
    }

    /* Highlight C example code. */
    function highlightCode(code, typeInfo) {
        return highlight(code, typeInfo, 'code');
    }

    Coogle.highlight = {
        esc: esc,
        buildTypeSet: buildTypeSet,
        signature: highlightSignature,
        code: highlightCode,
        highlightSignature: highlightSignature,
        highlightCode: highlightCode
    };
})(typeof window !== 'undefined' ? window : globalThis);
