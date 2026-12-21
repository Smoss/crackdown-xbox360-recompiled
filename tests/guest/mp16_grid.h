#pragma once

#include "check.h"
#include "guest/guest_world.h"
#include "mp16/players.h"
#include "mp16/ai.h"

static uint32_t district_first, district_selected;
static unsigned district_visits;
void crackdown_mp16_district_prepare(PPCRegister& tracker) {
  if (tracker.u32 != district_first) tracker.u64 = district_selected;
}
void crackdown_mp16_district_ai_index(PPCRegister& index) {
  index.u64 = crackdown::mp16::DistrictBank(index.u32);
}
void crackdown_mp16_district_candidate_index(PPCRegister& index) {
  index.u64 = crackdown::mp16::DistrictBank(index.u32);
}
REX_EXTERN(district_visit) {
  using namespace crackdown;
  const auto tracker = district_visits ? district_selected : district_first;
  CHECK(LoadBE32(base + ctx.r6.u32, 276) == district_visits);
  CHECK(LoadBE32(base + ctx.r4.u32, 0) == LoadBE32(base + tracker, 96));
  CHECK(LoadBE32(base + ctx.r4.u32, 8) == LoadBE32(base + tracker, 104));
  ++district_visits;
}

struct GridRemote {
  uint32_t storage = 0;
  uint32_t tracker() const { return storage; }
  uint32_t grid() const { return storage + 160; }
};
static std::array<GridRemote, crackdown::mp16::kSeats> grid_remotes;
void crackdown_mp16_grid_cache(PPCRegister& tracker, PPCRegister& record) {
  record.u64 = crackdown::mp16::TrackerGridRecord(grid_remotes, tracker.u32, record.u32);
}

static void TestGrid(uint8_t* base) {
  using namespace crackdown;
  using namespace crackdown::mp16;
  using namespace guest_test;
  constexpr uint32_t grid = kHeap + 0xD00000, manager = grid + 0x11000;
  StoreBE32(base + kGridManager, 0, manager);
  StoreBE32(base + kStreamingGrid, 0, grid);
  StoreBE32(base + kPlayerTrackerVtable, 24, kGridRadius);
  StoreBE32(base + kPlayerTrackerVtable, 32, kGridHeight);
  StoreBE32(base + manager, 288, kPlayerTrackerVtable);
  StoreBE32(base + kGridScaleFloat, 0, std::bit_cast<uint32_t>(87.f));
  StoreBE64(base + kGridScaleDouble, 0, std::bit_cast<uint64_t>(87.));
  base[grid + 61970] = 3;
  for (unsigned offset : {61972u, 61976u})
    StoreBE32(base + grid, offset, std::bit_cast<uint32_t>(1.f));
  for (unsigned i = 0; i < kSeats; ++i) {
    const auto tracker = manager + 288 + 192 * i;
    if (i >= 2) grid_remotes[i].storage = tracker;
    ConfigureTracker(base, manager, tracker, i);
    StoreBE32(base + tracker, 96, std::bit_cast<uint32_t>(10.f + i));
    StoreBE32(base + tracker, 104, std::bit_cast<uint32_t>(40.f + i));
    auto ctx = Registers(grid, tracker);
    advance_grid(ctx, base);
  }
  for (unsigned i = 0; i < kSeats; ++i) {
    const auto p = i < 2 ? grid + 61952 + i * 6 : grid_remotes[i].grid();
    CHECK(base[p] == 10 + i && base[p+1] == 40 + i);
    CHECK(base[p+2] == 7 + i && base[p+3] == 37 + i);
    CHECK(base[p+4] == 13 + i && base[p+5] == 43 + i);
  }
  // The native loop still sees two pointers. Rotate the second through
  // every seat and verify both the chosen position and the bank written.
  constexpr auto district = grid + 0x14000;
  district_first = manager + 288;
  StoreBE32(base + manager, 608, district_first);
  StoreBE32(base + manager, 612, district_first + 192);
  base[manager + 616] = 2;
  for (unsigned i = 1; i < kSeats; ++i) {
    district_selected = district_first + i * 192;
    district_visits = 0;
    auto ctx = Registers(district, grid);
    district_pass(ctx, base);
    CHECK(district_visits == 2);
    CHECK(LoadBE32(base + district_selected, 20) == i);
  }
  CHECK(base[grid + 61970] == 3);
  for (unsigned offset : {61972u, 61976u})
    CHECK(LoadBE32(base + grid, offset) == std::bit_cast<uint32_t>(1.f));
}

