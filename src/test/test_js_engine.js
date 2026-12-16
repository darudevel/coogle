#!/usr/bin/env node
/* test_js_engine.js - run shared search test cases against the JS engine.
 *
 * Mirrors src/test/search_runner.c exactly:
 *   - loads web/js/cdecl.js + web/js/search.js (classic scripts) via
 *     vm.runInThisContext with a minimal window/globalThis shim
 *   - loads web/db/index.js (window.COOGLE_INDEX) and web/db/cases.js
 *     (window.COOGLE_CASES)
 *   - runs every case with the same semantics:
 *       case.error truthy (boolean true) -> query must be an error
 *       case.must_not_match[]            -> ids absent from all results
 *       case.top3_contains[]             -> ids present in the top 3 results
 *       case.must_contain[]              -> ids present anywhere in the results
 *
 * Usage: node src/test/test_js_engine.js [index.js] [cases.js]
 * With no arguments it uses web/db/index.js and web/db/cases.js; if those do
 * not exist yet it prints a skip notice and exits 0 (so `make test` works
 * before `make data` has generated the JS database).
 */
'use strict';

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const ROOT = path.resolve(__dirname, '..', '..');
const DEFAULT_INDEX = path.join(ROOT, 'web', 'db', 'index.js');
const DEFAULT_CASES = path.join(ROOT, 'web', 'db', 'cases.js');

function loadScript(file) {
    let code = fs.readFileSync(file, 'utf8');
    if (code.charCodeAt(0) === 0xFEFF) code = code.slice(1); /* strip BOM */
    vm.runInThisContext(code, { filename: file });
}

