#include "mp16/ai.h"
#include "mp16/combat.h"
#include "mp16/input.h"
#include "guest_checked_memory.h"
#include "guest_hooks.h"
#include "guest_layout.h"
#include "guest_memory.h"
#include "online_runtime.h"
#include <rex/ppc/recompiled_code.h>

namespace crackdown::hooks {
namespace {
using namespace mp16;

Pose Point(uint8_t* base, uint32_t p) {
  return {guest::LoadFloat(base, p), guest::LoadFloat(base, p+4), guest::LoadFloat(base, p+8)};
}

AgentDistances Positions(const guest::CheckedMemory& mem, uint8_t* base, const CombatRoster& roster) {
  AgentDistances result;
  result.leaders = roster.leaders;
  for (int i = 0; i < kSeats; ++i) {
    const auto body = roster.characters[i];
    if (!body || mem.Load32(roster.controllers[i] + 292) != body + 32 ||
        !mem.Readable(body, 404) || !(guest::LoadFloat(base, body + 400) > 0)) continue;
    result.agents[i] = Point(base, body + kCharacterPositionOffset);
    result.agents[i].health = 1;
  }
  return result;
}
}  // namespace

void Mp16CityVehicleFlag(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return original(ctx, base);
  const auto mem = guest::CheckedMemory::ForGuestThread();
  mp16::CityVehicleFlag(roster, Layout().character_vehicle, uint8_t(ctx.r4.u32),
      [&](uint32_t p) { return mem.Load32(p).value_or(0); },
      [&](uint32_t p, uint8_t value) {
        if (mem.Writable(p, 1)) guest::Store8(base, p, value);
      });
}

void Mp16CityVehicleState(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return original(ctx, base);
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto type = mem.Load32(kTu6CityVehicleType);
  if (!type) return;
  auto pointer = [&](uint32_t p) {
    const auto address = mem.Load32(p).value_or(0);
    return guest::Plausible(address) ? address : 0u;
  };
  mp16::CityVehicleState(roster, Layout().character_vehicle, uint8_t(ctx.r4.u32), pointer,
      [&](uint32_t vehicle) {
        const auto table = pointer(vehicle + 52);
        if (!table) return false;
        const auto target = pointer(table + 4);
        if (!target) return false;
        auto* check = rex::ppc::ResolveFunction(target);
        if (!check) return false;
        auto call = ctx;
        call.r3.u64 = vehicle + 52;
        call.r4.u64 = *type;
        check(call, base);
        return (call.r3.u32 & 0xff) != 0;
      },
      [&](uint32_t p, uint8_t value) {
        if (mem.Writable(p, 1)) guest::Store8(base, p, value);
      });
}

void Mp16GangEvent(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  mp16::GangEvent event(ctx.lr, ctx.r5.u32, ctx.r6.u32, ctx.r25.u32);
  original(ctx, base);
}

void Mp16IndexedAgent(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return original(ctx, base);
  const auto actor = mp16::GangEvent::Controller(roster, ctx.lr, ctx.r3.u32);
  const auto controller = actor ? actor : mp16::IndexedController(roster, ctx.r3.u32,
      ctx.lr == kTu6DistrictOwnerReturn, mp16::AppliedTicks());
  ctx.r3.u64 = controller;
}

void Mp16NearestAgent(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto origin = ctx.r3.u32 & ~15u;  // lvx128
  if (!roster.HasExternalTracker() || !mem.Readable(origin, 12)) return original(ctx, base);
  const auto best = Positions(mem, base, roster).Nearest(Point(base, origin));
  ctx.r3.u64 = best.slot ? roster.controllers[best.slot-1] : 0;
  if (!mp16::probing_ai && Mp16StreamingTest()) {
    mp16::observations.targets.fetch_or(mp16::Bit(best.slot));
    ++mp16::observations.queries;
  }
}

void Mp16CrowdCandidate(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return original(ctx, base);
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto list = ctx.r3.u32;
  if (!guest::Plausible(list) || !mem.Readable(list, 32)) return original(ctx, base);
  const auto first = list + 32;
  const auto end = guest::Load32(base, list + 16);
  ctx.r3.u64 = 0;
  // 82375FB0 starts recycling at 18 entries. The array is inline.
  if (end <= first || (end-first)%4 || end-first > 18*4 || !mem.Readable(first, end-first)) return;
  const auto positions = Positions(mem, base, roster);
  float furthest = 0;
  uint32_t candidate = guest::Load32(base, first);
  for (auto entry = first; entry < end; entry += 4) {
    const auto controller = guest::Load32(base, entry);
    if (!guest::Plausible(controller) || !mem.Readable(controller, 2690) ||
        !guest::Load8(base, controller + 2689)) continue;
    const auto link = guest::Load32(base, controller + 292);
    if (!guest::Plausible(link) || !mem.Readable(link - 32, kCharacterPositionOffset + 12)) continue;
    const auto p = Point(base, link - 32 + kCharacterPositionOffset);
    if (!p.Valid()) continue;
    const float distance = positions.CrowdDistance(p);
    if (std::isfinite(distance) && distance > furthest) {
      candidate = controller;
      furthest = distance;
    }
  }
  ctx.r3.u64 = candidate;
  if (candidate && !mp16::probing_ai && Mp16StreamingTest()) ++mp16::observations.recycled;
}
}  // namespace crackdown::hooks

