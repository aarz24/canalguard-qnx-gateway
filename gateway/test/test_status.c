#include <math.h>
#include <string.h>

#include "canalguard_proto.h"
#include "cg_status.h"
#include "cg_test.h"
#include "cloud_payload.h"
#include "gateway_core.h"

static cg_status_t st;
static char buf[8192];

static void sample(void)
{
    memset(&st, 0, sizeof st);
    st.version = CG_STATUS_VERSION;
    st.uptime_s = 123;
    st.deadline_us = 10000;
    st.decisions = 1200;
    st.misses = 0;
    st.lat_p50_us = 41;
    st.lat_p99_us = 133;
    st.lat_max_us = 315;
    st.lat_mean_us = 48;
    st.packets = 1200;
    st.rejected = 14;
    st.replies = 1200;
    st.node_count = 2;

    cg_node_status_t *a = &st.node[0];
    a->node_id = 1;
    a->online = 1;
    a->level = CG_LEVEL_KUNING;
    a->source = CG_SRC_PREDICTIVE;
    a->node_level = CG_LEVEL_HIJAU;
    a->node_mode = CG_MODE_GATEWAY;
    a->flags = CG_FLAG_DHT_OK | CG_FLAG_ULTRASONIC_OK;
    a->seq = 77;
    a->age_ms = 1500;
    a->last_rtt_ms = 12;
    a->distance_cm = 61.5f;
    a->rise_cm_min = 4.0f;
    a->eta_merah_s = 472.0f;
    a->temp_c = 30.8f;
    a->hum_pct = 81.1f;
    a->battery_v = 11.49f;

    cg_node_status_t *b = &st.node[1];
    b->node_id = 7;
    b->online = 0;
    b->level = CG_LEVEL_MERAH;
    b->source = CG_SRC_SENSOR_LOST;
    b->node_mode = CG_MODE_FALLBACK;
    b->last_rtt_ms = CG_RTT_NONE;
    b->distance_cm = NAN;
    b->eta_merah_s = -1.0f;
}

static int balanced(const char *s)
{
    int curly = 0, square = 0, in_str = 0;
    for (; *s; s++) {
        if (*s == '"')
            in_str = !in_str;
        if (in_str)
            continue;
        curly += (*s == '{') - (*s == '}');
        square += (*s == '[') - (*s == ']');
        if (curly < 0 || square < 0)
            return 0;
    }
    return curly == 0 && square == 0 && !in_str;
}

static void json_has_every_field(void)
{
    sample();
    int n = cg_status_json(&st, buf, sizeof buf);
    CHECK(n > 0);
    CHECK_EQ((size_t)n, strlen(buf));
    CHECK(balanced(buf));
    CHECK(strstr(buf, "\"decisions\": 1200, \"deadline_misses\": 0") != NULL);
    CHECK(strstr(buf, "\"latency_us\": {\"p50\": 41, \"p99\": 133, \"max\": 315, \"mean\": 48}") != NULL);
    CHECK(strstr(buf, "\"rejected\": 14") != NULL);
    CHECK(strstr(buf, "{\"id\": 1, \"online\": true, \"age_ms\": 1500, \"level\": \"KUNING\", \"level_num\": 1, "
                      "\"source\": \"predictive\"") != NULL);
    CHECK(strstr(buf, "\"distance_cm\": 61.5, \"rise_cm_min\": 4.0, \"eta_merah_s\": 472,") != NULL);
    CHECK(strstr(buf, "\"battery_v\": 11.49") != NULL);
    CHECK(strstr(buf, "\"sensor_flags\": 3,") != NULL);
    CHECK(strstr(buf, "\"sensor_flags\": 0,") != NULL);
    CHECK(strstr(buf, "\"node_mode\": \"GATEWAY\", \"last_rtt_ms\": 12, \"seq\": 77}") != NULL);
    CHECK(strstr(buf, "{\"id\": 7, \"online\": false") != NULL);
    CHECK(strstr(buf, "\"source\": \"sensor-lost\"") != NULL);
    CHECK(strstr(buf, "\"distance_cm\": null") != NULL);
    CHECK(strstr(buf, "\"eta_merah_s\": null") != NULL);
    CHECK(strstr(buf, "\"last_rtt_ms\": null") != NULL);
    CHECK(strstr(buf, "nan") == NULL);
    CHECK(strstr(buf, "inf") == NULL);
}

static void cloud_requires_fresh_pinned_node(void)
{
    sample();
    CHECK(cg_cloud_node(&st, 1) == &st.node[0]);
    CHECK(cg_cloud_node(&st, 9) == NULL);
    st.node[1].online = 1; /* another node must never take over */
    st.node[0].online = 0;
    CHECK(cg_cloud_node(&st, 1) == NULL);
    CHECK(cg_cloud_node(&st, 7) == &st.node[1]);
    st.node[0].online = 1;
    st.node[0].age_ms = CG_LINK_TIMEOUT_MS - 1;
    CHECK(cg_cloud_node(&st, 1) != NULL);
    st.node[0].age_ms++;
    CHECK(cg_cloud_node(&st, 1) == NULL);
}

static void cloud_reports_sensor_health(void)
{
    sample();
    char payload[1024];
    CHECK(cg_cloud_payload(&st, &st.node[0], payload, sizeof payload) > 0);
    CHECK(balanced(payload));
    CHECK(strstr(payload, "\"gateway\":{\"os\":\"QNX 8.0\",\"node_id\":1,") != NULL);
    CHECK(strstr(payload, "\"node_seq\":77,\"sensor_flags\":3,") != NULL);
    CHECK(cg_cloud_payload(&st, &st.node[1], payload, sizeof payload) > 0);
    CHECK(strstr(payload, "\"sensor_flags\":0,") != NULL);
    CHECK(strstr(payload, "\"eta_merah_s\":null") != NULL);
    CHECK(strstr(payload, "nan") == NULL);
    CHECK_EQ(cg_cloud_payload(&st, &st.node[1], payload, 16), -1);
}

static void json_without_nodes(void)
{
    sample();
    st.node_count = 0;
    CHECK(cg_status_json(&st, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "\"nodes\": []") != NULL);
    CHECK(balanced(buf));
}

static void json_reports_a_short_buffer(void)
{
    sample();
    char small[64];
    memset(small, 'x', sizeof small);
    CHECK_EQ(cg_status_json(&st, small, sizeof small), -1);
    CHECK_EQ(small[0], '\0');
    CHECK_EQ(cg_status_json(&st, small, 0), -1);
}

static void node_count_is_clamped(void)
{
    sample();
    st.node_count = 1000; /* corrupt count must not read past node[] */
    int n = cg_status_json(&st, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(balanced(buf));
}

static void text_summary(void)
{
    sample();
    int n = cg_status_text(&st, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(strstr(buf, "decisions 1200, deadline misses 0\n") != NULL);
    CHECK(strstr(buf, "latency p50 41 us, p99 133 us, max 315 us, mean 48 us\n") != NULL);
    CHECK(strstr(buf, "node 1: KUNING (predictive), online, 61.5 cm, rising 4.0 cm/min, MERAH in ~7.9 min, seq 77") != NULL);
    CHECK(strstr(buf, "node 7: MERAH (sensor-lost), OFFLINE, 0.0 cm, seq 0, node mode FALLBACK\n") != NULL);
}

void test_status_all(void)
{
    RUN(json_has_every_field);
    RUN(cloud_requires_fresh_pinned_node);
    RUN(cloud_reports_sensor_health);
    RUN(json_without_nodes);
    RUN(json_reports_a_short_buffer);
    RUN(node_count_is_clamped);
    RUN(text_summary);
}
