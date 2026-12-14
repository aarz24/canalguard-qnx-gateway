#pragma once

#include <atomic>
#include <stdint.h>

// One producer (sensor loop), one HTTP worker and a Wi-Fi disconnect callback.
// The counter makes a disconnect, a gateway ACK or a newer reading invalidate
// a queued job, even when the worker is still opening a TLS connection.
struct UploadTicket {
  uint32_t generation;
  uint32_t sampledMs;
};

class FallbackPolicy {
  std::atomic<uint32_t> generation{0};

public:
  UploadTicket begin(uint32_t now) const { return {generation.load(), now}; }
  void invalidate() { generation.fetch_add(1); }

  bool publish(UploadTicket& ticket, bool fallback, bool connected) {
    if (!fallback || !connected) return false;
    uint32_t expected = ticket.generation;
    if (!generation.compare_exchange_strong(expected, expected + 1)) return false;
    ++ticket.generation;
    return true;
  }

  bool current(const UploadTicket& ticket, uint32_t now, uint32_t maxAge, bool connected) const {
    return connected && ticket.generation == generation.load() && now - ticket.sampledMs < maxAge;
  }
};

// The worker tracks history independently of queue contents. Replacing a
// pending live update cannot erase a due history entry.
struct HistoryClock {
  uint32_t lastMs;
  bool due(uint32_t now, uint32_t interval) const { return now - lastMs >= interval; }
  void complete(uint32_t now, bool ok) { if (ok) lastMs = now; }
};
