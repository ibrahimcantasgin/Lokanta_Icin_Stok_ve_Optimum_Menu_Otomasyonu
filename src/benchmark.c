#include "benchmark.h"
#include "hash_table.h"
#include "inventory.h"
#include "optimizer.h"
#include "recipes.h"
#include "search.h"
#include "sorting.h"
#include "timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR_DIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define MKDIR_DIR(p) mkdir((p), 0755)
#endif

/* Her sütunda aynı veri üzerinde beş ölçümün ortancası. */
enum { RUNS = 5 };
static double median(double a[RUNS]) {
    for (int i = 1; i < RUNS; i++) {
        double x = a[i];
        int j = i;
        while (j > 0 && a[j - 1] > x) {
            a[j] = a[j - 1];
            --j;
        }
        a[j] = x;
    }
    return a[RUNS / 2];
}

static bool run_search_benchmark(void) {
    const size_t sizes[5] = {100, 1000, 5000, 10000, 50000};
    const size_t Q = 10000;
    const size_t Q_HIT = 8000;

    FILE *csv = fopen("results/benchmark_search.csv", "w");
    if (!csv) {
        printf("[HATA] results/benchmark_search.csv acilamadi!\n");
        return false;
    }
    fprintf(csv, "N,Q,linear_ms,linear_avg_cmp,linear_mem_kb,"
                 "binary_prep_ms,binary_search_ms,binary_avg_cmp,binary_mem_kb,"
                 "hash_build_ms,hash_search_ms,hash_avg_probe,hash_collisions,hash_rehashes,hash_load_"
                 "factor,hash_mem_kb\n");

    puts("\n  ARAMA    10.000 sorgu   %80 isabet   Süreler ms");
    puts("  Kayıt       Doğrusal       İkili         Hash     Hash yoklama");
    for (size_t s = 0; s < 5; s++) {
        size_t N = sizes[s];
        if (N == 0 || N > 50000) { fclose(csv); return false; }
        Rng64 rng;
        rng_seed(&rng, 0xB3170001ULL + (uint64_t)N);

        BenchRecord *raw_arr = (BenchRecord *)malloc(N * sizeof(BenchRecord));
        BenchRecord *sorted_arr = (BenchRecord *)malloc(N * sizeof(BenchRecord));
        char (*queries)[MAX_CODE_LEN] = (char (*)[MAX_CODE_LEN])malloc(Q * MAX_CODE_LEN);
        if (!raw_arr || !sorted_arr || !queries) {
            free(raw_arr);
            free(sorted_arr);
            free(queries);
            fclose(csv);
            return false;
        }

        for (size_t i = 0; i < N; i++) {
            snprintf(raw_arr[i].key, MAX_CODE_LEN, "ing_%06lu", (unsigned long)i);
            raw_arr[i].payload = i;
        }
        /* Deterministic Fisher-Yates shuffle for unsorted raw array */
        for (size_t i = N - 1; i > 0; i--) {
            size_t j = (size_t)(rng_next(&rng) % (uint64_t)(i + 1));
            BenchRecord tmp = raw_arr[i];
            raw_arr[i] = raw_arr[j];
            raw_arr[j] = tmp;
        }
        memcpy(sorted_arr, raw_arr, N * sizeof(BenchRecord));

        /* Build query workload: 80% HIT, 20% MISS */
        for (size_t q = 0; q < Q; q++) {
            if (q < Q_HIT) {
                size_t pick = (size_t)(rng_next(&rng) % (uint64_t)N);
                snprintf(queries[q], MAX_CODE_LEN, "ing_%06lu", (unsigned long)pick);
            } else {
                snprintf(queries[q], MAX_CODE_LEN, "miss_%06lu", (unsigned long)(q - Q_HIT));
            }
        }
        /* Shuffle query sequence */
        for (size_t q = Q - 1; q > 0; q--) {
            size_t j = (size_t)(rng_next(&rng) % (uint64_t)(q + 1));
            char tmp[MAX_CODE_LEN];
            memcpy(tmp, queries[q], MAX_CODE_LEN);
            memcpy(queries[q], queries[j], MAX_CODE_LEN);
            memcpy(queries[j], tmp, MAX_CODE_LEN);
        }

        double tl[RUNS], tp[RUNS], tb[RUNS], th[RUNS], tc[RUNS];
        double lin_avg = 0, bin_avg = 0, hash_avg = 0, hash_lf = 0, hash_mem_kb = 0;
        uint64_t hash_collisions = 0, hash_rehashes = 0;
        const double lin_mem_kb = N * sizeof(BenchRecord) / 1024.0, bin_mem_kb = lin_mem_kb;
        bool valid = true;
        for (int rep = 0; rep < RUNS && valid; rep++) {
            HighResTimer t;
            uint64_t lc = 0, bc = 0, hc = 0;
            size_t hits[3] = {0};
            timer_start(&t);
            for (size_t q = 0; q < Q; q++) {
                SearchMetrics a = bench_linear_search(raw_arr, N, queries[q]);
                lc += a.comparisons;
                hits[0] += a.found;
            }
            tl[rep] = timer_elapsed_ms(&t);
            memcpy(sorted_arr, raw_arr, N * sizeof(*raw_arr));
            SortMetrics prep;
            if (!merge_sort_bench_records(sorted_arr, N, &prep)) {
                valid = false;
                break;
            }
            tp[rep] = prep.elapsed_ms;
            timer_start(&t);
            for (size_t q = 0; q < Q; q++) {
                SearchMetrics a = bench_binary_search(sorted_arr, N, queries[q]);
                bc += a.comparisons;
                hits[1] += a.found;
            }
            tb[rep] = timer_elapsed_ms(&t);
            HashTable ht = {0};
            timer_start(&t);
            if (!ht_init(&ht, HT_INITIAL_CAPACITY)) {
                valid = false;
                break;
            }
            for (size_t i = 0; i < N; i++) {
                if (!ht_insert(&ht, raw_arr[i].key, raw_arr[i].payload)) {
                    valid = false;
                    break;
                }
            }
            tc[rep] = timer_elapsed_ms(&t);
            timer_start(&t);
            for (size_t q = 0; q < Q; q++) {
                SearchMetrics a = bench_hash_search(&ht, queries[q]);
                hc += a.comparisons;
                hits[2] += a.found;
            }
            th[rep] = timer_elapsed_ms(&t);
            hash_collisions = ht.total_collisions;
            hash_rehashes = ht.rehash_count;
            hash_lf = ht_load_factor(&ht);
            hash_mem_kb = ht_memory_bytes(&ht) / 1024.0;
            ht_free(&ht);
            if (hits[0] != Q_HIT || hits[1] != Q_HIT || hits[2] != Q_HIT) {
                valid = false;
            }
            lin_avg = (double)lc / Q;
            bin_avg = (double)bc / Q;
            hash_avg = (double)hc / Q;
        }
        free(raw_arr);
        free(sorted_arr);
        free(queries);
        if (!valid) {
            fclose(csv);
            return false;
        }
        double lin_ms = median(tl), bin_ms = median(tb), hash_ms = median(th);
        double prep_ms = median(tp), hash_build_ms = median(tc);
        printf("  %5lu  %13.4f %11.4f %12.4f %15.2f\n", (unsigned long)N, lin_ms, bin_ms, hash_ms,
               hash_avg);
        fprintf(csv, "%lu,%lu,%.4f,%.2f,%.2f,%.4f,%.4f,%.2f,%.2f,%.4f,%.4f,%.4f,%llu,%llu,%.4f,%.2f\n",
                (unsigned long)N, (unsigned long)Q, lin_ms, lin_avg, lin_mem_kb, prep_ms, bin_ms,
                bin_avg, bin_mem_kb, hash_build_ms, hash_ms, hash_avg,
                (unsigned long long)hash_collisions, (unsigned long long)hash_rehashes, hash_lf,
                hash_mem_kb);
    }
    return fclose(csv) == 0;
}

