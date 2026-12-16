/* search_runner - runs shared search test cases against coogle.db.
 *
 * Case format (tests/search_cases.json):
 *   {
 *     "q": "char * -> char * -> char *",
 *     "top3_contains": ["libc/strcpy", "libc/strcat"],
 *     "must_contain": ["libc/strncpy"],       (optional, anywhere in results)
 *     "must_not_match": ["libc/free"],         (optional, must be absent)
 *     "error": true                            (optional, query must be an error)
 *   }
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "json.h"
#include "search.h"

static double now_ms(void) {
    static LARGE_INTEGER freq;
    static int init = 0;
    if (!init) { QueryPerformanceFrequency(&freq); init = 1; }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static int run_case(SearchEngine *eng, const cJSON *tc, int index,
                    SearchHit **hits_buf, int nentries, double *time_ms_out) {
    const char *q = json_string(tc, "q");
    if (!q) {
        printf("case %d: missing q\n", index);
        return 1;
    }
    char err[256] = "";
    double t0 = now_ms();
    int n = search_run(eng, q, *hits_buf, nentries, err, sizeof(err));
    double dt = now_ms() - t0;
    if (time_ms_out && dt > *time_ms_out) *time_ms_out = dt;

    bool expect_error = json_bool(tc, "error", 0);
    if (expect_error) {
        if (n < 0) return 0;
        printf("FAIL case %d [%s]: expected an error, got %d results\n", index, q, n);
        return 1;
    }
    if (n < 0) {
        printf("FAIL case %d [%s]: query error: %s\n", index, q, err);
        return 1;
    }
    int fails = 0;
    const cJSON *must_not = cJSON_GetObjectItemCaseSensitive(tc, "must_not_match");
    if (must_not && cJSON_IsArray(must_not)) {
        for (const cJSON *id = must_not->child; id; id = id->next) {
            if (!cJSON_IsString(id)) continue;
            for (int i = 0; i < n; i++) {
                const DbEntry *e = &eng->db->entries[(*hits_buf)[i].entry_index];
                if (strcmp(db_str(eng->db, e->id_off), id->valuestring) == 0) {
                    printf("FAIL case %d [%s]: must_not_match id %s matched (rank %d, cost %d)\n",
                           index, q, id->valuestring, i + 1, (*hits_buf)[i].cost);
                    fails++;
                    break;
                }
            }
        }
    }
    const cJSON *top3 = cJSON_GetObjectItemCaseSensitive(tc, "top3_contains");
    if (top3 && cJSON_IsArray(top3)) {
        int topn = n < 3 ? n : 3;
        for (const cJSON *id = top3->child; id; id = id->next) {
            if (!cJSON_IsString(id)) continue;
            int found = -1;
            for (int i = 0; i < topn; i++) {
                const DbEntry *e = &eng->db->entries[(*hits_buf)[i].entry_index];
                if (strcmp(db_str(eng->db, e->id_off), id->valuestring) == 0) { found = i; break; }
            }
            if (found < 0) {
                printf("FAIL case %d [%s]: top3 missing %s (top results:", index, q, id->valuestring);
                for (int i = 0; i < topn; i++) {
                    const DbEntry *e = &eng->db->entries[(*hits_buf)[i].entry_index];
                    printf(" %s(%d)", db_str(eng->db, e->id_off), (*hits_buf)[i].cost);
                }
                printf(")\n");
                fails++;
            }
        }
    }
    const cJSON *must = cJSON_GetObjectItemCaseSensitive(tc, "must_contain");
    if (must && cJSON_IsArray(must)) {
        for (const cJSON *id = must->child; id; id = id->next) {
            if (!cJSON_IsString(id)) continue;
            int found = 0;
            for (int i = 0; i < n; i++) {
                const DbEntry *e = &eng->db->entries[(*hits_buf)[i].entry_index];
                if (strcmp(db_str(eng->db, e->id_off), id->valuestring) == 0) { found = 1; break; }
            }
            if (!found) {
                printf("FAIL case %d [%s]: must_contain %s not in %d results\n", index, q, id->valuestring, n);
                fails++;
            }
        }
    }
    return fails;
}

int main(int argc, char **argv) {
    const char *db_path = argc > 1 ? argv[1] : "build/coogle.db";
    const char *cases_path = argc > 2 ? argv[2] : "tests/search_cases.json";
    bool require_fast = false;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--require-fast") == 0) require_fast = true;
    }
    CoogleDB db;
    char err[256];
    if (!db_load(db_path, &db, err, sizeof(err))) {
        fprintf(stderr, "search_runner: %s\n", err);
        return 2;
    }
    SearchEngine eng;
    if (!search_engine_init(&eng, &db, err, sizeof(err))) {
        fprintf(stderr, "search_runner: %s\n", err);
        db_free(&db);
        return 2;
    }
    cJSON *cases = json_parse_file(cases_path, err, sizeof(err));
    if (!cases || !cJSON_IsArray(cases)) {
        fprintf(stderr, "search_runner: %s: %s\n", cases_path, cases ? "expected an array" : err);
        if (cases) cJSON_Delete(cases);
        search_engine_free(&eng);
        db_free(&db);
        return 2;
    }
    int nentries = (int)db.hdr.nentries;
    SearchHit *hits = (SearchHit *)malloc((size_t)(nentries > 0 ? nentries : 1) * sizeof(SearchHit));
    if (!hits) return 2;

    int total = 0, passed = 0;
    double max_ms = 0.0, sum_ms = 0.0;
    int idx = 0;
    for (const cJSON *tc = cases->child; tc; tc = tc->next, idx++) {
        if (!cJSON_IsObject(tc)) continue;
        total++;
        double case_max = 0.0;
        int fails = run_case(&eng, tc, idx, &hits, nentries, &case_max);
        sum_ms += case_max;
        if (!fails) passed++;
    }
    /* one max per case is not quite per query, run timings again over all cases */
    for (const cJSON *tc = cases->child; tc; tc = tc->next, idx++) {
        const char *q = json_string(tc, "q");
        if (!q) continue;
        double t0 = now_ms();
        search_run(&eng, q, hits, nentries, err, sizeof(err));
        double dt = now_ms() - t0;
        if (dt > max_ms) max_ms = dt;
        if (dt > 5.0) printf("slow case [%s]: %.3f ms\n", q, dt);
    }
    printf("search: %d/%d cases passed (%d entries, avg %.3f ms, max %.3f ms)\n",
           passed, total, nentries, total ? sum_ms / total : 0.0, max_ms);
    if (require_fast && max_ms > 5.0) {
        printf("search: FAIL max query time %.3f ms exceeds 5 ms budget\n", max_ms);
        passed = total - 1;
    }
    free(hits);
    cJSON_Delete(cases);
    search_engine_free(&eng);
    db_free(&db);
    return passed == total ? 0 : 1;
}
