#pragma once

#include "be_bytes.h"
#include <cstring>
#include "mp16/presence.h"
#include "mp16/combat.h"
#include "guest_layout.h"
#include <limits>
#include <bit>

namespace crackdown::mp16 {
inline constexpr char kPlayerProfile[] = "Player";

// Allow a new type 4 route at the start of each four-tick AI scan.
// An existing assignment or graph always takes the normal update.
inline bool DeferInitialRoute(uint32_t tick, uint32_t type, uint32_t assigned, uint32_t graph) {
  return tick % 4 != 0 && type == 4 && !assigned && !graph;
}

// The AI actor at controller+2516 joins a profile through a 20-byte
// list node. Each observer uses that node's index as a matrix column.
template <class Read>
uint16_t PlayerPerceptionMask(const CombatRoster& roster, Read read) {
  uint16_t seats = 0, columns = 0;
  uint32_t profile = 0;
  for (int i = 0; i < kSeats; ++i) {
    const auto controller = roster.controllers[i];
    if (!controller) continue;
    const auto actor = read(controller + 2516);
    if (!actor || read(actor + 32) != controller) continue;
    const auto group = read(actor + 96);
    if (!group || (profile && profile != group) || read(group + 32) != kSeats) continue;
    const auto pool = read(group + 8);
    if (!pool || read(pool + 24) != kSeats) continue;
    const auto start = read(pool + 4);
    const auto node = read(actor + 104);
    if (!start || node < start || (node - start) % 20 || (node - start) / 20 >= kSeats ||
        read(node + 4) != actor) continue;
    const auto column = Bit(1 + (node - start) / 20);
    if (columns & column) continue;
    profile = group;
    columns |= column;
    seats |= Bit(i + 1);
  }
  return seats;
}

// The caller uses the returned controller's tracker immediately. Verify
// both directions of the live character link before exposing an extra seat.
template <class Read>
uint32_t ExtraTrackerOwner(const CombatRoster& roster, const GuestLayout& layout,
                           uint32_t query, Read read) {
  if (!roster.session || !query) return 0;
  auto body = read(query, layout.ai_subject);
  if (!roster.Slot(body)) {
    const auto vehicle = read(query, layout.ai_vehicle);
    if (!vehicle) return 0;
    const auto seats = read(vehicle, layout.vehicle_seats);
    if (!seats) return 0;
    const auto link = read(seats, layout.driver_link);
    if (link <= 32) return 0;
    const auto driver = link - 32;
    const auto index = roster.Slot(driver);
    if (!index) return 0;
    body = roster.characters[index-1];
    if (driver == roster.controllers[index-1] && (!body || read(body, layout.character_vehicle) != vehicle))
      return 0;
  }
  const int slot = roster.Slot(body);
  if (slot < 3 || roster.characters[slot - 1] != body) return 0;
  const auto controller = roster.controllers[slot - 1];
  if (!controller || read(controller, 292) != body + 32 ||
      read(body, layout.character_owner) != controller + layout.owner_bias ||
      !read(controller, layout.controller_tracker)) return 0;
  return controller;
}

// Each crowd filter needs the result IDs until it has finished reading
// them. Preserve the three shared index arrays and replace only the output.
template <class Allocate>
uint32_t PrivateCrowdIndex(uint8_t* base, uint32_t index, Allocate allocate) {
  constexpr uint32_t header = 24;
  const auto count = LoadBE32(base + index, 8);
  if (!count || count > (UINT32_MAX - header) / 4) return 0;
  const uint32_t storage = allocate(header + count * 4);
  if (!storage) return 0;
  std::memcpy(base + storage, base + index, header);
  StoreBE32(base + storage, 20, storage + header);
  return storage;
}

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

// TU6 copies controller+8044 into r6. That bank must stay 0 or 1 because
// gang+92 immediately follows the two ratings. Preserve the controller
// across the guest call for its two eligibility queries only.
class GangEvent {
  static inline thread_local uint32_t actor = 0;
  uint32_t previous = actor;
 public:
  GangEvent(uint32_t caller, uint32_t type, uint32_t bank, uint32_t controller) {
    // Only TU6 looks up the actor twice inside its enforcer event.
    actor = caller == kLayoutTitleUpdate6.enforcer_event_return &&
            type == 0 && bank == 1 ? controller : 0;
  }
  ~GangEvent() { actor = previous; }
  GangEvent(const GangEvent&) = delete;
  GangEvent& operator=(const GangEvent&) = delete;

