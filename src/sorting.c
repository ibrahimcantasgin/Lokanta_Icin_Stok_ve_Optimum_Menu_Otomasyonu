#include "sorting.h"
#include "timer.h"

#include <stdlib.h>
#include <string.h>

int lot_cmp_expiry(const StockLot *a, const StockLot *b) {
    if (a->days_left < b->days_left) {
        return -1;
    }
    if (a->days_left > b->days_left) {
        return 1;
    }
    int c = strcmp(a->code, b->code);
    if (c != 0) {
        return c;
    }
    return strcmp(a->lot_id, b->lot_id);
}

int lot_cmp_name(const StockLot *a, const StockLot *b) {
    int c = strcmp(a->code, b->code);
    if (c != 0) {
        return c;
    }
    return strcmp(a->lot_id, b->lot_id);
}

/* ---------------- Merge Sort for StockLot ---------------- */

static void merge_lots_range(StockLot *arr, StockLot *tmp, size_t lo, size_t mid, size_t hi,
                             LotCompareFn cmp, SortMetrics *m) {
    size_t i = lo;
    size_t j = mid + 1;
    size_t k = lo;

    while (i <= mid && j <= hi) {
        m->comparisons++;
        /* <= preserves stability: equal elements keep original relative order */
        if (cmp(&arr[i], &arr[j]) <= 0) {
            tmp[k++] = arr[i++];
        } else {
            tmp[k++] = arr[j++];
        }
        m->moves++;
    }
    while (i <= mid) {
        tmp[k++] = arr[i++];
        m->moves++;
    }
    while (j <= hi) {
        tmp[k++] = arr[j++];
        m->moves++;
    }
    for (size_t p = lo; p <= hi; p++) {
        arr[p] = tmp[p];
        m->moves++;
    }
}

static void merge_sort_lots_rec(StockLot *arr, StockLot *tmp, size_t lo, size_t hi, LotCompareFn cmp,
                                SortMetrics *m) {
    if (lo >= hi) {
        return;
    }
    size_t mid = lo + (hi - lo) / 2;
    merge_sort_lots_rec(arr, tmp, lo, mid, cmp, m);
    merge_sort_lots_rec(arr, tmp, mid + 1, hi, cmp, m);
    merge_lots_range(arr, tmp, lo, mid, hi, cmp, m);
}

