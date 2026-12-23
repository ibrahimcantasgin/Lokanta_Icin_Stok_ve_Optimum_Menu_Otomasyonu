#include "optimizer.h"
#include "inventory.h"
#include "sorting.h"
#include "timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t lot_idx;
    int taken;
} LotDelta;

typedef struct {
    const Inventory *inv;
    const RecipeBook *book;
    int *rem_lot_qty;
    int *rem_ing_total;
    LotDelta *undo_buf;
    size_t undo_cap;
    size_t undo_top;
} OptWorkState;

static bool work_state_init(OptWorkState *ws, const Inventory *inv, const RecipeBook *book) {
    ws->inv = inv;
    ws->book = book;
    ws->rem_lot_qty = (int *)calloc(inv->lot_count > 0 ? inv->lot_count : 1, sizeof(int));
    ws->rem_ing_total = (int *)calloc(inv->ing_count > 0 ? inv->ing_count : 1, sizeof(int));
    ws->undo_cap = (inv->lot_count > 0 ? inv->lot_count : 1) * 4 + 64;
    ws->undo_buf = (LotDelta *)malloc(ws->undo_cap * sizeof(LotDelta));
    ws->undo_top = 0;

    if (!ws->rem_lot_qty || !ws->rem_ing_total || !ws->undo_buf) {
        free(ws->rem_lot_qty);
        free(ws->rem_ing_total);
        free(ws->undo_buf);
        return false;
    }

    for (size_t i = 0; i < inv->lot_count; i++) {
        const StockLot *lot = &inv->lots[i];
        ws->rem_lot_qty[i] = (lot->days_left >= 0 && !lot->is_purged && lot->qty > 0) ? lot->qty : 0;
    }
    for (size_t i = 0; i < inv->ing_count; i++) {
        ws->rem_ing_total[i] = inv->ingredients[i].total_usable_qty;
    }
    return true;
}

static void work_state_free(OptWorkState *ws) {
    free(ws->rem_lot_qty);
    free(ws->rem_ing_total);
    free(ws->undo_buf);
    ws->rem_lot_qty = NULL;
    ws->rem_ing_total = NULL;
    ws->undo_buf = NULL;
}

static bool recipe_feasible_in_state(const OptWorkState *ws, const Recipe *r) {
    for (size_t i = 0; i < r->item_count; i++) {
        int ing_idx = r->items[i].ing_idx;
        if (ing_idx < 0 || (size_t)ing_idx >= ws->inv->ing_count) {
            return false;
        }
        if (ws->rem_ing_total[ing_idx] < r->items[i].qty) {
            return false;
        }
    }
    return true;
}

static size_t apply_recipe_fefo(OptWorkState *ws, const Recipe *r, double *out_delta_w,
                                double *out_delta_raw) {
    size_t mark = ws->undo_top;
    double dw = 0.0;
    double dr = 0.0;

    for (size_t i = 0; i < r->item_count; i++) {
        int ing_idx = r->items[i].ing_idx;
        int need = r->items[i].qty;
        ws->rem_ing_total[ing_idx] -= need;

        const IngredientEntry *ing = &ws->inv->ingredients[ing_idx];
        for (size_t j = 0; j < ing->lot_count && need > 0; j++) {
            size_t lot_idx = ing->lot_indices[j];
            int avail = ws->rem_lot_qty[lot_idx];
            if (avail <= 0) {
                continue;
            }
            int take = (avail >= need) ? need : avail;
            ws->rem_lot_qty[lot_idx] -= take;
            need -= take;

            if (ws->undo_top < ws->undo_cap) {
                ws->undo_buf[ws->undo_top].lot_idx = lot_idx;
                ws->undo_buf[ws->undo_top].taken = take;
                ws->undo_top++;
            }

            const StockLot *lot = &ws->inv->lots[lot_idx];
            if (lot->days_left >= 0 && lot->days_left <= PRIORITY_THRESHOLD_DAYS) {
                double raw = ((double)take / 1000.0) * lot->price_tl_kg;
                dr += raw;
                dw += raw / ((double)lot->days_left + 1.0);
            }
        }
    }

    *out_delta_w = dw;
    *out_delta_raw = dr;
    return mark;
}