function main() {
    const flags = process.argv.slice(2).filter((a) => a.startsWith('--'));
    const args = process.argv.slice(2).filter((a) => !a.startsWith('--'));
    const explicit = args.length > 0;
    const indexFile = args[0] ? path.resolve(args[0]) : DEFAULT_INDEX;
    const casesFile = args[1] ? path.resolve(args[1]) : DEFAULT_CASES;
    const quiet = flags.indexOf('--quiet') !== -1;

    if (!fs.existsSync(indexFile)) {
        if (explicit) {
            console.error('test_js_engine: index not found: ' + indexFile);
            process.exit(2);
        }
        console.log('js engine: web/db/index.js not found; skipping (run make data to generate it)');
        process.exit(0);
    }
    if (!fs.existsSync(casesFile)) {
        if (explicit) {
            console.error('test_js_engine: cases not found: ' + casesFile);
            process.exit(2);
        }
        console.log('js engine: web/db/cases.js not found; skipping (run make data to generate it)');
        process.exit(0);
    }

    /* Minimal browser shim: the engine scripts attach to window.Coogle, and
     * index.js/cases.js assign window.COOGLE_INDEX / window.COOGLE_CASES. */
    globalThis.window = globalThis;

    try {
        loadScript(path.join(ROOT, 'web', 'js', 'cdecl.js'));
        loadScript(path.join(ROOT, 'web', 'js', 'search.js'));
    } catch (err) {
        console.error('test_js_engine: failed to load engine scripts: ' + (err && err.stack ? err.stack : err));
        process.exit(2);
    }

    const Coogle = globalThis.Coogle;
    if (!Coogle || typeof Coogle.search !== 'function' || typeof Coogle.createEngine !== 'function') {
        console.error('test_js_engine: Coogle.search / Coogle.createEngine not defined after loading engine scripts');
        process.exit(2);
    }

    try {
        loadScript(indexFile);
    } catch (err) {
        console.error('test_js_engine: failed to load ' + indexFile + ': ' + (err && err.stack ? err.stack : err));
        process.exit(2);
    }
    const index = globalThis.COOGLE_INDEX;
    if (!index || !Array.isArray(index.entries)) {
        console.error('test_js_engine: ' + indexFile + ' did not define window.COOGLE_INDEX.entries');
        process.exit(2);
    }

    try {
        loadScript(casesFile);
    } catch (err) {
        console.error('test_js_engine: failed to load ' + casesFile + ': ' + (err && err.stack ? err.stack : err));
        process.exit(2);
    }
    const cases = globalThis.COOGLE_CASES;
    if (!Array.isArray(cases)) {
        console.error('test_js_engine: ' + casesFile + ' did not define window.COOGLE_CASES');
        process.exit(2);
    }

    let engine;
    try {
        engine = Coogle.createEngine(index);
    } catch (err) {
        console.error('test_js_engine: ' + (err && err.message ? err.message : err));
        process.exit(2);
    }

    const nentries = index.entries.length;
    const now = (typeof performance !== 'undefined' && performance.now)
        ? () => performance.now()
        : () => Number(process.hrtime.bigint()) / 1e6;

    let total = 0;
    let passed = 0;
    let maxMs = 0;
    let sumMs = 0;

    function runCase(tc, idx) {
        const q = (tc && typeof tc === 'object' && !Array.isArray(tc) && typeof tc.q === 'string') ? tc.q : null;
        if (q === null) {
            console.log('case ' + idx + ': missing q');
            return 1;
        }
        const t0 = now();
        const res = Coogle.search(q, engine);
        const dt = now() - t0;
        sumMs += dt;
        if (dt > maxMs) maxMs = dt;

        const hitIds = res.hits.map((h) => h.entry.id);
        const n = res.hits.length;
        let fails = 0;

        const expectError = tc.error === true;
        if (expectError) {
            if (!res.ok) return 0;
            console.log('FAIL case ' + idx + ' [' + q + ']: expected an error, got ' + n + ' results');
            return 1;
        }
        if (!res.ok) {
            console.log('FAIL case ' + idx + ' [' + q + ']: query error: ' + res.error);
            return 1;
        }

        if (Array.isArray(tc.must_not_match)) {
            for (const id of tc.must_not_match) {
                if (typeof id !== 'string') continue;
                for (let i = 0; i < n; i++) {
                    if (hitIds[i] === id) {
                        console.log('FAIL case ' + idx + ' [' + q + ']: must_not_match id ' + id +
                            ' matched (rank ' + (i + 1) + ', cost ' + res.hits[i].cost + ')');
                        fails++;
                        break;
                    }
                }
            }
        }
        if (Array.isArray(tc.top3_contains)) {
            const topn = Math.min(n, 3);
            for (const id of tc.top3_contains) {
                if (typeof id !== 'string') continue;
                let found = -1;
                for (let i = 0; i < topn; i++) {
                    if (hitIds[i] === id) { found = i; break; }
                }
                if (found < 0) {
                    const tops = [];
                    for (let i = 0; i < topn; i++) tops.push(hitIds[i] + '(' + res.hits[i].cost + ')');
                    console.log('FAIL case ' + idx + ' [' + q + ']: top3 missing ' + id +
                        ' (top results: ' + (tops.length ? tops.join(' ') : '') + ')');
                    fails++;
                }
            }
        }
        if (Array.isArray(tc.must_contain)) {
            for (const id of tc.must_contain) {
                if (typeof id !== 'string') continue;
                if (hitIds.indexOf(id) === -1) {
                    console.log('FAIL case ' + idx + ' [' + q + ']: must_contain ' + id +
                        ' not in ' + n + ' results');
                    fails++;
                }
            }
        }

        if (fails === 0 && !quiet) {
            console.log('PASS case ' + idx + ' [' + q + '] (' + n + ' hit' + (n === 1 ? '' : 's') + ')');
        }
        return fails;
    }

    for (let idx = 0; idx < cases.length; idx++) {
        const tc = cases[idx];
        /* search_runner.c only counts objects (cJSON_IsObject). */
        if (!tc || typeof tc !== 'object' || Array.isArray(tc)) continue;
        total++;
        let fails = 0;
        if (typeof tc.q !== 'string') {
            console.log('case ' + idx + ': missing q');
            fails = 1;
        } else {
            fails = runCase(tc, idx);
        }
        if (!fails) passed++;
    }

    console.log('js engine: ' + passed + '/' + total + ' cases passed (' + nentries +
        ' entries, avg ' + (total ? (sumMs / total).toFixed(3) : '0.000') + ' ms, max ' +
        maxMs.toFixed(3) + ' ms)');
    process.exit(passed === total ? 0 : 1);
}

main();
