#include <pthread.h>
#include <sched.h>
#include <stdint.h>

#include "cg_test.h"
#include "spsc_ring.h"

typedef struct {
    uint32_t seq;
    uint32_t check;
} item_t;

CG_DEFINE_RING(small_ring, item_t, 8)
CG_DEFINE_RING(big_ring, item_t, 64)

static uint32_t check_of(uint32_t seq)
{
    return seq * 2654435761u;
}

static void ring_fills_and_drains_in_order(void)
{
    small_ring_t r;
    item_t it = { 0, 0 }; /* pop() writes it only on success */
    small_ring_init(&r);
    CHECK_EQ(small_ring_pop(&r, &it), 0);
    for (uint32_t i = 0; i < 8; i++) {
        item_t x = { i, check_of(i) };
        CHECK_EQ(small_ring_push(&r, &x), 1);
    }
    item_t extra = { 99, 0 };
    CHECK_EQ(small_ring_push(&r, &extra), 0); /* full */
    CHECK_EQ(small_ring_count(&r), 8);
    for (uint32_t i = 0; i < 8; i++) {
        CHECK_EQ(small_ring_pop(&r, &it), 1);
        CHECK_EQ(it.seq, i);
    }
    CHECK_EQ(small_ring_pop(&r, &it), 0);
}

static void ring_survives_index_wraparound(void)
{
    small_ring_t r;
    item_t it = { 0, 0 }; /* pop() writes it only on success */
    small_ring_init(&r);
    atomic_store(&r.head, 0xFFFFFFF0u);
    atomic_store(&r.tail, 0xFFFFFFF0u);
    uint32_t next_in = 0, next_out = 0, bad = 0;
    for (int round = 0; round < 40; round++) {
        for (int k = 0; k < 3; k++) {
            item_t x = { next_in, check_of(next_in) };
            if (small_ring_push(&r, &x))
                next_in++;
        }
        for (int k = 0; k < 2; k++) {
            if (small_ring_pop(&r, &it)) {
                bad += (it.seq != next_out || it.check != check_of(next_out));
                next_out++;
            }
        }
    }
    while (small_ring_pop(&r, &it)) {
        bad += (it.seq != next_out);
        next_out++;
    }
    CHECK_EQ(bad, 0);
    CHECK_EQ(next_out, next_in);
    CHECK(atomic_load(&r.head) < 0xFFFFFFF0u); /* the index really wrapped past 2^32 */
}

#define N_ITEMS 200000u
static big_ring_t shared_ring;

static void *producer(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < N_ITEMS;) {
        item_t x = { i, check_of(i) };
        if (big_ring_push(&shared_ring, &x))
            i++;
        else
            sched_yield();
    }
    return NULL;
}

static void ring_two_threads_keep_every_item_in_order(void)
{
    pthread_t t;
    big_ring_init(&shared_ring);
    int rc = pthread_create(&t, NULL, producer, NULL);
    CHECK_EQ(rc, 0);
    if (rc != 0)
        return;
    uint32_t next = 0, bad = 0;
    while (next < N_ITEMS) {
        item_t it = { 0, 0 };
        if (big_ring_pop(&shared_ring, &it)) {
            bad += (it.seq != next || it.check != check_of(next));
            next++;
        } else {
            sched_yield();
        }
    }
    pthread_join(t, NULL);
    CHECK_EQ(bad, 0);
    CHECK_EQ(next, N_ITEMS);
    CHECK_EQ(big_ring_count(&shared_ring), 0);
}

void test_ring_all(void)
{
    RUN(ring_fills_and_drains_in_order);
    RUN(ring_survives_index_wraparound);
    RUN(ring_two_threads_keep_every_item_in_order);
}