static void restore_recipe_fefo(OptWorkState *ws, const Recipe *r, size_t mark) {
    while (ws->undo_top > mark) {
        ws->undo_top--;
        ws->rem_lot_qty[ws->undo_buf[ws->undo_top].lot_idx] += ws->undo_buf[ws->undo_top].taken;
    }
    for (size_t i = 0; i < r->item_count; i++) {
        ws->rem_ing_total[r->items[i].ing_idx] += r->items[i].qty;
    }
}

/* Deterministic tie-breaking: weighted_score DESC, raw_priority_tl DESC, (soup, main, side) ID ASC */
static bool is_better_menu(const RecipeBook *book, bool has_best, double cur_w, double cur_raw,
                           int s_idx, int m_idx, int y_idx, const MenuResult *best) {
    if (!has_best) {
        return true;
    }
    if (dabs(cur_w - best->weighted_score) >= SCORE_EPSILON) {
        return cur_w > best->weighted_score;
    }
    if (dabs(cur_raw - best->raw_priority_tl) >= SCORE_EPSILON) {
        return cur_raw > best->raw_priority_tl;
    }
    int c1 = strcmp(book->recipes[s_idx].id, book->recipes[best->soup_idx].id);
    if (c1 != 0) {
        return c1 < 0;
    }
    int c2 = strcmp(book->recipes[m_idx].id, book->recipes[best->main_idx].id);
    if (c2 != 0) {
        return c2 < 0;
    }
    return strcmp(book->recipes[y_idx].id, book->recipes[best->side_idx].id) < 0;
}

/* Individual FEFO score of a recipe on current inventory */
static void compute_recipe_initial_score(const Inventory *inv, const Recipe *r, double *out_w,
                                         double *out_raw) {
    double w = 0.0;
    double raw = 0.0;
    for (size_t i = 0; i < r->item_count; i++) {
        double iw = 0.0;
        double ir = 0.0;
        if (r->items[i].ing_idx >= 0 &&
            inv_preview_fefo_score(inv, (size_t)r->items[i].ing_idx, r->items[i].qty, &iw, &ir)) {
            w += iw;
            raw += ir;
        }
    }
    *out_w = w;
    *out_raw = raw;
}

/*
 * Mathematically admissible upper bound for a recipe under arbitrary multi-lot prices:
 * For each ingredient needed in quantity Q, take top-Q grams/ml from active lots sorted
 * in descending order of weighted unit rate r_i = (price_i / 1000) / (d_i + 1) (if 0 <= d_i <= 3).
 * By fractional knapsack optimality, no feasible FEFO consumption of Q can exceed this bound.
 */
typedef struct {
    int qty;
    double rate;
} LotRate;

static double compute_recipe_upper_bound(const Inventory *inv, const Recipe *r) {
    double ub = 0.0;
    LotRate stack_rates[64];

    for (size_t i = 0; i < r->item_count; i++) {
        int ing_idx = r->items[i].ing_idx;
        if (ing_idx < 0) {
            continue;
        }
        const IngredientEntry *ing = &inv->ingredients[ing_idx];
        size_t m = ing->lot_count;
        LotRate *rates = (m <= 64) ? stack_rates : (LotRate *)malloc(m * sizeof(LotRate));
        if (!rates) {
            /* Safe fallback using max_rate * qty */
            double max_r = 0.0;
            for (size_t j = 0; j < m; j++) {
                const StockLot *lot = &inv->lots[ing->lot_indices[j]];
                if (lot->days_left >= 0 && lot->days_left <= PRIORITY_THRESHOLD_DAYS &&
                    !lot->is_purged && lot->qty > 0) {
                    double rate = (lot->price_tl_kg / 1000.0) / ((double)lot->days_left + 1.0);
                    if (rate > max_r) {
                        max_r = rate;
                    }
                }
            }
            ub += (double)r->items[i].qty * max_r;
            continue;
        }

        size_t active_n = 0;
        for (size_t j = 0; j < m; j++) {
            const StockLot *lot = &inv->lots[ing->lot_indices[j]];
            if (lot->days_left >= 0 && !lot->is_purged && lot->qty > 0) {
                double rate = 0.0;
                if (lot->days_left <= PRIORITY_THRESHOLD_DAYS) {
                    rate = (lot->price_tl_kg / 1000.0) / ((double)lot->days_left + 1.0);
                }
                /* Insert descending by rate (insertion sort; m is tiny) */
                size_t pos = active_n;
                while (pos > 0 && rates[pos - 1].rate < rate) {
                    rates[pos] = rates[pos - 1];
                    pos--;
                }
                rates[pos].qty = lot->qty;
                rates[pos].rate = rate;
                active_n++;
            }
        }

        int need = r->items[i].qty;
        for (size_t j = 0; j < active_n && need > 0; j++) {
            if (rates[j].rate <= 0.0) {
                break;
            }
            int take = (rates[j].qty >= need) ? need : rates[j].qty;
            ub += (double)take * rates[j].rate;
            need -= take;
        }

        if (rates != stack_rates) {
            free(rates);
        }
    }
    return ub;
}

