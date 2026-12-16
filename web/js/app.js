/* app.js - Coogle frontend controller: search-as-you-type, hash routing,
 * lazy per-library doc loading, detail view, keyboard shortcuts.
 *
 * Classic script; uses the shared window.Coogle namespace (search, cdecl,
 * highlight, router, render) and window.COOGLE_INDEX / window.COOGLE_DOCS.
 * No fetch/XHR, no ES modules, only relative URLs: works from file://.
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle;
    var doc = root.document;
    if (!Coogle || !doc) return;

    var SEARCH_DEBOUNCE_MS = 80;
    var MAX_RESULTS = 300; /* rendered hits; all hits stay in state.result.hits */

    var index = null;
    var engine = null;
    var typeInfo = null;
    var entries = [];
    var entryById = Object.create(null);
    var libCounts = Object.create(null);
    var knownLibs = Object.create(null);

    var els = {};
    var debounceTimer = null;
    var toastTimer = null;
    var libPromises = Object.create(null);

    var state = {
        view: 'home',          /* 'home' | 'search' | 'detail' */
        query: '',             /* typed text in the search box (without implicit filters) */
        result: null,          /* { ok, error, hits, query } from Coogle.search */
        selected: 0,           /* selected hit index (within rendered hits) */
        libFilter: 'all',      /* library select / sidebar value: 'all' or a lib id */
        unreviewedOnly: false, /* adds not:reviewed to the effective query */
        lastQuery: '',         /* typed query of the results view we came from */
        lastSelected: 0,
        lastScroll: 0,
        detail: null,          /* { id, status, doc, entry, lib, kind, error } */
        detailToken: 0
    };

    /* ------------------------------------------------------------------ */
    /* Helpers                                                             */
    /* ------------------------------------------------------------------ */

    function cancelDebounce() {
        if (debounceTimer) {
            clearTimeout(debounceTimer);
            debounceTimer = null;
        }
    }

    function libOfId(id) {
        var s = String(id || '');
        var i = s.indexOf('/');
        return i > 0 ? s.slice(0, i) : '';
    }

    function showToast(msg) {
        if (!els.toast) return;
        els.toast.textContent = msg;
        els.toast.classList.add('show');
        if (toastTimer) clearTimeout(toastTimer);
        toastTimer = setTimeout(function () {
            els.toast.classList.remove('show');
            toastTimer = null;
        }, 1800);
    }

    /* Effective query = typed query + implicit library filter (+lib) +
     * unreviewed-only toggle (not:reviewed). Typed filters are kept untouched. */
    function effectiveQuery() {
        var parts = [];
        var q = state.query.trim();
        if (q) parts.push(q);
        if (state.libFilter && state.libFilter !== 'all') parts.push('+' + state.libFilter);
        if (state.unreviewedOnly) parts.push('not:reviewed');
        return parts.join(' ');
    }

    function hasActiveImplicitFilters() {
        return (state.libFilter && state.libFilter !== 'all') || state.unreviewedOnly;
    }

    /* ------------------------------------------------------------------ */
    /* Sidebar library list                                                */
    /* ------------------------------------------------------------------ */

    function renderLibList() {
        if (!els.libList) return;
        var libs = (index && index.libs && index.libs.length) ? index.libs : (Coogle.LIBS || []);
        var total = entries.length;
        var html = libButton('all', 'all libraries', total, state.libFilter === 'all');
        for (var i = 0; i < libs.length; i++) {
            var lib = libs[i];
            html += libButton(lib, lib, libCounts[lib] || 0, state.libFilter === lib);
        }
        els.libList.innerHTML = html;
    }

    function libButton(value, label, count, active) {
        return '<li><button type="button" class="lib-item' + (active ? ' active' : '') + '" data-lib="' +
            Coogle.render.esc(value) + '" aria-pressed="' + (active ? 'true' : 'false') + '">' +
            '<span class="lib-name">' + Coogle.render.esc(label) + '</span>' +
            '<span class="lib-count">' + count + '</span></button></li>';
    }

    /* ------------------------------------------------------------------ */
    /* Rendering                                                           */
    /* ------------------------------------------------------------------ */

    function updateDocumentTitle() {
        if (state.view === 'detail' && state.detail) {
            var d = state.detail;
            if (d.status === 'ready') {
                doc.title = (d.doc.name || d.id) + ' — ' + (d.doc.lib || '') + ' — Coogle';
            } else if (d.status === 'loading') {
                doc.title = d.id + ' — Coogle';
            } else {
                doc.title = 'Not found — Coogle';
            }
            return;
        }
        if (state.view === 'search' && state.result) {
            var q = state.query.trim() || effectiveQuery();
            doc.title = (q ? q + ' — ' : '') + 'Coogle';
            return;
        }
        doc.title = 'Coogle — C API search';
    }

    function renderCurrent() {
        if (!els.view) return;
        if (state.view === 'home') {
            els.view.innerHTML = Coogle.render.home(typeInfo);
        } else if (state.view === 'search') {
            renderSearchView();
        } else if (state.view === 'detail') {
            renderDetailView();
        }
    }

    function renderSearchView() {
        var res = state.result;
        if (!res) {
            els.view.innerHTML = '';
            return;
        }
        var eff = effectiveQuery();
        var displayQuery = state.query.trim() ? state.query.trim() : eff;

        var pills = '';
        if (state.libFilter !== 'all') {
            pills += '<button type="button" class="filter-pill" data-clear="lib" aria-label="Clear library filter: ' +
                Coogle.render.esc(state.libFilter) + '">library: <strong>' + Coogle.render.esc(state.libFilter) +
                '</strong> <span aria-hidden="true">×</span></button>';
        }
        if (state.unreviewedOnly) {
            pills += '<button type="button" class="filter-pill" data-clear="unreviewed" aria-label="Clear unreviewed-only filter">' +
                '<strong>unreviewed only</strong> <span aria-hidden="true">×</span></button>';
        }

        var summary;
        if (!res.ok) {
            summary = '<span class="summary-error">Invalid query</span>';
        } else {
            var n = res.hits.length;
            var shown = Math.min(n, MAX_RESULTS);
            summary = '<strong>' + n + '</strong> result' + (n === 1 ? '' : 's') +
                (n > shown ? ' <span class="muted">(showing top ' + shown + ')</span>' : '') +
                ' for <code class="eff-query">' + Coogle.render.esc(displayQuery) + '</code>';
        }

        var html = '<div class="results-head">' +
            '<div class="results-summary" role="status" aria-live="polite">' + summary + '</div>' +
            (pills ? '<div class="active-filters" aria-label="Active filters">' + pills + '</div>' : '') +
            '</div>';

        if (!res.ok) {
            html += Coogle.render.errorPanel(res.error);
        } else if (res.hits.length === 0) {
            html += Coogle.render.noResults(displayQuery);
        } else {
            var shownHits = res.hits.slice(0, MAX_RESULTS);
            html += Coogle.render.results(shownHits, state.selected, typeInfo);
            if (res.hits.length > MAX_RESULTS) {
                html += '<p class="limit-note">Showing the top ' + MAX_RESULTS + ' of ' + res.hits.length +
                    ' matches. Add a library, header or behavior filter to narrow the list.</p>';
            }
        }
        els.view.innerHTML = html;
    }

    function renderDetailView() {
        var d = state.detail;
        if (!d) {
            els.view.innerHTML = '';
            return;
        }
        if (d.status === 'loading') {
            els.view.innerHTML = Coogle.render.detailLoading(d.id);
            return;
        }
        if (d.status === 'error') {
            els.view.innerHTML = Coogle.render.detailError(d.id, d.kind, d.lib);
            return;
        }
        els.view.innerHTML = Coogle.render.detail(d.doc, d.entry, typeInfo, state.lastQuery || '');
    }

    /* ------------------------------------------------------------------ */
    /* Search flow                                                         */
    /* ------------------------------------------------------------------ */

    /* performSearch: run the search for the current input + filters and render.
     * opts.selected  - selection index (default 0)
     * opts.updateHash - replace the URL hash with #q=<typed query> (or clear it)
     * opts.scrollTop  - scroll the window to the top after rendering */
    function performSearch(opts) {
        opts = opts || {};
        cancelDebounce();
        var eff = effectiveQuery();
        state.selected = (opts.selected !== undefined) ? opts.selected : 0;
        state.detailToken++;

        if (eff === '') {
            state.view = 'home';
            state.result = null;
            state.detail = null;
            state.selected = 0;
            if (opts.updateHash) Coogle.router.replace('');
            renderCurrent();
            updateDocumentTitle();
            if (opts.scrollTop && root.scrollTo) root.scrollTo(0, 0);
            return;
        }

        var res = Coogle.search(eff, engine);
        state.result = res;
        state.view = 'search';
        state.detail = null;
        var shown = res.ok ? Math.min(res.hits.length, MAX_RESULTS) : 0;
        if (shown === 0) state.selected = 0;
        else if (!isFinite(state.selected) || state.selected < 0) state.selected = 0;
        else if (state.selected >= shown) state.selected = shown - 1;

        if (opts.updateHash) {
            var typed = state.query.trim();
            Coogle.router.replace(typed ? Coogle.router.buildSearchHash(state.query) : '');
        }
        renderCurrent();
        updateDocumentTitle();
        if (opts.scrollTop && root.scrollTo) root.scrollTo(0, 0);
    }

    function scheduleSearch() {
        cancelDebounce();
        debounceTimer = setTimeout(function () {
            debounceTimer = null;
            performSearch({ updateHash: true, scrollTop: true });
        }, SEARCH_DEBOUNCE_MS);
    }

    function flushSearchOnly() {
        performSearch({ updateHash: true, scrollTop: true });
    }

    function openSelected() {
        if (state.view !== 'search' || !state.result || !state.result.ok) return false;
        var shown = Math.min(state.result.hits.length, MAX_RESULTS);
        if (!shown) return false;
        var idx = Math.max(0, Math.min(state.selected, shown - 1));
        var hit = state.result.hits[idx];
        state.lastQuery = state.query;
        state.lastSelected = idx;
        state.lastScroll = root.scrollY || root.pageYOffset || 0;
        var hash = Coogle.router.buildDetailHash(hit.entry.id);
        if (root.location.hash === hash) routeDetail(hit.entry.id);
        else root.location.hash = hash;
        return true;
    }

    function setSelected(idx, scroll) {
        var hits = (state.result && state.result.ok) ? state.result.hits : [];
        var shown = Math.min(hits.length, MAX_RESULTS);
        if (!shown) return;
        idx = Math.max(0, Math.min(idx, shown - 1));
        var old = els.view.querySelector('.result-item.selected');
        if (old) {
            old.classList.remove('selected');
            var oldLink = old.querySelector('.result-link');
            if (oldLink) oldLink.removeAttribute('aria-current');
        }
        state.selected = idx;
        var el = els.view.querySelector('.result-item[data-idx="' + idx + '"]');
        if (el) {
            el.classList.add('selected');
            var a = el.querySelector('.result-link');
            if (a) a.setAttribute('aria-current', 'true');
            if (scroll && el.scrollIntoView) el.scrollIntoView({ block: 'nearest' });
        }
    }

    /* ------------------------------------------------------------------ */
    /* Lazy doc loading and detail routing                                 */
    /* ------------------------------------------------------------------ */

    function loadLib(lib) {
        if (root.COOGLE_DOCS && root.COOGLE_DOCS[lib]) return Promise.resolve();
        if (libPromises[lib]) return libPromises[lib];
        var p = new Promise(function (resolve, reject) {
            var s = doc.createElement('script');
            s.src = 'db/' + encodeURIComponent(lib) + '.js';
            s.async = true;
            s.onload = function () {
                if (root.COOGLE_DOCS && root.COOGLE_DOCS[lib]) resolve();
                else reject(new Error('db/' + lib + '.js loaded but did not define docs for ' + lib));
            };
            s.onerror = function () {
                delete libPromises[lib]; /* allow a retry later */
                if (s.parentNode) s.parentNode.removeChild(s);
                reject(new Error('failed to load db/' + lib + '.js'));
            };
            (doc.head || doc.documentElement).appendChild(s);
        });
        libPromises[lib] = p;
        return p;
    }

    function routeDetail(id) {
        cancelDebounce();
        state.view = 'detail';
        state.detail = { id: id, status: 'loading', doc: null, entry: null, lib: null, kind: null, error: null };
        var token = ++state.detailToken;
        renderCurrent();
        updateDocumentTitle();
        if (root.scrollTo) root.scrollTo(0, 0);

        var entry = entryById[id] || null;
        var lib = entry ? entry.lib : libOfId(id);
        if (!lib || !knownLibs[lib]) {
            state.detail = { id: id, status: 'error', kind: 'notfound', lib: lib, doc: null, entry: entry, error: null };
            renderCurrent();
            updateDocumentTitle();
            return;
        }
        state.detail.lib = lib;

        /* Fast path: docs for this library are already loaded. */
        if (root.COOGLE_DOCS && root.COOGLE_DOCS[lib]) {
            finishDetail(token, id, lib, entry);
            return;
        }

        loadLib(lib).then(function () {
            if (token !== state.detailToken) return;
            finishDetail(token, id, lib, entry);
        }, function (err) {
            if (token !== state.detailToken) return;
            state.detail = { id: id, status: 'error', kind: 'load', lib: lib, doc: null, entry: entry, error: err && err.message };
            renderCurrent();
            updateDocumentTitle();
        });
    }

    function finishDetail(token, id, lib, entry) {
        if (token !== state.detailToken) return;
        var docs = root.COOGLE_DOCS && root.COOGLE_DOCS[lib];
        var d = docs && docs[id];
        if (!d) {
            state.detail = { id: id, status: 'error', kind: 'notfound', lib: lib, doc: null, entry: entry, error: null };
            renderCurrent();
            updateDocumentTitle();
            return;
        }
        state.detail = { id: id, status: 'ready', doc: d, entry: entry || entryById[id] || null, lib: lib, kind: null, error: null };
        renderCurrent();
        updateDocumentTitle();
    }

    /* ------------------------------------------------------------------ */
    /* Hash routing                                                        */
    /* ------------------------------------------------------------------ */

    function routeSearchFromHash(q) {
        cancelDebounce();
        if (els.q.value !== q) els.q.value = q;
        state.query = q;
        var sameAsLast = (q.trim() !== '' && q.trim() === (state.lastQuery || '').trim());
        var sel = sameAsLast ? state.lastSelected : 0;
        var restoreScroll = sameAsLast ? state.lastScroll : 0;
        state.lastQuery = '';
        state.lastScroll = 0;
        performSearch({ updateHash: false, selected: sel });
        if (root.scrollTo) root.scrollTo(0, sameAsLast ? restoreScroll : 0);
    }

    function onHashChange() {
        var route = Coogle.router.parseHash(root.location.hash);
        if (route.view === 'detail') {
            routeDetail(route.id);
        } else if (route.view === 'search') {
            routeSearchFromHash(route.q);
        } else {
            cancelDebounce();
            state.query = '';
            els.q.value = '';
            state.view = 'home';
            state.result = null;
            state.selected = 0;
            state.detail = null;
            state.detailToken++;
            renderCurrent();
            updateDocumentTitle();
            if (root.scrollTo) root.scrollTo(0, 0);
        }
    }

    function goBackFromDetail() {
        var q = state.lastQuery || '';
        if (q.trim() !== '') {
            var hash = Coogle.router.buildSearchHash(q);
            if (root.location.hash !== hash) root.location.hash = hash;
            else routeSearchFromHash(q);
        } else {
            if (root.location.hash && root.location.hash !== '#') {
                root.location.hash = '';
            } else {
                state.query = '';
                els.q.value = '';
                state.view = 'home';
                state.result = null;
                state.detail = null;
                state.selected = 0;
                renderCurrent();
                updateDocumentTitle();
            }
        }
    }

    function goHome() {
        cancelDebounce();
        state.query = '';
        els.q.value = '';
        state.libFilter = 'all';
        state.unreviewedOnly = false;
        els.libSelect.value = 'all';
        els.unreviewedToggle.checked = false;
        state.lastQuery = '';
        renderLibList();
        state.view = 'home';
        state.result = null;
        state.selected = 0;
        state.detail = null;
        state.detailToken++;
        if (root.location.hash && root.location.hash !== '#') {
            root.location.hash = '';
        } else {
            renderCurrent();
            updateDocumentTitle();
        }
        if (root.scrollTo) root.scrollTo(0, 0);
    }

    function onFiltersChanged() {
        cancelDebounce();
        if (state.view === 'detail') state.detailToken++;
        performSearch({ updateHash: true, scrollTop: true });
    }

    function clearFilter(which) {
        if (which === 'lib') {
            state.libFilter = 'all';
            els.libSelect.value = 'all';
        } else if (which === 'unreviewed') {
            state.unreviewedOnly = false;
            els.unreviewedToggle.checked = false;
        }
        renderLibList();
        onFiltersChanged();
    }

    /* ------------------------------------------------------------------ */
    /* Copy example                                                        */
    /* ------------------------------------------------------------------ */

    function copyExample(btn) {
        var block = btn.closest ? btn.closest('.example-block') : null;
        var codeEl = block ? block.querySelector('pre code') : null;
        var text = codeEl ? codeEl.textContent : '';

        function done(ok) {
            if (ok) {
                showToast('Copied to clipboard');
                var old = btn.textContent;
                btn.textContent = 'Copied!';
                setTimeout(function () {
                    if (btn.textContent === 'Copied!') btn.textContent = old || 'Copy';
                }, 1500);
            } else {
                showToast('Copy failed — select the code and press Ctrl+C');
            }
        }

        function fallback() {
            try {
                var ta = doc.createElement('textarea');
                ta.value = text;
                ta.setAttribute('readonly', '');
                ta.style.position = 'fixed';
                ta.style.top = '-1000px';
                ta.style.opacity = '0';
                doc.body.appendChild(ta);
                ta.select();
                ta.setSelectionRange(0, text.length);
                var ok = false;
                try { ok = doc.execCommand('copy'); } catch (e) { ok = false; }
                doc.body.removeChild(ta);
                done(!!ok);
            } catch (err) {
                done(false);
            }
        }

        if (root.navigator && root.navigator.clipboard && root.navigator.clipboard.writeText) {
            root.navigator.clipboard.writeText(text).then(function () { done(true); }, fallback);
        } else {
            fallback();
        }
    }

    /* ------------------------------------------------------------------ */
    /* Events                                                              */
    /* ------------------------------------------------------------------ */

    function onViewClick(e) {
        var t = e.target;
        if (!t || !t.closest) return;

        var copyBtn = t.closest('.copy-btn');
        if (copyBtn) {
            e.preventDefault();
            copyExample(copyBtn);
            return;
        }
        var clearBtn = t.closest('[data-clear]');
        if (clearBtn) {
            e.preventDefault();
            clearFilter(clearBtn.getAttribute('data-clear'));
            return;
        }
        var retryBtn = t.closest('[data-retry]');
        if (retryBtn) {
            e.preventDefault();
            if (state.detail) routeDetail(state.detail.id);
            return;
        }
        var backLink = t.closest('.back-link');
        if (backLink) {
            e.preventDefault();
            goBackFromDetail();
            return;
        }
        var resLink = t.closest('.result-link');
        if (resLink) {
            /* Remember where we were so Esc / Back restores the results view. */
            var item = resLink.closest('.result-item');
            var idx = item ? parseInt(item.getAttribute('data-idx'), 10) : state.selected;
            state.lastQuery = state.query;
            state.lastSelected = isNaN(idx) ? 0 : idx;
            state.lastScroll = root.scrollY || root.pageYOffset || 0;
            return; /* let the anchor's #e=... navigation happen */
        }
    }

    function onDocumentKeyDown(e) {
        var key = e.key;
        var target = e.target || {};
        var tag = (target.tagName || '').toLowerCase();
        var isTyping = tag === 'input' || tag === 'textarea' || tag === 'select' || target.isContentEditable === true;
        if (e.altKey || e.ctrlKey || e.metaKey) return;

        if (key === '/' && !isTyping) {
            e.preventDefault();
            els.q.focus();
            els.q.select();
            return;
        }

        if (key === 'ArrowDown' || key === 'ArrowUp') {
            if (state.view !== 'search') return;
            var hits = (state.result && state.result.ok) ? state.result.hits : [];
            var shown = Math.min(hits.length, MAX_RESULTS);
            if (shown > 0) {
                e.preventDefault();
                var next = state.selected + (key === 'ArrowDown' ? 1 : -1);
                setSelected(next, true);
            }
            return;
        }

        if (key === 'Enter') {
            /* Enter in the search input is handled by the input's own listener;
             * links and buttons keep their native Enter behavior. */
            if (tag === 'input' || tag === 'textarea' || tag === 'select' || tag === 'a' || tag === 'button') return;
            if (state.view === 'search' && state.result && state.result.ok && state.result.hits.length > 0) {
                e.preventDefault();
                openSelected();
            }
            return;
        }

        if (key === 'Escape') {
            if (state.view === 'detail') {
                e.preventDefault();
                goBackFromDetail();
                return;
            }
            if (state.view === 'search') {
                e.preventDefault();
                if (state.query !== '') {
                    els.q.value = '';
                    state.query = '';
                    performSearch({ updateHash: true, scrollTop: true });
                } else if (isTyping && target.blur) {
                    target.blur();
                }
                return;
            }
            if (isTyping && target.blur) target.blur();
        }
    }

    function attachListeners() {
        els.form.addEventListener('submit', function (e) {
            e.preventDefault();
            flushSearchOnly();
        });

        els.q.addEventListener('input', function () {
            state.query = els.q.value;
            scheduleSearch();
        });

        els.q.addEventListener('keydown', function (e) {
            if (e.key === 'Enter' && !e.isComposing) {
                e.preventDefault();
                var hasResults = state.view === 'search' && state.result && state.result.ok &&
                    state.result.hits.length > 0;
                /* If the results on screen are already up to date, Enter opens the
                 * currently selected hit without re-running the search (which
                 * would reset the selection to the first result). Otherwise flush
                 * the pending debounce first. */
                if (debounceTimer === null && hasResults) {
                    openSelected();
                } else {
                    flushSearchOnly();
                    if (state.view === 'search' && state.result && state.result.ok &&
                        state.result.hits.length > 0) {
                        openSelected();
                    }
                }
            }
        });

        els.libSelect.addEventListener('change', function () {
            state.libFilter = els.libSelect.value || 'all';
            renderLibList();
            onFiltersChanged();
        });

        els.unreviewedToggle.addEventListener('change', function () {
            state.unreviewedOnly = !!els.unreviewedToggle.checked;
            onFiltersChanged();
        });

        els.libList.addEventListener('click', function (e) {
            var btn = (e.target && e.target.closest) ? e.target.closest('button[data-lib]') : null;
            if (!btn) return;
            var lib = btn.getAttribute('data-lib') || 'all';
            if (lib === state.libFilter) return;
            state.libFilter = lib;
            els.libSelect.value = lib;
            renderLibList();
            onFiltersChanged();
        });

        els.view.addEventListener('click', onViewClick);

        var brand = doc.querySelector('.brand');
        if (brand) {
            brand.addEventListener('click', function (e) {
                e.preventDefault();
                goHome();
            });
        }

        doc.addEventListener('keydown', onDocumentKeyDown);
        root.addEventListener('hashchange', onHashChange);
    }

    function initRoute() {
        var route = Coogle.router.parseHash(root.location.hash);
        if (route.view === 'detail') {
            routeDetail(route.id);
        } else if (route.view === 'search') {
            routeSearchFromHash(route.q);
        } else {
            state.view = 'home';
            renderCurrent();
            updateDocumentTitle();
        }
    }

    function init() {
        els.form = doc.getElementById('search-form');
        els.q = doc.getElementById('q');
        els.libSelect = doc.getElementById('lib-select');
        els.unreviewedToggle = doc.getElementById('unreviewed-toggle');
        els.libList = doc.getElementById('lib-list');
        els.view = doc.getElementById('view');
        els.toast = doc.getElementById('toast');
        if (!els.form || !els.q || !els.view || !els.libSelect || !els.unreviewedToggle || !els.libList) return;

        if (!Coogle.search || !Coogle.engineFor || !Coogle.highlight || !Coogle.router || !Coogle.render) {
            els.view.innerHTML = '<div class="notice notice-error" role="alert"><strong>Coogle scripts did not load correctly.</strong> Check the <code>js/</code> folder.</div>';
            return;
        }

        index = root.COOGLE_INDEX;
        if (!index || !Array.isArray(index.entries)) {
            els.view.innerHTML = Coogle.render.fatal('db/index.js was not loaded. Run "make data" to generate web/db and reload this page.');
            return;
        }
        try {
            engine = Coogle.engineFor(index);
        } catch (err) {
            els.view.innerHTML = Coogle.render.fatal('Could not compile the search index: ' + (err && err.message ? err.message : String(err)));
            return;
        }
        typeInfo = Coogle.highlight.buildTypeSet(index);

        var libs = (index.libs && index.libs.length) ? index.libs : (Coogle.LIBS || []);
        for (var li = 0; li < libs.length; li++) knownLibs[libs[li]] = true;
        entries = index.entries;
        for (var i = 0; i < entries.length; i++) {
            var e = entries[i];
            entryById[e.id] = e;
            libCounts[e.lib] = (libCounts[e.lib] || 0) + 1;
            if (e.lib) knownLibs[e.lib] = true;
        }

        els.libSelect.value = 'all';
        els.unreviewedToggle.checked = false;
        renderLibList();
        attachListeners();
        initRoute();
    }

    if (doc.readyState === 'loading') doc.addEventListener('DOMContentLoaded', init);
    else init();
})(typeof window !== 'undefined' ? window : globalThis);
