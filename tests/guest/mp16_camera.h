#pragma once

#include "check.h"
#include "guest/guest_world.h"
#include "mp16/local_view.h"
#include "mp16/players.h"

// Camera animation, effects and observer registration are outside
// this fixture. The guest owns camera allocation from the free list,
// controller association, active flags and the current view pointer.
REX_EXTERN(reset_camera) {}
REX_EXTERN(camera_effects) {}
REX_EXTERN(register_local) {}
REX_EXTERN(notify_local) {}

namespace guest_test {
inline uint32_t pending_camera_node;
inline void AllocateCameraNode(PPCContext& ctx) {
  CHECK(ctx.r3.u32 == 12 && pending_camera_node);
  ctx.r3.u64 = pending_camera_node;
  pending_camera_node = 0;
}
constexpr uint32_t kCameraTarget = 0x82200010, kCameraFollow = 0x82200014;
inline bool CameraVirtual(PPCContext& ctx, uint32_t target) {
  if (target == kCameraTarget) {
    ctx.r3.u64 = ctx.r3.u32 + 272;
    return true;
  }
  return target == kCameraFollow;
}

inline void CheckLocalViews(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  using namespace crackdown::mp16;
  constexpr auto manager = kHeap + 0x600000, head = manager + 1024;
  constexpr auto character = manager + 2048, vt = manager + 4096;
  auto node = [](int i) { return head + 16 * (1 + i); };
  auto camera = [](int i) { return manager + 8192 * (1 + i); };
  auto owner = [](int i) { return manager + 8192 * (1 + kSeats + i); };
  auto word = [&](auto address, auto value) { StoreBE32(base + address, 0, value); };
  auto invoke = [&](auto fn, auto... args) {
    auto ctx = Registers(args...);
    fn(ctx, base);
    return ctx.r3.u32;
  };
  word(layout.camera_manager, manager);
  word(manager + 260, head);
  word(head, head);
  word(head + 4, head);
  word(character, vt);
  word(vt + 336, kCameraTarget);
  word(vt + 172, kCameraFollow);
  for (int i = 0; i < kSeats; ++i) {
    pending_camera_node = node(i);
    word(manager + 512, camera(i));
    invoke(link_camera, manager + 256, head, manager + 512);
    CHECK(!pending_camera_node);
    CHECK(LoadBE32(base + manager, 264) == 1u + i);
    CHECK(LoadBE32(base + head, 4) == node(i));
    CHECK(LoadBE32(base + node(i), 8) == camera(i));
    word(camera(i), vt);
    base[camera(i) + layout.camera_player_flag] = 1;
    word(owner(i) + 292, character + 32);
    word(owner(i) + layout.controller_tracker, 0x1000 + i);
  }
  for (int i = 0; i < kSeats; ++i) {
    invoke(attach_camera, manager + 512, manager, owner(i), i == 0);
    CHECK(LoadBE32(base + owner(i), layout.controller_camera) == camera(i));
    CHECK(LoadBE32(base + camera(i), layout.camera_controller) == owner(i));
    CHECK(LoadBE32(base + manager, 272) == camera(0));
  }
  // Exhaustion must leave all prior links intact.
  constexpr auto spare = manager + 0x50000;
  invoke(attach_camera, manager + 512, manager, spare, 0);
  CHECK(!LoadBE32(base + spare, layout.controller_camera));
  word(layout.player_controller, owner(0));
  base[owner(0) + layout.controller_input_enabled] = 1;
  for (int i = 1; i < kSeats; ++i) {
    const int selected = (5 * i) % kSeats;
    SelectLocalView(base, layout, owner(0), owner(selected), manager,
                    [&](auto p) { invoke(local_controller, p); },
                    [&](auto p) { invoke(select_camera, p); });
    CHECK(LoadBE32(base + layout.player_controller, 0) == owner(selected));
    CHECK(LoadBE32(base + layout.remote, 0) == owner(0));
    CHECK(LoadBE32(base + manager, 272) == camera(selected));
    CHECK(base[owner(selected) + layout.controller_input_enabled] == 1);
    CHECK(base[owner(0) + layout.controller_input_enabled] == 1);
    for (int j = 0; j < kSeats; ++j) {
      CHECK(LoadBE32(base + camera(j), layout.camera_active) == (j == selected ? 3u : 0u));
      CHECK(LoadBE32(base + owner(j), layout.controller_tracker) == 0x1000u + j);
    }
  }
  word(layout.camera_manager, 0);
  word(layout.player_controller, 0);
  word(layout.remote, 0);
}
}  // namespace guest_test
