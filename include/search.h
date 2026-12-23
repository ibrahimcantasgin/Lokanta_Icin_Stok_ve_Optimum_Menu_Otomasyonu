#ifndef SEARCH_H
#define SEARCH_H

#include "types.h"

/* Ensure name-sorted index of Inventory.ingredients is up to date (rebuilds if dirty) */
bool search_ensure_name_index(Inventory *inv, SortMetrics *out_sort_metrics);

/* 1. Linear Search O(n) over Inventory.ingredients */
SearchMetrics search_linear_ingredient(const Inventory *inv, const char *code);

/* 2. Binary Search O(log n) over sorted name index of Inventory.ingredients */
SearchMetrics search_binary_ingredient(Inventory *inv, const char *code);

/* 3. FNV-1a Open Addressing Hash Table Search O(1) avg */
SearchMetrics search_hash_ingredient(Inventory *inv, const char *code);

/* Generic array versions for Search Benchmark (on StockLot or key arrays) */
typedef struct {
    char key[MAX_CODE_LEN];
    size_t payload;
} BenchRecord;

bool merge_sort_bench_records(BenchRecord *arr, size_t n, SortMetrics *metrics);
SearchMetrics bench_linear_search(const BenchRecord *arr, size_t n, const char *key);
SearchMetrics bench_binary_search(const BenchRecord *sorted_arr, size_t n, const char *key);
SearchMetrics bench_hash_search(HashTable *ht, const char *key);

#endif /* SEARCH_H */
