#include "mp16/ai.h"
#include "be_bytes.h"
#include "mp16/combat.h"
#include "mp16/gangs.h"
#include "mp16/input.h"
#include "guest_checked_memory.h"
#include "guest_hooks.h"
#include "guest_image.h"
#include "guest_layout.h"
#include "guest_memory.h"
#include "online_runtime.h"
#include "online_log.h"
#include <rex/ppc/recompiled_code.h>

namespace crackdown::hooks {
namespace {
using namespace mp16;

std::recursive_mutex gang_mutex;
GangTable gang_table;
std::atomic<uint32_t> gang_session{0};
thread_local bool changing_gang = false;
thread_local uint32_t district_actor = 0;

// Once the remote bank represents multiple agents, keep the table until
// session teardown. Otherwise the last extra player's rating would become
// slot 2's rating when the roster shrinks back to the embedded trackers.
bool UsesGangTable(const CombatRoster& roster) {
  return roster.session && (roster.HasExternalTracker() || gang_session == roster.session);
}

bool SyncGangs(uint8_t* base, const CombatRoster& roster) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto manager = mem.Load32(Layout().gang_manager).value_or(0);
  if (!guest::Plausible(manager) || !mem.Readable(manager, 192)) return false;
  const auto bytes = guest::Load32(base, manager + 128) - (manager + 144);
  std::array<uint32_t, GangTable::capacity> list{};
  if (!bytes || bytes % 4 || bytes > sizeof(list)) return false;
  for (size_t i = 0; i < bytes / 4; ++i) {
    list[i] = guest::Load32(base, manager + 144 + 4 * i);
    if (!guest::Plausible(list[i]) || !mem.Writable(list[i], Layout().gang_dispatch + 1)) return false;
  }
  gang_table.Sync(roster, base, list, bytes / 4, Layout());
  gang_session = roster.session;
  return true;
}

// Opt-in loopback diagnostic after the ordinary 60-second route. Invoke
// the bound TU6 event instead of assigning a rating or an active flag.
void ProbeGangEvents(PPCContext& ctx, uint8_t* base, const CombatRoster& roster) {
  const auto tick = AppliedTicks();
  const auto report = SelectedGuest().calls->gang_event;
  const bool staged = Mp16AlertTest();
  if (!report || gang_table.count < 7 ||
      (staged ? tick != 570 : tick < 1830 || tick > 2100 || tick % 30)) return;
  for (int seat = 2; seat <= 4; ++seat) {
    if (staged && seat != 3) continue;
    const auto controller = roster.controllers[seat - 1];
    if (!controller || !guest::CheckedMemory::ForGuestThread().Readable(controller, Layout().controller_bank + 4)) return;
    const auto bank = guest::Load32(base, controller + crackdown::Layout().controller_bank);
    if (bank != 1) return;
    const int gang = seat + 2;
    auto& g = gang_table.gangs[gang];
    const auto limit = guest::Load32(base, g.address + 56);
    if (!limit || limit > 100) continue;
    if (staged || tick == 1830) {
      // Leave the last point for an actual combat event.
      for (unsigned n = 0; n < limit - unsigned(staged); ++n) {
        auto call = ctx;
        call.lr = Layout().enforcer_event_return;
        call.r25.u64 = controller;
        call.r4.u64 = gang;
        call.r5.u64 = 0;
        call.r6.u64 = bank;
        call.r7.u64 = 0;
        report(call, base);
      }
    }
    const auto& a = g.agents[seat - 1];
    uint16_t alerts = 0;
    for (int i = 0; i < kSeats; ++i) {
      if (!roster.controllers[i]) continue;
      const auto alert = gang_table.Alert(roster, roster.controllers[i], g.address);
      if (!alert.has_value()) return;
      if (*alert) alerts |= Bit(i + 1);
    }
    static LogBudget budgets[3];
    WriteOnlineLog(budgets[seat - 2], "[MP16]",
        std::format("gang probe frame={} gang={} seat={} limit={} rating={} elapsed={} active={} owner={} alerts={}",
            tick, gang, seat, limit, a.rating, a.elapsed, a.active, g.Remote() + 1, alerts), OnlineLogKind::kDetail);
  }
}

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
  if (changing_gang || ctx.lr != Layout().enforcer_event_return || ctx.r5.u32 != 0)
    return original(ctx, base);
  const auto roster = mp16::combat.load();
  const int seat = roster.Slot(ctx.r25.u32);
  if (!UsesGangTable(roster) || !seat || roster.controllers[seat - 1] != ctx.r25.u32 ||
      ctx.r6.u32 != unsigned(seat != 1)) return original(ctx, base);
  std::lock_guard lock(gang_mutex);
  if (!SyncGangs(base, roster)) return original(ctx, base);
  std::array<uint8_t, GangTable::capacity> flags{};
  for (size_t i = 0; i < gang_table.count; ++i) {
    auto& g = gang_table.gangs[i];
    flags[i] = base[g.address + g.active_offset + ctx.r6.u32];
    g.Begin(base + g.address, seat - 1);
  }
  changing_gang = true;
  original(ctx, base);
  changing_gang = false;
  for (size_t i = 0; i < gang_table.count; ++i) {
    auto& g = gang_table.gangs[i];
    const float before = g.agents[seat - 1].rating;
    g.End(base + g.address, seat - 1, flags[i]);
    const float after = g.agents[seat - 1].rating;
    if (Mp16RetaliationTest() && after != before)
      CRACKDOWN_ONLINE_EVENT("[MP16]", "retaliation rating frame={} gang={} seat={} before={} after={} limit={}",
          AppliedTicks(), i, seat, before, after, guest::Load32(base, g.address + 56));
  }
}

