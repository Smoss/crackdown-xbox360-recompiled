#pragma once

#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"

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

inline void CheckCrowd(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  auto word = [&](auto address, auto value) { StoreBE32(base + address, 0, value); };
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

void crackdown_mp16_crowd_member(PPCRegister& member) {
  CHECK(!member.u32);
  if (guest_test::second_region) member.u64 = guest_test::crowd_member + 512;
}
void crackdown_mp16_crowd_primary(PPCRegister& player) { player.u64 = guest_test::crowd_host; }
void crackdown_mp16_crowd_single(PPCRegister& player) { player.u64 = guest_test::crowd_host; }
void crackdown_mp16_crowd_controller(PPCRegister& player) { player.u64 = guest_test::crowd_peer; }