static bool collect_valid_candidates(const Inventory *inv, const RecipeBook *book, bool use_upper_bound,
                                     RecipeCandidate *cands[CAT_COUNT], size_t counts[CAT_COUNT]) {
    for (int c = 0; c < CAT_COUNT; c++) {
        counts[c] = 0;
        cands[c] =
            (RecipeCandidate *)malloc((book->count > 0 ? book->count : 1) * sizeof(RecipeCandidate));
        if (!cands[c]) {
            for (int prev = 0; prev < c; prev++) {
                free(cands[prev]);
                cands[prev] = NULL;
            }
            return false;
        }
    }

    for (size_t i = 0; i < book->count; i++) {
        const Recipe *r = &book->recipes[i];
        if (!r->is_valid) {
            continue;
        }
        double init_w = 0.0, init_raw = 0.0;
        compute_recipe_initial_score(inv, r, &init_w, &init_raw);
        double primary = use_upper_bound ? compute_recipe_upper_bound(inv, r) : init_w;

        RecipeCandidate *dst = &cands[r->category][counts[r->category]++];
        dst->recipe_idx = (int)i;
        dst->primary_score = primary;
        dst->secondary_score = init_raw;
        safe_copy_str(dst->id, MAX_RECIPE_ID_LEN, r->id);
    }
    return true;
}

static void free_candidates(RecipeCandidate *cands[CAT_COUNT]) {
    for (int c = 0; c < CAT_COUNT; c++) {
        free(cands[c]);
        cands[c] = NULL;
    }
}

/* ==================== 1. GREEDY OPTIMIZER ==================== */

