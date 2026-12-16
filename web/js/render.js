/* render.js - HTML builders for Coogle's home, results and detail views.
 *
 * Classic script; attaches to window.Coogle.render. All data-derived strings
 * are HTML-escaped here. Event handling lives in app.js (no inline handlers).
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};
    var H = Coogle.highlight || {};
    var R = Coogle.router || {};

    function esc(s) {
        if (s === null || s === undefined) return '';
        return String(s)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#39;');
    }

    function detailHref(id) {
        if (R.buildDetailHash) return R.buildDetailHash(id);
        return '#e=' + encodeURIComponent(id == null ? '' : String(id));
    }

    function searchHref(q) {
        if (R.buildSearchHash) return R.buildSearchHash(q);
        return '#q=' + encodeURIComponent(q == null ? '' : String(q));
    }

    function basename(id) {
        if (!id) return '';
        var s = String(id);
        var i = s.lastIndexOf('/');
        return i >= 0 ? s.slice(i + 1) : s;
    }

    function libOf(id) {
        if (!id) return '';
        var s = String(id);
        var i = s.indexOf('/');
        return i >= 0 ? s.slice(0, i) : '';
    }

    function highlightSig(sig, typeInfo) {
        if (H.signature) return H.signature(sig || '', typeInfo);
        return esc(sig || '');
    }

    function highlightCode(code, typeInfo) {
        if (H.code) return H.code(code || '', typeInfo);
        return esc(code || '');
    }

    /* ------------------------------------------------------------------ */
    /* Chips and badges                                                    */
    /* ------------------------------------------------------------------ */

    function chips(entry) {
        if (!entry) return '';
        var out = '';
        var alloc = entry.alloc;
        if (alloc) {
            var fw = entry.free_with || (alloc && alloc.free_with) || null;
            if (fw) {
                out += '<span class="chip chip-alloc" title="Allocates memory; release with ' + esc(fw) + '">🟥 allocates → ' + esc(basename(fw)) + '()</span>';
            } else {
                out += '<span class="chip chip-alloc" title="Allocates memory (free function not documented)">🟥 allocates</span>';
            }
        }
        if (entry.mut && entry.mut.length) {
            out += '<span class="chip chip-mut" title="Modifies arguments in place">🟧 mutates ' + esc(entry.mut.join(', ')) + '</span>';
        }
        if (entry.own === 3 || ((entry.flags || 0) & 8)) {
            out += '<span class="chip chip-static" title="Returns a pointer to a static internal buffer, overwritten on the next call">🟨 static buffer</span>';
        }
        if (entry.thread === false) {
            out += '<span class="chip chip-thread" title="Not thread-safe">⚠ not thread-safe</span>';
        }
        if (entry.dangerous === true) {
            out += '<span class="chip chip-danger" title="Dangerous API">☠ dangerous</span>';
        }
        if (entry.deprecated === true) {
            out += '<span class="chip chip-deprecated" title="Deprecated">deprecated</span>';
        }
        if (entry.stub === true) {
            out += '<span class="badge badge-stub" title="Prototype only; no documentation yet">no docs yet</span>';
        }
        if (entry.reviewed === false) {
            out += '<span class="badge badge-unreviewed" title="Not yet reviewed by a human">unreviewed</span>';
        }
        return out;
    }

    /* Derive index-like flags from a full doc (used when the index entry is unavailable). */
    function indexLikeFromDoc(doc) {
        var mem = doc.memory || {};
        var saf = doc.safety || {};
        var ret = doc.returns || {};
        var alloc = (mem.allocates && typeof mem.allocates === 'object') ? mem.allocates : null;
        var ownMap = { none: 0, owned: 1, borrowed: 2, static: 3 };
        var flags = 0;
        if (alloc) flags |= 1;
        if (mem.frees === true) flags |= 2;
        if (mem.mutates && mem.mutates.length) flags |= 4;
        if (ret.ownership === 'static') flags |= 8;
        if (saf.thread_safe === true) flags |= 16;
        if (saf.reentrant === true) flags |= 32;
        if (saf.deprecated === true) flags |= 64;
        if (saf.dangerous === true) flags |= 128;
        if (doc.reviewed === true) flags |= 256;
        return {
            alloc: alloc,
            free_with: alloc ? (alloc.free_with || null) : null,
            mut: mem.mutates || [],
            own: ownMap[ret.ownership] !== undefined ? ownMap[ret.ownership] : 0,
            thread: saf.thread_safe,
            dangerous: saf.dangerous,
            deprecated: saf.deprecated,
            reviewed: doc.reviewed,
            stub: doc.stub,
            flags: flags
        };
    }

    function metaBadges(entry) {
        return '<span class="meta-badges">' +
            '<span class="badge badge-lib">' + esc(entry.lib) + '</span>' +
            '<span class="sep" aria-hidden="true">·</span>' +
            '<span class="badge badge-header">' + esc(entry.header) + '</span>' +
            '<span class="sep" aria-hidden="true">·</span>' +
            '<span class="badge badge-since">' + esc(entry.since || 'unknown') + '</span>' +
            '</span>';
    }

    /* ------------------------------------------------------------------ */
    /* Home                                                                */
    /* ------------------------------------------------------------------ */

    var EXAMPLES = [
        'strtok',
        'char * -> char * -> char *',
        '_ -> size_t is:alloc',
        'FILE* -> _ +libc',
        'void *(size_t)',
        'SDL_Window* -> _'
    ];

    function home() {
        var ex = '';
        for (var i = 0; i < EXAMPLES.length; i++) {
            var q = EXAMPLES[i];
            ex += '<li><a class="example-link" href="' + esc(searchHref(q)) + '"><code>' + esc(q) + '</code></a></li>';
        }
        return '' +
            '<section class="home" aria-labelledby="home-title">' +
            '  <h1 id="home-title" class="home-title">Search C APIs by name or by signature</h1>' +
            '  <p class="home-lead">Coogle is a Hoogle-style search engine for C libraries: the C standard library, POSIX, Win32 basics, SDL3, raylib, libcurl and GLFW.</p>' +
            '  <p class="home-lead">Type a function name, a rough type signature in Hoogle style (<code>a -&gt; b -&gt; c</code>) or C style (<code>char *(const char *, int)</code>), and combine it with filters such as <code>+libc</code>, <code>-win32</code>, <code>h:stdio.h</code>, <code>is:alloc</code> or <code>std:&lt;=c99</code>. Use <code>_</code> as a wildcard for any type and omit the return type with <code>(char *, char *)</code>.</p>' +
            '  <div class="panel examples-panel">' +
            '    <h2>Example searches</h2>' +
            '    <ul class="example-list">' + ex + '</ul>' +
            '  </div>' +
            '  <div class="home-tips">' +
            '    <p><strong>Signature queries:</strong> <code>char * -> char * -> char *</code> (last item is the return type), <code>_ -> size_t is:alloc</code> (anything returning an integer-like size type), <code>FILE* -> _ +libc</code>, <code>void *(size_t)</code>.</p>' +
            '    <p><strong>Name queries:</strong> <code>strtok</code>, <code>createwin</code> (matches <code>SDL_CreateWindow</code> at a word boundary), <code>fre</code> (fuzzy matches).</p>' +
            '    <p><strong>Behavior filters:</strong> <code>is:alloc</code>, <code>is:frees</code>, <code>is:mutates</code>, <code>is:static-buf</code>, <code>is:threadsafe</code>, <code>is:reentrant</code>, <code>is:deprecated</code>, <code>is:dangerous</code>, <code>is:reviewed</code> and <code>not:flag</code> to negate.</p>' +
            '  </div>' +
            '</section>';
    }

    /* ------------------------------------------------------------------ */
    /* Results                                                             */
    /* ------------------------------------------------------------------ */

    function resultItem(entry, idx, selected, typeInfo) {
        var chipsHtml = chips(entry);
        return '' +
            '<li class="result-item' + (entry.stub ? ' is-stub' : '') + (selected ? ' selected' : '') + '" data-idx="' + idx + '" data-id="' + esc(entry.id) + '">' +
            '  <a class="result-link" href="' + esc(detailHref(entry.id)) + '"' + (selected ? ' aria-current="true"' : '') + '>' +
            '    <div class="result-sig"><code class="sig">' + highlightSig(entry.sig, typeInfo) + '</code></div>' +
            '    <div class="result-meta">' + metaBadges(entry) + '<span class="chips">' + chipsHtml + '</span></div>' +
            '    <p class="result-summary">' + esc(entry.summary) + '</p>' +
            '  </a>' +
            '</li>';
    }

    /* results: renders the <ol> of hits (already sliced by app). */
    function results(hits, selected, typeInfo) {
        var out = '<ol id="results" class="results" aria-label="Search results">';
        for (var i = 0; i < hits.length; i++) {
            out += resultItem(hits[i].entry, i, i === selected, typeInfo);
        }
        out += '</ol>';
        return out;
    }

    function errorPanel(message) {
        return '<div class="notice notice-error" role="alert"><strong>Query error:</strong> ' + esc(message) +
            '<div class="notice-hint">Check the filter cheat sheet in the sidebar or try a simpler query, e.g. <code>strtok</code> or <code>char * -&gt; int</code>.</div></div>';
    }

    function noResults(effectiveQuery) {
        return '<div class="empty-state">' +
            '<p class="empty-title">No functions match <code>' + esc(effectiveQuery) + '</code>.</p>' +
            '<p class="empty-hint">Try a shorter name, a looser signature (use <code>_</code> wildcards) or remove a filter.</p>' +
            '<p class="empty-hint">Examples: <a href="' + esc(searchHref('strtok')) + '"><code>strtok</code></a>, <a href="' + esc(searchHref('char * -> char * -> char *')) + '"><code>char * -&gt; char * -&gt; char *</code></a>, <a href="' + esc(searchHref('_ -> size_t is:alloc')) + '"><code>_ -&gt; size_t is:alloc</code></a></p>' +
            '</div>';
    }

    /* ------------------------------------------------------------------ */
    /* Detail view                                                         */
    /* ------------------------------------------------------------------ */

    function boolVal(v) {
        if (v === true) return '<span class="val val-yes">yes</span>';
        if (v === false) return '<span class="val val-no">no</span>';
        return '<span class="val val-unknown">unknown</span>';
    }

    function ownershipBadge(own) {
        switch (own) {
            case 'owned': return '<span class="own own-owned">owned — caller frees</span>';
            case 'borrowed': return '<span class="own own-borrowed">borrowed</span>';
            case 'static': return '<span class="own own-static">static buffer</span>';
            case 'none': return '<span class="own own-none">none</span>';
            default: return '<span class="own own-none">' + esc(own || 'unknown') + '</span>';
        }
    }

    function entryLink(id) {
        if (!id) return '';
        var name = basename(id);
        var lib = libOf(id);
        return '<a class="entry-link" href="' + esc(detailHref(id)) + '" title="' + esc(id) + '"><code>' + esc(name) + '</code>' +
            (lib ? '<span class="entry-lib">' + esc(lib) + '</span>' : '') + '</a>';
    }

    function entryLinks(ids) {
        if (!ids || !ids.length) return '<span class="muted">—</span>';
        var out = '<span class="link-chips">';
        for (var i = 0; i < ids.length; i++) out += entryLink(ids[i]);
        out += '</span>';
        return out;
    }

    function paramRows(params) {
        if (!params || !params.length) {
            return '<p class="muted">No parameters.</p>';
        }
        var rows = '';
        for (var i = 0; i < params.length; i++) {
            var p = params[i] || {};
            var dir = p.dir || 'in';
            var dirClass = (dir === 'out' || dir === 'inout') ? ('dir-' + dir) : 'dir-in';
            var nullable = p.nullable === true ? '<span class="val val-yes">yes</span>'
                : p.nullable === false ? '<span class="val val-no">no</span>'
                : '<span class="val val-unknown">—</span>';
            var desc = p.desc ? '<span class="param-desc">' + esc(p.desc) + '</span>' : '<span class="muted">No description.</span>';
            var extra = '';
            if (p.size_param) extra += '<div class="param-extra">Sized by <code>' + esc(p.size_param) + '</code>.</div>';
            if (p.nul_terminated === true) extra += '<div class="param-extra">NUL-terminated.</div>';
            else if (p.nul_terminated === false) extra += '<div class="param-extra">Not NUL-terminated.</div>';
            rows += '<tr>' +
                '<td class="p-name"><code>' + esc(p.name || '') + '</code></td>' +
                '<td class="p-dir"><span class="dir ' + dirClass + '">' + esc(dir) + '</span></td>' +
                '<td class="p-null">' + nullable + '</td>' +
                '<td class="p-desc">' + desc + extra + '</td>' +
                '</tr>';
        }
        return '<div class="table-wrap"><table class="params-table">' +
            '<thead><tr><th scope="col">Name</th><th scope="col">Dir</th><th scope="col">Nullable</th><th scope="col">Description</th></tr></thead>' +
            '<tbody>' + rows + '</tbody></table></div>';
    }

    function detail(doc, indexEntry, typeInfo, backQuery) {
        var entry = indexEntry || indexLikeFromDoc(doc);
        var header = doc.header || '';
        var sig = doc.signature || '';
        var summary = doc.summary || '';
        var params = doc.params || [];
        var ret = doc.returns || {};
        var errno = doc.errno || [];
        var mem = doc.memory || {};
        var saf = doc.safety || {};
        var impl = doc.implementation || '';
        var pitfalls = doc.pitfalls || [];
        var example = doc.example || '';
        var seeAlso = doc.see_also || [];
        var tags = doc.tags || [];
        var stub = doc.stub === true;

        var backHref = backQuery ? searchHref(backQuery) : '#';
        var html = '<article class="detail" aria-labelledby="detail-title">';

        /* breadcrumb */
        html += '<nav class="breadcrumb" aria-label="Breadcrumb">' +
            '<a class="back-link" href="' + esc(backHref) + '">← Back to results</a>' +
            '<span class="crumb-sep" aria-hidden="true">/</span>' +
            '<span class="crumb-lib">' + esc(doc.lib || '') + '</span>' +
            '<span class="crumb-sep" aria-hidden="true">/</span>' +
            '<span class="crumb-name">' + esc(doc.name || '') + '</span>' +
            '</nav>';

        /* header */
        html += '<header class="detail-head">' +
            '<h1 id="detail-title" class="detail-title"><code>' + esc(doc.name || '') + '</code></h1>' +
            '<div class="result-meta">' + metaBadges(doc) + '<span class="chips">' + chips(entry) + '</span></div>' +
            (summary ? '<p class="detail-summary">' + esc(summary) + '</p>' : '') +
            '</header>';

        if (stub) {
            html += '<div class="notice notice-stub" role="note"><strong>No documentation yet.</strong> ' +
                'This entry only has the prototype extracted from <code>' + esc(header || 'the headers') + '</code>. ' +
                'Parameters, behavior, memory ownership and safety notes have not been written for it yet.</div>';
        }

        /* Synopsis */
        html += '<section class="panel" aria-labelledby="h-synopsis">' +
            '<h2 id="h-synopsis">Synopsis</h2>' +
            (header ? '<div class="include-line"><code>#include &lt;' + esc(header) + '&gt;</code></div>' : '') +
            '<pre class="sig-block"><code class="sig">' + highlightSig(sig, typeInfo) + '</code></pre>' +
            '</section>';

        /* Parameters */
        html += '<section class="panel" aria-labelledby="h-params">' +
            '<h2 id="h-params">Parameters</h2>' + paramRows(params) + '</section>';

        if (stub) {
            /* Stub entries: skip the empty documentation panels, keep cross references if any. */
            if (seeAlso.length) {
                html += '<section class="panel" aria-labelledby="h-see-also"><h2 id="h-see-also">See also</h2>' + entryLinks(seeAlso) + '</section>';
            }
            if (tags.length) {
                html += '<section class="panel" aria-labelledby="h-tags"><h2 id="h-tags">Tags</h2>' + tagList(tags) + '</section>';
            }
            html += '</article>';
            return html;
        }

        /* Return value */
        var retHtml = '';
        if (ret.desc) retHtml += '<p class="ret-desc">' + esc(ret.desc) + '</p>';
        else retHtml += '<p class="muted">No return value documented.</p>';
        retHtml += '<dl class="kv">' +
            '<dt>Ownership</dt><dd>' + ownershipBadge(ret.ownership) + '</dd>';
        if (ret.on_error !== null && ret.on_error !== undefined && ret.on_error !== '') {
            retHtml += '<dt>On error</dt><dd>' + esc(ret.on_error) + '</dd>';
        }
        retHtml += '</dl>';
        html += '<section class="panel" aria-labelledby="h-returns"><h2 id="h-returns">Return value</h2>' + retHtml + '</section>';

        /* Errors / errno */
        var errHtml = '';
        if (errno.length) {
            errHtml += '<ul class="errno-list">';
            for (var e = 0; e < errno.length; e++) errHtml += '<li><code>' + esc(errno[e]) + '</code></li>';
            errHtml += '</ul>';
        } else {
            errHtml += '<p class="muted">No <code>errno</code> values documented.</p>';
        }
        html += '<section class="panel" aria-labelledby="h-errors"><h2 id="h-errors">Errors &amp; errno</h2>' + errHtml + '</section>';

        /* Memory & ownership */
        var alloc = mem.allocates;
        var allocHtml;
        if (alloc && typeof alloc === 'object') {
            allocHtml = '<span class="val val-yes">yes</span>';
            if (alloc.what) allocHtml += ' — ' + esc(alloc.what);
            var fw = alloc.free_with;
            if (fw) allocHtml += ' · free with ' + entryLink(fw);
            else allocHtml += ' · <span class="muted">no free function documented</span>';
        } else {
            allocHtml = '<span class="val val-no">no</span>';
        }
        var mutHtml = (mem.mutates && mem.mutates.length)
            ? mem.mutates.map(function (m) { return '<code>' + esc(m) + '</code>'; }).join(', ')
            : '<span class="muted">none</span>';
        var rpi = mem.returns_ptr_into;
        var rpiHtml;
        if (rpi === 'static') rpiHtml = '<span class="val val-yes">static buffer</span>';
        else if (rpi) rpiHtml = '<code>' + esc(rpi) + '</code>';
        else rpiHtml = '<span class="muted">—</span>';
        html += '<section class="panel" aria-labelledby="h-memory"><h2 id="h-memory">Memory &amp; ownership</h2>' +
            '<dl class="kv">' +
            '<dt>Allocates</dt><dd>' + allocHtml + '</dd>' +
            '<dt>Frees</dt><dd>' + (mem.frees === true ? '<span class="val val-yes">yes</span>' : '<span class="val val-no">no</span>') + '</dd>' +
            '<dt>Mutates</dt><dd>' + mutHtml + '</dd>' +
            '<dt>Returns pointer into</dt><dd>' + rpiHtml + '</dd>' +
            '<dt>Lifetime pair</dt><dd>' + (mem.pair ? entryLink(mem.pair) : '<span class="muted">—</span>') + '</dd>' +
            '<dt>Hidden state</dt><dd>' + (mem.hidden_state ? esc(mem.hidden_state) : '<span class="muted">none</span>') + '</dd>' +
            '</dl></section>';

        /* Thread & signal safety */
        html += '<section class="panel" aria-labelledby="h-safety"><h2 id="h-safety">Thread &amp; signal safety</h2>' +
            '<dl class="kv kv-safety">' +
            '<dt>Thread-safe</dt><dd>' + boolVal(saf.thread_safe) + '</dd>' +
            '<dt>Reentrant</dt><dd>' + boolVal(saf.reentrant) + '</dd>' +
            '<dt>Async-signal-safe</dt><dd>' + boolVal(saf.async_signal_safe) + '</dd>' +
            '<dt>Bounds checked</dt><dd>' + boolVal(saf.bounds_checked) + '</dd>' +
            '<dt>Deprecated</dt><dd>' + boolVal(saf.deprecated) + '</dd>' +
            '<dt>Dangerous</dt><dd>' + boolVal(saf.dangerous) + '</dd>' +
            '<dt>Alternatives</dt><dd>' + entryLinks(saf.alternatives) + '</dd>' +
            '</dl></section>';

        /* How it works */
        html += '<section class="panel" aria-labelledby="h-impl"><h2 id="h-impl">How it works</h2>' +
            (impl ? '<p class="prose">' + esc(impl) + '</p>' : '<p class="muted">No implementation notes documented.</p>') +
            '</section>';

        /* Pitfalls */
        var pitHtml;
        if (pitfalls.length) {
            pitHtml = '<ul class="pitfalls">';
            for (var pi = 0; pi < pitfalls.length; pi++) pitHtml += '<li>' + esc(pitfalls[pi]) + '</li>';
            pitHtml += '</ul>';
        } else {
            pitHtml = '<p class="muted">No pitfalls documented.</p>';
        }
        html += '<section class="panel" aria-labelledby="h-pitfalls"><h2 id="h-pitfalls">Pitfalls</h2>' + pitHtml + '</section>';

        /* Example */
        if (example) {
            html += '<section class="panel" aria-labelledby="h-example"><h2 id="h-example">Example</h2>' +
                '<div class="example-block">' +
                '<div class="code-head"><span class="code-title">C</span><button type="button" class="copy-btn" aria-label="Copy example code">Copy</button></div>' +
                '<pre class="code"><code class="c-code">' + highlightCode(example, typeInfo) + '</code></pre>' +
                '</div></section>';
        }

        /* See also */
        if (seeAlso.length) {
            html += '<section class="panel" aria-labelledby="h-see-also"><h2 id="h-see-also">See also</h2>' + entryLinks(seeAlso) + '</section>';
        }

        /* Uncertain notes */
        if (doc.notes_uncertain && doc.notes_uncertain.length) {
            var unc = '';
            for (var ui = 0; ui < doc.notes_uncertain.length; ui++) unc += '<li>' + esc(doc.notes_uncertain[ui]) + '</li>';
            html += '<section class="panel panel-uncertain" aria-labelledby="h-uncertain"><h2 id="h-uncertain">Uncertain notes</h2><ul class="pitfalls">' + unc + '</ul></section>';
        }

        /* Tags */
        if (tags.length) {
            html += '<section class="panel" aria-labelledby="h-tags"><h2 id="h-tags">Tags</h2>' + tagList(tags) + '</section>';
        }

        html += '</article>';
        return html;
    }

    function tagList(tags) {
        var out = '<div class="tags">';
        for (var i = 0; i < tags.length; i++) out += '<span class="tag">#' + esc(tags[i]) + '</span>';
        out += '</div>';
        return out;
    }

    function detailLoading(id) {
        return '<div class="detail-state" role="status"><p class="loading-text">Loading documentation for <code>' + esc(id) + '</code>…</p></div>';
    }

    function detailError(id, kind, lib) {
        if (kind === 'notfound') {
            return '<div class="detail-state"><div class="notice notice-error" role="alert"><strong>Entry not found:</strong> no documentation entry with id <code>' + esc(id) + '</code> exists in this database.' +
                '<div class="notice-hint"><a class="back-link" href="#">← Back to search</a></div></div></div>';
        }
        return '<div class="detail-state"><div class="notice notice-error" role="alert"><strong>Could not load documentation.</strong> ' +
            'The data file <code>db/' + esc(lib || '?') + '.js</code> could not be loaded for <code>' + esc(id) + '</code>. Make sure the <code>db/</code> folder is complete.' +
            '<div class="notice-hint"><button type="button" class="btn-small" data-retry="1">Retry</button> <a class="back-link" href="#">← Back to search</a></div></div></div>';
    }

    function fatal(message) {
        return '<div class="detail-state"><div class="notice notice-error" role="alert"><strong>Coogle data is not available.</strong> ' + esc(message) + '</div></div>';
    }

    Coogle.render = {
        esc: esc,
        basename: basename,
        chips: chips,
        indexLikeFromDoc: indexLikeFromDoc,
        home: home,
        results: results,
        resultItem: resultItem,
        errorPanel: errorPanel,
        noResults: noResults,
        detail: detail,
        detailLoading: detailLoading,
        detailError: detailError,
        fatal: fatal,
        EXAMPLES: EXAMPLES
    };
})(typeof window !== 'undefined' ? window : globalThis);
