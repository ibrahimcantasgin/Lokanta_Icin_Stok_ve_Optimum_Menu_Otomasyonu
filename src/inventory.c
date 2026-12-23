#include "inventory.h"
#include "hash_table.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim_whitespace(char *s) {
    if (!s) {
        return;
    }
    size_t len = strlen(s);
    while (len > 0 &&
           (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') {
        start++;
    }
    if (start > 0) {
        memmove(s, s + start, len - start + 1);
    }
}

static int parse_lot_number(const char *lot_id) {
    if (!lot_id) {
        return 0;
    }
    const char *p = lot_id;
    while (*p && !isdigit((unsigned char)*p)) {
        p++;
    }
    if (*p == '\0') {
        return 0;
    }
    long n = strtol(p, NULL, 10);
    return n > 0 && n < INT_MAX - 1 ? (int)n : 0;
}

bool inv_init(Inventory *inv) {
    if (!inv) {
        return false;
    }
    memset(inv, 0, sizeof(Inventory));
    inv->lot_cap = 64;
    inv->lots = (StockLot *)calloc(inv->lot_cap, sizeof(StockLot));
    if (!inv->lots) {
        return false;
    }

    inv->ing_cap = 64;
    inv->ingredients = (IngredientEntry *)calloc(inv->ing_cap, sizeof(IngredientEntry));
    if (!inv->ingredients) {
        free(inv->lots);
        inv->lots = NULL;
        return false;
    }

    if (!ht_init(&inv->hash_table, 64)) {
        free(inv->lots);
        free(inv->ingredients);
        inv->lots = NULL;
        inv->ingredients = NULL;
        return false;
    }

    inv->name_sorted_idx = NULL;
    inv->name_sorted_count = 0;
    inv->name_index_dirty = true;
    inv->total_waste_tl = 0.0;
    inv->current_day = 0;
    inv->next_lot_num = 1;
    inv->stock_csv_path[0] = '\0';
    return true;
}

void inv_free(Inventory *inv) {
    if (!inv) {
        return;
    }
    if (inv->ingredients) {
        for (size_t i = 0; i < inv->ing_count; i++) {
            free(inv->ingredients[i].lot_indices);
            inv->ingredients[i].lot_indices = NULL;
        }
        free(inv->ingredients);
        inv->ingredients = NULL;
    }
    free(inv->lots);
    inv->lots = NULL;
    free(inv->name_sorted_idx);
    inv->name_sorted_idx = NULL;
    ht_free(&inv->hash_table);
    inv->lot_count = 0;
    inv->lot_cap = 0;
    inv->ing_count = 0;
    inv->ing_cap = 0;
    inv->name_sorted_count = 0;
    inv->name_index_dirty = true;
}

static bool fefo_lot_before(const Inventory *inv, size_t idx_a, size_t idx_b) {
    const StockLot *a = &inv->lots[idx_a];
    const StockLot *b = &inv->lots[idx_b];
    if (a->days_left != b->days_left) {
        return a->days_left < b->days_left;
    }
    return strcmp(a->lot_id, b->lot_id) < 0;
}

static bool ing_insert_lot_fefo(Inventory *inv, IngredientEntry *ing, size_t lot_idx) {
    if (ing->lot_count >= ing->lot_cap) {
        size_t new_cap = (ing->lot_cap == 0) ? 4 : ing->lot_cap * 2;
        size_t *grown = (size_t *)realloc(ing->lot_indices, new_cap * sizeof(size_t));
        if (!grown) {
            return false;
        }
        ing->lot_indices = grown;
        ing->lot_cap = new_cap;
    }

    size_t pos = ing->lot_count;
    while (pos > 0 && fefo_lot_before(inv, lot_idx, ing->lot_indices[pos - 1])) {
        ing->lot_indices[pos] = ing->lot_indices[pos - 1];
        pos--;
    }
    ing->lot_indices[pos] = lot_idx;
    ing->lot_count++;
    return true;
}

static void inv_recompute_usable_totals(Inventory *inv) {
    for (size_t i = 0; i < inv->ing_count; i++) {
        IngredientEntry *ing = &inv->ingredients[i];
        int sum = 0;
        for (size_t j = 0; j < ing->lot_count; j++) {
            const StockLot *lot = &inv->lots[ing->lot_indices[j]];
            if (lot->days_left >= 0 && !lot->is_purged && lot->qty > 0) {
                sum += lot->qty;
            }
        }
        assert(sum >= 0);
        ing->total_usable_qty = sum;
    }
}

