#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include "be_bytes.h"

namespace crackdown::mp16 {

// TU6's skill serializer writes a mode byte, then two levels and two
// big-endian progress floats per category. Never send the live component
// itself: it also contains pointers, temporary buffs and event handlers.
struct AgentSkills {
  static constexpr int count = 5;
  static constexpr size_t bytes = 1 + count * 10;
  std::array<uint8_t, bytes> data{};
  bool operator==(const AgentSkills&) const = default;

  bool Valid() const {
    if (data[0] > 1) return false;
    for (int i = 0; i < count; ++i) {
      const auto row = data.data() + 1 + 10 * i;
      if (!row[0] || row[0] > 5 || !row[1] || row[1] > 5) return false;
      for (int offset : {2, 6}) {
        const float value = std::bit_cast<float>(LoadBE32(row, offset));
        if (!(value >= 0 && value < 2147483648.f)) return false;
      }
    }
    return true;
  }

  static AgentSkills Read(const uint8_t* skills) {
    AgentSkills result;
    result.data[0] = skills[341];
    for (int i = 0; i < count; ++i) {
      auto row = result.data.data() + 1 + 10 * i;
      row[0] = skills[12 + i];
      row[1] = skills[17 + i];
      StoreBE32(row, 2, LoadBE32(skills, 28 + 4 * i));
      StoreBE32(row, 6, LoadBE32(skills, 48 + 4 * i));
    }
    return result;
  }

  template<class SetLevel>
  bool Apply(uint8_t* skills, SetLevel set) const {
    if (!Valid()) return false;
    if (Read(skills) == *this) return true;
    skills[341] = data[0];
    for (int i = 0; i < count; ++i) {
      const auto row = data.data() + 1 + 10 * i;
      skills[12 + i] = row[0];
      if (skills[17 + i] != row[1]) set(i, row[1]);
      // TU6 clears both counters in the level setter.
      StoreBE32(skills, 28 + 4 * i, LoadBE32(row, 2));
      StoreBE32(skills, 48 + 4 * i, LoadBE32(row, 6));
    }
    skills[340] = 1;
    return Read(skills) == *this;
  }
};
}  // namespace crackdown::mp16