/* ==================== 2. SORTING BENCHMARK ==================== */

typedef enum { DIST_RANDOM = 0, DIST_REVERSE = 1, DIST_MANY_DUP = 2 } SortDist;

static const char *dist_name(SortDist d) {
    switch (d) {
    case DIST_RANDOM:
        return "RANDOM";
    case DIST_REVERSE:
        return "REVERSE";
    case DIST_MANY_DUP:
        return "MANY_DUP";
    default:
        return "UNKNOWN";
    }
}

static void generate_sort_dataset(StockLot *arr, size_t n, SortDist dist, uint64_t seed) {
    Rng64 rng;
    rng_seed(&rng, seed);

    for (size_t i = 0; i < n; i++) {
        memset(&arr[i], 0, sizeof(StockLot));
        snprintf(arr[i].lot_id, MAX_LOT_ID_LEN, "B%06lu", (unsigned long)i);
        snprintf(arr[i].code, MAX_CODE_LEN, "item_%04lu", (unsigned long)(rng_next(&rng) % 500ULL));
        snprintf(arr[i].display_name, MAX_NAME_LEN, "Item %lu", (unsigned long)i);
        safe_copy_str(arr[i].unit, MAX_UNIT_LEN, "g");
        arr[i].price_tl_kg = 50.0 + (double)(rng_next(&rng) % 600ULL);
        arr[i].qty = rng_range(&rng, 100, 5000);

        if (dist == DIST_RANDOM) {
            arr[i].days_left = rng_range(&rng, -5, 120);
        } else if (dist == DIST_REVERSE) {
            arr[i].days_left = (int)(n - i) - 10;
        } else {
            arr[i].days_left = rng_range(&rng, -2, 5);
        }
        arr[i].is_purged = (arr[i].days_left < 0);
        if (arr[i].is_purged) {
            arr[i].qty = 0;
        }
    }
}