bool inv_add_lot(Inventory *inv, const char *lot_id_opt, const char *code, const char *display_name,
                 int qty, int min_threshold, const char *unit, double price_tl_kg, int days_left) {
    if (!inv || !code || code[0] == '\0' || qty < 0 || min_threshold < 0 || price_tl_kg < 0.0) {
        return false;
    }

    if (!unit || (strcmp(unit, "g") && strcmp(unit, "ml")) || !isfinite(price_tl_kg) ||
        price_tl_kg > 1e9 || strlen(code) >= MAX_CODE_LEN || strchr(code, ',') ||
        (display_name && (strchr(display_name, ',') || strlen(display_name) >= MAX_NAME_LEN)) ||
        days_left == INT_MIN || (lot_id_opt && strlen(lot_id_opt) >= MAX_LOT_ID_LEN)) {
        return false;
    }
    size_t check_idx;
    if (ht_lookup(&inv->hash_table, code, &check_idx, NULL)) {
        const IngredientEntry *entry = &inv->ingredients[check_idx];
        if (strcmp(entry->unit, unit) || qty > INT_MAX - entry->total_usable_qty) {
            return false;
        }
    }
    if (inv->lot_count >= inv->lot_cap) {
        size_t new_cap = (inv->lot_cap == 0) ? 64 : inv->lot_cap * 2;
        StockLot *grown = (StockLot *)realloc(inv->lots, new_cap * sizeof(StockLot));
        if (!grown) {
            return false;
        }
        inv->lots = grown;
        inv->lot_cap = new_cap;
    }

    size_t new_lot_idx = inv->lot_count;
    StockLot *lot = &inv->lots[new_lot_idx];
    memset(lot, 0, sizeof(StockLot));

    if (lot_id_opt && lot_id_opt[0] != '\0') {
        safe_copy_str(lot->lot_id, MAX_LOT_ID_LEN, lot_id_opt);
        int parsed_num = parse_lot_number(lot_id_opt);
        if (parsed_num >= inv->next_lot_num) {
            inv->next_lot_num = parsed_num + 1;
        }
    } else {
        snprintf(lot->lot_id, MAX_LOT_ID_LEN, "L%03d", inv->next_lot_num++);
    }

    safe_copy_str(lot->code, MAX_CODE_LEN, code);
    safe_copy_str(lot->display_name, MAX_NAME_LEN,
                  (display_name && display_name[0] != '\0') ? display_name : code);
    safe_copy_str(lot->unit, MAX_UNIT_LEN, (unit && unit[0] != '\0') ? unit : "g");
    lot->qty = qty;
    lot->price_tl_kg = price_tl_kg;
    lot->days_left = days_left;
    lot->is_purged = (days_left < 0 && qty == 0);

    inv->lot_count++;

    size_t ing_idx = 0;
    if (!ht_lookup(&inv->hash_table, code, &ing_idx, NULL)) {
        /* Brand new ingredient: add to catalog & FNV-1a Hash Table */
        if (inv->ing_count >= inv->ing_cap) {
            size_t new_cap = (inv->ing_cap == 0) ? 64 : inv->ing_cap * 2;
            IngredientEntry *grown =
                (IngredientEntry *)realloc(inv->ingredients, new_cap * sizeof(IngredientEntry));
            if (!grown) {
                inv->lot_count--;
                return false;
            }
            inv->ingredients = grown;
            inv->ing_cap = new_cap;
        }

        ing_idx = inv->ing_count;
        IngredientEntry *ing = &inv->ingredients[ing_idx];
        memset(ing, 0, sizeof(IngredientEntry));
        safe_copy_str(ing->code, MAX_CODE_LEN, code);
        safe_copy_str(ing->display_name, MAX_NAME_LEN, lot->display_name);
        safe_copy_str(ing->unit, MAX_UNIT_LEN, lot->unit);
        ing->min_threshold = min_threshold;
        ing->total_usable_qty = 0;
        ing->lot_indices = NULL;
        ing->lot_count = 0;
        ing->lot_cap = 0;

        if (!ht_insert(&inv->hash_table, code, ing_idx)) {
            inv->lot_count--;
            return false;
        }
        inv->ing_count++;
        inv->name_index_dirty = true;
    } else {
        /* Existing ingredient: update threshold only if unset */
        IngredientEntry *ing = &inv->ingredients[ing_idx];
        if (ing->min_threshold == 0 && min_threshold > 0) {
            ing->min_threshold = min_threshold;
        }
    }

    if (!ing_insert_lot_fefo(inv, &inv->ingredients[ing_idx], new_lot_idx)) {
        return false;
    }

    if (lot->days_left >= 0 && !lot->is_purged && lot->qty > 0) {
        inv->ingredients[ing_idx].total_usable_qty += lot->qty;
    }
    return true;
}