void Mp16GangRating(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step || changing_gang || ctx.r5.u32 > 1) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!UsesGangTable(roster)) return original(ctx, base);
  std::lock_guard lock(gang_mutex);
  if (!SyncGangs(base, roster)) return original(ctx, base);
  const auto address = ctx.r3.u32;
  const int bank = ctx.r5.u32;
  const auto controller = Layout().gang_reset_register == 29 ? ctx.r29.u32 : ctx.r30.u32;
  const int seat = ctx.lr == Layout().gang_reset_return ? roster.Slot(controller) : 0;
  original(ctx, base);
  for (size_t i = 0; i < gang_table.count; ++i) {
    auto& g = gang_table.gangs[i];
    if (g.address != address) continue;
    const float value = guest::LoadFloat(base, address + g.rating_offset + bank * 4);
    // One controller being reset must not erase other agents' ratings.
    // Campaign-wide gang changes still apply to everyone in that bank.
    for (int s = 0; s < kSeats; ++s) {
      if (!roster.controllers[s] || (s != 0) != bool(bank) || (seat && seat != s + 1)) continue;
      g.agents[s].rating = value;
      if (value == 0) g.agents[s] = {};
    }
    g.Publish(base + address);
    break;
  }
}

void Mp16GangDecay(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!UsesGangTable(roster)) return original(ctx, base);
  const auto transition = SelectedGuest().calls->gang_transition;
  const auto timer = ctx.r3.u32;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  std::lock_guard lock(gang_mutex);
  if (!transition || !guest::Plausible(timer) || !mem.Writable(timer, 16) ||
      !SyncGangs(base, roster)) return original(ctx, base);
  const auto now = guest::Load32(base, Layout().gang_clock);
  const int32_t elapsed = int32_t(now - guest::Load32(base, timer + 12));
  guest::Store32(base, timer + 12, now);
  if ((Mp16GangTest() || Mp16AlertTest()) && elapsed > 0) ProbeGangEvents(ctx, base, roster);
  if (Mp16StreamingTest() && AppliedTicks() % 30 == 0 && elapsed > 0)
    CRACKDOWN_ONLINE_EVENT("[MP16]", "gang decay frame={} gangs={} elapsed={}",
        AppliedTicks(), gang_table.count, elapsed);
  gang_table.Advance(base, elapsed > 0 ? elapsed : 0,
      [&](uint32_t gang, int bank, bool active, int owner) {
        auto call = ctx;
        call.r3.u64 = gang;
        call.r4.u64 = bank;
        call.r5.u64 = active;
        transition(call, base);
        if (active && owner == 3 && Mp16PatrolTest() && Mp16RapidPatrolTest() && !patrol_alert)
          patrol_alert = AppliedTicks();
        if (Mp16StreamingTest())
          CRACKDOWN_ONLINE_EVENT("[MP16]", "gang change frame={} gang={} bank={} owner={} active={}",
              AppliedTicks(), guest::Load32(base, gang + Layout().gang_id), bank, owner, active);
      });
  const auto scene = Positions(mem, base, roster);
  const int remote = DistrictSeat(roster.leaders, AppliedTicks());
  std::array<int, kSeats> regions{};
  for (int i = 0; i < kSeats; ++i)
    if (scene.agents[i].health) regions[i] = scene.Nearest(scene.agents[i], scene.leaders).slot;
  for (size_t i = 0; i < gang_table.count; ++i) {
    auto& g = gang_table.gangs[i];
    g.Route(base + g.address, regions, remote);
    if (i == 5 && Mp16PatrolTest() && elapsed > 0 && AppliedTicks() % 30 == 0) {
      const auto& a = g.agents[2];
      CRACKDOWN_ONLINE_EVENT("[MP16]",
          "patrol frame={} gang=5 seat=3 rating={} elapsed={} delay={} decay={} active={} owner={}",
          AppliedTicks(), a.rating, a.elapsed, guest::Load32(base, g.address + 68),
          guest::Load32(base, g.address + (a.active ? 72 : 64)), a.active, g.owners[1]);
    }
    if ((Mp16GangTest() || Mp16RetaliationTest()) && elapsed > 0 && AppliedTicks() % 30 == 0 && (g.owners[0] || g.owners[1])) {
      static LogBudget budgets[GangTable::capacity];
      WriteOnlineLog(budgets[i], "[MP16]",
          std::format("gang district frame={} gang={} home={} remote={} tracker={}",
              AppliedTicks(), i, g.owners[0], g.owners[1], remote), OnlineLogKind::kDetail);
    }
  }
}

