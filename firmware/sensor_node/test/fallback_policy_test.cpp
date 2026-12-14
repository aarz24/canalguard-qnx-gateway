// Host test. Run from firmware/sensor_node with a C++11 compiler.
// g++ -std=c++11 -Wall -Wextra test/fallback_policy_test.cpp -o .pio/policy-test
#include "../src/fallback_policy.h"

#include <cassert>
#include <cstdio>

int main() {
  constexpr uint32_t ttl = 10000, minute = 60000;
  FallbackPolicy policy;
  auto first = policy.begin(10);
  assert(!policy.publish(first, false, true));   // gateway owns uploads
  assert(!policy.publish(first, true, false));   // disconnected
  assert(policy.publish(first, true, true));
  assert(policy.current(first, 11, ttl, true));
  assert(!policy.current(first, 11, ttl, false));

  auto next = policy.begin(3010);
  assert(policy.current(first, 3011, ttl, true));  // still sampling
  assert(policy.publish(next, true, true));
  assert(!policy.current(first, 3012, ttl, true));  // newer job replaced it
  assert(policy.current(next, 3013, ttl, true));

  // The Wi-Fi disconnect callback or a gateway ACK can interrupt acquisition,
  // TLS negotiation or the gap between the live PUT and history POST.
  auto interrupted = policy.begin(6010);
  policy.invalidate();
  assert(!policy.publish(interrupted, true, true));
  assert(!policy.current(next, 6012, ttl, true));
  auto restored = policy.begin(9010);
  assert(policy.publish(restored, true, true));
  assert(policy.current(restored, 9011, ttl, true));
  policy.invalidate();
  assert(!policy.current(restored, 9012, ttl, true));

  // Both age checks must work across the 32-bit millis() rollover.
  constexpr uint32_t start = UINT32_MAX - 800;
  auto wrapped = policy.begin(start);
  assert(policy.publish(wrapped, true, true));
  assert(policy.current(wrapped, start + ttl - 1, ttl, true));
  assert(!policy.current(wrapped, start + ttl, ttl, true));
  HistoryClock history{start};
  assert(!history.due(start + minute - 1, minute));
  assert(history.due(start + minute, minute));
  history.complete(start + minute, false);
  assert(history.due(start + minute + 1, minute));
  history.complete(start + minute + 2, true);
  assert(!history.due(start + minute + 3, minute));
  assert(history.due(start + 2 * minute + 2, minute));
  std::puts("Fallback queue policy, ownership changes, expiry and history clock passed.");
}