double inv_purge_expired(Inventory *inv, bool verbose, int *out_purged_count) {
    if (!inv) {
        return 0.0;
    }
    double waste_this_run = 0.0;
    int purged_count = 0;

    for (size_t i = 0; i < inv->lot_count; i++) {
        StockLot *lot = &inv->lots[i];
        if (lot->days_left < 0) {
            if (lot->qty > 0) {
                double waste_tl = ((double)lot->qty / 1000.0) * lot->price_tl_kg;
                waste_this_run += waste_tl;
                inv->total_waste_tl += waste_tl;
                purged_count++;
                if (verbose) {
                    printf(
                        "[IMHA - SKT DOLDU] %s | %s (%s) | Imha: %d %s | SKT: %d gun | Fire: %.2f TL\n",
                        lot->lot_id, lot->display_name, lot->code, lot->qty, lot->unit, lot->days_left,
                        waste_tl);
                }
                lot->qty = 0;
            }
            lot->is_purged = true;
        }
    }

    inv_recompute_usable_totals(inv);

    if (out_purged_count) {
        *out_purged_count = purged_count;
    }
    if (verbose && purged_count > 0) {
        printf(
            "[FIRE OZETI] Bu taramada %d parti imha edildi | Fire: %.2f TL | Kumulatif Fire: %.2f TL\n",
            purged_count, waste_this_run, inv->total_waste_tl);
    }
    return waste_this_run;
}

double inv_advance_day(Inventory *inv, bool verbose, int *out_purged_count) {
    if (!inv) {
        return 0.0;
    }
    inv->current_day++;
    for (size_t i = 0; i < inv->lot_count; i++) {
        if (inv->lots[i].days_left > INT_MIN + 1) {
            inv->lots[i].days_left -= 1;
        }
    }
    if (verbose) {
        printf("\n=== GUN ILERLETILDI -> Gun %d ===\n", inv->current_day);
    }
    double waste = inv_purge_expired(inv, verbose, out_purged_count);
    inv_check_critical_thresholds(inv, verbose);
    return waste;
}

int inv_check_critical_thresholds(const Inventory *inv, bool print_alerts) {
    if (!inv) {
        return 0;
    }
    int count = 0;
    for (size_t i = 0; i < inv->ing_count; i++) {
        const IngredientEntry *ing = &inv->ingredients[i];
        if (ing->total_usable_qty < ing->min_threshold) {
            count++;
            if (print_alerts) {
                int diff = ing->min_threshold - ing->total_usable_qty;
                printf("  %-20.20s %6d %-2s    %6d %-2s    %6d %s\n", ing->code, ing->total_usable_qty,
                       ing->unit, ing->min_threshold, ing->unit, diff, ing->unit);
            }
        }
    }
    return count;
}

