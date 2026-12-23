#include "tests.h"
#include "hash_table.h"
#include "inventory.h"
#include "optimizer.h"
#include "recipes.h"
#include "search.h"
#include "sorting.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Release derlemesinde de koşulu çalıştır. Hata halinde uygulamayı kapatma. */
#define CHECK(test)                                                                                     \
    do {                                                                                                \
        if (!(test)) {                                                                                  \
            fprintf(stderr, "\n  Test başarısız (tests.c, satır %d)  %s\n", __LINE__, #test);           \
            goto cleanup;                                                                               \
        }                                                                                               \
    } while (0)

static int find_recipe_by_id(const RecipeBook *book, const char *id) {
    for (size_t i = 0; i < book->count; i++) {
        if (strcmp(book->recipes[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int cmp_days_only(const StockLot *a, const StockLot *b) {
    if (a->days_left < b->days_left) {
        return -1;
    }
    if (a->days_left > b->days_left) {
        return 1;
    }
    return 0;
}

/* TEST 1: Startup SKT Purge & Waste */
static bool test_startup_purge_and_waste(void) {
    bool pass = false;
    Inventory inv = {0};
    CHECK(inv_init(&inv));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));

    CHECK(inv.lot_count == 50);
    CHECK(inv.ing_count == 50);

    /* L001, L002, L003 must be zeroed and purged while keeping days_left < 0 */
    CHECK(strcmp(inv.lots[0].lot_id, "L001") == 0 && inv.lots[0].qty == 0 && inv.lots[0].is_purged &&
          inv.lots[0].days_left == -3);
    CHECK(strcmp(inv.lots[1].lot_id, "L002") == 0 && inv.lots[1].qty == 0 && inv.lots[1].is_purged &&
          inv.lots[1].days_left == -2);
    CHECK(strcmp(inv.lots[2].lot_id, "L003") == 0 && inv.lots[2].qty == 0 && inv.lots[2].is_purged &&
          inv.lots[2].days_left == -1);

    /* Expected startup waste = 54 + 48 + 1500 = 1602.00 TL */
    CHECK(dabs(inv.total_waste_tl - 1602.00) < 1e-6);

    /* Expected 4 critical threshold alerts: taze_feslegen, taze_nane, balik_fileto, maydanoz */
    int alerts = inv_check_critical_thresholds(&inv, false);
    CHECK(alerts == 4);
    pass = true;
cleanup:
    inv_free(&inv);
    return pass;
}

/* TEST 2: Scenario 1 Menu Optimization Exact Verification */
static bool test_scenario1_optimization(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    CHECK(book.count == 30);
    CHECK(find_recipe_by_id(&book, "C09") >= 0 &&
          !book.recipes[find_recipe_by_id(&book, "C09")].is_valid);
    CHECK(find_recipe_by_id(&book, "C10") >= 0 &&
          !book.recipes[find_recipe_by_id(&book, "C10")].is_valid);
    CHECK(find_recipe_by_id(&book, "A10") >= 0 &&
          !book.recipes[find_recipe_by_id(&book, "A10")].is_valid);
    CHECK(find_recipe_by_id(&book, "Y10") >= 0 &&
          !book.recipes[find_recipe_by_id(&book, "Y10")].is_valid);

    MenuResult grd = optimize_menu_greedy(&inv, &book);
    MenuResult bt = optimize_menu_backtracking(&inv, &book);
    MenuResult bnb = optimize_menu_branch_and_bound(&inv, &book);

    CHECK(grd.found && bt.found && bnb.found);
    CHECK(bt.valid_menus == 515);

    /* Greedy: C01 + A02 + Y03 -> 1643.50, 4445.00 TL */
    CHECK(strcmp(book.recipes[grd.soup_idx].id, "C01") == 0);
    CHECK(strcmp(book.recipes[grd.main_idx].id, "A02") == 0);
    CHECK(strcmp(book.recipes[grd.side_idx].id, "Y03") == 0);
    CHECK(dabs(grd.weighted_score - 1643.50) < 1e-6);
    CHECK(dabs(grd.raw_priority_tl - 4445.00) < 1e-6);

    /* Backtracking == Branch & Bound: C02 + A01 + Y03 -> 2014.0833..., 5467.00 TL */
    CHECK(bt.soup_idx == bnb.soup_idx && bt.main_idx == bnb.main_idx && bt.side_idx == bnb.side_idx);
    CHECK(strcmp(book.recipes[bnb.soup_idx].id, "C02") == 0);
    CHECK(strcmp(book.recipes[bnb.main_idx].id, "A01") == 0);
    CHECK(strcmp(book.recipes[bnb.side_idx].id, "Y03") == 0);
    CHECK(dabs(bt.weighted_score - bnb.weighted_score) < 1e-9);
    CHECK(dabs(bnb.weighted_score - (24169.0 / 12.0)) < 1e-6); /* 2014.083333... */
    CHECK(dabs(bnb.raw_priority_tl - 5467.00) < 1e-6);
    CHECK(dabs(bt.raw_priority_tl - 5467.00) < 1e-6);
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    return pass;
}

/* TEST 3: Multi-Lot FEFO (Existing Lot Expiry Must Not Be Overwritten) */
static bool test_fefo_multi_lot_preservation(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    MenuResult bnb = optimize_menu_branch_and_bound(&inv, &book);
    double cook_w = 0.0, cook_raw = 0.0;
    CHECK(menu_commit_cook(&inv, &book, bnb.soup_idx, bnb.main_idx, bnb.side_idx, &cook_w, &cook_raw));
    CHECK(dabs(cook_w - bnb.weighted_score) < 1e-6);
    CHECK(dabs(cook_raw - bnb.raw_priority_tl) < 1e-6);

    /* After cooking C02+A01+Y03, tereyagi must have 1400 - 350 - 1000 = 50 g left at days_left=2 */
    size_t idx = 0;
    CHECK(ht_lookup(&inv.hash_table, "tereyagi", &idx, NULL));
    CHECK(inv.ingredients[idx].total_usable_qty == 50);
    CHECK(inv.ingredients[idx].lot_count == 1);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[0]].days_left == 2);

    /* Add new lot: 2000 g, days_left=14, price=420 TL/kg */
    CHECK(inv_add_lot(&inv, NULL, "tereyagi", "Tereyagi", 2000, 800, "g", 420.0, 14));
    CHECK(inv.ingredients[idx].lot_count == 2);
    CHECK(inv.ingredients[idx].total_usable_qty == 2050);

    /* Verify strict FEFO order & old lot untouched */
    size_t lot0 = inv.ingredients[idx].lot_indices[0];
    size_t lot1 = inv.ingredients[idx].lot_indices[1];
    CHECK(inv.lots[lot0].days_left == 2 && inv.lots[lot0].qty == 50);
    CHECK(inv.lots[lot1].days_left == 14 && inv.lots[lot1].qty == 2000);

    /* Consume 350 g -> 50 g from days_left=2 lot (becomes 0), 300 g from days_left=14 lot (becomes 1700)
     */
    double dw = 0.0, dr = 0.0;
    CHECK(inv_consume_fefo_by_idx(&inv, idx, 350, &dw, &dr));
    CHECK(inv.lots[lot0].qty == 0);
    CHECK(inv.lots[lot1].qty == 1700);
    CHECK(inv.ingredients[idx].total_usable_qty == 1700);
    /* Only the 50 g from days_left=2 lot contributes to priority score: (50/1000)*400 = 20 TL, 20/3
     * = 6.6667 */
    CHECK(dabs(dr - 20.0) < 1e-6);
    CHECK(dabs(dw - (20.0 / 3.0)) < 1e-6);
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    return pass;
}

/* TEST 4: Replenishing Purged/Expired Product */
static bool test_replenish_purged_item(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    int a10 = find_recipe_by_id(&book, "A10");
    CHECK(a10 >= 0 && !book.recipes[a10].is_valid);

    CHECK(inv_add_lot(&inv, NULL, "balik_fileto", "Balik Fileto", 3000, 1500, "g", 520.0, 4));
    recipes_validate_against_inventory(&book, &inv);

    size_t idx = 0;
    CHECK(ht_lookup(&inv.hash_table, "balik_fileto", &idx, NULL));
    CHECK(inv.ingredients[idx].total_usable_qty == 3000);
    CHECK(inv.ingredients[idx].lot_count == 2);
    CHECK(book.recipes[a10].is_valid);
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    return pass;
}

/* TEST 5: Brand-New Ingredient + Hash Table Insert & Rehash (alpha > 0.70) */
static bool test_new_ingredient_and_rehash(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    HashTable ht = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    int c10 = find_recipe_by_id(&book, "C10");
    CHECK(c10 >= 0 && !book.recipes[c10].is_valid);

    /* Add brand-new ingredient not in initial stock or hash table */
    CHECK(inv_add_lot(&inv, NULL, "kuzu_kelle", "Kuzu Kelle", 5000, 1500, "g", 380.0, 2));
    CHECK(inv.name_index_dirty);
    recipes_validate_against_inventory(&book, &inv);
    CHECK(book.recipes[c10].is_valid);

    /* Binary search must rebuild dirty index and find kuzu_kelle */
    SearchMetrics bin_res = search_binary_ingredient(&inv, "kuzu_kelle");
    CHECK(bin_res.found);
    CHECK(!inv.name_index_dirty);

    /* Explicit HashTable rehash stress test (start cap=16, insert 200 keys -> alpha <= 0.70) */
    CHECK(ht_init(&ht, 16));
    for (size_t i = 0; i < 200; i++) {
        char k[MAX_CODE_LEN];
        snprintf(k, sizeof(k), "rehash_key_%03lu", (unsigned long)i);
        CHECK(ht_insert(&ht, k, i));
        CHECK(ht_load_factor(&ht) <= HT_MAX_LOAD_FACTOR + 1e-9);
    }
    CHECK(ht.rehash_count >= 4);
    CHECK(ht.capacity >= 512);
    for (size_t i = 0; i < 200; i++) {
        char k[MAX_CODE_LEN];
        snprintf(k, sizeof(k), "rehash_key_%03lu", (unsigned long)i);
        size_t out_v = 0;
        CHECK(ht_lookup(&ht, k, &out_v, NULL));
        CHECK(out_v == i);
    }
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    ht_free(&ht);
    return pass;
}

/* TEST 6: Negative Stock Protection & Scarce Stock (0 Valid Menus) */
static bool test_negative_stock_and_scarce_menus(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    size_t idx = 0;
    CHECK(ht_lookup(&inv.hash_table, "tereyagi", &idx, NULL));
    int before_qty = inv.ingredients[idx].total_usable_qty;

    /* Must reject over-consumption without mutating stock */
    CHECK(!inv_consume_fefo_by_idx(&inv, idx, before_qty + 1, NULL, NULL));
    CHECK(inv.ingredients[idx].total_usable_qty == before_qty);
    CHECK(!inv_consume_fefo_by_idx(&inv, idx, -10, NULL, NULL));

    /* Advance 400 days so every lot expires -> 0 valid menus */
    for (int d = 0; d < 400; d++) {
        inv_advance_day(&inv, false, NULL);
    }
    for (size_t i = 0; i < inv.lot_count; i++) {
        CHECK(inv.lots[i].qty == 0);
    }
    recipes_validate_against_inventory(&book, &inv);

    MenuResult grd = optimize_menu_greedy(&inv, &book);
    MenuResult bt = optimize_menu_backtracking(&inv, &book);
    MenuResult bnb = optimize_menu_branch_and_bound(&inv, &book);
    CHECK(!grd.found && !bt.found && !bnb.found);
    CHECK(bt.valid_menus == 0);
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    return pass;
}

/* TEST 7: Sort Stability & Search Consistency */
static bool test_sort_stability_and_search_consistency(void) {
    bool pass = false;
    Inventory inv = {0};
    StockLot *copy_m = NULL;
    StockLot *copy_q = NULL;
    /* 1) Stability test on equal days_left */
    StockLot stab[6];
    memset(stab, 0, sizeof(stab));
    const int days[6] = {2, 1, 2, 0, 2, 1};
    for (int i = 0; i < 6; i++) {
        snprintf(stab[i].lot_id, MAX_LOT_ID_LEN, "ID%d", i);
        snprintf(stab[i].code, MAX_CODE_LEN, "c%d", i);
        stab[i].days_left = days[i];
    }
    CHECK(merge_sort_lots(stab, 6, cmp_days_only, NULL));
    /* Expected exact order for stable sort: ID3(0), ID1(1), ID5(1), ID0(2), ID2(2), ID4(2) */
    CHECK(strcmp(stab[0].lot_id, "ID3") == 0);
    CHECK(strcmp(stab[1].lot_id, "ID1") == 0);
    CHECK(strcmp(stab[2].lot_id, "ID5") == 0);
    CHECK(strcmp(stab[3].lot_id, "ID0") == 0);
    CHECK(strcmp(stab[4].lot_id, "ID2") == 0);
    CHECK(strcmp(stab[5].lot_id, "ID4") == 0);

    /* 2) Merge Sort vs Quick Sort equality + Search 3-way consistency on stok.csv */
    CHECK(inv_init(&inv));
    CHECK(inv_load_csv(&inv, "tests/fixtures/stok.csv", false));

    copy_m = (StockLot *)malloc(inv.lot_count * sizeof(StockLot));
    copy_q = (StockLot *)malloc(inv.lot_count * sizeof(StockLot));
    CHECK(copy_m && copy_q);
    memcpy(copy_m, inv.lots, inv.lot_count * sizeof(StockLot));
    memcpy(copy_q, inv.lots, inv.lot_count * sizeof(StockLot));

    CHECK(merge_sort_lots(copy_m, inv.lot_count, lot_cmp_expiry, NULL));
    quick_sort_lots(copy_q, inv.lot_count, lot_cmp_expiry, NULL);
    CHECK(lots_is_sorted(copy_m, inv.lot_count, lot_cmp_expiry));
    CHECK(lots_is_sorted(copy_q, inv.lot_count, lot_cmp_expiry));
    CHECK(copy_m[0].days_left < 0); /* Negative days_left must appear first */
    for (size_t i = 0; i < inv.lot_count; i++) {
        CHECK(strcmp(copy_m[i].lot_id, copy_q[i].lot_id) == 0);
    }

    /* 3) Linear, Binary, Hash must match on every ingredient + MISS */
    for (size_t i = 0; i < inv.ing_count; i++) {
        const char *code = inv.ingredients[i].code;
        SearchMetrics sm_l = search_linear_ingredient(&inv, code);
        SearchMetrics sm_b = search_binary_ingredient(&inv, code);
        SearchMetrics sm_h = search_hash_ingredient(&inv, code);
        CHECK(sm_l.found && sm_b.found && sm_h.found);
        CHECK(sm_l.index == i && sm_b.index == i && sm_h.index == i);
    }
    CHECK(!search_linear_ingredient(&inv, "olmayan_malzeme").found);
    CHECK(!search_binary_ingredient(&inv, "olmayan_malzeme").found);
    CHECK(!search_hash_ingredient(&inv, "olmayan_malzeme").found);
    pass = true;
cleanup:
    inv_free(&inv);
    free(copy_m);
    free(copy_q);
    return pass;
}

/* TEST 8: Scenario 2 Multi-Lot Stress Test (60+ lots, 45 recipes, BT==B&B, Multi-Lot FEFO) */
static bool test_scenario2_stress_and_multilot_fefo(void) {
    bool pass = false;
    Inventory inv = {0};
    RecipeBook book = {0};
    CHECK(inv_init(&inv));
    CHECK(recipes_init(&book));
    CHECK(inv_load_csv(&inv, "tests/fixtures/senaryo2_stok.csv", false));
    CHECK(recipes_load_csv(&book, "tests/fixtures/senaryo2_tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);

    CHECK(inv.lot_count >= 60);
    CHECK(book.count == 45);

    /* Verify critical items have multiple lots in strict FEFO order */
    const char *crit[5] = {"tereyagi", "krema", "dana_kusbasi", "tavuk_gogsu", "kasar_peyniri"};
    for (int i = 0; i < 5; i++) {
        size_t idx = 0;
        CHECK(ht_lookup(&inv.hash_table, crit[i], &idx, NULL));
        CHECK(inv.ingredients[idx].lot_count >= 3);
        for (size_t j = 1; j < inv.ingredients[idx].lot_count; j++) {
            const StockLot *prev = &inv.lots[inv.ingredients[idx].lot_indices[j - 1]];
            const StockLot *curr = &inv.lots[inv.ingredients[idx].lot_indices[j]];
            CHECK(prev->days_left <= curr->days_left);
        }
    }

    /* 4 expired lots purged -> waste = 66.5 + 58.5 + 1512 + 1716 = 3353.00 TL */
    int expired_lot_cnt = 0;
    for (size_t i = 0; i < inv.lot_count; i++) {
        if (inv.lots[i].days_left < 0) {
            CHECK(inv.lots[i].qty == 0 && inv.lots[i].is_purged);
            expired_lot_cnt++;
        }
    }
    CHECK(expired_lot_cnt == 4);
    CHECK(dabs(inv.total_waste_tl - 3353.00) < 1e-6);

    /* 4 purged + 6 active below min_threshold = 10 critical alerts */
    CHECK(inv_check_critical_thresholds(&inv, false) == 10);

    MenuResult grd = optimize_menu_greedy(&inv, &book);
    MenuResult bt = optimize_menu_backtracking(&inv, &book);
    MenuResult bnb = optimize_menu_branch_and_bound(&inv, &book);

    CHECK(bt.found && bnb.found);
    CHECK(bt.soup_idx == bnb.soup_idx && bt.main_idx == bnb.main_idx && bt.side_idx == bnb.side_idx);
    CHECK(dabs(bt.weighted_score - bnb.weighted_score) < 1e-6);
    CHECK(dabs(bt.raw_priority_tl - bnb.raw_priority_tl) < 1e-6);

    /* Greedy must clearly deviate from Global Optimum in Scenario 2 */
    CHECK(!grd.found || grd.weighted_score < bnb.weighted_score - 1.0);

    /* Cook optimum menu (C15 + A01 + Y01) and verify exact multi-lot FEFO score & lot deductions */
    double cook_w = 0.0, cook_raw = 0.0;
    CHECK(menu_commit_cook(&inv, &book, bnb.soup_idx, bnb.main_idx, bnb.side_idx, &cook_w, &cook_raw));
    CHECK(dabs(cook_w - bnb.weighted_score) < 1e-6);
    CHECK(dabs(cook_raw - bnb.raw_priority_tl) < 1e-6);
    for (size_t i = 0; i < inv.lot_count; i++) {
        CHECK(inv.lots[i].qty >= 0);
    }

    /* Lot-by-lot FEFO deduction checks on 3-lot critical ingredients:
     * tereyagi (1400g): 600@0 -> 0, 500@2 -> 0, 400@10 -> 100
     * dana_kusbasi (4800g): 2200@0 -> 0, 2000@2 -> 0, 1200@8 -> 600
     * kasar_peyniri (1250g): 500@0 -> 0, 450@2 -> 0, 350@12 -> 50
     * krema (1100ml): 700@0 -> 0, 600@2 -> 200, 300@9 -> 300 */
    size_t idx = 0;
    CHECK(ht_lookup(&inv.hash_table, "tereyagi", &idx, NULL));
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[0]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[1]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[2]].qty == 100);
    CHECK(inv.ingredients[idx].total_usable_qty == 100);

    CHECK(ht_lookup(&inv.hash_table, "dana_kusbasi", &idx, NULL));
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[0]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[1]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[2]].qty == 600);
    CHECK(inv.ingredients[idx].total_usable_qty == 600);

    CHECK(ht_lookup(&inv.hash_table, "kasar_peyniri", &idx, NULL));
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[0]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[1]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[2]].qty == 50);
    CHECK(inv.ingredients[idx].total_usable_qty == 50);

    CHECK(ht_lookup(&inv.hash_table, "krema", &idx, NULL));
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[0]].qty == 0);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[1]].qty == 200);
    CHECK(inv.lots[inv.ingredients[idx].lot_indices[2]].qty == 300);
    CHECK(inv.ingredients[idx].total_usable_qty == 500);

    CHECK(bt.valid_menus == 1897 && dabs(bt.weighted_score - 3858.25) < 1e-6);
    CHECK(grd.found && dabs(grd.weighted_score - 3187.6083333333) < 1e-6);
    CHECK(!strcmp(book.recipes[bnb.soup_idx].id, "C15"));
    CHECK(!strcmp(book.recipes[bnb.main_idx].id, "A01"));
    CHECK(!strcmp(book.recipes[bnb.side_idx].id, "Y01"));
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    return pass;
}

