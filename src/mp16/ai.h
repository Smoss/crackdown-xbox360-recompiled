#pragma once

#include "mp16/presence.h"
#include "mp16/combat.h"
#include <limits>
#include <bit>

namespace crackdown::mp16 {
// Streaming diagnostics count only calls made by the game.
struct AiObservations {
  std::atomic<uint16_t> targets{0};
  std::atomic<unsigned> queries{0}, recycled{0};
  std::array<std::atomic<unsigned>, 6> regions{};
  std::atomic<uint16_t> selected{0};
  std::array<std::atomic<uint16_t>, 3> districts{};
  std::atomic<uint16_t> crowd_sources{0};
  void Clear() {
    targets = 0;
    queries = recycled = 0;
    for (auto& count : regions) count = 0;
    selected = 0;
    for (auto& mask : districts) mask = 0;
    crowd_sources = 0;
  }
};
inline AiObservations observations;
inline thread_local bool probing_ai = false;

// Keep the host in bank zero. Rotate the second bank on applied ticks
// so both district passes see the same tracker despite render timing.
inline int DistrictSeat(uint16_t leaders, uint32_t tick) {
  leaders &= ~Bit(1);
  if (!leaders) return 0;
  auto skip = (tick / 31) % std::popcount(leaders);
  while (skip--) leaders &= leaders - 1;
  return std::countr_zero(leaders) + 1;
}

// The controller lookup takes a zero-based player index. Only the district
// rules caller uses the second bank to represent the current remote region.
inline uint32_t IndexedController(const CombatRoster& roster, uint32_t index,
                                  bool district, uint32_t tick) {
  if (index >= kSeats) return 0;
  if (district && index == 1) {
    const int seat = DistrictSeat(roster.leaders, tick);
    if (seat) index = seat - 1;
  }
  return roster.controllers[index];
}

// TU6 8221EF28 broadcasts a byte to occupied controllers before updating
// the vehicles themselves. On-foot controllers keep their existing byte.
template<class Load, class Store>
void CityVehicleFlag(const CombatRoster& roster, uint32_t vehicle_offset,
                     uint8_t value, Load load, Store store) {
  for (int i = 0; i < kSeats; ++i) {
    const auto controller = roster.controllers[i], body = roster.characters[i];
    if (controller && body && load(controller + 292) == body + 32 && load(body + vehicle_offset))
      store(controller + 7804, value);
  }
}

// The vehicle update is called independently by the city reset path. Retain
// the guest type check, then re-read the attachment after the virtual call.
template<class Load, class Accept, class Store>
void CityVehicleState(const CombatRoster& roster, uint32_t vehicle_offset,
                      uint8_t value, Load load, Accept accepts, Store store) {
  for (int i = 0; i < kSeats; ++i) {
    const auto controller = roster.controllers[i], body = roster.characters[i];
    if (!controller || !body || load(controller + 292) != body + 32) continue;
    const auto vehicle = load(body + vehicle_offset);
    if (!vehicle || !accepts(vehicle)) continue;
    if (load(controller + 292) != body + 32 || load(body + vehicle_offset) != vehicle) continue;
    const auto component = load(vehicle + 5212);
    if (!component) continue;
    const auto state = load(component + 44);
    if (state) store(state + 109, value);
  }
}

struct AgentDistances {
  std::array<Pose, kSeats> agents{};
  uint16_t leaders = 0;

  struct Match {
    int slot;
    float squared;
  };

  Match Nearest(const Pose& origin, uint16_t mask = 0xffff,
                float limit = std::numeric_limits<float>::infinity()) const {
    Match best{0, limit};
    for (int i = 0; i < kSeats; ++i) {
      const auto& p = agents[i];
      if (!(mask & Bit(i + 1)) || !p.health || !p.Valid()) continue;
      const float x = origin.x - p.x, y = origin.y - p.y, z = origin.z - p.z;
      const float d = x*x + y*y + z*z;
      // Keep the earlier slot on ties, regardless of guest allocation order.
      if (d < best.squared) best = {i + 1, d};
    }
    return best;
  }

  // At capacity TU6 chooses the furthest eligible crowd member. Measure
  // against its closest loaded region so a distant party keeps its crowd.
  Match ClosestRegion(const Pose& p) const {
    const auto region = Nearest(p, leaders);
    return region.slot ? region : Nearest(p);
  }
  float CrowdDistance(const Pose& p) const { return ClosestRegion(p).squared; }

  // ReXGlue reverses the guest vector bytes on load. X is lane 3.
  // Feed both native comparisons the same center, leaving W untouched.
  int SupplyRegion(const float* candidate, float* first, float* second) const {
    Pose origin{candidate[3], candidate[2], candidate[1]};
    if (!origin.Valid()) return 0;
    const auto slot = ClosestRegion(origin).slot;
    if (!slot) return 0;
    const auto& p = agents[slot - 1];
    first[3] = second[3] = p.x;
    first[2] = second[2] = p.y;
    first[1] = second[1] = p.z;
    return slot;
  }
};

void PublishRegions(uint8_t* base, const CombatRoster& roster);
}  // namespace crackdown::mp16
