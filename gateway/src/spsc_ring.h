/*
 * spsc_ring.h - lock-free single-producer, single-consumer ring buffer.
 *
 * Exactly one thread pushes and exactly one other thread pops. No locks and no
 * system calls, so a high-priority thread can hand data to another thread
 * without ever blocking. SLOTS must be a power of two.
 *
 *   CG_DEFINE_RING(rx_ring, my_item_t, 64)   defines rx_ring_t, rx_ring_init(),
 *                                             rx_ring_push(), rx_ring_pop(), rx_ring_count()
 */
#ifndef CG_SPSC_RING_H
#define CG_SPSC_RING_H

#include <stdatomic.h>
#include <stdint.h>

#define CG_DEFINE_RING(name, type, slots)                                                    \
    _Static_assert((slots) > 0 && ((slots) & ((slots) - 1)) == 0,                             \
                   #name ": slots must be a power of two");                                   \
    typedef struct {                                                                          \
        _Atomic uint32_t head; /* next slot to write; only the producer stores it */          \
        _Atomic uint32_t tail; /* next slot to read; only the consumer stores it */           \
        type slot[slots];                                                                     \
    } name##_t;                                                                               \
                                                                                              \
    static inline void name##_init(name##_t *r)                                               \
    {                                                                                         \
        atomic_init(&r->head, 0u);                                                            \
        atomic_init(&r->tail, 0u);                                                            \
    }                                                                                         \
                                                                                              \
    /* Producer only. Returns 0 if the ring is full. */                                       \
    static inline int name##_push(name##_t *r, const type *item)                              \
    {                                                                                         \
        uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);                 \
        uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);                 \
        if (head - tail >= (uint32_t)(slots))                                                 \
            return 0;                                                                         \
        r->slot[head & ((uint32_t)(slots) - 1u)] = *item;                                     \
        atomic_store_explicit(&r->head, head + 1u, memory_order_release);                     \
        return 1;                                                                             \
    }                                                                                         \
                                                                                              \
    /* Consumer only. Returns 0 if the ring is empty. */                                      \
    static inline int name##_pop(name##_t *r, type *out)                                      \
    {                                                                                         \
        uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);                 \
        uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);                 \
        if (head == tail)                                                                     \
            return 0;                                                                         \
        *out = r->slot[tail & ((uint32_t)(slots) - 1u)];                                      \
        atomic_store_explicit(&r->tail, tail + 1u, memory_order_release);                     \
        return 1;                                                                             \
    }                                                                                         \
                                                                                              \
    static inline uint32_t name##_count(name##_t *r)                                          \
    {                                                                                         \
        uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);                 \
        return atomic_load_explicit(&r->head, memory_order_acquire) - tail;                   \
    }

#endif /* CG_SPSC_RING_H */
