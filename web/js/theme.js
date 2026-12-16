/* theme.js - Coogle theme state (default dark vs. darker), persisted in
 * localStorage under "coogle-theme" with try/catch (file:// may restrict
 * storage). Loaded in <head> so data-theme is applied before first paint;
 * app.js binds the #theme-toggle button and calls Coogle.theme.sync().
 *
 * Classic script; attaches to window.Coogle.theme.
 */
(function (root) {
    'use strict';

    var Coogle = root.Coogle = root.Coogle || {};
    var doc = root.document;
    var KEY = 'coogle-theme';

    function normalize(theme) {
        return theme === 'darker' ? 'darker' : 'dark';
    }

    function readStored() {
        try {
            var store = root.localStorage;
            if (!store) return 'dark';
            var v = store.getItem(KEY);
            if (v === 'darker' || v === 'dark') return v;
        } catch (e) {
            /* Storage blocked (privacy settings, unusual file:// policy). */
        }
        return 'dark';
    }

    function writeStored(theme) {
        try {
            if (root.localStorage) root.localStorage.setItem(KEY, theme);
        } catch (e) {
            /* Persistence is best-effort only. */
        }
    }

    var currentTheme = readStored();

    function applyToDocument() {
        if (doc && doc.documentElement) {
            doc.documentElement.setAttribute('data-theme', currentTheme);
        }
    }

    function syncButton() {
        if (!doc) return;
        var btn = doc.getElementById('theme-toggle');
        if (!btn) return;
        var darker = currentTheme === 'darker';
        btn.setAttribute('aria-pressed', darker ? 'true' : 'false');
        btn.setAttribute('title', darker
            ? 'Darker theme is on — switch to the default dark theme'
            : 'Switch to the darker theme');
        var label = btn.querySelector('.theme-label');
        if (label) label.textContent = darker ? 'Darker on' : 'Darker';
    }

    /* set(theme): switch theme, persist it, update <html data-theme> and button. */
    function setTheme(theme) {
        currentTheme = normalize(theme);
        writeStored(currentTheme);
        applyToDocument();
        syncButton();
        return currentTheme;
    }

    function toggle() {
        return setTheme(currentTheme === 'darker' ? 'dark' : 'darker');
    }

    /* sync(): re-apply the current theme and refresh the toggle button label. */
    function sync() {
        applyToDocument();
        syncButton();
        return currentTheme;
    }

    /* Apply immediately so the first paint already uses the stored theme. */
    applyToDocument();

    Coogle.theme = {
        KEY: KEY,
        current: function () { return currentTheme; },
        set: setTheme,
        toggle: toggle,
        sync: sync,
        readStored: readStored
    };
})(typeof window !== 'undefined' ? window : globalThis);