/* Tüm üçlüleri bağımsız denetle. Her malzemenin talebini tek seferde
   topla ve partileri ortak stoktan bir kez geçir. Arama ağacı kullanılmaz. */
static bool exhaustive(int scenario) {
    Inventory inv = {0};
    RecipeBook book = {0};
    int *need = NULL;
    bool pass = false;
    CHECK(inv_load_csv(
        &inv, scenario == 1 ? "tests/fixtures/stok.csv" : "tests/fixtures/senaryo2_stok.csv", false));
    CHECK(recipes_load_csv(&book, scenario == 1 ? "tests/fixtures/tarifler.csv"
                                                : "tests/fixtures/senaryo2_tarifler.csv"));
    recipes_validate_against_inventory(&book, &inv);
    need = calloc(inv.ing_count, sizeof(*need));
    CHECK(need);
    MenuResult bt = optimize_menu_backtracking(&inv, &book);
    MenuResult bb = optimize_menu_branch_and_bound(&inv, &book);
    CHECK(bt.found && bb.found);
    uint64_t valid = 0, tried = 0;
    double best = -1, most_raw = -1, today_best = 0, today_raw = 0;
    for (size_t c = 0; c < book.count; c++) {
        if (book.recipes[c].category == CAT_SOUP) {
            for (size_t a = 0; a < book.count; a++) {
                if (book.recipes[a].category == CAT_MAIN) {
                    for (size_t y = 0; y < book.count; y++) {
                        if (book.recipes[y].category == CAT_SIDE) {
                            ++tried;
                            size_t ids[3] = {c, a, y};
                            memset(need, 0, inv.ing_count * sizeof(*need));
                            bool ok = true;
                            for (int k = 0; k < 3 && ok; k++) {
                                Recipe *r = &book.recipes[ids[k]];
                                for (size_t i = 0; i < r->item_count; i++) {
                                    int idx = r->items[i].ing_idx;
                                    if (idx < 0 ||
                                        r->items[i].qty >
                                            inv.ingredients[idx].total_usable_qty - need[idx]) {
                                        ok = false;
                                        break;
                                    }
                                    need[idx] += r->items[i].qty;
                                }
                            }
                            if (!ok) {
                                continue;
                            }
                            ++valid;
                            double score = 0, raw = 0, today = 0;
                            for (size_t i = 0; i < inv.ing_count; i++) {
                                const IngredientEntry *e = &inv.ingredients[i];
                                for (size_t j = 0; j < e->lot_count && need[i]; j++) {
                                    StockLot *l = &inv.lots[e->lot_indices[j]];
                                    if (l->days_left < 0) {
                                        continue;
                                    }
                                    int used = need[i] < l->qty ? need[i] : l->qty;
                                    need[i] -= used;
                                    double value = used * l->price_tl_kg / 1000;
                                    if (l->days_left <= PRIORITY_THRESHOLD_DAYS) {
                                        raw += value;
                                        score += value / (1 + l->days_left);
                                        if (!l->days_left) {
                                            today += value;
                                        }
                                    }
                                }
                                CHECK(need[i] == 0);
                            }
                            if (score > best) {
                                best = score;
                                today_best = today;
                            }
                            if (raw > most_raw) {
                                most_raw = raw;
                                today_raw = today;
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK(tried == (scenario == 1 ? 1000u : 3375u));
    CHECK(valid == bt.valid_menus && dabs(best - bt.weighted_score) < 1e-6 &&
          dabs(best - bb.weighted_score) < 1e-6);
    if (scenario == 2) {
        CHECK(dabs(most_raw - 5747.05) < 1e-6 && dabs(today_raw - 2090.8) < 1e-6);
        CHECK(dabs(today_best - 2994) < 1e-6);
    }
    pass = true;
cleanup:
    inv_free(&inv);
    recipes_free(&book);
    free(need);
    return pass;
}
static bool check_one(void) {
    return exhaustive(1);
}
static bool check_two(void) {
    return exhaustive(2);
}

bool run_all_tests(void) {
    const struct {
        const char *name;
        bool (*run)(void);
    } tests[] = {
        {"Başlangıç firesi ve kritik eşikler", test_startup_purge_and_waste},
        {"Senaryo 1   Menü, puan ve 515 geçerli seçenek", test_scenario1_optimization},
        {"FEFO   Eski ve yeni partiden doğru miktarda tüketim", test_fefo_multi_lot_preservation},
        {"Tükenen ürün yenilenince tarifin açılması", test_replenish_purged_item},
        {"Yeni malzeme, ikili arama ve hash tablosunun büyümesi", test_new_ingredient_and_rehash},
        {"Yetersiz stok, negatif talep ve boş menü", test_negative_stock_and_scarce_menus},
        {"Sıralama kararlılığı ve üç aramanın tutarlılığı", test_sort_stability_and_search_consistency},
        {"Senaryo 2   1.897 geçerli seçenek ve çoklu parti düşümü",
         test_scenario2_stress_and_multilot_fefo},
        {"Tam tarama   Senaryo 1 için 1.000 üçlü", check_one},
        {"Tam tarama   Senaryo 2 için 3.375 üçlü ve TL karşılaştırması", check_two},
    };
    unsigned count = (unsigned)(sizeof(tests) / sizeof(tests[0])), passed = 0;
    puts("\n  DOĞRULAMA   Sabit test verileri");
    for (unsigned i = 0; i < count; ++i) {
        bool ok = tests[i].run();
        if (ok) {
            ++passed;
        }
        printf("  %2u  %-5s   %s\n", i + 1, ok ? "OK" : "HATA", tests[i].name);
    }
    printf("\n  %u/%u test geçti. Güncel stok değişmedi.\n", passed, count);
    return passed == count;
}