void Mp16SquadCandidate(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto squad = ctx.r3.u32, candidate = ctx.r4.u32;
  original(ctx, base);
  if (!ctx.r3.u8 || !candidate) return;
  const auto roster = mp16::combat.load();
  if (!UsesGangTable(roster) || !roster.Slot(candidate)) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto read = [&](uint32_t p) { return mem.Load32(p).value_or(0); };
  // Both games traverse the member list at +80. District spawns use
  // roles 4/6 and the occupant constructor flags ordinary traffic.
  const auto end = read(squad + 64);
  if (end <= squad + 80 || end > squad + 112 || end % 4) return;
  for (auto p = squad + 80; p < end; p += 4) {
    const auto member = read(p);
    if (!guest::Plausible(member)) continue;
    const auto npc = read(member + 40) - 32;
    if (!guest::Plausible(npc) || read(npc + Layout().npc_squad) != squad) continue;
    const auto role = read(npc + Layout().npc_role);
    const auto ordinary = npc + Layout().npc_ordinary;
    if ((role != 4 && role != 6) || !mem.Readable(ordinary, 1) || guest::Load8(base, ordinary)) continue;
    const auto gang = read(npc + 276);
    std::lock_guard lock(gang_mutex);
    if (!gang_table.DeferCandidate(roster, Positions(mem, base, roster), candidate, gang)) return;
    ctx.r3.u64 = 0;
    if (Mp16BystanderTest())
      CRACKDOWN_ONLINE_EVENT("[MP16]", "squad defer frame={} gang={} seat={}",
          AppliedTicks(), read(gang + Layout().gang_id), roster.Slot(candidate));
    return;
  }
}

void Mp16TrafficOccupant(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step || (!Mp16AlertTest() && !mp16::patrol_alert)) return original(ctx, base);
  const auto car = ctx.r3.u32;
  const auto index = ctx.r8.u8;
  const auto ordinary = ctx.r9.u8;
  original(ctx, base);
  if (!ctx.r3.u32) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto link = mem.Load32(ctx.r3.u32 + 292).value_or(0);
  if (!guest::Plausible(link)) return;
  static LogBudget arrivals(256, 5);
  WriteOnlineLog(arrivals, "[MP16]", std::format(
      "traffic occupant frame={} car={:08X} index={} ordinary={} npc={:08X} body={:08X} serial={:08X}",
      AppliedTicks(), car, index, ordinary, ctx.r3.u32, link - 32, mem.Load32(link - 32 + 192).value_or(0)),
      OnlineLogKind::kDetail);
}

void Mp16GangVehicle(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step || !Mp16RetaliationTest()) return original(ctx, base);
  const auto gang = ctx.r5.u32;
  const auto bank = ctx.r4.u8;
  original(ctx, base);
  if (!ctx.r3.u32 || bank > 1) return;
  std::lock_guard lock(gang_mutex);
  for (size_t i = 0; i < gang_table.count; ++i) {
    const auto& g = gang_table.gangs[i];
    if (gang == g.address)
      CRACKDOWN_ONLINE_EVENT("[MP16]", "district spawn frame={} gang={} bank={} owner={} car={:08X}",
          AppliedTicks(), i, bank, g.owners[bank], ctx.r3.u32);
  }
}