// Feed the native facing test a tracker outside the two stock members.
// If it detaches, the hook must take the guest's no-target exit before
// either the controller transform or the tracker owner is dereferenced.
static crackdown::mp16::CombatRoster facing_roster;
static uint8_t* facing_base;
static const crackdown::GuestLayout* facing_layout;
static uint32_t facing_subject, facing_owner;
static unsigned facing_calls;
bool crackdown_mp16_facing_search(PPCContext& ctx) {
  using namespace crackdown;
  if (!(facing_roster.leaders & ~3u)) return false;
  auto read = [](uint32_t address) { return LoadBE32(facing_base + address, 0); };
  const auto origin = ctx.r3.u32 & ~15u;
  CHECK(origin == facing_subject + 128);
  const mp16::Pose subject{std::bit_cast<float>(read(origin)), std::bit_cast<float>(read(origin + 4)),
                           std::bit_cast<float>(read(origin + 8))};
  ctx.r28.u64 = mp16::FacingTracker(facing_roster, *facing_layout, subject,
                                   float(ctx.f31.f64), float(ctx.f30.f64), read);
  return true;
}
bool crackdown_mp16_nearest_tracker_owner(PPCRegister& tracker, PPCRegister& controller) {
  using namespace crackdown;
  const auto owner = mp16::TrackerOwner(facing_roster, tracker.u32, *facing_layout,
      [](uint32_t addr) { return LoadBE32(facing_base + addr, 0); });
  if (!owner) return true;
  controller.u64 = owner;
  return false;
}
static bool FacingVirtual(PPCContext& ctx, uint32_t target) {
  if (target == 0x82200034) {
    const auto actor = ctx.r4.u32 - 32;
    if (actor != facing_subject) {
      CHECK(actor == facing_owner);
      ++facing_calls;
    }
    ctx.r3.u64 = actor + 128;
    return true;
  }
  if (target == 0x82200038) {
    CHECK(ctx.r3.u32 == facing_subject);
    ctx.r3.u64 = facing_subject + 256;
    return true;
  }
  if (target == 0x8220003C) {
    CHECK(ctx.r3.u32 == facing_owner);
    ctx.f1.f64 = 0;
    return true;
  }
  return false;
}
static void CheckTrackerOwner(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  using namespace guest_test;
  constexpr auto manager = kHeap + 0xD20000, ai = manager + 1024, vt = ai + 512;
  constexpr auto network = ai + 1024, member = network + 2048, tracker = member + 1024;
  auto word = [&](uint32_t addr, uint32_t value) { StoreBE32(base + addr, 0, value); };
  facing_base = base;
  facing_layout = &layout;
  facing_subject = manager + 8192;
  word(layout.streaming, manager);
  word(layout.network, network);
  word(network + 1048, member);
  word(member + layout.member_controller, facing_subject);
  word(manager + 608, tracker);
  base[manager + 616] = 1;
  word(kFacingLimit, 0x7f7fffff);
  word(ai + 128, facing_subject + 32);
  word(facing_subject, vt);
  word(facing_subject + 32, vt);
  word(vt + 12, 0x82200034);
  word(vt + 336, 0x82200038);
  word(vt + 192, 0x8220003C);
  word(tracker + 96, std::bit_cast<uint32_t>(10.f));
  for (int i = 0; i < mp16::kSeats; ++i) {
    facing_owner = manager + 16384 + i * 8192;
    word(facing_owner, vt);
    word(facing_owner + 32, vt);
    word(facing_owner + 128, std::bit_cast<uint32_t>(10.f));
    word(facing_owner + layout.controller_tracker, tracker);
    word(tracker + 36, facing_owner + 32);
    facing_roster.controllers[i] = facing_owner;
    facing_calls = 0;
    auto ctx = Registers(ai);
    face_tracker(ctx, base);
    CHECK(facing_calls == 1);
    word(facing_owner + layout.controller_tracker, 0);
    ctx = Registers(ai);
    face_tracker(ctx, base);
    CHECK(!ctx.r3.u32 && facing_calls == 1);
  }
  // Only the first two entries fit before the manager's count byte.
  // Each additional seat must be selectable without modifying this list.
  const auto region = [](int i) { return manager + 0x30000 + i * 192; };
  word(manager + 608, region(0));
  word(manager + 612, region(1));
  base[manager + 616] = 2;
  facing_roster.session = 1;
  facing_roster.leaders = 0xffff;
  for (int i = 0; i < mp16::kSeats; ++i) {
    const auto controller = facing_roster.controllers[i];
    word(controller + layout.controller_tracker, region(i));
    word(region(i) + 36, controller + 32);
    word(region(i) + 96, std::bit_cast<uint32_t>(float(100 + i * 10)));
  }
  auto select = [&](int i) {
    facing_owner = facing_roster.controllers[i];
    facing_calls = 0;
    auto ctx = Registers(ai);
    face_tracker(ctx, base);
    CHECK(facing_calls == 1);
    CHECK(base[manager + 616] == 2 && LoadBE32(base + manager, 612) == region(1));
  };
  for (int i = 0; i < mp16::kSeats; ++i) {
    word(facing_subject + 128, std::bit_cast<uint32_t>(float(101 + i * 10)));
    select(i);
  }
  word(facing_subject + 128, std::bit_cast<uint32_t>(245.f));
  select(14);  // Equal distances favor the lower slot.
  facing_roster.leaders &= ~mp16::Bit(15);
  select(15);
  word(region(15) + 36, 0);
  select(13);
  word(kFacingLimit, std::bit_cast<uint32_t>(225.f));  // Strict range boundary.
  facing_calls = 0;
  auto outside = Registers(ai);
  face_tracker(outside, base);
  CHECK(!outside.r3.u32 && !facing_calls);
  // Use the native nearest-controller getter with a single member, but
  // vary its tracker ID. Poison every record beyond the remote bank.
  constexpr auto district = manager + 0x32000;
  word(kDensityManager, manager);
  word(manager + 260, district);
  word(kDensityMax, std::bit_cast<uint32_t>(1.f));
  word(kDensityScale, std::bit_cast<uint32_t>(0.125f));
  word(ai + kDensityOffset, std::bit_cast<uint32_t>(8.f));
  word(facing_subject + layout.controller_tracker, tracker);
  for (int i = 0; i < mp16::kSeats; ++i)
    word(district + 488 + 8 * i, i == 0 ? 0x00010001 : i == 1 ? 0x00020003 : 0x00070007);
  for (int i = 0; i < mp16::kSeats; ++i) {
    word(tracker + 20, i);
    auto ctx = Registers(ai);
    ai_density(ctx, base);
    CHECK(ctx.f1.f64 == (i ? 5.0 : 2.0));
    CHECK(LoadBE32(base + tracker, 20) == unsigned(i));
  }
  word(kDensityManager, 0);
  facing_roster = {};
  word(layout.network, 0);
  word(layout.streaming, 0);
  facing_base = nullptr;
}
