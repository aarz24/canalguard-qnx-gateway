#include "cg_test.h"

int cg_test_checks;
int cg_test_failures;

void test_proto_all(void);
void test_alert_all(void);
void test_forecast_all(void);
void test_core_all(void);
void test_latency_all(void);
void test_ring_all(void);
void test_status_all(void);

int main(void)
{
    test_proto_all();
    test_alert_all();
    test_forecast_all();
    test_core_all();
    test_latency_all();
    test_ring_all();
    test_status_all();
    printf("\n%d checks, %d failed\n", cg_test_checks, cg_test_failures);
    return cg_test_failures ? 1 : 0;
}