namespace crackdown::mp16 {
namespace {
void DistrictTracker(unsigned site, PPCRegister& tracker) {
  if (!fixed_step) return;
  const auto roster = combat.load();
  if (!roster.HasExternalTracker()) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto index = mem.Load32(tracker.u32 + 20).value_or(kSeats);
  if (index > 1) return;
  int seat = index + 1;
  const auto next = DistrictSeat(roster.leaders, AppliedTicks());
  if (index == 1 && next > 2) {
    const auto controller = roster.controllers[next - 1];
    const auto p = mem.Load32(controller + 5280).value_or(0);
    auto* base = guest::Membase();
    if (base && controller && guest::Plausible(p) && mem.Readable(p, 160)) {
      const auto id = guest::Load32(base, p + 20);
      if (id >= 2 && id < kSeats && (guest::Load8(base, p + 136) & 14) == 14 &&
          guest::Load8(base, p + 144) == 1) {
        tracker.u64 = p;
        seat = next;
      }
    }
  }
  if (Mp16StreamingTest()) observations.districts[site].fetch_or(Bit(seat));
}

// The native arrays of counters and density records have only two banks.
// Remap the loaded register, preserving the tracker's real streaming ID.
void DistrictIndex(PPCRegister& index) {
  if (fixed_step && index.u32 >= 2 && index.u32 < kSeats) index.u64 = 1;
}

std::mutex region_mutex;
AgentDistances regions;
bool measure_regions = false;

void SupplyRegion(unsigned site, PPCVRegister& point, PPCVRegister& a, PPCVRegister& b) {
  if (!fixed_step) return;
  std::lock_guard lock(region_mutex);
  if (!regions.leaders) return;
  const auto slot = regions.SupplyRegion(point.f32, a.f32, b.f32);
  if (measure_regions && slot) {
    ++observations.regions[site];
    observations.selected.fetch_or(Bit(slot));
  }
}
}  // namespace

// Sample once per applied frame. The guest loops can visit hundreds of
// objects, including on worker threads without direct guest memory access.
void PublishRegions(uint8_t* base, const CombatRoster& roster) {
  AgentDistances snapshot;
  if (base && roster.leaders && roster.HasExternalTracker())
    snapshot = hooks::Positions(guest::CheckedMemory::ForGuestThread(), base, roster);
  std::lock_guard lock(region_mutex);
  regions = snapshot;
  measure_regions = base && Mp16StreamingTest();
}
}  // namespace crackdown::mp16

namespace {
// 82379BA0 checks network membership first and then reloads the remote
// controller from a global. No guest calls occur between these loads.
thread_local uint32_t crowd_controller;
thread_local int crowd_seat;
}

