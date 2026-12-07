// base/map: open-addressing hash maps.
//
// Map    u64 -> u64 (values are often indices or pointers).
// StrMap Str -> u64, keys are copied into the map.
#ifndef WYE_MAP_H
#define WYE_MAP_H

#include "base/base.h"
#include "base/str.h"

typedef struct Map {
    u64 *keys;
    u64 *vals;
    u8 *used;
    usize cap; // power of two or 0
    usize len;
} Map;

bool map_get(const Map *m, u64 key, u64 *out);
// Returns true when the key was already present (its value is replaced).
bool map_put(Map *m, u64 key, u64 val);
bool map_remove(Map *m, u64 key);
void map_clear(Map *m);
void map_free(Map *m);
// Iteration: usize i = 0; while (map_next(&m, &i, &k, &v)) { ... }
bool map_next(const Map *m, usize *iter, u64 *key, u64 *val);

typedef struct StrMapEntry {
    Str key;
    u64 hash;
    u64 val;
} StrMapEntry;

typedef struct StrMap {
    StrMapEntry *entries; // key.ptr == NULL marks an empty slot
    usize cap;
    usize len;
} StrMap;

bool strmap_get(const StrMap *m, Str key, u64 *out);
bool strmap_put(StrMap *m, Str key, u64 val);
bool strmap_remove(StrMap *m, Str key);
void strmap_free(StrMap *m);

#endif