void Mp16DistrictSkill(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step || ctx.r4.u32 > 1) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!UsesGangTable(roster)) return original(ctx, base);
  const auto previous = district_actor;
  district_actor = 0;
  {
    std::lock_guard lock(gang_mutex);
    if (gang_table.session == roster.session) {
      for (size_t i = 0; i < gang_table.count; ++i) {
        const auto& g = gang_table.gangs[i];
        if (ctx.r3.u32 != g.address) continue;
        const int seat = g.owners[ctx.r4.u32];
        if (!seat || !roster.controllers[seat - 1] ||
            roster.controllers[seat - 1] != gang_table.controllers[seat - 1]) {
          ctx.r3.u64 = 0;
          district_actor = previous;
          return;
        }
        district_actor = roster.controllers[seat - 1];
        break;
      }
    }
  }
  original(ctx, base);
  district_actor = previous;
}

void Mp16IndexedAgent(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker() &&
      (!UsesGangTable(roster) || !(district_actor || ctx.lr == kTu6EnforcerActorReturn ||
                                  ctx.lr == kTu6EnforcerAllyReturn))) return original(ctx, base);
  const auto actor = ctx.lr == Layout().district_owner_return ? district_actor :
      mp16::GangEvent::Controller(roster, ctx.lr, ctx.r3.u32);
  const auto controller = actor ? actor : mp16::IndexedController(roster, ctx.r3.u32,
      ctx.lr == Layout().district_owner_return, mp16::AppliedTicks());
  ctx.r3.u64 = controller;
}

// The native resolver checks only the two session members. Preserve its
// identity comparisons and handle an unrecognized external agent on miss.
void Mp16AiTrackerOwner(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto query = ctx.r3.u32;
  original(ctx, base);
  if (!mp16::fixed_step || ctx.r3.u32) return;
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto controller = mp16::ExtraTrackerOwner(roster, Layout(), query,
      [&](uint32_t object, uint32_t offset) -> uint32_t {
        if (!guest::Plausible(object) || object > UINT32_MAX - offset) return 0;
        return mem.Load32(object + offset).value_or(0);
      });
  if (!controller) return;
  ctx.r3.u64 = controller;
  if (Mp16StreamingTest()) {
    static LogBudget budget(32, 1);
    WriteOnlineLog(budget, "[MP16]", std::format("AI tracker owner slot={} frame={}",
        roster.Slot(controller), mp16::AppliedTicks()), OnlineLogKind::kDetail);
  }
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

// Peers can see the newly streamed navigation graph a tick apart.
// Only the retrying path search can wait for the next shared AI cycle.
// One-shot assignments, including the spawn setup, must run immediately.
void Mp16InitialRoute(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::fixed_step && uint32_t(ctx.lr) == Layout().route_retry_return && mp16::combat.load().session) {
    const auto mem = guest::CheckedMemory::ForGuestThread();
    const auto brain = ctx.r3.u32;
    const auto path = mem.Load32(brain + 120).value_or(0);
    if (guest::Plausible(path) &&
        mp16::DeferInitialRoute(mp16::AppliedTicks(), mem.Load32(ctx.r4.u32 + 20).value_or(0),
            mem.Load32(brain + 132).value_or(UINT32_MAX), mem.Load32(path + 104).value_or(UINT32_MAX)))
      return;
  }
  original(ctx, base);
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
  if (end <= first || (end-first)%4 || end-first > mp16::CrowdPool::capacity*4 || !mem.Readable(first, end-first)) return;
  const auto positions = Positions(mem, base, roster);
  mp16::CrowdPool pool;
  for (auto entry = first; entry < end; entry += 4) {
    const auto controller = guest::Load32(base, entry);
    if (!guest::Plausible(controller) || !mem.Readable(controller, Layout().crowd_eligible + 1)) continue;
    const auto link = guest::Load32(base, controller + 292);
    if (!guest::Plausible(link) || !mem.Readable(link - 32, kCharacterPositionOffset + 12)) continue;
    const auto p = Point(base, link - 32 + kCharacterPositionOffset);
    if (!p.Valid()) continue;
    pool.Add(controller, positions.ClosestRegion(p), guest::Load8(base, controller + Layout().crowd_eligible) != 0);
  }
  const auto candidate = pool.Recycle(positions.leaders, guest::Load32(base, first));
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
    const auto p = mem.Load32(controller + crackdown::Layout().controller_tracker).value_or(0);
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
  if (fixed_step) index.u64 = DistrictBank(index.u32);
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
  if (!base) {
    std::lock_guard lock(hooks::gang_mutex);
    hooks::gang_table = {};
    hooks::gang_session = 0;
    patrol_alert = 0;
  }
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
// The crowd pass sets up trackers before projecting the views.
// Keep the same transforms for the entire pass,
// even if the simulation advances while the crowd job is running.
struct CrowdViews {
  uint32_t session = 0;
  std::array<std::array<uint8_t, 64>, 2> transforms{};
  std::array<bool, 2> valid{};

  void Capture(unsigned bank, uint32_t character) {
    if (!character) return;
    auto mem = crackdown::guest::CheckedMemory::ForGuestThread();
    if (auto* src = mem.View(character + 272, 64, false)) {
      std::memcpy(transforms[bank].data(), src, 64);
      valid[bank] = true;
    }
  }
};
thread_local CrowdViews crowd_views;
}

