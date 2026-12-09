/*
 * latency.h - fixed-size latency histogram: no allocation, constant-time add,
 * so the alert thread can record every decision without delaying the next one.
 *
 * Bucket widths: 1 us below 1 ms, 10 us below 10 ms, 100 us below 100 ms,
 * then one overflow bucket. The exact maximum is tracked separately.
 */
#ifndef CG_LATENCY_H
#define CG_LATENCY_H

#include <stdint.h>

#define CG_LAT_FINE_END    1000u   /* 1 us buckets below this */
#define CG_LAT_MID_END     10000u  /* 10 us buckets below this */
#define CG_LAT_COARSE_END  100000u /* 100 us buckets below this */
#define CG_LAT_MID_COUNT   ((CG_LAT_MID_END - CG_LAT_FINE_END) / 10u)
#define CG_LAT_COARSE_COUNT ((CG_LAT_COARSE_END - CG_LAT_MID_END) / 100u)
#define CG_LAT_BUCKETS     (CG_LAT_FINE_END + CG_LAT_MID_COUNT + CG_LAT_COARSE_COUNT + 1u)

typedef struct {
    uint64_t count;
    uint64_t sum_us;
    uint64_t misses;      /* samples above deadline_us */
    uint32_t deadline_us;
    uint32_t max_us;
    uint32_t bucket[CG_LAT_BUCKETS];
} cg_lat_t;

void cg_lat_init(cg_lat_t *l, uint32_t deadline_us);
void cg_lat_add(cg_lat_t *l, uint32_t us);

/*
 * Latency that covers permille/1000 of the samples (500 = median, 990 = p99):
 * the top of the bucket holding that sample, never more than the real maximum.
 * Returns 0 when there are no samples.
 */
uint32_t cg_lat_percentile(const cg_lat_t *l, unsigned permille);

/* Mean latency in us, rounded down. 0 when there are no samples. */
uint32_t cg_lat_mean(const cg_lat_t *l);

#endif /* CG_LATENCY_H */