MenuResult optimize_menu_greedy(const Inventory *inv, const RecipeBook *book) {
    MenuResult res = {false, -1, -1, -1, 0.0, 0.0, 0, 0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    RecipeCandidate *cands[CAT_COUNT];
    size_t counts[CAT_COUNT];
    if (!collect_valid_candidates(inv, book, false, cands, counts)) {
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    for (int c = 0; c < CAT_COUNT; c++) {
        if (!merge_sort_candidates_desc(cands[c], counts[c])) {
            free_candidates(cands);
            return res;
        }
    }

    OptWorkState ws;
    if (!work_state_init(&ws, inv, book)) {
        free_candidates(cands);
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    int chosen[CAT_COUNT] = {-1, -1, -1};
    double total_w = 0.0;
    double total_raw = 0.0;
    bool ok = true;

    for (int c = 0; c < CAT_COUNT; c++) {
        bool picked = false;
        for (size_t i = 0; i < counts[c]; i++) {
            res.nodes_visited++;
            int r_idx = cands[c][i].recipe_idx;
            const Recipe *r = &book->recipes[r_idx];
            if (!recipe_feasible_in_state(&ws, r)) {
                res.stock_pruned++;
                continue;
            }
            double dw = 0.0, dr = 0.0;
            (void)apply_recipe_fefo(&ws, r, &dw, &dr);
            total_w += dw;
            total_raw += dr;
            chosen[c] = r_idx;
            picked = true;
            break;
        }
        if (!picked) {
            ok = false;
            break;
        }
    }

    if (ok) {
        res.found = true;
        res.soup_idx = chosen[CAT_SOUP];
        res.main_idx = chosen[CAT_MAIN];
        res.side_idx = chosen[CAT_SIDE];
        res.weighted_score = total_w;
        res.raw_priority_tl = total_raw;
        res.valid_menus = 1;
    }

    work_state_free(&ws);
    free_candidates(cands);
    res.elapsed_ms = timer_elapsed_ms(&timer);
    return res;
}

/* ==================== 2. BACKTRACKING OPTIMIZER ==================== */

typedef struct {
    OptWorkState *ws;
    RecipeCandidate *cands[CAT_COUNT];
    size_t counts[CAT_COUNT];
    int cur_sel[CAT_COUNT];
    MenuResult *best;
} BtContext;

static void bt_dfs(BtContext *ctx, int depth, double cur_w, double cur_raw) {
    if (depth == CAT_COUNT) {
        ctx->best->valid_menus++;
        if (is_better_menu(ctx->ws->book, ctx->best->found, cur_w, cur_raw, ctx->cur_sel[0],
                           ctx->cur_sel[1], ctx->cur_sel[2], ctx->best)) {
            ctx->best->found = true;
            ctx->best->soup_idx = ctx->cur_sel[0];
            ctx->best->main_idx = ctx->cur_sel[1];
            ctx->best->side_idx = ctx->cur_sel[2];
            ctx->best->weighted_score = cur_w;
            ctx->best->raw_priority_tl = cur_raw;
        }
        return;
    }

    size_t n = ctx->counts[depth];
    for (size_t i = 0; i < n; i++) {
        ctx->best->nodes_visited++;
        int r_idx = ctx->cands[depth][i].recipe_idx;
        const Recipe *r = &ctx->ws->book->recipes[r_idx];
        if (!recipe_feasible_in_state(ctx->ws, r)) {
            ctx->best->stock_pruned++;
            continue;
        }
        double dw = 0.0, dr = 0.0;
        size_t mark = apply_recipe_fefo(ctx->ws, r, &dw, &dr);
        ctx->cur_sel[depth] = r_idx;
        bt_dfs(ctx, depth + 1, cur_w + dw, cur_raw + dr);
        restore_recipe_fefo(ctx->ws, r, mark);
    }
}

MenuResult optimize_menu_backtracking(const Inventory *inv, const RecipeBook *book) {
    MenuResult res = {false, -1, -1, -1, 0.0, 0.0, 0, 0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    BtContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    if (!collect_valid_candidates(inv, book, false, ctx.cands, ctx.counts)) {
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    if (ctx.counts[0] == 0 || ctx.counts[1] == 0 || ctx.counts[2] == 0) {
        free_candidates(ctx.cands);
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    OptWorkState ws;
    if (!work_state_init(&ws, inv, book)) {
        free_candidates(ctx.cands);
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }
    ctx.ws = &ws;
    ctx.best = &res;

    bt_dfs(&ctx, 0, 0.0, 0.0);

    work_state_free(&ws);
    free_candidates(ctx.cands);
    res.elapsed_ms = timer_elapsed_ms(&timer);
    return res;
}

/* ==================== 3. BRANCH AND BOUND OPTIMIZER ==================== */

typedef struct {
    OptWorkState *ws;
    RecipeCandidate *cands[CAT_COUNT];
    size_t counts[CAT_COUNT];
    double suffix_max_ub[CAT_COUNT]; /* Max UB of strictly deeper categories */
    int cur_sel[CAT_COUNT];
    MenuResult *best;
} BnbContext;

static void bnb_dfs(BnbContext *ctx, int depth, double cur_w, double cur_raw) {
    if (depth == CAT_COUNT) {
        ctx->best->valid_menus++;
        if (is_better_menu(ctx->ws->book, ctx->best->found, cur_w, cur_raw, ctx->cur_sel[0],
                           ctx->cur_sel[1], ctx->cur_sel[2], ctx->best)) {
            ctx->best->found = true;
            ctx->best->soup_idx = ctx->cur_sel[0];
            ctx->best->main_idx = ctx->cur_sel[1];
            ctx->best->side_idx = ctx->cur_sel[2];
            ctx->best->weighted_score = cur_w;
            ctx->best->raw_priority_tl = cur_raw;
        }
        return;
    }

    size_t n = ctx->counts[depth];
    double rest_ub = ctx->suffix_max_ub[depth];

    for (size_t i = 0; i < n; i++) {
        /* Candidates are sorted by primary_score (UB) DESC: if this candidate fails bound, all later
         * ones also fail */
        if (ctx->best->found && cur_w + ctx->cands[depth][i].primary_score + rest_ub <
                                    ctx->best->weighted_score - SCORE_EPSILON) {
            ctx->best->bound_pruned += (uint64_t)(n - i);
            break;
        }

        ctx->best->nodes_visited++;
        int r_idx = ctx->cands[depth][i].recipe_idx;
        const Recipe *r = &ctx->ws->book->recipes[r_idx];
        if (!recipe_feasible_in_state(ctx->ws, r)) {
            ctx->best->stock_pruned++;
            continue;
        }

        double dw = 0.0, dr = 0.0;
        size_t mark = apply_recipe_fefo(ctx->ws, r, &dw, &dr);

        /* Secondary bound check after exact FEFO delta (even tighter in multi-lot case) */
        if (ctx->best->found && cur_w + dw + rest_ub < ctx->best->weighted_score - SCORE_EPSILON) {
            ctx->best->bound_pruned++;
            restore_recipe_fefo(ctx->ws, r, mark);
            continue;
        }

        ctx->cur_sel[depth] = r_idx;
        bnb_dfs(ctx, depth + 1, cur_w + dw, cur_raw + dr);
        restore_recipe_fefo(ctx->ws, r, mark);
    }
}

MenuResult optimize_menu_branch_and_bound(const Inventory *inv, const RecipeBook *book) {
    MenuResult res = {false, -1, -1, -1, 0.0, 0.0, 0, 0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    BnbContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    if (!collect_valid_candidates(inv, book, true, ctx.cands, ctx.counts)) {
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    if (ctx.counts[0] == 0 || ctx.counts[1] == 0 || ctx.counts[2] == 0) {
        free_candidates(ctx.cands);
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }

    for (int c = 0; c < CAT_COUNT; c++) {
        if (!merge_sort_candidates_desc(ctx.cands[c], ctx.counts[c])) {
            free_candidates(ctx.cands);
            return res;
        }
    }

    double max_ub_main = ctx.cands[CAT_MAIN][0].primary_score;
    double max_ub_side = ctx.cands[CAT_SIDE][0].primary_score;
    ctx.suffix_max_ub[0] = max_ub_main + max_ub_side;
    ctx.suffix_max_ub[1] = max_ub_side;
    ctx.suffix_max_ub[2] = 0.0;

    OptWorkState ws;
    if (!work_state_init(&ws, inv, book)) {
        free_candidates(ctx.cands);
        res.elapsed_ms = timer_elapsed_ms(&timer);
        return res;
    }
    ctx.ws = &ws;
    ctx.best = &res;

    bnb_dfs(&ctx, 0, 0.0, 0.0);

    work_state_free(&ws);
    free_candidates(ctx.cands);
    res.elapsed_ms = timer_elapsed_ms(&timer);
    return res;
}

/* ==================== MENU FEASIBILITY & ATOMIC FEFO COOKING ==================== */

bool menu_is_feasible(const Inventory *inv, const RecipeBook *book, int soup_idx, int main_idx,
                      int side_idx) {
    if (!inv || !book) {
        return false;
    }
    int idxs[3] = {soup_idx, main_idx, side_idx};
    for (int k = 0; k < 3; k++) {
        if (idxs[k] < 0 || (size_t)idxs[k] >= book->count || (int)book->recipes[idxs[k]].category != k ||
            !book->recipes[idxs[k]].is_valid) {
            return false;
        }
    }

    int *req = (int *)calloc(inv->ing_count > 0 ? inv->ing_count : 1, sizeof(int));
    if (!req) {
        return false;
    }

    bool feasible = true;
    for (int k = 0; k < 3 && feasible; k++) {
        const Recipe *r = &book->recipes[idxs[k]];
        for (size_t i = 0; i < r->item_count; i++) {
            int ing_idx = r->items[i].ing_idx;
            if (ing_idx < 0 || (size_t)ing_idx >= inv->ing_count) {
                feasible = false;
                break;
            }
            if (r->items[i].qty > inv->ingredients[ing_idx].total_usable_qty - req[ing_idx]) {
                feasible = false;
                break;
            }
            req[ing_idx] += r->items[i].qty;
        }
    }

    if (feasible) {
        for (size_t i = 0; i < inv->ing_count; i++) {
            if (req[i] > inv->ingredients[i].total_usable_qty) {
                feasible = false;
                break;
            }
        }
    }

    free(req);
    return feasible;
}

bool menu_commit_cook(Inventory *inv, const RecipeBook *book, int soup_idx, int main_idx, int side_idx,
                      double *out_weighted_score, double *out_raw_priority_tl) {
    if (!menu_is_feasible(inv, book, soup_idx, main_idx, side_idx)) {
        return false;
    }

    int idxs[3] = {soup_idx, main_idx, side_idx};
    int *req = (int *)calloc(inv->ing_count > 0 ? inv->ing_count : 1, sizeof(int));
    if (!req) {
        return false;
    }

    for (int k = 0; k < 3; k++) {
        const Recipe *r = &book->recipes[idxs[k]];
        for (size_t i = 0; i < r->item_count; i++) {
            req[r->items[i].ing_idx] += r->items[i].qty;
        }
    }

    double total_w = 0.0;
    double total_raw = 0.0;
    for (size_t i = 0; i < inv->ing_count; i++) {
        if (req[i] > 0) {
            double dw = 0.0, dr = 0.0;
            bool ok = inv_consume_fefo_by_idx(inv, i, req[i], &dw, &dr);
            if (!ok) {
                free(req);
                return false;
            }
            total_w += dw;
            total_raw += dr;
        }
    }

    free(req);
    if (out_weighted_score) {
        *out_weighted_score = total_w;
    }
    if (out_raw_priority_tl) {
        *out_raw_priority_tl = total_raw;
    }
    return true;
}

void optimizer_print_comparison(const RecipeBook *book, const MenuResult *greedy, const MenuResult *bt,
                                const MenuResult *bnb) {
    const char *names[] = {"Greedy", "Backtracking", "Dal ve sınır"};
    const MenuResult *rows[] = {greedy, bt, bnb};
    puts("\n  Yöntem          Menü             Puan   Stok (TL)    Düğüm   Süre (ms)");
    puts("  ----------------------------------------------------------------------");
    for (int i = 0; i < 3; ++i) {
        const MenuResult *r = rows[i];
        if (!r->found) {
            printf("  %-15s Tam menü bulunamadı.\n", names[i]);
            continue;
        }
        char ids[3 * MAX_RECIPE_ID_LEN + 4];
        snprintf(ids, sizeof(ids), "%s/%s/%s", book->recipes[r->soup_idx].id,
                 book->recipes[r->main_idx].id, book->recipes[r->side_idx].id);
        printf("  %-*s %-12s %9.2f %11.2f %8llu %11.4f\n", i == 2 ? 17 : 15, names[i], ids,
               r->weighted_score, r->raw_priority_tl, (unsigned long long)r->nodes_visited,
               r->elapsed_ms);
    }
    if (!bt->found || !bnb->found) {
        puts(bt->found == bnb->found ? "\n  Stoklar üç çeşit yemek için yetersiz."
                                     : "\n  Uyarı! Kesin yöntemlerin sonuçları uyuşmuyor.");
        return;
    }
    if (bt->soup_idx != bnb->soup_idx || bt->main_idx != bnb->main_idx ||
        bt->side_idx != bnb->side_idx || dabs(bt->weighted_score - bnb->weighted_score) > 1e-6) {
        puts("  Uyarı! Kesin yöntemlerin sonuçları uyuşmuyor.");
        return;
    }
    printf("\n  En iyi menü     %s\n                  %s\n                  %s\n",
           book->recipes[bnb->soup_idx].name, book->recipes[bnb->main_idx].name,
           book->recipes[bnb->side_idx].name);
    printf("\n  %llu geçerli menü. İki kesin yöntem aynı sonucu buldu.\n",
           (unsigned long long)bt->valid_menus);
    if (greedy->found && bt->weighted_score > SCORE_EPSILON) {
        printf("  Greedy puan kaybı  %%%.2f  (en iyi puana göre)\n",
               100 * (bt->weighted_score - greedy->weighted_score) / bt->weighted_score);
    }
    printf("  Dal ve sınır       %llu stok, %llu üst sınır elemesi\n",
           (unsigned long long)bnb->stock_pruned, (unsigned long long)bnb->bound_pruned);
    puts("  Stok (TL)          Tüketilen 0-3 günlük ürünlerin alış değeri");
}
