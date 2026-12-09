#include "latency.h"

#include <string.h>

static uint32_t bucket_of(uint32_t us)
{
    if (us < CG_LAT_FINE_END)
        return us;
    if (us < CG_LAT_MID_END)
        return CG_LAT_FINE_END + (us - CG_LAT_FINE_END) / 10u;
    if (us < CG_LAT_COARSE_END)
        return CG_LAT_FINE_END + CG_LAT_MID_COUNT + (us - CG_LAT_MID_END) / 100u;
    return CG_LAT_BUCKETS - 1u;
}

/* Largest value that lands in bucket b; UINT32_MAX for the overflow bucket. */
static uint32_t bucket_top(uint32_t b)
{
    if (b < CG_LAT_FINE_END)
        return b;
    b -= CG_LAT_FINE_END;
    if (b < CG_LAT_MID_COUNT)
        return CG_LAT_FINE_END + b * 10u + 9u;
    b -= CG_LAT_MID_COUNT;
    if (b < CG_LAT_COARSE_COUNT)
        return CG_LAT_MID_END + b * 100u + 99u;
    return UINT32_MAX;
}

void cg_lat_init(cg_lat_t *l, uint32_t deadline_us)
{
    memset(l, 0, sizeof *l);
    l->deadline_us = deadline_us;
}

void cg_lat_add(cg_lat_t *l, uint32_t us)
{
    l->count++;
    l->sum_us += us;
    if (us > l->deadline_us)
        l->misses++;
    if (us > l->max_us)
        l->max_us = us;
    l->bucket[bucket_of(us)]++;
}

uint32_t cg_lat_percentile(const cg_lat_t *l, unsigned permille)
{
    if (l->count == 0)
        return 0;
    if (permille > 1000u)
        permille = 1000u;
    uint64_t rank = (l->count * permille + 999u) / 1000u; /* 1-based rank of the sample */
    if (rank == 0)
        rank = 1;
    uint64_t seen = 0;
    for (uint32_t b = 0; b < CG_LAT_BUCKETS; b++) {
        seen += l->bucket[b];
        if (seen >= rank) {
            uint32_t top = bucket_top(b);
            return top < l->max_us ? top : l->max_us;
        }
    }
    return l->max_us;
}

uint32_t cg_lat_mean(const cg_lat_t *l)
{
    return l->count ? (uint32_t)(l->sum_us / l->count) : 0u;
}