bool inv_load_csv(Inventory *inv, const char *path, bool verbose) {
    if (!inv || !path) {
        return false;
    }

    /* Reset existing state cleanly */
    inv_free(inv);
    if (!inv_init(inv)) {
        return false;
    }
    safe_copy_str(inv->stock_csv_path, MAX_PATH_LEN, path);

    FILE *fp = fopen(path, "r");
    if (!fp) {
        return false;
    }

    char line[512];
    bool is_header = true;
    while (fgets(line, sizeof(line), fp) != NULL) {
        trim_whitespace(line);
        if (line[0] == '\0') {
            continue;
        }
        if (is_header) {
            is_header = false;
            if (strncmp(line, "lot_id", 6) == 0) {
                continue;
            }
        }

        if (strncmp(line, "#STATE,", 7) == 0) {
            if (sscanf(line + 7, "%d,%lf", &inv->current_day, &inv->total_waste_tl) != 2 ||
                inv->current_day < 0 || inv->current_day >= INT_MAX || !isfinite(inv->total_waste_tl) ||
                inv->total_waste_tl < 0.0) {
                fclose(fp);
                return false;
            }
            continue;
        }

        /* Parse 8 CSV fields:
         * lot_id,malzeme_kodu,gorunen_ad,stok_miktar,min_esik,birim,fiyat_tl_kg,days_left */
        char *fields[8];
        int field_idx = 0;
        char *p = line;
        fields[field_idx++] = p;
        while (*p != '\0' && field_idx < 8) {
            if (*p == ',') {
                *p = '\0';
                fields[field_idx++] = p + 1;
            }
            p++;
        }
        if (field_idx != 8) {
            fclose(fp);
            return false;
        }
        for (int i = 0; i < 8; i++) {
            trim_whitespace(fields[i]);
        }

        char *tail;
        long q = strtol(fields[3], &tail, 10);
        if (*tail || tail == fields[3] || q < 0 || q >= INT_MAX) {
            fclose(fp);
            return false;
        }
        long threshold = strtol(fields[4], &tail, 10);
        if (*tail || tail == fields[4] || threshold < 0 || threshold >= INT_MAX) {
            fclose(fp);
            return false;
        }
        double price = strtod(fields[6], &tail);
        if (*tail || tail == fields[6]) {
            fclose(fp);
            return false;
        }
        long d = strtol(fields[7], &tail, 10);
        if (*tail || tail == fields[7] || d <= INT_MIN || d >= INT_MAX) {
            fclose(fp);
            return false;
        }
        int qty = (int)q, min_esik = (int)threshold, days_left = (int)d;
        if (!inv_add_lot(inv, fields[0], fields[1], fields[2], qty, min_esik, fields[5], price,
                         days_left)) {
            fclose(fp);
            return false;
        }
    }
    bool loaded = !ferror(fp) && inv->lot_count > 0;
    fclose(fp);
    if (!loaded) {
        return false;
    }

    /* Mandatory rule: purge expired lots immediately upon load */
    int purged = 0;
    inv_purge_expired(inv, verbose, &purged);
    if (verbose) {
        inv_check_critical_thresholds(inv, true);
    }
    return true;
}

bool inv_save_csv(const Inventory *inv, const char *path) {
    if (!inv || !path) {
        return false;
    }
    char tmp[MAX_PATH_LEN + 5];
    if (strlen(path) >= MAX_PATH_LEN) {
        return false;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp) {
        return false;
    }
    fprintf(fp, "lot_id,malzeme_kodu,gorunen_ad,stok_miktar,min_esik,birim,fiyat_tl_kg,days_left\n");
    for (size_t i = 0; i < inv->lot_count; i++) {
        const StockLot *lot = &inv->lots[i];
        int min_esik = 0;
        /* Retrieve min_threshold from catalog via linear scan (safe on const inv) */
        for (size_t k = 0; k < inv->ing_count; k++) {
            if (strcmp(inv->ingredients[k].code, lot->code) == 0) {
                min_esik = inv->ingredients[k].min_threshold;
                break;
            }
        }
        fprintf(fp, "%s,%s,%s,%d,%d,%s,%.17g,%d\n", lot->lot_id, lot->code, lot->display_name, lot->qty,
                min_esik, lot->unit, lot->price_tl_kg, lot->days_left);
    }
    fprintf(fp, "#STATE,%d,%.17g\n", inv->current_day, inv->total_waste_tl);
    bool ok = !ferror(fp);
    if (fclose(fp) != 0) {
        ok = false;
    }
#ifdef _WIN32
    if (ok) {
        ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }
#else
    if (ok) {
        ok = rename(tmp, path) == 0;
    }
#endif
    if (!ok) {
        remove(tmp);
    }
    return ok;
}

