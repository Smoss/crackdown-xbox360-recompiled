#pragma once

#include <bit>
#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"

namespace guest_test {
constexpr auto world = kHeap + 0x900000, chassis = world + 256, motion = world + 512;
constexpr auto transform = world + 1024, sync_object = world + 2048;
constexpr uint32_t kSum = 0x8220001C;
inline unsigned locks, blasts, moved;
inline bool WorldVirtual(PPCContext& ctx, uint8_t* base, uint32_t target, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  if (target == layout.motion_transform) {
    CHECK(ctx.r3.u32 == motion && ctx.r4.u32 == transform);
    set_transform(ctx, base);
    return true;
  }
  if (target != kSum) return false;
  const auto object = ctx.r3.u32;
  CHECK(locks == 1 && base[object + 80] == 1);
  CHECK(object == sync_object || object == sync_object + 256);
  StoreBE64(base + object, 56, std::bit_cast<uint64_t>(object == sync_object ? 4.5 : -1.25));
  return true;
}
}  // namespace guest_test

REX_EXTERN(enter_sync) { ++guest_test::locks; }
REX_EXTERN(leave_sync) { CHECK(guest_test::locks == 1); --guest_test::locks; }
REX_EXTERN(init_quaternion) {}  // overwritten by the native matrix conversion
REX_EXTERN(notify_body) {
  CHECK(ctx.r3.u32 == guest_test::chassis);
  ++guest_test::moved;
}
REX_EXTERN(dispatch_blast) {
  using namespace crackdown;
  using namespace guest_test;
  CHECK(ctx.r3.u32 == world && ctx.r5.u32 == 7 && ctx.r6.u32 == 1);
  CHECK(!ctx.r7.u32 && !ctx.r8.u32);
  CHECK((LoadBE32(base + ctx.r1.u32, 84) & 65535) == 0xabcd);
  for (unsigned i = 0; i < 12; i += 4)
    CHECK(LoadBE32(base + ctx.r4.u32, 48 + i) == LoadBE32(base + transform, 48 + i));
  ++blasts;
}

namespace guest_test {
inline void CheckWorld(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  auto word = [&](uint32_t p, uint32_t x) { StoreBE32(base + p, 0, x); };
  auto number = [&](uint32_t p, float x) { word(p, std::bit_cast<uint32_t>(x)); };
  auto call = [&](auto fn, auto... args) {
    auto ctx = Registers(args...);
    fn(ctx, base);
  };
  // Havok's transform, linear and angular setters use guest vector loads.
  number(0x82000A90, 1.f);
  number(0x82000BAC, .5f);
  for (int i : {0, 20, 40}) number(transform + i, 1.f);
  number(transform + 48, 34.f);
  number(transform + 52, -6.f);
  number(transform + 56, 1.25f);
  word(chassis + 80, motion);
  word(motion, world);
  word(world + 80, layout.motion_transform);
  call(move_body, chassis, transform);
  CHECK(moved == 1);
  for (unsigned i = 0; i < 64; i += 4)
    CHECK(LoadBE32(base + motion, 16 + i) == LoadBE32(base + transform, i));
  call(set_linear, motion, transform + 48);
  call(set_angular, motion, transform + 16);
  for (unsigned i = 0; i < 16; i += 4) {
    CHECK(LoadBE32(base + motion, 208 + i) == LoadBE32(base + transform, 48 + i));
    CHECK(LoadBE32(base + motion, 224 + i) == LoadBE32(base + transform, 16 + i));
  }
  call(point_blast, world, transform + 48, 7, 0xabcd);
  CHECK(blasts == 1);

  // Two contributing sync objects and one skipped entry. The manager
  // must restore each object's flags and release its critical section.
  constexpr auto list = world + 4096;
  word(world + 16, list);
  word(world + 20, list + 12);
  word(world + 12, kSum);
  for (int i = 0; i < 3; ++i) {
    const auto entry = list + 128 + 4*i, object = sync_object + 128*i;
    word(list + 4*i, entry);
    word(entry, object);
    word(object, world);
    base[object + 77] = i != 1;
  }
  base[layout.sync_enabled] = 1;
  call(sum_world, world);
  base[layout.sync_enabled] = 0;
  CHECK(!locks && LoadBE32(base + world, 64) == 2 && LoadBE32(base + world, 68) == 1);
  CHECK(LoadBE64(base + world, 56) == std::bit_cast<uint64_t>(3.25));
  CHECK(!base[sync_object + 80] && !base[sync_object + 256 + 80]);
}
}  // namespace guest_test
