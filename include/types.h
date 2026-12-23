#ifndef TYPES_H
#define TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAX_LOT_ID_LEN 32
#define MAX_CODE_LEN 64
#define MAX_NAME_LEN 96
#define MAX_UNIT_LEN 8
#define MAX_RECIPE_ID_LEN 16
#define MAX_RECIPE_NAME_LEN 96
#define MAX_RECIPE_ING 32
#define MAX_PATH_LEN 256

#define PRIORITY_THRESHOLD_DAYS 3
#define SCORE_EPSILON 1e-9

typedef enum { CAT_SOUP = 0, CAT_MAIN = 1, CAT_SIDE = 2, CAT_COUNT = 3 } RecipeCategory;

/* Layer 1: Physical stock batch (lot) */
typedef struct {
    char lot_id[MAX_LOT_ID_LEN];
    char code[MAX_CODE_LEN];
    char display_name[MAX_NAME_LEN];
    int qty; /* Always >= 0 (g or ml) */
    char unit[MAX_UNIT_LEN];
    double price_tl_kg; /* Purchase price per 1000 g/ml */
    int days_left;      /* Remaining days to expiry (may be < 0) */
    bool is_purged;     /* True if expired and zeroed */
} StockLot;

/* Layer 2: Catalog entry indexed by FNV-1a Hash Table */
typedef struct {
    char code[MAX_CODE_LEN];
    char display_name[MAX_NAME_LEN];
    char unit[MAX_UNIT_LEN];
    int min_threshold;
    int total_usable_qty; /* Sum of qty for active lots (days_left >= 0) */
    size_t *lot_indices;  /* Indices into Inventory.lots in FEFO order */
    size_t lot_count;
    size_t lot_cap;
} IngredientEntry;

/* Open-addressing hash slot */
typedef enum { SLOT_EMPTY = 0, SLOT_FILLED = 1, SLOT_DELETED = 2 } SlotState;

typedef struct {
    char key[MAX_CODE_LEN];
    size_t value_idx; /* Index into Inventory.ingredients */
    uint64_t hash;
    SlotState state;
} HashSlot;

typedef struct {
    HashSlot *slots;
    size_t capacity;   /* Always power of 2 */
    size_t count;      /* Active filled entries */
    size_t tombstones; /* Deleted entries */
    uint64_t total_probes;
    uint64_t total_lookups;
    uint64_t total_collisions;
    uint64_t rehash_count;
} HashTable;

/* Two-layer Inventory container */
typedef struct {
    StockLot *lots;
    size_t lot_count;
    size_t lot_cap;

    IngredientEntry *ingredients;
    size_t ing_count;
    size_t ing_cap;

    HashTable hash_table;

    size_t *name_sorted_idx; /* Indices into ingredients sorted by code */
    size_t name_sorted_count;
    bool name_index_dirty;

    double total_waste_tl;
    int current_day;
    int next_lot_num;
    char stock_csv_path[MAX_PATH_LEN];
} Inventory;

/* Recipe structures */
typedef struct {
    char code[MAX_CODE_LEN];
    int qty;     /* Required g/ml for 50-portion batch */
    int ing_idx; /* Resolved index in Inventory.ingredients, -1 if MISS */
} RecipeIngredient;

typedef struct {
    char id[MAX_RECIPE_ID_LEN];
    RecipeCategory category;
    char name[MAX_RECIPE_NAME_LEN];
    RecipeIngredient items[MAX_RECIPE_ING];
    size_t item_count;
    bool is_valid;
    char invalid_reason[128];
} Recipe;

typedef struct {
    Recipe *recipes;
    size_t count;
    size_t cap;
    char recipe_csv_path[MAX_PATH_LEN];
} RecipeBook;

/* Metrics structs */
typedef struct {
    uint64_t comparisons;
    uint64_t moves;
    size_t aux_bytes;
    double elapsed_ms;
} SortMetrics;

typedef struct {
    bool found;
    size_t index;
    uint64_t comparisons; /* Or probes for hash table */
    double elapsed_us;
} SearchMetrics;

typedef struct {
    bool found;
    int soup_idx; /* Index into RecipeBook.recipes */
    int main_idx;
    int side_idx;
    double weighted_score;
    double raw_priority_tl;

    uint64_t nodes_visited;
    uint64_t stock_pruned;
    uint64_t bound_pruned;
    uint64_t valid_menus;
    double elapsed_ms;
} MenuResult;

/* Inline helpers to avoid external math dependencies */
static inline double dabs(double x) {
    return (x < 0.0) ? -x : x;
}

static inline void safe_copy_str(char *dst, size_t dst_size, const char *src) {
    if (dst_size == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* Deterministic xorshift64 PRNG */
typedef struct {
    uint64_t state;
} Rng64;

static inline void rng_seed(Rng64 *rng, uint64_t seed) {
    rng->state = (seed == 0ULL) ? 0x9E3779B97F4A7C15ULL : seed;
}

static inline uint64_t rng_next(Rng64 *rng) {
    uint64_t x = rng->state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng->state = x;
    return x;
}

static inline int rng_range(Rng64 *rng, int lo, int hi) {
    if (hi <= lo) {
        return lo;
    }
    uint64_t span = (uint64_t)(hi - lo + 1);
    return lo + (int)(rng_next(rng) % span);
}

#endif /* TYPES_H */
