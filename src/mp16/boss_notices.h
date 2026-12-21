#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace crackdown::mp16 {
// Each boss can die once per campaign. Publish its tick from the game
// thread and let the HUD consume only completed ticks. This keeps two
// same-tick defeats in ID order even if a render falls between them.
struct BossNotices {
  std::array<std::atomic<uint32_t>, 21> ready{};
  void Reset() {
    for (auto& tick : ready) tick = 0;
  }
  void Defeat(unsigned id, uint32_t tick) {
    if (id >= ready.size() || tick == UINT32_MAX) return;
    uint32_t empty = 0;
    ready[id].compare_exchange_strong(empty, tick + 1);
  }
  std::optional<unsigned> Next(uint32_t applied, uint32_t shown) const {
    std::optional<unsigned> result;
    uint32_t first = 0;
    for (unsigned id = 0; id < ready.size(); ++id) {
      if (shown & (1u << id)) continue;
      const auto tick = ready[id].load();
      if (tick && tick <= applied && (!result || tick < first)) {
        first = tick;
        result = id;
      }
    }
    return result;
  }
};
}  // namespace crackdown::mp16
