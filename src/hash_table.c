#include "hash_table.h"

#include <stdlib.h>
#include <string.h>

static size_t next_power_of_two(size_t n) {
    size_t cap = HT_INITIAL_CAPACITY;
    while (cap < n) {
        if (cap > (SIZE_MAX / 2)) {
            return cap;
        }
        cap <<= 1;
    }
    return cap;
}

uint64_t ht_fnv1a_64(const char *key) {
    uint64_t hash = 14695981039346656037ULL;
    const unsigned char *p = (const unsigned char *)key;
    while (*p != '\0') {
        hash ^= (uint64_t)(*p);
        hash *= 1099511628211ULL;
        p++;
    }
    return hash;
}

bool ht_init(HashTable *ht, size_t initial_capacity) {
    size_t cap = next_power_of_two(initial_capacity);
    ht->slots = (HashSlot *)calloc(cap, sizeof(HashSlot));
    if (!ht->slots) {
        ht->capacity = 0;
        ht->count = 0;
        ht->tombstones = 0;
        return false;
    }
    ht->capacity = cap;
    ht->count = 0;
    ht->tombstones = 0;
    ht->total_probes = 0;
    ht->total_lookups = 0;
    ht->total_collisions = 0;
    ht->rehash_count = 0;
    return true;
}

void ht_free(HashTable *ht) {
    free(ht->slots);
    ht->slots = NULL;
    ht->capacity = 0;
    ht->count = 0;
    ht->tombstones = 0;
}

void ht_clear(HashTable *ht) {
    if (ht->slots && ht->capacity > 0) {
        memset(ht->slots, 0, ht->capacity * sizeof(HashSlot));
    }
    ht->count = 0;
    ht->tombstones = 0;
    ht->total_probes = 0;
    ht->total_lookups = 0;
    ht->total_collisions = 0;
}

void ht_reset_stats(HashTable *ht) {
    ht->total_probes = 0;
    ht->total_lookups = 0;
    ht->total_collisions = 0;
}

static bool ht_rehash(HashTable *ht, size_t new_cap) {
    HashSlot *new_slots = (HashSlot *)calloc(new_cap, sizeof(HashSlot));
    if (!new_slots) {
        return false;
    }
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < ht->capacity; i++) {
        if (ht->slots[i].state == SLOT_FILLED) {
            uint64_t h = ht->slots[i].hash;
            size_t idx = (size_t)(h & mask);
            if (new_slots[idx].state == SLOT_FILLED) {
                ht->total_collisions++;
            }
            while (new_slots[idx].state == SLOT_FILLED) {
                idx = (idx + 1) & mask;
            }
            new_slots[idx] = ht->slots[i];
        }
    }
    free(ht->slots);
    ht->slots = new_slots;
    ht->capacity = new_cap;
    ht->tombstones = 0;
    ht->rehash_count++;
    return true;
}

