#pragma once

#include "lockstep16/engine.h"

namespace crackdown::mp16 {
// Type 12 is ordered by the pickup manager, skipping transient type 5.
// The save uses a big-endian availability word. The network uses a
// collected bit so that an absent record represents a new agent.
struct OrbProfile {
  static constexpr size_t count = 800;
  std::array<uint8_t, count / 8> bits{};
  bool operator==(const OrbProfile&) const = default;
  bool Has(size_t i) const { return i < count && (bits[i/8] & (1u << (i%8))); }
  bool Collect(size_t i) {
    if (i >= count || Has(i)) return false;
    bits[i/8] |= uint8_t(1u << (i%8));
    return true;
  }
  bool Read(std::span<const uint8_t> data) {
    if (data.size() != 4*count) return false;
    OrbProfile next;
    for (size_t i = 0; i < count; ++i) {
      const auto available = LoadBE32(data.data(), i*4);
      if (available > 1) return false;
      if (!available) next.Collect(i);
    }
    *this = next;
    return true;
  }
  void Write(uint8_t* data) const {
    for (size_t i = 0; i < count; ++i) StoreBE32(data, i*4, !Has(i));
  }
};
using OrbProfiles = std::array<OrbProfile, kSeats>;
}  // namespace crackdown::mp16
