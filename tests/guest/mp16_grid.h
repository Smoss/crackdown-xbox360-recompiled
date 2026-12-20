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
