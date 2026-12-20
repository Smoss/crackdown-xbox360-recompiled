#pragma once

#include "lockstep16/engine.h"
#include <mutex>

namespace crackdown::mp16 {
// Advance once per applied frame, never on a render or network poll.
// Latch until the character comes back to avoid repeating the event
// during the controller's asynchronous transition through states 1 and 2.
struct RespawnTimer {
  static constexpr unsigned delay = 90;
  unsigned down = 0;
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
  bool Friendly(uint32_t source, uint32_t target) const {
    const int attacker = Slot(source), victim = Slot(target);
    return !pvp && attacker && victim && attacker != victim;
  }
  bool PreventLock(uint32_t owner, uint32_t reference) const {
    return reference >= 32 && Friendly(owner,reference - 32);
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
    roster_ = roster;
  }
 private:
  mutable std::mutex mutex_;
  CombatRoster roster_;
};
inline CombatState combat;
}  // namespace crackdown::mp16
