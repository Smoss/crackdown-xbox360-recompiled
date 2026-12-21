#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

#include "be_bytes.h"
#include "lockstep16/engine.h"

namespace crackdown::mp16 {

// TU6 uses the closest tracker in XZ and fades over the final
// ten metres at unit scale. Keep the title's squared-distance curve.
inline float TrackerFade(float distance2, float radius, float scale) {
  const float outer2 = radius * radius;
  const float inner = radius - 10.f * (scale * scale);
  const float width = std::fma(-inner, inner, outer2);
  if (!(distance2 >= 0 && distance2 < outer2 && width > 0)) return 0;
  return std::min(1.f, (outer2 - distance2) * (1.f / width));
}

// The input manager constructs two banks of 80 24-byte actions per
// network provider. Keep the scratch pad alive until the guest call returns.
struct Provider {
  uint32_t address;
  uint32_t state[2];
  uint32_t pad;
};

class InputPool {
 public:
  static constexpr uint32_t kStride = 1932 + 2 * 1920 + 80 + 4;  // 16-byte alignment
  static constexpr uint32_t kHandlers = 80 * 112;
  static constexpr uint32_t kBytes = kSeats * (kStride + 2 * kHandlers);
  uint32_t Handler(int slot, int mode, int action) const {
    if (!block_ || !Bit(slot) || unsigned(mode) >= 2 || unsigned(action) >= 80) return 0;
    return block_ + kSeats * kStride + ((slot - 1) * 2 + mode) * kHandlers + action * 112;
  }
  bool Bind(uint32_t block) {
    if (!block || block % 16 || block > UINT32_MAX - kBytes) return false;
    block_ = block;
    return true;
  }
  Provider At(int slot) const {
    if (!block_ || !Bit(slot)) return {};
    const auto p = block_ + (slot - 1) * kStride;
    return {p, {p + 1932, p + 3852}, p + 5772};
  }
  template <class InitProvider, class InitState, class BindState>
  void Initialize(InitProvider provider, InitState state, BindState bind) const {
    if (!block_) return;
    for (int s = 1; s <= kSeats; ++s) {
      const auto p = At(s);
      provider(p.address);
      for (auto bank : p.state) state(bank);
      // The guest skips the binding call for mode 0 on a fresh provider.
      bind(p.address, p.state[0], 0);
    }
  }
  // Both native switches allocate 12 handler types with 32-byte vtable spacing.
  // Pressed/released flags at +88/+89 must remain private to each seat.
  template <class Readable>
  bool CloneAction(uint8_t* base, uint32_t entry, uint32_t first_vtable, int mode,
                   int index, Readable readable) const {
    if (!Handler(1, mode, index) || !readable(entry, 24)) return false;
    const auto src = LoadBE32(base + entry, 12);
    if (!src || !readable(src, 4)) return false;
    const auto offset = LoadBE32(base + src, 0) - first_vtable;
    if (offset % 32 || offset >= 12 * 32) return false;
    const auto kind = offset / 32;
    const auto size = kind < 2 ? 96u : (kind == 3 || kind >= 9 ? 112u : 104u);
    if (!readable(src, size)) return false;
    for (int s = 1; s <= kSeats; ++s) {
      const auto dest = At(s).state[mode] + index * 24;
      const auto handler = Handler(s, mode, index);
      std::copy_n(base + entry, 24, base + dest);
      std::copy_n(base + src, size, base + handler);
      StoreBE32(base + dest, 12, handler);
    }
    return true;
  }
  template <class ApplyPad>
  bool Apply(uint8_t* base, const Frame& f, ApplyPad apply) const {
    if (!base || !block_) return false;
    for (int s = 1; s <= kSeats; ++s) {
      if (!(f.mask & Bit(s))) continue;
      const auto p = At(s);
      const auto& pad = f.pads[s - 1];
      std::copy_n(pad.begin(), kActions, base + p.pad);
      apply(p.address, p.pad, 0, p.state[0]);
    }
    return true;
  }
 private:
  uint32_t block_ = 0;
};

// Iterate the frozen roster in slot order, including holes left by kicks.
// Q30 unit rotations for 2*pi/N, N=2..16. Use integer millimetres at the
// spawn boundary so platforms need no matching trigonometric library.
struct Spawn {
  int slot;
  uint8_t preset;
  int32_t x_mm, z_mm;
};

inline uint32_t CostumeCount(const std::array<Spawn, kSeats>& ring) {
  unsigned used = 0;
  for (const auto& point : ring)
    if (point.slot && point.preset < 8) used |= 1u << point.preset;
  return std::popcount(used);
}

template <class Emit>
void ForEachSpawn(const Start& start, Emit emit) {
  struct Rotation { int64_t cos, sin; };
  static constexpr Rotation rotations[] = {
      {-1073741824, 0},
      {-536870912, 929887697},
      {0, 1073741824},
      {331804471, 1021189159},
      {536870912, 929887697},
      {669467077, 839485162},
      {759250125, 759250125},
      {822533958, 690187940},
      {868675383, 631129609},
      {903289103, 580508657},
      {929887697, 536870912},
      {950751168, 498992706},
      {967407956, 465879117},
      {980911966, 436730145},
      {992008094, 410903207}
  };
  static_assert(std::size(rotations) == kSeats - 1);
  const int n = std::popcount(start.mask);
  if (n < 2) return;
  const auto [c, s] = rotations[n - 2];
  constexpr int64_t scale = 1 << 16;
  auto mm = [](int64_t v) { return int32_t((v + (v >= 0 ? scale / 2 : -scale / 2)) / scale); };
  int64_t x = 3500 * scale, z = 0;
  for (int slot = 1; slot <= kSeats; ++slot) {
    if (!(start.mask & Bit(slot))) continue;
    emit(Spawn{slot, start.presets[slot - 1], mm(x), mm(z)});
    const auto next_x = (x * c - z * s) / (1LL << 30);
    z = (x * s + z * c) / (1LL << 30);
    x = next_x;
  }
}

struct Player {
  uint32_t controller = 0;
  uint32_t character = 0;
  uint32_t tracker = 0;
  int32_t x = 0, z = 0;  // Whole metres in the simulation plane.
};

// The manager replaces the base tracker's abstract sector queries after
// construction. Share its concrete methods, never its intrusive lists.
inline void ConfigureTracker(uint8_t* base, uint32_t manager, uint32_t tracker, uint32_t index) {
  StoreBE32(base + tracker, 0, LoadBE32(base + manager, 288));
  StoreBE32(base + tracker, 20, index);
}

template<class Remotes>
uint32_t TrackerGridRecord(const Remotes& remotes, uint32_t tracker, uint32_t native) {
  for (const auto& r : remotes)
    if (r.storage && r.tracker() == tracker) return r.grid();
  return native;
}

struct Clusters {
  uint16_t leaders = 0;
  std::array<int, kSeats> leader{};
};

class PlayerRegistry16 {
 public:
  bool HasPlayers() const {
    for (const auto& player : players_) if (player.controller) return true;
    return false;
  }
  bool Attach(int slot, Player player) {
    if (!Bit(slot) || !player.controller || Slot(player.controller) || players_[slot - 1].controller) return false;
    players_[slot - 1] = player;
    return true;
  }
  int Slot(uint32_t controller) const {
    if (controller) {
      for (int i = 0; i < kSeats; ++i) if (players_[i].controller == controller) return i + 1;
    }
    return 0;
  }
  void Detach(uint32_t controller) {
    if (const int slot = Slot(controller)) players_[slot - 1] = {};
  }
  Player* Find(int slot) {
    return Bit(slot) && players_[slot - 1].controller ? &players_[slot - 1] : nullptr;
  }
  // Registration has already assigned a guest tracker to each controller.
  // TU6 maintains per-sector membership in addition to the flag at +136.
  // Invoke its transition routine for bit 1, then mirror the separate bit 2
  // write performed at registration. Validate the entire set before mutation.
  template <class SetStreaming>
  bool UpdateStreaming(uint8_t* base, int cap, SetStreaming set) const {
    if (!base) return false;
    for (int i = 0; i < kSeats; ++i) {
      const auto& p = players_[i];
      if (!p.controller) continue;
      if (!p.tracker || p.tracker > UINT32_MAX - 160 || !(base[p.tracker + 136] & 8)) return false;
      for (int j = 0; j < i; ++j) if (players_[j].tracker == p.tracker) return false;
    }
    const auto clusters = Cluster(cap);
    for (int i = 0; i < kSeats; ++i) {
      const auto tracker = players_[i].tracker;
      if (!tracker) continue;
      const bool leader = (clusters.leaders & Bit(i + 1)) != 0;
      auto& flags = base[tracker + 136];
      if (bool(flags & 2) != leader) set(tracker, leader);
      flags = uint8_t((flags & ~4) | (leader ? 4 : 0));
    }
    return true;
  }

  Clusters Cluster(int cap) const {
    Clusters result;
    int count = 0;
    cap = std::clamp(cap, 1, kSeats);
    for (int i = 0; i < kSeats; ++i) {
      if (!players_[i].controller) continue;
      uint64_t best = UINT64_MAX;
      int nearest = 0;
      for (int j = 0; j < i; ++j) {
        if (!(result.leaders & Bit(j + 1))) continue;
        const int64_t dx = int64_t(players_[i].x) - players_[j].x;
        const int64_t dz = int64_t(players_[i].z) - players_[j].z;
        const auto xx = uint64_t(dx) * dx, zz = uint64_t(dz) * dz;
        const auto d = xx > UINT64_MAX - zz ? UINT64_MAX : xx + zz;
        if (!nearest || d < best) {
          nearest = j + 1;
          best = d;
        }
      }
      if (count < cap && best > 180 * 180) {
        ++count;
        result.leaders |= Bit(i + 1);
        nearest = i + 1;
      }
      result.leader[i] = nearest;
    }
    return result;
  }
 private:
  std::array<Player, kSeats> players_{};
};
}  // namespace crackdown::mp16