static bool run_sort_benchmark(void) {
    const size_t sizes[5] = {100, 1000, 5000, 10000, 50000};
    const SortDist dists[3] = {DIST_RANDOM, DIST_REVERSE, DIST_MANY_DUP};

    FILE *csv = fopen("results/benchmark_sort.csv", "w");
    if (!csv) {
        printf("[HATA] results/benchmark_sort.csv acilamadi!\n");
        return false;
    }
    fprintf(csv, "N,distribution,merge_ms,merge_cmp,merge_moves,merge_aux_kb,"
                 "quick_ms,quick_cmp,quick_moves,quick_aux_kb\n");

    puts("\n  SIRALAMA    İlk sütun kayıt sayısı. Süreler ms");
    puts("  Kayıt   Dağılım        Merge       Quick   Merge ek dizi (KiB)");
    for (size_t s = 0; s < 5; s++) {
        size_t N = sizes[s];
        if (N == 0 || N > 50000) { fclose(csv); return false; }
        for (int d = 0; d < 3; d++) {
            StockLot *base = (StockLot *)malloc(N * sizeof(StockLot));
            StockLot *a_merge = (StockLot *)malloc(N * sizeof(StockLot));
            StockLot *a_quick = (StockLot *)malloc(N * sizeof(StockLot));
            if (!base || !a_merge || !a_quick) {
                free(base);
                free(a_merge);
                free(a_quick);
                fclose(csv);
                return false;
            }

            generate_sort_dataset(base, N, dists[d], 0xB3170200ULL + (uint64_t)N * 13ULL + (uint64_t)d);
            SortMetrics mm = {0}, qm = {0};
            double mt[RUNS], qt[RUNS];
            for (int rep = 0; rep < RUNS; rep++) {
                memcpy(a_merge, base, N * sizeof(StockLot));
                memcpy(a_quick, base, N * sizeof(StockLot));
                if (!merge_sort_lots(a_merge, N, lot_cmp_expiry, &mm)) {
                    free(base);
                    free(a_merge);
                    free(a_quick);
                    fclose(csv);
                    return false;
                }
                quick_sort_lots(a_quick, N, lot_cmp_expiry, &qm);
                if (!lots_is_sorted(a_merge, N, lot_cmp_expiry) ||
                    !lots_is_sorted(a_quick, N, lot_cmp_expiry)) {
                    free(base);
                    free(a_merge);
                    free(a_quick);
                    fclose(csv);
                    return false;
                }
                mt[rep] = mm.elapsed_ms;
                qt[rep] = qm.elapsed_ms;
            }
            mm.elapsed_ms = median(mt);
            qm.elapsed_ms = median(qt);
            double m_aux_kb = mm.aux_bytes / 1024.0, q_aux_kb = qm.aux_bytes / 1024.0;
            printf("  %5lu   %-9s %10.4f %11.4f %17.2f\n", (unsigned long)N, dist_name(dists[d]),
                   mm.elapsed_ms, qm.elapsed_ms, m_aux_kb);
            fprintf(csv, "%lu,%s,%.4f,%llu,%llu,%.2f,%.4f,%llu,%llu,%.2f\n", (unsigned long)N,
                    dist_name(dists[d]), mm.elapsed_ms, (unsigned long long)mm.comparisons,
                    (unsigned long long)mm.moves, m_aux_kb, qm.elapsed_ms,
                    (unsigned long long)qm.comparisons, (unsigned long long)qm.moves, q_aux_kb);

            free(base);
            free(a_merge);
            free(a_quick);
        }
    }
    return fclose(csv) == 0;
}

