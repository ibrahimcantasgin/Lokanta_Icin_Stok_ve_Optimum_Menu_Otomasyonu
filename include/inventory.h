#ifndef INVENTORY_H
#define INVENTORY_H

#include "types.h"

bool inv_init(Inventory *inv);
void inv_free(Inventory *inv);

/* Load stock lots from CSV, then immediately purge expired lots (days_left < 0) */
bool inv_load_csv(Inventory *inv, const char *path, bool verbose);

/* Save current lots back to CSV */
bool inv_save_csv(const Inventory *inv, const char *path);

/* Add a single lot (supports existing active item FEFO, purged item replenishment, or brand-new
 * ingredient) */
bool inv_add_lot(Inventory *inv, const char *lot_id_opt, const char *code, const char *display_name,
                 int qty, int min_threshold, const char *unit, double price_tl_kg, int days_left);

/* Purge all lots with days_left < 0 and qty > 0; returns waste in TL for this purge */
double inv_purge_expired(Inventory *inv, bool verbose, int *out_purged_count);

/* Advance 1 day (days_left -= 1 for all lots), purge newly expired lots, and report */
double inv_advance_day(Inventory *inv, bool verbose, int *out_purged_count);

/* Check and optionally print critical threshold alerts (total_usable_qty < min_threshold) */
int inv_check_critical_thresholds(const Inventory *inv, bool print_alerts);

/* Consume qty of ingredient by code/index in strict FEFO order; rejects if insufficient stock */
bool inv_consume_fefo_by_idx(Inventory *inv, size_t ing_idx, int req_qty, double *out_weighted_score,
                             double *out_raw_priority_tl);

/* Compute FEFO score for a single ingredient without modifying inventory */
bool inv_preview_fefo_score(const Inventory *inv, size_t ing_idx, int req_qty,
                            double *out_weighted_score, double *out_raw_priority_tl);

/* Print detailed FEFO lots for an ingredient */
void inv_print_ingredient_detail(const Inventory *inv, size_t ing_idx);

#endif /* INVENTORY_H */
