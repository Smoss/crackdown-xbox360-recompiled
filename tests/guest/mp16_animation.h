#pragma once

#include "guest/guest_world.h"
#include "guest_layout.h"
#include "check.h"

namespace {
constexpr uint32_t animation_agent = guest_test::kHeap + 0x790000, animation_table = animation_agent + 8192;
constexpr uint32_t animation_system = animation_agent + 12288, render_object = animation_agent + 16384;
constexpr uint32_t animation_lookup = 0x82200100, animation_kind = 0x82200104;
constexpr uint32_t animation_attach = 0x82200108, animation_finish = 0x8220010C;
unsigned animation_step;
const crackdown::GuestLayout* animation_layout;
}  // namespace

REX_EXTERN(reset_animation_state) {
  CHECK(ctx.r3.u32 == animation_agent + animation_layout->character_animation - 192 && ++animation_step == 1);
}

REX_EXTERN(select_animation_map) {
  CHECK(ctx.r3.u32 == animation_agent + animation_layout->character_animation && ctx.r4.u32 == animation_agent + 18000 && ++animation_step == 3);
  crackdown::StoreBE32(base + ctx.r3.u32, animation_layout->character_animation_map - animation_layout->character_animation, ctx.r4.u32);
}

static void CheckAgentAnimation(uint8_t* base, const crackdown::GuestLayout& layout) {
  animation_layout = &layout;
  crackdown::StoreBE32(base + layout.animation_manager, 0, animation_system);
  crackdown::StoreBE32(base + animation_system, 408 + 4 * 2, animation_agent + 19000);
  crackdown::StoreBE32(base + animation_agent, 0, animation_table);
  crackdown::StoreBE32(base + animation_agent, 368, render_object);
  crackdown::StoreBE32(base + animation_agent, animation_layout->character_animation, animation_table + 2048);
  crackdown::StoreBE32(base + animation_table, kAnimationLookupSlot, animation_lookup);
  crackdown::StoreBE32(base + animation_table, kAnimationKindSlot, animation_kind);
  crackdown::StoreBE32(base + animation_table, 2048 + 12, animation_attach);
  crackdown::StoreBE32(base + animation_table, 444, animation_finish);
  auto ctx = guest_test::Registers(animation_agent);
  bind_agent_animation(ctx, base);
  CHECK(ctx.r3.u32 == 1 && animation_step == 6);
  CHECK(crackdown::LoadBE32(base + animation_agent, animation_layout->character_animation_map) == animation_agent + 18000);
  CHECK(crackdown::LoadBE32(base + animation_agent, animation_layout->character_animation_map + 4) == animation_agent + 19000);
  crackdown::StoreBE32(base + layout.animation_manager, 0, 0);
}

static bool AnimationVirtual(PPCContext& ctx, uint8_t* base, uint32_t target) {
  if (target == animation_lookup) {
    CHECK(ctx.r3.u32 == animation_agent && ++animation_step == 2);
    ctx.r3.u64 = animation_agent + 18000;
    return true;
  }
  if (target == animation_kind) {
    CHECK(ctx.r3.u32 == animation_agent && ++animation_step == 4);
    ctx.r3.u64 = 2;
    return true;
  }
  if (target == animation_attach) {
    CHECK(ctx.r3.u32 == animation_agent + animation_layout->character_animation && ctx.r4.u32 == render_object && ++animation_step == 5);
    CHECK(crackdown::LoadBE32(base + animation_agent, animation_layout->character_animation_map + 4) == animation_agent + 19000);
    return true;
  }
  if (target == animation_finish) {
    CHECK(ctx.r3.u32 == animation_agent && ++animation_step == 6);
    return true;
  }
  return false;
}