void crackdown_mp16_crowd_member(PPCRegister& member) {
  using namespace crackdown;
  crowd_controller = 0;
  crowd_views = {};
  if (!mp16::fixed_step) return;
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return;
  crowd_views.session = roster.session;
  crowd_views.Capture(0, roster.characters[0]);
  const int seat = mp16::DistrictSeat(roster.leaders, roster.tick);
  if (!seat || member.u32) return;
  const auto controller = roster.controllers[seat - 1];
  if (!guest::Plausible(controller)) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto entry = mem.Load32(controller + crackdown::Layout().controller_member).value_or(0);
  const auto tracker = mem.Load32(controller + crackdown::Layout().controller_tracker).value_or(0);
  if (!guest::Plausible(entry) || mem.Load32(entry + crackdown::Layout().member_controller) != controller ||
      !guest::Plausible(tracker) || !mem.Readable(tracker, 160)) return;
  member.u64 = entry;
  crowd_controller = controller;
  crowd_seat = seat;
  crowd_views.Capture(1, roster.characters[seat - 1]);
}

// These are the two scratch views populated by the crowd manager.
// Never write the local camera or a view from a different caller.
void crackdown_mp16_crowd_view(PPCRegister& view) {
  using namespace crackdown;
  if (!mp16::fixed_step) return;
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  if (!guest::Plausible(view.u32)) return;
  const auto views = Layout().crowd_views;
  const auto secondary = mem.Load32(views + 4).value_or(0);
  const int seat = mp16::CrowdViewSeat(view.u32, mem.Load32(views).value_or(0),
      secondary, roster.leaders, mp16::AppliedTicks());
  if (!seat || !roster.characters[seat - 1]) return;
  const int bank = secondary == view.u32 ? 1 : 0;
  const auto src = crowd_views.session == roster.session && crowd_views.valid[bank]
      ? crowd_views.transforms[bank].data()
      : mem.View(roster.characters[seat - 1] + 272, 64, false);
  const auto dst = mem.View(view.u32, 120, true);
  if (!src || !dst) return;
  // Only the three spatial components belong to the actor. Its fourth
  // position word can be a sentinel, not a homogeneous coordinate.
  for (unsigned i = 0; i < 4; ++i) {
    std::memcpy(dst + 16*i, src + 16*i, 12);
    StoreBE32(dst, 16*i + 12, std::bit_cast<uint32_t>(i == 3 ? 1.f : 0.f));
  }
  // Use TU6's standard 16:9 gameplay projection for the crowd on both
  // views. A camera without a live viewport otherwise retains the 4:3
  // placeholder and creates a different set of nearby pedestrians.
  constexpr std::array<float, 6> projection{0.f, .1f, .6940894127f, .3904252946f,
                                             1.4407365322f, 2.5613095760f};
  for (unsigned i = 0; i < projection.size(); ++i)
    StoreBE32(dst, 84 + 4*i, std::bit_cast<uint32_t>(projection[i]));
  StoreBE32(dst, 108, 1);
  StoreBE32(dst, 112, std::bit_cast<uint32_t>(.05f));
  StoreBE32(dst, 116, std::bit_cast<uint32_t>(20000.f));
}

