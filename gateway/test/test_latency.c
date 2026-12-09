#include <stdint.h>

#include "cg_test.h"
#include "latency.h"

static cg_lat_t l; /* about 11 KB, kept off the stack */

static void empty_histogram_reports_zero(void)
{
    cg_lat_init(&l, 10000);
    CHECK_EQ(l.count, 0);
    CHECK_EQ(l.max_us, 0);
    CHECK_EQ(l.deadline_us, 10000);
    CHECK_EQ(cg_lat_percentile(&l, 500), 0);
    CHECK_EQ(cg_lat_mean(&l), 0);
}

static void percentiles_are_exact_below_1ms(void)
{
    cg_lat_init(&l, 90);
    for (uint32_t us = 1; us <= 100; us++)
        cg_lat_add(&l, us);
    CHECK_EQ(l.count, 100);
    CHECK_EQ(cg_lat_percentile(&l, 1), 1);
    CHECK_EQ(cg_lat_percentile(&l, 500), 50);
    CHECK_EQ(cg_lat_percentile(&l, 990), 99);
    CHECK_EQ(cg_lat_percentile(&l, 1000), 100);
    CHECK_EQ(l.max_us, 100);
    CHECK_EQ(cg_lat_mean(&l), 50); /* 5050 / 100, rounded down */
    CHECK_EQ(l.misses, 10);        /* 91 to 100 are over 90 */
}

static void bucket_edges_round_up_to_bucket_top(void)
{
    /* With a far larger second sample, the median is the top of the first sample's bucket. */
    static const uint32_t v[]    = { 0, 999, 1000, 1009, 1010, 9999, 10000, 10099, 10100, 99999, 100000 };
    static const uint32_t want[] = { 0, 999, 1009, 1009, 1019, 9999, 10099, 10099, 10199, 99999, 200000 };
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        cg_lat_init(&l, 10000);
        cg_lat_add(&l, v[i]);
        cg_lat_add(&l, 200000);
        CHECK_EQ(cg_lat_percentile(&l, 500), want[i]);
    }
}

static void percentile_never_exceeds_max(void)
{
    cg_lat_init(&l, 10000);
    cg_lat_add(&l, 1234);
    cg_lat_add(&l, 1500);
    CHECK_EQ(cg_lat_percentile(&l, 500), 1239);  /* 10 us bucket 1230-1239 */
    CHECK_EQ(cg_lat_percentile(&l, 1000), 1500); /* bucket top 1509, capped at the real max */

    cg_lat_init(&l, 10000);
    cg_lat_add(&l, 15000);
    CHECK_EQ(cg_lat_percentile(&l, 500), 15000);
    cg_lat_add(&l, 250000); /* beyond 100 ms: overflow bucket */
    CHECK_EQ(cg_lat_percentile(&l, 1000), 250000);
    CHECK_EQ(l.max_us, 250000);
}

static void deadline_counts_only_late_samples(void)
{
    cg_lat_init(&l, 10000);
    cg_lat_add(&l, 9999);
    cg_lat_add(&l, 10000); /* exactly on the deadline is on time */
    CHECK_EQ(l.misses, 0);
    cg_lat_add(&l, 10001);
    CHECK_EQ(l.misses, 1);
    CHECK_EQ(l.count, 3);
}

void test_latency_all(void)
{
    RUN(empty_histogram_reports_zero);
    RUN(percentiles_are_exact_below_1ms);
    RUN(bucket_edges_round_up_to_bucket_top);
    RUN(percentile_never_exceeds_max);
    RUN(deadline_counts_only_late_samples);
}