bool inv_preview_fefo_score(const Inventory *inv, size_t ing_idx, int req_qty,
                            double *out_weighted_score, double *out_raw_priority_tl) {
    if (!inv || ing_idx >= inv->ing_count || req_qty < 0) {
        return false;
    }
    const IngredientEntry *ing = &inv->ingredients[ing_idx];
    if (ing->total_usable_qty < req_qty) {
        return false;
    }

    int need = req_qty;
    double weighted = 0.0;
    double raw = 0.0;

    for (size_t i = 0; i < ing->lot_count && need > 0; i++) {
        const StockLot *lot = &inv->lots[ing->lot_indices[i]];
        if (lot->days_left < 0 || lot->is_purged || lot->qty <= 0) {
            continue;
        }
        int take = (lot->qty >= need) ? need : lot->qty;
        need -= take;
        if (lot->days_left <= PRIORITY_THRESHOLD_DAYS) {
            double r = ((double)take / 1000.0) * lot->price_tl_kg;
            raw += r;
            weighted += r / ((double)lot->days_left + 1.0);
        }
    }

    if (need > 0) {
        return false;
    }
    if (out_weighted_score) {
        *out_weighted_score = weighted;
    }
    if (out_raw_priority_tl) {
        *out_raw_priority_tl = raw;
    }
    return true;
}

bool inv_consume_fefo_by_idx(Inventory *inv, size_t ing_idx, int req_qty, double *out_weighted_score,
                             double *out_raw_priority_tl) {
    if (!inv || ing_idx >= inv->ing_count || req_qty < 0) {
        return false;
    }
    IngredientEntry *ing = &inv->ingredients[ing_idx];

    /* Strict negative-stock guard before touching any lot */
    if (ing->total_usable_qty < req_qty) {
        return false;
    }

    /* Double-check exact active sum before mutating */
    int avail_check = 0;
    for (size_t i = 0; i < ing->lot_count; i++) {
        const StockLot *lot = &inv->lots[ing->lot_indices[i]];
        if (lot->days_left >= 0 && !lot->is_purged && lot->qty > 0) {
            avail_check += lot->qty;
        }
    }
    if (avail_check < req_qty) {
        return false;
    }

    int need = req_qty;
    double weighted = 0.0;
    double raw = 0.0;

    for (size_t i = 0; i < ing->lot_count && need > 0; i++) {
        StockLot *lot = &inv->lots[ing->lot_indices[i]];
        if (lot->days_left < 0 || lot->is_purged || lot->qty <= 0) {
            continue;
        }
        int take = (lot->qty >= need) ? need : lot->qty;
        lot->qty -= take;
        need -= take;
        ing->total_usable_qty -= take;

        assert(lot->qty >= 0);
        assert(ing->total_usable_qty >= 0);

        if (lot->days_left <= PRIORITY_THRESHOLD_DAYS) {
            double r = ((double)take / 1000.0) * lot->price_tl_kg;
            raw += r;
            weighted += r / ((double)lot->days_left + 1.0);
        }
    }

    assert(need == 0);
    if (out_weighted_score) {
        *out_weighted_score = weighted;
    }
    if (out_raw_priority_tl) {
        *out_raw_priority_tl = raw;
    }
    return true;
}

void inv_print_ingredient_detail(const Inventory *inv, size_t ing_idx) {
    if (!inv || ing_idx >= inv->ing_count) {
        return;
    }
    const IngredientEntry *ing = &inv->ingredients[ing_idx];
    printf("\n%s (%s)\n", ing->display_name, ing->code);
    printf("Toplam %d %s    Alt sınır %d %s    Parti %lu\n", ing->total_usable_qty, ing->unit,
           ing->min_threshold, ing->unit, (unsigned long)ing->lot_count);
    printf("  %-8s %-10s %-12s %-10s %-12s\n", "Parti", "Miktar",
           strcmp(ing->unit, "ml") == 0 ? "TL/L" : "TL/kg", "Kalan gün", "Durum");
    printf("  ----------------------------------------------------------\n");
    for (size_t i = 0; i < ing->lot_count; i++) {
        const StockLot *lot = &inv->lots[ing->lot_indices[i]];
        const char *status = "NORMAL";
        if (lot->is_purged || lot->days_left < 0) {
            status = "SÜRESİ GEÇTİ";
        } else if (lot->qty == 0) {
            status = "TÜKENDİ";
        } else if (lot->days_left <= PRIORITY_THRESHOLD_DAYS) {
            status = "ÖNCELİKLİ";
        }
        printf("  %-8s %6d %-3s %10.2f   %6d gün   %-12s\n", lot->lot_id, lot->qty, lot->unit,
               lot->price_tl_kg, lot->days_left, status);
    }
}
