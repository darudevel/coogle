/* testpage.js - runs window.COOGLE_CASES against the JS search engine for
 * web/test.html. Semantics mirror src/test/search_runner.c exactly:
 *   - case.error truthy        -> query must fail
 *   - case.must_not_match[]    -> ids absent from all results
 *   - case.top3_contains[]     -> ids present in the top 3 results
 *   - case.must_contain[]      -> ids present anywhere in the results
 * Works fully offline from file:// (no fetch/XHR, classic scripts only).
 */
(function (root) {
    'use strict';

    var doc = root.document;
    var Coogle = root.Coogle;

    function esc(s) {
        if (s === null || s === undefined) return '';
        return String(s)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#39;');
    }

    function setSummary(html, cls) {
        var el = doc.getElementById('test-summary');
        if (!el) return;
        el.innerHTML = html;
        el.className = 'test-summary' + (cls ? ' ' + cls : '');
    }

    function run() {
        var resultsEl = doc.getElementById('test-results');
        if (!Coogle || !Coogle.search || !Coogle.createEngine) {
            setSummary('<strong>Error:</strong> the engine scripts (js/cdecl.js, js/search.js) did not load.', 'fail');
            return;
        }
        var index = root.COOGLE_INDEX;
        if (!index || !Array.isArray(index.entries)) {
            setSummary('<strong>Data not loaded:</strong> <code>db/index.js</code> is missing. Run <code>make data</code> (or <code>coogle-datacc</code>) to generate <code>web/db/</code>, then reload this page.', 'fail');
            return;
        }
        var cases = root.COOGLE_CASES;
        if (!Array.isArray(cases)) {
            setSummary('<strong>Test cases not loaded:</strong> <code>db/cases.js</code> is missing. Run <code>make data</code> to generate <code>web/db/cases.js</code>, then reload this page.', 'fail');
            return;
        }
        var engine;
        try {
            engine = Coogle.createEngine(index);
        } catch (err) {
            setSummary('<strong>Engine init failed:</strong> ' + esc(err && err.message ? err.message : String(err)), 'fail');
            return;
        }

        var t0 = (root.performance && root.performance.now) ? root.performance.now() : Date.now();
        var total = 0, passed = 0, failed = 0;
        var rows = [];
        var maxMs = 0, sumMs = 0;

        for (var idx = 0; idx < cases.length; idx++) {
            var tc = cases[idx];
            /* search_runner.c skips non-object entries without counting them. */
            if (!tc || typeof tc !== 'object' || Array.isArray(tc)) continue;
            total++;

            var q = (typeof tc.q === 'string') ? tc.q : null;
            if (q === null) {
                failed++;
                rows.push('<li class="test-case fail"><div class="tc-line"><span class="tc-badge fail">FAIL</span><span class="tc-num">case ' + idx + '</span><code class="tc-q">(missing q)</code></div><ul class="tc-fails"><li>missing q</li></ul></li>');
                continue;
            }

            var qt0 = (root.performance && root.performance.now) ? root.performance.now() : Date.now();
            var res = Coogle.search(q, engine);
            var dt = ((root.performance && root.performance.now) ? root.performance.now() : Date.now()) - qt0;
            sumMs += dt;
            if (dt > maxMs) maxMs = dt;

            var fails = [];
            var hits = res.hits || [];
            var n = hits.length;
            var expectError = tc.error === true; /* mirrors json_bool(tc, "error", 0) */

            if (expectError) {
                if (res.ok) {
                    fails.push('expected an error, got ' + n + ' results');
                }
            } else if (!res.ok) {
                fails.push('query error: ' + res.error);
            } else {
                /* must_not_match: absent from all results */
                if (Array.isArray(tc.must_not_match)) {
                    for (var mi = 0; mi < tc.must_not_match.length; mi++) {
                        var badId = tc.must_not_match[mi];
                        if (typeof badId !== 'string') continue;
                        for (var hi = 0; hi < n; hi++) {
                            if (hits[hi].entry.id === badId) {
                                fails.push('must_not_match id ' + badId + ' matched (rank ' + (hi + 1) + ', cost ' + hits[hi].cost + ')');
                                break;
                            }
                        }
                    }
                }
                /* top3_contains: present in top 3 */
                if (Array.isArray(tc.top3_contains)) {
                    var topn = Math.min(n, 3);
                    for (var ti = 0; ti < tc.top3_contains.length; ti++) {
                        var wantTop = tc.top3_contains[ti];
                        if (typeof wantTop !== 'string') continue;
                        var foundTop = false;
                        for (var k = 0; k < topn; k++) {
                            if (hits[k].entry.id === wantTop) { foundTop = true; break; }
                        }
                        if (!foundTop) {
                            var tops = [];
                            for (var t2 = 0; t2 < topn; t2++) tops.push(hits[t2].entry.id + '(' + hits[t2].cost + ')');
                            fails.push('top3 missing ' + wantTop + ' (top results: ' + (tops.length ? tops.join(' ') : '(none)') + ')');
                        }
                    }
                }
                /* must_contain: present anywhere in results */
                if (Array.isArray(tc.must_contain)) {
                    for (var ci = 0; ci < tc.must_contain.length; ci++) {
                        var want = tc.must_contain[ci];
                        if (typeof want !== 'string') continue;
                        var found = false;
                        for (var h2 = 0; h2 < n; h2++) {
                            if (hits[h2].entry.id === want) { found = true; break; }
                        }
                        if (!found) {
                            fails.push('must_contain ' + want + ' not in ' + n + ' results');
                        }
                    }
                }
            }

            if (fails.length === 0) {
                passed++;
                rows.push('<li class="test-case pass"><div class="tc-line"><span class="tc-badge pass">PASS</span><span class="tc-num">case ' + idx + '</span><code class="tc-q">' + esc(q) + '</code><span class="tc-note">' + n + ' hit' + (n === 1 ? '' : 's') + '</span></div></li>');
            } else {
                failed++;
                var fl = '';
                for (var fi = 0; fi < fails.length; fi++) fl += '<li>' + esc(fails[fi]) + '</li>';
                rows.push('<li class="test-case fail"><div class="tc-line"><span class="tc-badge fail">FAIL</span><span class="tc-num">case ' + idx + '</span><code class="tc-q">' + esc(q) + '</code></div><ul class="tc-fails">' + fl + '</ul></li>');
            }
        }

        var elapsed = ((root.performance && root.performance.now) ? root.performance.now() : Date.now()) - t0;
        var allPass = failed === 0 && total > 0;
        var cls = failed === 0 ? 'pass' : 'fail';
        setSummary(
            '<strong class="sum-main">' + passed + ' / ' + total + ' cases passed</strong>' +
            '<span class="sum-detail">' + failed + ' failed · ' + index.entries.length + ' entries · ' +
            'avg ' + (total ? (sumMs / total).toFixed(3) : '0.000') + ' ms/query · max ' + maxMs.toFixed(3) + ' ms · ' +
            elapsed.toFixed(1) + ' ms total</span>',
            cls
        );
        if (resultsEl) {
            resultsEl.innerHTML = rows.length ? '<ol class="test-list">' + rows.join('') + '</ol>' : '<p class="muted">No test cases in db/cases.js.</p>';
        }
        doc.title = (allPass ? 'PASS' : 'FAIL') + ' ' + passed + '/' + total + ' — Coogle JS test';
    }

    if (doc.readyState === 'loading') doc.addEventListener('DOMContentLoaded', run);
    else run();
})(typeof window !== 'undefined' ? window : globalThis);
