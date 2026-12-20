#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <vector>
#include "lockstep16/skills.h"

namespace crackdown::mp16 {

// Slot numbers are one-based on the wire and at the API boundary.
constexpr int kSeats = 16;
constexpr uint16_t kPort = 16000;
constexpr uint16_t Bit(int slot) { return slot >= 1 && slot <= kSeats ? uint16_t(1u << (slot - 1)) : 0; }
constexpr size_t kActions = 80;
constexpr size_t kRespawnChoice = kActions;
constexpr size_t kRoomSave = kActions + 1;
using Pad = std::array<uint8_t, kActions + 2>;
using Bytes = std::vector<uint8_t>;
// One bit per TU6 Agency weapon. Menu selection IDs stay local.
using WeaponUnlocks = std::array<uint8_t, 3>;
constexpr size_t kProfileBytes = AgentSkills::bytes + sizeof(WeaponUnlocks);
struct Start {
  uint32_t epoch = 0;
  uint32_t seed = 0;
  uint16_t mask = 0;
  uint8_t delay = 3;
  uint8_t bubbles = 4;
  bool pvp = false;
  std::array<uint8_t, kSeats> presets{};
  std::array<AgentSkills, kSeats> skills{};
  std::array<WeaponUnlocks, kSeats> weapons{};
  bool late_join = false;
  bool keys = false;
  bool HasSkills() const { return skills[0] != AgentSkills{}; }
  bool Valid() const;
  Bytes Encode() const;
  static std::optional<Start> Decode(std::span<const uint8_t> packet);
  bool operator==(const Start&) const = default;
};

struct RaceBoard {
  uint8_t course = 0;  // TU6 mission index + 1. Zero stops the race.
  std::array<uint8_t, kSeats> progress{}, order{};
  bool operator==(const RaceBoard&) const = default;
  bool Valid(uint16_t mask) const {
    if (!course) return *this == RaceBoard{};
    if (course > 35) return false;
    uint16_t remaining = mask;
    for (auto seat : order) {
      if (!remaining && !seat) continue;
      if (!(remaining & Bit(seat))) return false;
      remaining &= ~Bit(seat);
    }
    return !remaining;
  }
};

struct Frame {
  static constexpr uint8_t kBundle = 0x11;
  uint32_t tick = 0;
  uint16_t mask = 0;
  bool pvp = false;
  uint8_t bubbles = 0;
  uint64_t checksum = 0;  // World immediately before this logical tick.
  std::array<Pad, kSeats> pads{};
  uint8_t tag = 0;  // One-based owner, zero when Rocket Tag is off.
  bool launchers = false;
  RaceBoard race{};
  bool operator==(const Frame&) const = default;
  Bytes Bundle(uint32_t epoch) const;
  static std::optional<Frame> Decode(uint32_t epoch, std::span<const uint8_t> packet);
  uint64_t NextHash() const {
    auto result = checksum;
    for (const auto& pad : pads)
      for (auto v : pad) result = result * 131 + v;
    if (tag) result = result * 131 + tag + (launchers ? 32 : 0);
    if (race.course) {
      result = result * 131 + race.course;
      for (auto p : race.progress) result = result * 131 + p;
      for (auto s : race.order) result = result * 131 + s;
    }
    return result * 131 + mask;
  }
};
struct WorldCheck {
  uint32_t frame, count;
  uint64_t sum;
};
struct Drift {
  uint32_t tick;
  int slot;
  uint64_t expected, actual;
};

// The caller owns the simulation clock. Capture once per logical tick and keep
// polling while suspended. No simulation work is allowed until Poll returns a frame.
class LockstepEngine16 {
 public:
  using Send = std::function<void(int, const Bytes&)>;
  LockstepEngine16(Start start, int slot, uint64_t now_ms, uint32_t first_tick = 0);
  bool ScheduleJoin(int slot, uint32_t tick);
  bool Receive(int from, std::span<const uint8_t> bytes, uint64_t now_ms, const Send& send);
  std::optional<Frame> Poll(uint64_t now_ms, const Pad& local, uint64_t checksum, const Send& send);
  // Guest physics can trail input delivery. Compare the native sums by
  // applied frame, independently of the rolling pad-history check.
  void RecordWorld(WorldCheck check, const Send& send);
  const std::optional<Drift>& world_drift() const { return world_drift_; }
  void Disconnect(int slot);
  void Settings(bool pvp, uint8_t bubbles, uint8_t tag = 0, bool launchers = false,
                RaceBoard race = {});
  bool PvpEnabled() const { return start_.pvp; }
  uint32_t tick() const { return tick_; }
  uint16_t mask() const { return start_.mask; }
  const std::optional<Drift>& drift() const { return drift_; }
  bool host_lost() const { return host_lost_; }

 private:
  struct Input {
    uint16_t present = 0;
    std::array<Pad, kSeats> pads{};
  };
  Start start_;
  uint8_t tag_ = 0;
  bool launchers_ = false;
  RaceBoard race_{};
  int slot_;
  uint32_t tick_ = 0;
  int joining_ = 0;
  uint32_t join_tick_ = 0;
  std::array<uint64_t, kSeats> last_{};
  std::array<uint32_t, kSeats> evict_{};
  // Delayed traffic from a previous occupant cannot drive a reused seat.
  std::array<uint32_t, kSeats> admitted_{};
  std::map<uint32_t, Input> inputs_;
  std::map<uint32_t, Frame> frames_;
  std::optional<Drift> drift_, world_drift_;
  std::map<uint32_t, WorldCheck> world_checks_;
  uint64_t retry_ = 0;
  bool host_lost_ = false;
};
}  // namespace crackdown::mp16
