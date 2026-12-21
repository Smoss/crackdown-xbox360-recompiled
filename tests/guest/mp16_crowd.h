#pragma once

#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"
#include "mp16/ai.h"

// Exercise the register handoff from each generated hook to the native
// crowd manager. Supply a deterministic pair in place of the live roster.
namespace guest_test {
constexpr auto crowd = kHeap + 0xE00000, crowd_host = crowd + 4096;
constexpr auto crowd_peer = crowd_host + 8192, crowd_member = crowd + 2048;
constexpr uint32_t crowd_virtual = 0x82200030;
inline bool second_region;
inline unsigned published;

inline bool CrowdVirtual(PPCContext& ctx, uint32_t target) {
  if (target != crowd_virtual) return false;
  const auto controller = published++ ? crowd_peer : crowd_host;
  CHECK(ctx.r4.u32 == controller + 32);
  ctx.r3.u64 = controller + 128;
  return true;
}

inline void CheckCrowdIndex(uint8_t* base) {
  using namespace crackdown;
  constexpr uint32_t index = kHeap + 0xE10000, points = index + 256, data = index + 512;
  constexpr uint32_t sorted = index + 0x6000, ranks = index + 0x9000, point = index + 64;
  constexpr uint32_t out = index + 80, original = index + 0xc000, count = 1024;
  auto word = [&](uint32_t addr, uint32_t value) { StoreBE32(base + addr, 0, value); };
  word(index + 4, points);
  word(index + 8, count);
  word(index + 12, sorted);
  word(index + 16, ranks);
  word(index + 20, original);
  word(original, 0xdeadbeef);
  word(points + 12, count);
  word(points + 20, count);
  word(points + 24, data);
  for (unsigned i = 0; i < count; ++i) {
    word(data + 20*i, i);
    for (unsigned axis = 0; axis < 3; ++axis) {
      word(data + 20*i + 4 + axis*4, std::bit_cast<uint32_t>(float(i)));
      word(sorted + 4*(axis*count + i), i);
      word(ranks + 4*(axis*count + i), i);
    }
  }
  // A second query runs before the first caller has filtered its results.
  auto query = [&](uint32_t dst, float center, float radius) {
    auto copy = mp16::PrivateCrowdIndex(base, index, [&](uint32_t bytes) {
      CHECK(bytes == 24 + 4*count);
      word(dst + bytes, 0xabcd);
      return dst;
    });
    CHECK(copy == dst);
    for (unsigned axis = 0; axis < 3; ++axis)
      word(point + axis*4, std::bit_cast<uint32_t>(center));
    auto ctx = Registers(copy, point, 0, out);
    ctx.f1.f64 = radius;
    spatial_query(ctx, base);
    CHECK(LoadBE32(base + out, 0) == copy + 24);
    CHECK(LoadBE32(base + copy, 24 + 4*count) == 0xabcd);
    return ctx.r3.u32;
  };
  constexpr auto first = original + 8192, second = first + 8192;
  CHECK(query(first, 512.f, 1024.f) == count);
  CHECK(query(second, 800.f, 1.5f) == 3);
  for (unsigned i = 0; i < count; ++i) CHECK(LoadBE32(base + first, 24 + 4*i) == i);
  for (unsigned i = 0; i < 3; ++i) CHECK(LoadBE32(base + second, 24 + 4*i) == 799 + i);
  CHECK(LoadBE32(base + original, 0) == 0xdeadbeef);
  CHECK(!mp16::PrivateCrowdIndex(base, index, [](uint32_t) { return 0u; }));
  for (auto n : {0u, UINT32_MAX}) {
    word(index + 8, n);
    CHECK(!mp16::PrivateCrowdIndex(base, index, [](uint32_t) { CHECK(false); return 0u; }));
  }
}

constexpr uint32_t city_grid = kHeap + 0xE30000, city_cell = city_grid + 2048;
inline void CheckCrowd(uint8_t* base, const crackdown::GuestLayout& layout) {
  CheckCrowdIndex(base);
  using namespace crackdown;
  auto word = [&](auto address, auto value) { StoreBE32(base + address, 0, value); };
  constexpr auto link = city_cell + 128, mask = link + 32;
  word(city_grid + 1396, link);
  word(link + 4, link + 8);
  auto insert = Registers(city_grid, 123, 8, mask);
  grid_insert(insert, base);
  CHECK(LoadBE32(base + city_grid, 1396) == link + 8);
  CHECK(LoadBE32(base + city_cell, kCellHead) == link);
  CHECK(base[city_cell + kCellCount] == 0 && base[city_cell + kCellCount + 1] == 1);
  CHECK(LoadBE32(base + link, 0) == 123 && base[mask + 1] == 8);
  word(layout.network, crowd);
  word(crowd + 1048, crowd_member);
  word(crowd_member + layout.member_controller, crowd_host);
  word(crowd_member + 512 + layout.member_controller, crowd_peer);
  for (auto player : {crowd_host, crowd_peer}) {
    word(player + 32, player + 64);
    word(player + 64 + 12, crowd_virtual);
    word(player + layout.controller_tracker, player + 256);
    word(player + 128, std::bit_cast<uint32_t>(player == crowd_host ? 10.f : 20.f));
    word(player + 256 + 96, std::bit_cast<uint32_t>(player == crowd_host ? 11.f : 21.f));
  }
  for (bool split : {false, true, false}) {
    second_region = split;
    published = 0;
    auto ctx = Registers(0);
    publish_crowd(ctx, base);
    CHECK(published == (split ? 2u : 1u));
    CHECK(LoadBE32(base + kCrowdCount, 0) == published);
    for (unsigned i = 0; i < 2 * published; ++i) {
      auto player = i < 2 ? crowd_host : crowd_peer;
      CHECK(LoadBE32(base + kCrowdCount, 8 + 16 * i) ==
            LoadBE32(base + player, i % 2 ? 256 + 96 : 128));
    }
  }
  word(layout.network, 0);
}
}  // namespace guest_test

REX_EXTERN(grid_cell) {
  CHECK(ctx.r3.u32 == guest_test::city_grid);
  ctx.r3.u64 = guest_test::city_cell;
}

void crackdown_mp16_crowd_member(PPCRegister& member) {
  CHECK(!member.u32);
  if (guest_test::second_region) member.u64 = guest_test::crowd_member + 512;
}
void crackdown_mp16_crowd_primary(PPCRegister& player) { player.u64 = guest_test::crowd_host; }
void crackdown_mp16_crowd_single(PPCRegister& player) { player.u64 = guest_test::crowd_host; }
void crackdown_mp16_crowd_controller(PPCRegister& player) { player.u64 = guest_test::crowd_peer; }
