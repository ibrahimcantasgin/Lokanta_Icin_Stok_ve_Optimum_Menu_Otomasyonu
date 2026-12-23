#ifndef HASH_TABLE_H
#define HASH_TABLE_H

#include "types.h"

#define HT_INITIAL_CAPACITY 16
#define HT_MAX_LOAD_FACTOR 0.70

uint64_t ht_fnv1a_64(const char *key);

bool ht_init(HashTable *ht, size_t initial_capacity);
void ht_free(HashTable *ht);
void ht_clear(HashTable *ht);

bool ht_insert(HashTable *ht, const char *key, size_t value_idx);
bool ht_lookup(HashTable *ht, const char *key, size_t *out_value_idx, uint64_t *out_probes);
bool ht_remove(HashTable *ht, const char *key);

double ht_load_factor(const HashTable *ht);
size_t ht_memory_bytes(const HashTable *ht);
void ht_reset_stats(HashTable *ht);

#endif /* HASH_TABLE_H */
