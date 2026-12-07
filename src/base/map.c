#include "base/map.h"

#include <stdlib.h>

// Both maps use linear probing and backward-shift deletion, so there are no
// tombstones and lookups stay short. Load factor is kept under 3/4.

static usize map_slot(const Map *m, u64 key, bool *found) {
    usize mask = m->cap - 1;
    usize i = (usize)hash_u64(key) & mask;
    while (m->used[i]) {
        if (m->keys[i] == key) {
            *found = true;
            return i;
        }
        i = (i + 1) & mask;
    }
    *found = false;
    return i;
}

static void map_resize(Map *m, usize new_cap) {
    Map old = *m;
    m->keys = malloc(new_cap * sizeof(u64));
    m->vals = malloc(new_cap * sizeof(u64));
    m->used = calloc(new_cap, 1);
    ASSERT(m->keys && m->vals && m->used);
    m->cap = new_cap;
    m->len = 0;
    for (usize i = 0; i < old.cap; i++) {
        if (old.used[i]) map_put(m, old.keys[i], old.vals[i]);
    }
    free(old.keys);
    free(old.vals);
    free(old.used);
}

bool map_get(const Map *m, u64 key, u64 *out) {
    if (m->len == 0) return false;
    bool found;
    usize i = map_slot(m, key, &found);
    if (found && out) *out = m->vals[i];
    return found;
}

bool map_put(Map *m, u64 key, u64 val) {
    if ((m->len + 1) * 4 > m->cap * 3) map_resize(m, m->cap ? m->cap * 2 : 16);
    bool found;
    usize i = map_slot(m, key, &found);
    m->keys[i] = key;
    m->vals[i] = val;
    if (!found) {
        m->used[i] = 1;
        m->len++;
    }
    return found;
}

bool map_remove(Map *m, u64 key) {
    if (m->len == 0) return false;
    bool found;
    usize i = map_slot(m, key, &found);
    if (!found) return false;
    usize mask = m->cap - 1;
    usize j = i;
    for (;;) {
        j = (j + 1) & mask;
        if (!m->used[j]) break;
        usize home = (usize)hash_u64(m->keys[j]) & mask;
        // Move j back into the hole unless its home lies cyclically in (i, j].
        bool stays = i <= j ? (home > i && home <= j) : (home > i || home <= j);
        if (!stays) {
            m->keys[i] = m->keys[j];
            m->vals[i] = m->vals[j];
            i = j;
        }
    }
    m->used[i] = 0;
    m->len--;
    return true;
}

void map_clear(Map *m) {
    if (m->cap) memset(m->used, 0, m->cap);
    m->len = 0;
}

void map_free(Map *m) {
    free(m->keys);
    free(m->vals);
    free(m->used);
    *m = (Map){0};
}

bool map_next(const Map *m, usize *iter, u64 *key, u64 *val) {
    while (*iter < m->cap) {
        usize i = (*iter)++;
        if (m->used[i]) {
            if (key) *key = m->keys[i];
            if (val) *val = m->vals[i];
            return true;
        }
    }
    return false;
}

static usize strmap_slot(const StrMap *m, Str key, u64 hash, bool *found) {
    usize mask = m->cap - 1;
    usize i = (usize)hash & mask;
    while (m->entries[i].key.ptr) {
        if (m->entries[i].hash == hash && str_eq(m->entries[i].key, key)) {
            *found = true;
            return i;
        }
        i = (i + 1) & mask;
    }
    *found = false;
    return i;
}

static void strmap_resize(StrMap *m, usize new_cap) {
    StrMap old = *m;
    m->entries = calloc(new_cap, sizeof(StrMapEntry));
    ASSERT(m->entries);
    m->cap = new_cap;
    for (usize i = 0; i < old.cap; i++) {
        StrMapEntry *e = &old.entries[i];
        if (!e->key.ptr) continue;
        bool found;
        usize j = strmap_slot(m, e->key, e->hash, &found);
        m->entries[j] = *e;
    }
    free(old.entries);
}

bool strmap_get(const StrMap *m, Str key, u64 *out) {
    if (m->len == 0) return false;
    bool found;
    usize i = strmap_slot(m, key, str_hash(key), &found);
    if (found && out) *out = m->entries[i].val;
    return found;
}

bool strmap_put(StrMap *m, Str key, u64 val) {
    if ((m->len + 1) * 4 > m->cap * 3) strmap_resize(m, m->cap ? m->cap * 2 : 16);
    u64 hash = str_hash(key);
    bool found;
    usize i = strmap_slot(m, key, hash, &found);
    if (!found) {
        char *copy = malloc(key.len + 1);
        ASSERT(copy);
        if (key.len) memcpy(copy, key.ptr, key.len);
        copy[key.len] = 0;
        m->entries[i].key = (Str){copy, key.len};
        m->entries[i].hash = hash;
        m->len++;
    }
    m->entries[i].val = val;
    return found;
}

bool strmap_remove(StrMap *m, Str key) {
    if (m->len == 0) return false;
    bool found;
    usize i = strmap_slot(m, key, str_hash(key), &found);
    if (!found) return false;
    free((void *)m->entries[i].key.ptr);
    usize mask = m->cap - 1;
    usize j = i;
    for (;;) {
        j = (j + 1) & mask;
        if (!m->entries[j].key.ptr) break;
        usize home = (usize)m->entries[j].hash & mask;
        bool stays = i <= j ? (home > i && home <= j) : (home > i || home <= j);
        if (!stays) {
            m->entries[i] = m->entries[j];
            i = j;
        }
    }
    m->entries[i] = (StrMapEntry){0};
    m->len--;
    return true;
}

void strmap_free(StrMap *m) {
    for (usize i = 0; i < m->cap; i++) free((void *)m->entries[i].key.ptr);
    free(m->entries);
    *m = (StrMap){0};
}
