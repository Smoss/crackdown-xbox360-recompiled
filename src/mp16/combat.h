#pragma once

#include "lockstep16/engine.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <mutex>

namespace crackdown::mp16 {
// Advance once per applied frame, never on a render or network poll.
// Latch until the character comes back to avoid repeating the event
// during the controller's asynchronous transition through states 1 and 2.
struct RespawnTimer {
  static constexpr unsigned delay = 90;
  unsigned down = 0;
  uint32_t event_tick = 0;

  // The guest releases state 2 when now > start + 4000. The native
  // resource check still runs on release. Count from the common event,
  // since local resource completion can differ by a simulation tick.
  static uint32_t ActivationStart(uint32_t now, uint32_t age) {
    constexpr uint32_t wait_ms = 4000;
    if (age > 120 && now > wait_ms) return now - wait_ms - 1;
    return std::min(now, UINT32_MAX - wait_ms);
  }

  bool Advance(bool fallen, unsigned duration = delay) {
    if (!fallen) down = 0;
    return fallen && down < duration && ++down == duration;
  }
};

// TU6 firearm damage records contain the source controller at +104. Targeting
// stores a reference to the entity's +32 interface instead.
struct CombatRoster {
  uint32_t session = 0;
  bool pvp = false;
  std::array<uint32_t,kSeats> characters{};
  std::array<uint32_t,kSeats> controllers{};
  uint16_t leaders = 0;
  uint8_t tag = 0;
  uint32_t tick = 0;
  bool host = false;
  // Only the first two seats use TU6's embedded player trackers. Evicting
  // a lower seat never renumbers the remaining controllers.
  bool HasExternalTracker() const {
    for (int i = 2; i < kSeats; ++i)
      if (characters[i]) return true;
    return false;
  }
  int Slot(uint32_t entity) const {
    if (entity && session) {
      for (int i = 0; i < kSeats; ++i)
        if (characters[i] == entity || controllers[i] == entity) return i+1;
    }
    return 0;
  }
  // Explosion entity references must preserve whether the guest supplied
  // a character or its controller. Zero leaves an unrelated object unbound.
  uint8_t EntityId(uint32_t entity) const {
    const int slot = Slot(entity);
    return slot ? uint8_t(slot + (controllers[slot - 1] == entity ? kSeats : 0)) : 0;
  }
  uint32_t Entity(uint8_t id) const {
    if (!id || id > 2 * kSeats || !session) return 0;
    return id <= kSeats ? characters[id - 1] : controllers[id - kSeats - 1];
  }
  bool Friendly(uint32_t source, uint32_t target) const {
    const int attacker = Slot(source), victim = Slot(target);
    return !pvp && attacker && victim && attacker != victim;
  }
  bool PreventLock(uint32_t owner, uint32_t reference) const {
    return reference >= 32 && Friendly(owner,reference - 32);
  }
};
// Host-only decisions. Damage workers contribute a bit per shooter. Consume
// completed ticks in order, breaking simultaneous hits by stable seat number.
struct RocketTag {
  uint8_t tagged_slot = 0;  // zero based, meaningful only while active
  bool active = false;
  uint32_t eligible = 0;
  uint8_t Owner() const { return active ? uint8_t(tagged_slot + 1) : 0; }
  uint8_t Advance(bool enabled, uint16_t seats, uint32_t tick, uint16_t hits) {
    if (!enabled || std::popcount(seats) < 2) {
      active = false;
      return 0;
    }
    if (!active || !(seats & Bit(Owner()))) {
      tagged_slot = uint8_t(std::countr_zero(seats));
      active = true;
      eligible = tick;
    } else if (tick >= eligible) {
      const auto scoring = uint16_t(hits & seats & ~Bit(Owner()));
      if (scoring) {
        tagged_slot = uint8_t(std::countr_zero(scoring));
        eligible = tick + 30;  // One second of immunity at 30 Hz.
      }
    }
    return Owner();
  }
};

// Damage may run on a physics worker rather than the input thread.
class CombatState {
 public:
  CombatRoster load() const {
    std::lock_guard lock(mutex_);
    return roster_;
  }
  void store(const CombatRoster& roster) {
    std::lock_guard lock(mutex_);
    if (roster_.session != roster.session || roster_.tag != roster.tag) hits_.clear();
    roster_ = roster;
  }
  // TU6 cTagMiniGame::damage (82229990) accepts blast and firearm hits.
  void Hit(const CombatRoster& r, uint32_t source, uint32_t target, uint32_t type, float amount) {
    if (!r.host || !r.tag || !r.pvp || (type != 7 && type != 9) || !std::isfinite(amount) || amount <= 0 ||
        r.Slot(target) != r.tag) return;
    const int shooter = r.Slot(source);
    if (!shooter || shooter == r.tag) return;
    std::lock_guard lock(mutex_);
    if (r.session == roster_.session && r.tag == roster_.tag && r.tick == roster_.tick)
      hits_[r.tick] |= Bit(shooter);
  }
  uint16_t TakeHits(uint32_t session, uint8_t owner, uint32_t eligible, uint16_t seats) {
    std::lock_guard lock(mutex_);
    if (session != roster_.session || !owner || owner != roster_.tag) return 0;
    while (!hits_.empty() && hits_.begin()->first < roster_.tick) {
      const auto [tick, hits] = *hits_.begin();
      hits_.erase(hits_.begin());
      if (tick >= eligible && (hits & seats)) return hits & seats;
    }
    return 0;
  }
 private:
  std::map<uint32_t, uint16_t> hits_;
  mutable std::mutex mutex_;
  CombatRoster roster_;
};
inline CombatState combat;
}  // namespace crackdown::mp16