  static uint32_t Controller(const CombatRoster& roster, uint32_t caller, uint32_t index) {
    if (!actor || index != 1 ||
        (caller != kTu6EnforcerActorReturn && caller != kTu6EnforcerAllyReturn)) return 0;
    const int seat = roster.Slot(actor);
    return seat > 2 && roster.controllers[seat - 1] == actor ? actor : 0;
  }
};

// Only the two stock counters are available during district spawning.
// The tracker itself keeps its original ID for streaming membership.
constexpr uint32_t DistrictBank(uint32_t id) {
  return id >= 2 && id < kSeats ? 1 : id;
}

template<class Read>
uint32_t TrackerOwner(const CombatRoster& roster, uint32_t tracker, const GuestLayout& layout, Read read) {
  if (!tracker) return 0;
  for (auto c : roster.controllers)
    if (c && read(c + layout.controller_tracker) == tracker) return c;
  return 0;
}

// Keep the host in bank zero. Rotate the second bank on applied ticks
// so both district passes see the same tracker despite render timing.
inline int DistrictSeat(uint16_t leaders, uint32_t tick) {
  leaders &= ~Bit(1);
  if (!leaders) return 0;
  auto skip = (tick / 31) % std::popcount(leaders);
  while (skip--) leaders &= leaders - 1;
  return std::countr_zero(leaders) + 1;
}

// TU6 may consume the second scratch view for one last pass after
// districts merge. Anchor that pass to the host so local cameras
// cannot influence pedestrian removal and traffic AI.
inline int CrowdViewSeat(uint32_t view, uint32_t primary, uint32_t secondary,
                         uint16_t leaders, uint32_t tick) {
  if (!view) return 0;
  if (view == primary) return 1;
  if (view != secondary) return 0;
  const auto remote = DistrictSeat(leaders, tick);
  return remote ? remote : 1;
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

// The native facing test searches the two entries at streaming +608.
// Use the same tracker centers and squared range, retaining its owner
// reference for the subsequent virtual calls.
template<class Read>
uint32_t FacingTracker(const CombatRoster& roster, const GuestLayout& layout,
                       const Pose& subject, float limit, float inactive, Read read) {
  AgentDistances centers;
  std::array<uint32_t, kSeats> trackers{};
  for (int i = 0; i < kSeats; ++i) {
    const auto controller = roster.controllers[i];
    if (!controller || !(roster.leaders & Bit(i + 1))) continue;
    const auto tracker = read(controller + layout.controller_tracker);
    if (!tracker || tracker > UINT32_MAX - 104 || read(tracker + 36) != controller + 32) continue;
    const float x = std::bit_cast<float>(read(tracker + 96));
    const float y = std::bit_cast<float>(read(tracker + 100));
    const float z = std::bit_cast<float>(read(tracker + 104));
    if (x == inactive && y == inactive && z == inactive) continue;
    centers.agents[i] = {x, y, z, 1};
    trackers[i] = tracker;
  }
  const auto best = centers.Nearest(subject, roster.leaders, limit);
  return best.slot ? trackers[best.slot - 1] : 0;
}

// TU6's inline crowd list has 18 entries. At capacity, allow
// districts to borrow unused places, then reclaim from the most
// populated district with eligible members before disturbing a sparse one.
struct CrowdPool {
  static constexpr unsigned capacity = 18;
  struct Entry {
    uint32_t controller;
    AgentDistances::Match nearest;
    bool eligible;
  };
  std::array<Entry, capacity> entries{};
  std::array<unsigned, kSeats> population{};
  unsigned count = 0;

  void Add(uint32_t controller, AgentDistances::Match nearest, bool eligible) {
    if (!controller || count >= capacity || !Bit(nearest.slot)) return;
    ++population[nearest.slot-1];
    entries[count++] = {controller, nearest, eligible};
  }

  uint32_t Recycle(uint16_t leaders, uint32_t fallback) const {
    const auto regions = std::popcount(leaders);
    const auto share = regions > 1 && count == capacity ? capacity / regions : capacity;
    unsigned largest = share;
    float distance = -1;
    for (unsigned i = 0; i < count; ++i) {
      const auto& entry = entries[i];
      if (!entry.eligible) continue;
      const auto size = std::max(share, population[entry.nearest.slot-1]);
      if (size > largest || (size == largest && entry.nearest.squared > distance)) {
        largest = size;
        distance = entry.nearest.squared;
        fallback = entry.controller;
      }
    }
    return fallback;
  }
};

void PublishRegions(uint8_t* base, const CombatRoster& roster);
}  // namespace crackdown::mp16
