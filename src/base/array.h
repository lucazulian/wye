// base/array: growable arrays backed by malloc.
//
//   typedef Array(u32) U32Array;
//   U32Array xs = {0};
//   array_push(&xs, 7);
//   array_free(&xs);
#ifndef WYE_ARRAY_H
#define WYE_ARRAY_H

#include "base/base.h"
#include <stdlib.h>

#define Array(T)                                                                                   \
    struct {                                                                                       \
        T *items;                                                                                  \
        usize len;                                                                                 \
        usize cap;                                                                                 \
    }

void *array_grow_(void *items, usize *cap, usize need, usize elem_size);

#define array_reserve(a, n)                                                                        \
    ((a)->items = array_grow_((a)->items, &(a)->cap, (n), sizeof *(a)->items))
#define array_push(a, v) (array_reserve((a), (a)->len + 1), (a)->items[(a)->len++] = (v))
#define array_append(a, src, n)                                                                    \
    (array_reserve((a), (a)->len + (n)),                                                           \
     ((n) ? memcpy((a)->items + (a)->len, (src), (n) * sizeof *(a)->items) : (void *)0),           \
     (a)->len += (n))
#define array_pop(a) ((a)->items[--(a)->len])
#define array_last(a) ((a)->items[(a)->len - 1])
#define array_clear(a) ((a)->len = 0)
#define array_free(a) (free((a)->items), (a)->items = NULL, (a)->len = 0, (a)->cap = 0)
// Removes item i, keeping order.
#define array_remove(a, i)                                                                         \
    (memmove((a)->items + (i), (a)->items + (i) + 1, ((a)->len - (i) - 1) * sizeof *(a)->items),   \
     (a)->len--)

typedef Array(u8) ByteBuf;
typedef Array(u32) U32Array;

#endif