bool ht_insert(HashTable *ht, const char *key, size_t value_idx) {
    if (!ht || !ht->slots || !key || key[0] == '\0') {
        return false;
    }

    /* Check load factor before inserting */
    if ((double)(ht->count + 1) / (double)ht->capacity > HT_MAX_LOAD_FACTOR) {
        if (!ht_rehash(ht, ht->capacity * 2)) {
            return false;
        }
    } else if ((double)(ht->count + ht->tombstones + 1) / (double)ht->capacity > HT_MAX_LOAD_FACTOR) {
        /* Clear tombstones without unnecessary growth */
        if (!ht_rehash(ht, ht->capacity)) {
            return false;
        }
    }

    uint64_t h = ht_fnv1a_64(key);
    size_t mask = ht->capacity - 1;
    size_t home = (size_t)(h & mask);
    size_t idx = home;
    size_t first_tombstone = SIZE_MAX;

    if (ht->slots[home].state == SLOT_FILLED &&
        (ht->slots[home].hash != h || strcmp(ht->slots[home].key, key) != 0)) {
        ht->total_collisions++;
    }

    for (size_t step = 0; step < ht->capacity; step++) {
        HashSlot *slot = &ht->slots[idx];
        if (slot->state == SLOT_EMPTY) {
            size_t target = (first_tombstone != SIZE_MAX) ? first_tombstone : idx;
            if (first_tombstone != SIZE_MAX) {
                ht->tombstones--;
            }
            safe_copy_str(ht->slots[target].key, MAX_CODE_LEN, key);
            ht->slots[target].value_idx = value_idx;
            ht->slots[target].hash = h;
            ht->slots[target].state = SLOT_FILLED;
            ht->count++;
            return true;
        }
        if (slot->state == SLOT_FILLED) {
            if (slot->hash == h && strcmp(slot->key, key) == 0) {
                slot->value_idx = value_idx;
                return true;
            }
        } else if (slot->state == SLOT_DELETED) {
            if (first_tombstone == SIZE_MAX) {
                first_tombstone = idx;
            }
        }
        idx = (idx + 1) & mask;
    }

    if (first_tombstone != SIZE_MAX) {
        ht->tombstones--;
        safe_copy_str(ht->slots[first_tombstone].key, MAX_CODE_LEN, key);
        ht->slots[first_tombstone].value_idx = value_idx;
        ht->slots[first_tombstone].hash = h;
        ht->slots[first_tombstone].state = SLOT_FILLED;
        ht->count++;
        return true;
    }
    return false;
}

bool ht_lookup(HashTable *ht, const char *key, size_t *out_value_idx, uint64_t *out_probes) {
    if (!ht || !ht->slots || !key || key[0] == '\0') {
        if (out_probes) {
            *out_probes = 0;
        }
        return false;
    }

    uint64_t h = ht_fnv1a_64(key);
    size_t mask = ht->capacity - 1;
    size_t idx = (size_t)(h & mask);
    uint64_t probes = 0;

    for (size_t step = 0; step < ht->capacity; step++) {
        probes++;
        const HashSlot *slot = &ht->slots[idx];
        if (slot->state == SLOT_EMPTY) {
            ht->total_lookups++;
            ht->total_probes += probes;
            if (out_probes) {
                *out_probes = probes;
            }
            return false;
        }
        if (slot->state == SLOT_FILLED && slot->hash == h && strcmp(slot->key, key) == 0) {
            ht->total_lookups++;
            ht->total_probes += probes;
            if (out_value_idx) {
                *out_value_idx = slot->value_idx;
            }
            if (out_probes) {
                *out_probes = probes;
            }
            return true;
        }
        idx = (idx + 1) & mask;
    }

    ht->total_lookups++;
    ht->total_probes += probes;
    if (out_probes) {
        *out_probes = probes;
    }
    return false;
}

bool ht_remove(HashTable *ht, const char *key) {
    if (!ht || !ht->slots || !key || key[0] == '\0') {
        return false;
    }
    uint64_t h = ht_fnv1a_64(key);
    size_t mask = ht->capacity - 1;
    size_t idx = (size_t)(h & mask);

    for (size_t step = 0; step < ht->capacity; step++) {
        HashSlot *slot = &ht->slots[idx];
        if (slot->state == SLOT_EMPTY) {
            return false;
        }
        if (slot->state == SLOT_FILLED && slot->hash == h && strcmp(slot->key, key) == 0) {
            slot->state = SLOT_DELETED;
            ht->count--;
            ht->tombstones++;
            return true;
        }
        idx = (idx + 1) & mask;
    }
    return false;
}

double ht_load_factor(const HashTable *ht) {
    if (!ht || ht->capacity == 0) {
        return 0.0;
    }
    return (double)ht->count / (double)ht->capacity;
}

size_t ht_memory_bytes(const HashTable *ht) {
    if (!ht) {
        return 0;
    }
    return ht->capacity * sizeof(HashSlot) + sizeof(HashTable);
}
