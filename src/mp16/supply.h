#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace crackdown::mp16 {
// 823D1298 initializes 40 transforms, then two banks of 40 unlock
// bytes. The actual number of points is read from the live manager.
struct SupplyPoints {
  static constexpr unsigned capacity = 40;
  uint64_t mask = 0;
  uint8_t count = 0;
  bool operator==(const SupplyPoints&) const = default;

  bool Valid() const { return count <= capacity && !(mask >> count); }
  bool Open(unsigned index) const {
    return index < count && index < capacity && (mask & (uint64_t{1} << index));
  }
  // Choice zero is the original formation. Positive choices are
  // one-based so zero-filled inputs retain the default behavior.
  uint8_t Cycle(uint8_t choice, int direction) const {
    if (!Valid() || !direction) return 0;
    for (unsigned n = 0; n <= count; ++n) {
      choice = uint8_t((choice + (direction > 0 ? 1 : count)) % (count + 1));
      if (!choice || Open(choice - 1)) return choice;
    }
    return 0;
  }
  // TU6 type 10 stores unlock and visit bytes per point followed by
  // a personal visit counter. Only the unlock bits cross the network.
  bool Read(std::span<const uint8_t> data) {
    if (data.size() < 6 || data.size() > 4 + 2 * capacity || data.size() % 2) return false;
    SupplyPoints result{0, uint8_t((data.size() - 4) / 2)};
    for (unsigned i = 0; i < result.count; ++i) {
      if (data[2*i] > 1) return false;
      result.mask |= uint64_t(data[2*i]) << i;
    }
    *this = result;
    return true;
  }
};
}  // namespace crackdown::mp16
