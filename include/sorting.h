#ifndef SORTING_H
#define SORTING_H

#include "types.h"

typedef int (*LotCompareFn)(const StockLot *a, const StockLot *b);

/* Comparators for StockLot */
int lot_cmp_expiry(const StockLot *a, const StockLot *b);
int lot_cmp_name(const StockLot *a, const StockLot *b);

/* Hand-coded Merge Sort (stable, O(n log n) worst-case) */
bool merge_sort_lots(StockLot *arr, size_t n, LotCompareFn cmp, SortMetrics *metrics);

/* Hand-coded Deterministic Quick Sort (middle-element pivot, in-place, O(log n) stack) */
void quick_sort_lots(StockLot *arr, size_t n, LotCompareFn cmp, SortMetrics *metrics);

/* Verification helper */
bool lots_is_sorted(const StockLot *arr, size_t n, LotCompareFn cmp);

/* Hand-coded Merge Sort for ingredient index array (used for Binary Search index) */
bool merge_sort_ing_indices(size_t *indices, size_t n, const IngredientEntry *ingredients,
                            SortMetrics *metrics);

/* Hand-coded Merge Sort for recipe candidate ordering (optimizer) */
typedef struct {
    int recipe_idx;
    double primary_score;
    double secondary_score;
    char id[MAX_RECIPE_ID_LEN];
} RecipeCandidate;

bool merge_sort_candidates_desc(RecipeCandidate *arr, size_t n);

#endif /* SORTING_H */