static bool build_synthetic_opt_instance(Inventory *inv, RecipeBook *book, size_t K, uint64_t seed) {
    Rng64 rng;
    rng_seed(&rng, seed);

    if (!inv_init(inv) || !recipes_init(book)) {
        return false;
    }

    const size_t NUM_ING = 60;
    const size_t NUM_PRIORITY = 24;

    for (size_t i = 0; i < NUM_ING; i++) {
        char code[MAX_CODE_LEN];
        char name[MAX_NAME_LEN];
        snprintf(code, sizeof(code), "syn_ing_%02lu", (unsigned long)i);
        snprintf(name, sizeof(name), "Sentetik Malzeme %02lu", (unsigned long)i);

        if (i < 6) {
            /* Tightly constrained multi-lot high-value priority bottleneck ingredients */
            int d1 = rng_range(&rng, 0, 1);
            int d2 = rng_range(&rng, 2, 3);
            double p1 = (double)rng_range(&rng, 320, 680);
            double p2 = p1 * 0.92;
            int q1 = rng_range(&rng, 500, 900);
            int q2 = rng_range(&rng, 500, 900);
            if (!inv_add_lot(inv, NULL, code, name, q1, 500, "g", p1, d1)) {
                return false;
            }
            if (!inv_add_lot(inv, NULL, code, name, q2, 500, "g", p2, d2)) {
                return false;
            }
        } else if (i < NUM_PRIORITY) {
            int d = rng_range(&rng, 0, 3);
            double p = (double)rng_range(&rng, 70, 350);
            int q = rng_range(&rng, 1800, 4500);
            if (!inv_add_lot(inv, NULL, code, name, q, 600, "g", p, d)) {
                return false;
            }
        } else {
            int d = rng_range(&rng, 5, 180);
            double p = (double)rng_range(&rng, 30, 180);
            int q = rng_range(&rng, 6000, 15000);
            if (!inv_add_lot(inv, NULL, code, name, q, 1000, "g", p, d)) {
                return false;
            }
        }
    }

    const char prefixes[3] = {'C', 'A', 'Y'};
    size_t total_recipes = K * 3;
    Recipe *grown = realloc(book->recipes, total_recipes * sizeof(Recipe));
    if (!grown) {
        return false;
    }
    book->recipes = grown;
    book->cap = total_recipes;
    book->count = 0;

    for (int cat = 0; cat < CAT_COUNT; cat++) {
        for (size_t r = 0; r < K; r++) {
            Recipe *rec = &book->recipes[book->count++];
            memset(rec, 0, sizeof(Recipe));
            snprintf(rec->id, MAX_RECIPE_ID_LEN, "%c%03u", prefixes[cat], (unsigned)(r + 1));
            rec->category = (RecipeCategory)cat;
            snprintf(rec->name, MAX_RECIPE_NAME_LEN, "Sentetik %s %lu",
                     recipe_category_str((RecipeCategory)cat), (unsigned long)(r + 1));

            bool used[60];
            memset(used, 0, sizeof(used));
            size_t item_cnt = 0;

            /* 1-2 tight bottleneck ingredients (causes realistic shared-resource competition) */
            size_t n_bottle = (size_t)rng_range(&rng, 1, 2);
            for (size_t b = 0; b < n_bottle; b++) {
                size_t idx = (size_t)rng_range(&rng, 0, 5);
                if (used[idx]) {
                    continue;
                }
                used[idx] = true;
                snprintf(rec->items[item_cnt].code, MAX_CODE_LEN, "syn_ing_%02lu", (unsigned long)idx);
                /* Greedy trap on top soups (consume > 55% of bottleneck), moderate on others */
                if (cat == CAT_SOUP && r < 2) {
                    rec->items[item_cnt].qty = rng_range(&rng, 700, 1050);
                } else if (cat == CAT_MAIN && r < 3) {
                    rec->items[item_cnt].qty = rng_range(&rng, 650, 950);
                } else {
                    rec->items[item_cnt].qty = rng_range(&rng, 250, 650);
                }
                item_cnt++;
            }

            /* 2-3 regular priority ingredients */
            size_t n_prio = (size_t)rng_range(&rng, 2, 3);
            for (size_t p = 0; p < n_prio; p++) {
                size_t idx = (size_t)rng_range(&rng, 6, (int)(NUM_PRIORITY - 1));
                if (used[idx]) {
                    continue;
                }
                used[idx] = true;
                snprintf(rec->items[item_cnt].code, MAX_CODE_LEN, "syn_ing_%02lu", (unsigned long)idx);
                rec->items[item_cnt].qty = rng_range(&rng, 400, 1400);
                item_cnt++;
            }

            /* 2 normal pantry ingredients */
            for (size_t p = 0; p < 2; p++) {
                size_t idx = (size_t)rng_range(&rng, (int)NUM_PRIORITY, (int)(NUM_ING - 1));
                if (used[idx]) {
                    continue;
                }
                used[idx] = true;
                snprintf(rec->items[item_cnt].code, MAX_CODE_LEN, "syn_ing_%02lu", (unsigned long)idx);
                rec->items[item_cnt].qty = rng_range(&rng, 500, 2000);
                item_cnt++;
            }

            rec->item_count = item_cnt;
        }
    }

    recipes_validate_against_inventory(book, inv);
    return true;
}

