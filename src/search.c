#include "search.h"
#include "hash_table.h"
#include "sorting.h"
#include "timer.h"

#include <stdlib.h>
#include <string.h>

bool search_ensure_name_index(Inventory *inv, SortMetrics *out_sort_metrics) {
    if (!inv) {
        return false;
    }
    if (!inv->name_index_dirty && inv->name_sorted_count == inv->ing_count) {
        if (out_sort_metrics) {
            SortMetrics zero = {0, 0, 0, 0.0};
            *out_sort_metrics = zero;
        }
        return true;
    }

    free(inv->name_sorted_idx);
    inv->name_sorted_idx = NULL;
    inv->name_sorted_count = 0;

    if (inv->ing_count == 0) {
        inv->name_index_dirty = false;
        return true;
    }

    inv->name_sorted_idx = (size_t *)malloc(inv->ing_count * sizeof(size_t));
    if (!inv->name_sorted_idx) {
        return false;
    }
    for (size_t i = 0; i < inv->ing_count; i++) {
        inv->name_sorted_idx[i] = i;
    }
    inv->name_sorted_count = inv->ing_count;

    if (!merge_sort_ing_indices(inv->name_sorted_idx, inv->name_sorted_count, inv->ingredients,
                                out_sort_metrics)) {
        return false;
    }
    inv->name_index_dirty = false;
    return true;
}

SearchMetrics search_linear_ingredient(const Inventory *inv, const char *code) {
    SearchMetrics res = {false, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    for (size_t i = 0; i < inv->ing_count; i++) {
        res.comparisons++;
        if (strcmp(inv->ingredients[i].code, code) == 0) {
            res.found = true;
            res.index = i;
            break;
        }
    }

    res.elapsed_us = timer_elapsed_us(&timer);
    return res;
}

SearchMetrics search_binary_ingredient(Inventory *inv, const char *code) {
    SearchMetrics res = {false, 0, 0, 0.0};
    if (!search_ensure_name_index(inv, NULL)) {
        return res;
    }

    HighResTimer timer;
    timer_start(&timer);

    if (inv->name_sorted_count > 0) {
        size_t lo = 0;
        size_t hi = inv->name_sorted_count - 1;
        while (lo <= hi) {
            size_t mid = lo + (hi - lo) / 2;
            size_t ing_idx = inv->name_sorted_idx[mid];
            res.comparisons++;
            int cmp = strcmp(inv->ingredients[ing_idx].code, code);
            if (cmp == 0) {
                res.found = true;
                res.index = ing_idx;
                break;
            } else if (cmp < 0) {
                lo = mid + 1;
            } else {
                if (mid == 0) {
                    break;
                }
                hi = mid - 1;
            }
        }
    }

    res.elapsed_us = timer_elapsed_us(&timer);
    return res;
}

SearchMetrics search_hash_ingredient(Inventory *inv, const char *code) {
    SearchMetrics res = {false, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    size_t idx = 0;
    uint64_t probes = 0;
    if (ht_lookup(&inv->hash_table, code, &idx, &probes)) {
        res.found = true;
        res.index = idx;
    }
    res.comparisons = probes;
    res.elapsed_us = timer_elapsed_us(&timer);
    return res;
}

/* ---------------- Benchmark Record Helpers ---------------- */

static void merge_bench_range(BenchRecord *arr, BenchRecord *tmp, size_t lo, size_t mid, size_t hi,
                              SortMetrics *m) {
    size_t i = lo;
    size_t j = mid + 1;
    size_t k = lo;

    while (i <= mid && j <= hi) {
        m->comparisons++;
        if (strcmp(arr[i].key, arr[j].key) <= 0) {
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

static void merge_sort_bench_rec(BenchRecord *arr, BenchRecord *tmp, size_t lo, size_t hi,
                                 SortMetrics *m) {
    if (lo >= hi) {
        return;
    }
    size_t mid = lo + (hi - lo) / 2;
    merge_sort_bench_rec(arr, tmp, lo, mid, m);
    merge_sort_bench_rec(arr, tmp, mid + 1, hi, m);
    merge_bench_range(arr, tmp, lo, mid, hi, m);
}

bool merge_sort_bench_records(BenchRecord *arr, size_t n, SortMetrics *metrics) {
    SortMetrics local = {0, 0, 0, 0.0};
    HighResTimer timer;
    timer_start(&timer);

    if (n > 1) {
        BenchRecord *tmp = (BenchRecord *)malloc(n * sizeof(BenchRecord));
        if (!tmp) {
            return false;
        }
        local.aux_bytes = n * sizeof(BenchRecord);
        merge_sort_bench_rec(arr, tmp, 0, n - 1, &local);
        free(tmp);
    }

    local.elapsed_ms = timer_elapsed_ms(&timer);
    if (metrics) {
        *metrics = local;
    }
    return true;
}

SearchMetrics bench_linear_search(const BenchRecord *arr, size_t n, const char *key) {
    SearchMetrics res = {false, 0, 0, 0.0};
    for (size_t i = 0; i < n; i++) {
        res.comparisons++;
        if (strcmp(arr[i].key, key) == 0) {
            res.found = true;
            res.index = arr[i].payload;
            return res;
        }
    }
    return res;
}

SearchMetrics bench_binary_search(const BenchRecord *sorted_arr, size_t n, const char *key) {
    SearchMetrics res = {false, 0, 0, 0.0};
    if (n == 0) {
        return res;
    }
    size_t lo = 0;
    size_t hi = n - 1;
    while (lo <= hi) {
        size_t mid = lo + (hi - lo) / 2;
        res.comparisons++;
        int cmp = strcmp(sorted_arr[mid].key, key);
        if (cmp == 0) {
            res.found = true;
            res.index = sorted_arr[mid].payload;
            return res;
        } else if (cmp < 0) {
            lo = mid + 1;
        } else {
            if (mid == 0) {
                break;
            }
            hi = mid - 1;
        }
    }
    return res;
}

SearchMetrics bench_hash_search(HashTable *ht, const char *key) {
    SearchMetrics res = {false, 0, 0, 0.0};
    size_t val = 0;
    uint64_t probes = 0;
    if (ht_lookup(ht, key, &val, &probes)) {
        res.found = true;
        res.index = val;
    }
    res.comparisons = probes;
    return res;
}
