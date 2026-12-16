/* router.js - hash routing for Coogle (#q=<query>, #e=<id>).
 *
 * Classic script; attaches to window.Coogle.router. Uses only relative URLs
 * and works from file://. Queries and ids are percent-encoded; '+' is left
 * literal by encodeURIComponent so filter tokens like "+sdl" survive intact.
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};

    function safeDecode(s) {
        try {
            return decodeURIComponent(s);
        } catch (e) {
            /* Malformed percent escape: fall back to the raw text. */
            return s;
        }
    }

    /* parseHash: '#q=...' -> search, '#e=...' -> detail, anything else -> home. */
    function parseHash(hash) {
        var raw = hash;
        if (raw === undefined || raw === null) {
            raw = (typeof location !== 'undefined' && location.hash) ? location.hash : '';
        }
        raw = String(raw);
        if (raw.charAt(0) === '#') raw = raw.slice(1);
        if (raw === '') {
            return { view: 'home', q: '', id: '', raw: '' };
        }
        var eq = raw.indexOf('=');
        if (eq < 0) {
            return { view: 'home', q: '', id: '', raw: raw };
        }
        var key = raw.slice(0, eq).toLowerCase();
        var val = raw.slice(eq + 1);
        if (key === 'q') {
            return { view: 'search', q: safeDecode(val), id: '', raw: raw };
        }
        if (key === 'e') {
            return { view: 'detail', q: '', id: safeDecode(val), raw: raw };
        }
        return { view: 'home', q: '', id: '', raw: raw };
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
        parseHash: parseHash,
        buildSearchHash: buildSearchHash,
        buildDetailHash: buildDetailHash,
        replace: replace,
        navigate: navigate,
        safeDecode: safeDecode
    };
})(typeof window !== 'undefined' ? window : globalThis);
