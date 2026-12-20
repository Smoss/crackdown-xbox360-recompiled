#pragma once

#include "mp16/replay.h"

namespace crackdown::mp16::jip {

// In TU6 offline play, the title hands out descending negative serials.
// The original network session uses a separate ID space and is excluded.
struct Equipment {
  struct Item {
    int32_t serial = 0;
    std::array<uint32_t, 4> profile{};
    bool operator==(const Item&) const = default;
  };
  int32_t next = 0;
  std::array<std::array<Item, 3>, kSeats> seats{};
  bool operator==(const Equipment&) const = default;

  bool Valid(uint16_t mask) const {
    if (!mask || next > -1000 || next < -10000000) return false;
    std::array<int32_t, 3*kSeats> seen{};
    size_t count = 0;
    for (int i = 0; i < kSeats; ++i) {
      for (auto item : seats[i]) {
        if (!(mask & Bit(i+1))) {
          if (item != Item{}) return false;
          continue;
        }
        if (item.serial <= next || item.serial > -1000 || item.profile == Item{}.profile) return false;
        for (size_t j = 0; j < count; ++j)
          if (seen[j] == item.serial) return false;
        seen[count++] = item.serial;
      }
    }
    return true;
  }

  // Leave existing IDs alone or reserve unissued ones. Never rewind
  // allocation, reuse a retired ID or move an ID between active weapons.
  bool CanRestore(const Equipment& local, uint16_t mask) const {
    if (!Valid(mask) || !local.Valid(mask) || next > local.next) return false;
    for (int i = 0; i < kSeats; ++i) {
      for (int j = 0; j < 3; ++j) {
        const auto saved = seats[i][j], current = local.seats[i][j];
        if (saved.profile != current.profile ||
            (saved.serial != current.serial && saved.serial > local.next)) return false;
      }
    }
    return true;
  }

  Bytes Encode(uint16_t mask, uint32_t tick, uint64_t hash) const {
    if (!tick || !Valid(mask)) return {};
    Bytes data(22 + 60*std::popcount(mask));
    StoreBE32(data.data(), 0, 0x45515031);  // EQP1
    StoreBE32(data.data(), 4, tick);
    StoreBE64(data.data(), 8, hash);
    StoreBE16(data.data(), 16, mask);
    StoreBE32(data.data(), 18, uint32_t(next));
    size_t at = 22;
    for (int i = 0; i < kSeats; ++i) {
      if (!(mask & Bit(i+1))) continue;
      for (auto item : seats[i]) {
        StoreBE32(data.data(), at, uint32_t(item.serial));
        at += 4;
        for (auto word : item.profile) {
          StoreBE32(data.data(), at, word);
          at += 4;
        }
      }
    }
    return data;
  }

  static std::optional<Equipment> Decode(std::span<const uint8_t> data, uint16_t mask,
                                         uint32_t tick, uint64_t hash) {
    if (!tick || data.size() != 22u + 60u*std::popcount(mask) ||
        LoadBE32(data.data(), 0) != 0x45515031 || LoadBE32(data.data(), 4) != tick ||
        LoadBE64(data.data(), 8) != hash || LoadBE16(data.data(), 16) != mask) return {};
    Equipment out;
    out.next = std::bit_cast<int32_t>(LoadBE32(data.data(), 18));
    size_t at = 22;
    for (int i = 0; i < kSeats; ++i) {
      if (!(mask & Bit(i+1))) continue;
      for (auto& item : out.seats[i]) {
        item.serial = std::bit_cast<int32_t>(LoadBE32(data.data(), at));
        at += 4;
        for (auto& word : item.profile) {
          word = LoadBE32(data.data(), at);
          at += 4;
        }
      }
    }
    if (!out.Valid(mask)) return {};
    return out;
  }
};
}  // namespace crackdown::mp16::jip