// The game loads the camera owner for the first crowd center on both paths.
// A guest camera can be in a different district from the host.
void crackdown_mp16_crowd_primary(PPCRegister& controller) {
  using namespace crackdown;
  if (!mp16::fixed_step) return;
  const auto roster = mp16::combat.load();
  const auto host = roster.controllers[0];
  if (!roster.HasExternalTracker() || !guest::Plausible(host)) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto tracker = mem.Load32(host + crackdown::Layout().controller_tracker).value_or(0);
  if (guest::Plausible(tracker) && mem.Readable(tracker, 160)) controller.u64 = host;
}

void crackdown_mp16_crowd_single(PPCRegister& controller) {
  crackdown_mp16_crowd_primary(controller);
}

void crackdown_mp16_crowd_controller(PPCRegister& controller) {
  using namespace crackdown;
  if (!crowd_controller) return;
  controller.u64 = crowd_controller;
  crowd_controller = 0;
  if (Mp16StreamingTest()) mp16::observations.crowd_sources.fetch_or(mp16::Bit(crowd_seat));
}

namespace {
// The two single-gang branches still have the nearest controller in
// r3. The all-gangs loop keeps it in r28 and the current gang in r11.
// Jump directly to the comparison, leaving both native banks untouched.
bool AgentGangAlert(PPCContext& ctx, uint32_t controller, uint32_t gang) {
  using namespace crackdown;
  const auto roster = mp16::combat.load();
  std::lock_guard lock(hooks::gang_mutex);
  const auto active = hooks::gang_table.Alert(roster, controller, gang);
  if (!active.has_value()) return false;
  ctx.r29.u64 = controller != roster.controllers[0];
  ctx.r11.u64 = *active;
  return true;
}
}

bool crackdown_mp16_gang_actor(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step) return false;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto actor = mem.Load32(ctx.r31.u32 + 152).value_or(0);
  return actor && AgentGangAlert(ctx, ctx.r3.u32, mem.Load32(actor + 276).value_or(0));
}

bool crackdown_mp16_gang_scan(PPCContext& ctx) {
  return crackdown::mp16::fixed_step && AgentGangAlert(ctx, ctx.r28.u32, ctx.r11.u32);
}

bool crackdown_mp16_gang_response(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step) return false;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  return AgentGangAlert(ctx, ctx.r3.u32, mem.Load32(ctx.r28.u32 + 276).value_or(0));
}

// At the first distance comparison r3 still points to the subject's
// virtual position result. Resume at the native null test on r28.
bool crackdown_mp16_facing_search(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step) return false;
  const auto roster = mp16::combat.load();
  if (!roster.session || !(roster.leaders & ~3u)) return false;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto origin = ctx.r3.u32 & ~15u;
  if (!mem.Readable(origin, 12)) return false;
  auto read = [&](uint32_t address) { return mem.Load32(address).value_or(0); };
  const mp16::Pose subject{std::bit_cast<float>(read(origin)), std::bit_cast<float>(read(origin + 4)),
                           std::bit_cast<float>(read(origin + 8))};
  ctx.r28.u64 = mp16::FacingTracker(roster, Layout(), subject, float(ctx.f31.f64), float(ctx.f30.f64), read);
  if (Mp16StreamingTest() && ctx.r28.u32) {
    static LogBudget budget(32, 1);
    const int seat = roster.Slot(read(ctx.r28.u32 + 36) - 32);
    WriteOnlineLog(budget, "[MP16]", std::format("AI facing slot={} frame={}", seat, mp16::AppliedTicks()),
                   OnlineLogKind::kDetail);
  }
  return true;
}

// The native search accepts an arbitrary tracker but resolves its owner
// using two player slots. A detached tracker must take the no-target exit.
bool crackdown_mp16_nearest_tracker_owner(PPCRegister& tracker, PPCRegister& controller) {
  using namespace crackdown;
  if (!Mp16Enabled()) return false;
  const auto roster = mp16::combat.load();
  if (!roster.session) return false;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto owner = mp16::TrackerOwner(roster, tracker.u32, Layout(),
      [&](uint32_t address) { return mem.Load32(address).value_or(0); });
  if (!owner) return true;
  controller.u64 = owner;
  return false;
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
void crackdown_mp16_district_ai_index(PPCRegister& value) {
  crackdown::mp16::DistrictIndex(value);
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