static bool run_optimize_benchmark(void) {
    const size_t Ks[4] = {10, 20, 40, 80};

    FILE *csv = fopen("results/benchmark_optimize.csv", "w");
    if (!csv) {
        printf("[HATA] results/benchmark_optimize.csv acilamadi!\n");
        return false;
    }
    fprintf(
        csv,
        "K,combinations,greedy_ms,greedy_score,greedy_raw_tl,greedy_gap_pct,"
        "bt_ms,bt_nodes,bt_stock_pruned,bt_valid_menus,bt_score,bt_raw_tl,"
        "bnb_ms,bnb_nodes,bnb_stock_pruned,bnb_bound_pruned,bnb_score,bnb_raw_tl,speedup_bnb_vs_bt\n");

    puts("\n  MENÜ    K = kategori başına tarif sayısı    Süreler ms");
    puts("   K     Olasılık    Greedy        BT       B&B     Sapma    BT/B&B");
    for (size_t i = 0; i < 4; i++) {
        size_t K = Ks[i];
        Inventory inv = {0};
        RecipeBook book = {0};
        if (!build_synthetic_opt_instance(&inv, &book, K, 0xB3170300ULL + (uint64_t)K * 31ULL)) {
            inv_free(&inv);
            recipes_free(&book);
            fclose(csv);
            return false;
        }

        MenuResult grd = {0}, bt = {0}, bnb = {0};
        double mg[RUNS], mt[RUNS], mb[RUNS];
        for (int rep = 0; rep < RUNS; rep++) {
            grd = optimize_menu_greedy(&inv, &book);
            bt = optimize_menu_backtracking(&inv, &book);
            bnb = optimize_menu_branch_and_bound(&inv, &book);
            if (!bt.found || !bnb.found || dabs(bt.weighted_score - bnb.weighted_score) > 1e-6 ||
                dabs(bt.raw_priority_tl - bnb.raw_priority_tl) > 1e-6 || bt.soup_idx != bnb.soup_idx ||
                bt.main_idx != bnb.main_idx || bt.side_idx != bnb.side_idx) {
                recipes_free(&book);
                inv_free(&inv);
                fclose(csv);
                return false;
            }
            mg[rep] = grd.elapsed_ms;
            mt[rep] = bt.elapsed_ms;
            mb[rep] = bnb.elapsed_ms;
        }
        grd.elapsed_ms = median(mg);
        bt.elapsed_ms = median(mt);
        bnb.elapsed_ms = median(mb);
        double gap_pct = 0.0;
        if (bnb.found && bnb.weighted_score > SCORE_EPSILON) {
            gap_pct = grd.found ? 100.0 * (bnb.weighted_score - grd.weighted_score) / bnb.weighted_score
                                : 100.0;
        }
        double speedup = (bnb.elapsed_ms > 1e-6) ? (bt.elapsed_ms / bnb.elapsed_ms) : 1.0;
        unsigned long long combs = (unsigned long long)K * (unsigned long long)K * (unsigned long long)K;

        printf("  %2lu %11llu %10.4f %9.4f %9.4f %8.2f%%  %7.2fx\n", (unsigned long)K, combs,
               grd.elapsed_ms, bt.elapsed_ms, bnb.elapsed_ms, gap_pct, speedup);
        fprintf(csv,
                "%lu,%llu,%.4f,%.4f,%.2f,%.2f,%.4f,%llu,%llu,%llu,%.4f,%.2f,%.4f,%llu,%llu,%llu,%.4f,%."
                "2f,%.2f\n",
                (unsigned long)K, combs, grd.elapsed_ms, grd.weighted_score, grd.raw_priority_tl,
                gap_pct, bt.elapsed_ms, (unsigned long long)bt.nodes_visited,
                (unsigned long long)bt.stock_pruned, (unsigned long long)bt.valid_menus,
                bt.weighted_score, bt.raw_priority_tl, bnb.elapsed_ms,
                (unsigned long long)bnb.nodes_visited, (unsigned long long)bnb.stock_pruned,
                (unsigned long long)bnb.bound_pruned, bnb.weighted_score, bnb.raw_priority_tl, speedup);

        recipes_free(&book);
        inv_free(&inv);
    }
    puts("  BT = Geri izleme    B&B = Dal ve sınır    Sapma = Greedy puan kaybı");
    return fclose(csv) == 0;
}
bool run_full_benchmark_suite(void) {
    MKDIR_DIR("results");
    puts("\n  Performans deneyi    5 tekrarın ortancası. Lütfen bekleyin.");
    if (!run_search_benchmark() || !run_sort_benchmark() || !run_optimize_benchmark()) {
        puts("  Veri doğrulanamadı veya sonuç dosyası yazılamadı.");
        return false;
    }
    puts("\n  Üç karşılaştırma tamamlandı. CSV dosyaları results altında.");
    return true;
}
