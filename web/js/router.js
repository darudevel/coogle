/* router.js - hash routing for Coogle.
 *
 * Routes:
 *   ''           -> home
 *   '#q=<query>' -> search results (percent-encoded query)
 *   '#e=<id>'    -> entry detail (percent-encoded id)
 *   '#pairs'     -> lifetime pairs page
 *   '#dangerous' -> dangerous functions page
 *
 * Classic script; attaches to window.Coogle.router. Uses only relative URLs
 * and works from file://. Queries and ids are percent-encoded; '+' is left
 * literal by encodeURIComponent so filter tokens like "+sdl" survive intact.
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};

    var PAIRS_HASH = '#pairs';
    var DANGEROUS_HASH = '#dangerous';

    function safeDecode(s) {
        try {
            return decodeURIComponent(s);
        } catch (e) {
            /* Malformed percent escape: fall back to the raw text. */
            return s;
        }
    }

    function emptyRoute(view, raw) {
        return { view: view, q: '', id: '', raw: raw || '' };
    }

    /* parseHash: '#q=...' -> search, '#e=...' -> detail, '#pairs' -> pairs,
     * '#dangerous' -> dangerous, anything else -> home. */
    function parseHash(hash) {
        var raw = hash;
        if (raw === undefined || raw === null) {
            raw = (typeof location !== 'undefined' && location.hash) ? location.hash : '';
        }
        raw = String(raw);
        if (raw.charAt(0) === '#') raw = raw.slice(1);
        if (raw === '') return emptyRoute('home', '');
        var low = raw.toLowerCase();
        if (low === 'pairs') return emptyRoute('pairs', raw);
        if (low === 'dangerous') return emptyRoute('dangerous', raw);
        var eq = raw.indexOf('=');
        if (eq < 0) {
            return emptyRoute('home', raw);
        }
        var key = raw.slice(0, eq).toLowerCase();
        var val = raw.slice(eq + 1);
        if (key === 'q') {
            return { view: 'search', q: safeDecode(val), id: '', raw: raw };
        }
        if (key === 'e') {
            return { view: 'detail', q: '', id: safeDecode(val), raw: raw };
        }
        return emptyRoute('home', raw);
    }

    /* buildSearchHash: '#q=' + percent-encoded query. */
    function buildSearchHash(query) {
        return '#q=' + encodeURIComponent(query == null ? '' : String(query));
    }

    /* buildDetailHash: '#e=' + percent-encoded entry id. */
    function buildDetailHash(id) {
        return '#e=' + encodeURIComponent(id == null ? '' : String(id));
    }

    function baseUrl() {
        if (typeof location === 'undefined') return '';
        return location.pathname + location.search;
    }

    /* replace(hash): update the URL fragment without adding a history entry.
     * Falls back to assigning location.hash when replaceState is unavailable
     * (older browsers or unusual file:// security settings). */
    function replace(hash) {
        if (typeof history === 'undefined' || !history.replaceState) {
            if (typeof location !== 'undefined') location.hash = hash || '';
            return;
        }
        try {
            history.replaceState(null, '', baseUrl() + (hash || ''));
        } catch (e) {
            if (typeof location !== 'undefined') {
                if (hash) location.hash = hash;
                else if (location.hash) location.hash = '';
            }
        }
    }

    /* navigate(hash): push a new history entry via location.hash. */
    function navigate(hash) {
        if (typeof location === 'undefined') return;
        if (location.hash === hash) return;
        location.hash = hash || '';
    }

    Coogle.router = {
        PAIRS_HASH: PAIRS_HASH,
        DANGEROUS_HASH: DANGEROUS_HASH,
        parseHash: parseHash,
        buildSearchHash: buildSearchHash,
        buildDetailHash: buildDetailHash,
        replace: replace,
        navigate: navigate,
        safeDecode: safeDecode
    };
})(typeof window !== 'undefined' ? window : globalThis);