void crackdown_mp16_crowd_member(PPCRegister& member) {
  using namespace crackdown;
  crowd_controller = 0;
  if (!mp16::fixed_step || member.u32) return;
  const auto roster = mp16::combat.load();
  const int seat = mp16::DistrictSeat(roster.leaders, mp16::AppliedTicks());
  if (!seat || !roster.HasExternalTracker()) return;
  const auto controller = roster.controllers[seat - 1];
  if (!guest::Plausible(controller)) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto entry = mem.Load32(controller + 5264).value_or(0);
  const auto tracker = mem.Load32(controller + 5280).value_or(0);
  if (!guest::Plausible(entry) || mem.Load32(entry + 484) != controller ||
      !guest::Plausible(tracker) || !mem.Readable(tracker, 160)) return;
  member.u64 = entry;
  crowd_controller = controller;
  crowd_seat = seat;
}

void crackdown_mp16_crowd_controller(PPCRegister& controller) {
  using namespace crackdown;
  if (!crowd_controller) return;
  controller.u64 = crowd_controller;
  crowd_controller = 0;
  if (Mp16StreamingTest()) mp16::observations.crowd_sources.fetch_or(mp16::Bit(crowd_seat));
}

void crackdown_mp16_district_prepare(PPCRegister& value) {
  crackdown::mp16::DistrictTracker(0, value);
}
void crackdown_mp16_district_traffic(PPCRegister& value) {
  crackdown::mp16::DistrictTracker(1, value);
}
void crackdown_mp16_district_population(PPCRegister& value) {
  crackdown::mp16::DistrictTracker(2, value);
}
void crackdown_mp16_district_candidate_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}
void crackdown_mp16_district_count_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}
void crackdown_mp16_district_density_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}
void crackdown_mp16_district_population_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}
void crackdown_mp16_district_traffic_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}
void crackdown_mp16_district_location_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
}

void crackdown_mp16_pedestrian_region(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(0, ctx.v13, ctx.v124, ctx.v123);
}
void crackdown_mp16_character_region(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(1, ctx.v127, ctx.v116, ctx.v114);
}
void crackdown_mp16_vehicle_region(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(2, ctx.v127, ctx.v116, ctx.v114);
}
void crackdown_mp16_entity_region(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(3, ctx.v127, ctx.v116, ctx.v114);
}

// The pedestrian branch reloads a camera into v0 on each path. The
// native subtract consumes v0 immediately, retaining the original radius.
void crackdown_mp16_crowd_center_0(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(4, ctx.v124, ctx.v0, ctx.v0);
}
void crackdown_mp16_crowd_center_1(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(4, ctx.v124, ctx.v0, ctx.v0);
}
void crackdown_mp16_crowd_center_2(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(4, ctx.v124, ctx.v0, ctx.v0);
}
void crackdown_mp16_crowd_center_3(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(4, ctx.v124, ctx.v0, ctx.v0);
}
void crackdown_mp16_crowd_center_4(PPCContext& ctx) {
  crackdown::mp16::SupplyRegion(4, ctx.v124, ctx.v0, ctx.v0);
}

// The native code still owns the reference list and any explicit owner.
// Only replace the fallback used when the supplied reference is empty.
void crackdown_mp16_crowd_owner(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  if (mem.Load32(ctx.r20.u32 + 12) != 0) return;
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker() || !roster.leaders) return;
  auto* base = guest::Membase();
  const auto xyz = ctx.r25.u32 & ~15u;
  if (!base || !mem.Readable(xyz, 12)) return;
  const auto origin = hooks::Point(base, xyz);
  if (!origin.Valid()) return;
  const auto slot = hooks::Positions(mem, base, roster).ClosestRegion(origin).slot;
  if (!slot) return;
  ctx.r10.u64 = roster.controllers[slot - 1];
  if (Mp16StreamingTest()) {
    ++mp16::observations.regions[5];
    mp16::observations.selected.fetch_or(mp16::Bit(slot));
  }
}