bool merge_sort_lots(StockLot *arr, size_t n, LotCompareFn cmp, SortMetrics *metrics) {
    SortMetrics local = {0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    if (n <= 1) {
        local.elapsed_ms = timer_elapsed_ms(&timer);
        if (metrics) {
            *metrics = local;
        }
        return true;
    }

    StockLot *tmp = (StockLot *)malloc(n * sizeof(StockLot));
    if (!tmp) {
        return false;
    }
    local.aux_bytes = n * sizeof(StockLot);
    merge_sort_lots_rec(arr, tmp, 0, n - 1, cmp, &local);
    free(tmp);

    local.elapsed_ms = timer_elapsed_ms(&timer);
    if (metrics) {
        *metrics = local;
    }
    return true;
}

/* ---------------- Deterministic Quick Sort (Middle Pivot + Tail-Call Elimination) ---------------- */

static void quick_sort_lots_rec(StockLot *arr, ptrdiff_t lo, ptrdiff_t hi, LotCompareFn cmp,
                                SortMetrics *m) {
    while (lo < hi) {
        ptrdiff_t i = lo;
        ptrdiff_t j = hi;
        StockLot pivot = arr[lo + (hi - lo) / 2];

        while (i <= j) {
            while (cmp(&arr[i], &pivot) < 0) {
                m->comparisons++;
                i++;
            }
            m->comparisons++;

            while (cmp(&arr[j], &pivot) > 0) {
                m->comparisons++;
                j--;
            }
            m->comparisons++;

            if (i <= j) {
                if (i != j) {
                    StockLot swap_tmp = arr[i];
                    arr[i] = arr[j];
                    arr[j] = swap_tmp;
                    m->moves += 3;
                }
                i++;
                j--;
            }
        }

        /* Recurse on smaller partition, loop on larger partition -> O(log n) stack */
        ptrdiff_t left_size = (j > lo) ? (j - lo + 1) : 0;
        ptrdiff_t right_size = (hi > i) ? (hi - i + 1) : 0;

        if (left_size < right_size) {
            if (lo < j) {
                quick_sort_lots_rec(arr, lo, j, cmp, m);
            }
            lo = i;
        } else {
            if (i < hi) {
                quick_sort_lots_rec(arr, i, hi, cmp, m);
            }
            hi = j;
        }
    }
}

void quick_sort_lots(StockLot *arr, size_t n, LotCompareFn cmp, SortMetrics *metrics) {
    SortMetrics local = {0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    if (n > 1) {
        quick_sort_lots_rec(arr, 0, (ptrdiff_t)(n - 1), cmp, &local);
    }

    local.aux_bytes = 0; /* In-place (O(log n) call stack) */
    local.elapsed_ms = timer_elapsed_ms(&timer);
    if (metrics) {
        *metrics = local;
    }
}

bool lots_is_sorted(const StockLot *arr, size_t n, LotCompareFn cmp) {
    for (size_t i = 1; i < n; i++) {
        if (cmp(&arr[i - 1], &arr[i]) > 0) {
            return false;
        }
    }
    return true;
}

/* ---------------- Merge Sort for Ingredient Name Indices ---------------- */

static void merge_ing_idx_range(size_t *indices, size_t *tmp, size_t lo, size_t mid, size_t hi,
                                const IngredientEntry *ingredients, SortMetrics *m) {
    size_t i = lo;
    size_t j = mid + 1;
    size_t k = lo;

    while (i <= mid && j <= hi) {
        m->comparisons++;
        if (strcmp(ingredients[indices[i]].code, ingredients[indices[j]].code) <= 0) {
            tmp[k++] = indices[i++];
        } else {
            tmp[k++] = indices[j++];
        }
        m->moves++;
    }
    while (i <= mid) {
        tmp[k++] = indices[i++];
        m->moves++;
    }
    while (j <= hi) {
        tmp[k++] = indices[j++];
        m->moves++;
    }
    for (size_t p = lo; p <= hi; p++) {
        indices[p] = tmp[p];
        m->moves++;
    }
}

static void merge_sort_ing_idx_rec(size_t *indices, size_t *tmp, size_t lo, size_t hi,
                                   const IngredientEntry *ingredients, SortMetrics *m) {
    if (lo >= hi) {
        return;
    }
    size_t mid = lo + (hi - lo) / 2;
    merge_sort_ing_idx_rec(indices, tmp, lo, mid, ingredients, m);
    merge_sort_ing_idx_rec(indices, tmp, mid + 1, hi, ingredients, m);
    merge_ing_idx_range(indices, tmp, lo, mid, hi, ingredients, m);
}

bool merge_sort_ing_indices(size_t *indices, size_t n, const IngredientEntry *ingredients,
                            SortMetrics *metrics) {
    SortMetrics local = {0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    if (n <= 1) {
        local.elapsed_ms = timer_elapsed_ms(&timer);
        if (metrics) {
            *metrics = local;
        }
        return true;
    }

    size_t *tmp = (size_t *)malloc(n * sizeof(size_t));
    if (!tmp) {
        return false;
    }
    local.aux_bytes = n * sizeof(size_t);
    merge_sort_ing_idx_rec(indices, tmp, 0, n - 1, ingredients, &local);
    free(tmp);

    local.elapsed_ms = timer_elapsed_ms(&timer);
    if (metrics) {
        *metrics = local;
    }
    return true;
}

/* ---------------- Merge Sort for Optimizer Recipe Candidates (DESC) ---------------- */

static int cand_cmp_desc(const RecipeCandidate *a, const RecipeCandidate *b) {
    if (dabs(a->primary_score - b->primary_score) >= SCORE_EPSILON) {
        return (a->primary_score > b->primary_score) ? -1 : 1;
    }
    if (dabs(a->secondary_score - b->secondary_score) >= SCORE_EPSILON) {
        return (a->secondary_score > b->secondary_score) ? -1 : 1;
    }
    return strcmp(a->id, b->id);
}

static void merge_cand_range(RecipeCandidate *arr, RecipeCandidate *tmp, size_t lo, size_t mid,
                             size_t hi) {
    size_t i = lo;
    size_t j = mid + 1;
    size_t k = lo;

    while (i <= mid && j <= hi) {
        if (cand_cmp_desc(&arr[i], &arr[j]) <= 0) {
            tmp[k++] = arr[i++];
        } else {
            tmp[k++] = arr[j++];
        }
    }
    while (i <= mid) {
        tmp[k++] = arr[i++];
    }
    while (j <= hi) {
        tmp[k++] = arr[j++];
    }
    for (size_t p = lo; p <= hi; p++) {
        arr[p] = tmp[p];
    }
}

static void merge_sort_cand_rec(RecipeCandidate *arr, RecipeCandidate *tmp, size_t lo, size_t hi) {
    if (lo >= hi) {
        return;
    }
    size_t mid = lo + (hi - lo) / 2;
    merge_sort_cand_rec(arr, tmp, lo, mid);
    merge_sort_cand_rec(arr, tmp, mid + 1, hi);
    merge_cand_range(arr, tmp, lo, mid, hi);
}

bool merge_sort_candidates_desc(RecipeCandidate *arr, size_t n) {
    if (n <= 1) {
        return true;
    }
    RecipeCandidate *tmp = (RecipeCandidate *)malloc(n * sizeof(RecipeCandidate));
    if (!tmp) {
        return false;
    }
    merge_sort_cand_rec(arr, tmp, 0, n - 1);
    free(tmp);
    return true;
}
