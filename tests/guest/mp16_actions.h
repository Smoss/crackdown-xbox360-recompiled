#pragma once

#include "guest/guest_world.h"
#include "guest_layout.h"
#include "mp16/players.h"
#include "check.h"

namespace guest_test {
inline constexpr auto action_entry = kHeap + 0xC00000, action_source = action_entry + 256;
inline bool testing_action;
inline uint32_t action_bytes;

inline void AllocateAction(PPCContext& ctx) {
  CHECK(testing_action && !action_bytes);
  action_bytes = ctx.r3.u32;
  ctx.r3.u64 = action_source;
}

inline void CheckActions(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  using namespace crackdown::mp16;
  InputPool pool;
  CHECK(pool.Bind(action_entry + 4096));
  unsigned seen = 0;
  for (unsigned type = 1; type <= 14; ++type) {
    StoreBE32(base + action_entry, 12, 0);
    auto ctx = Registers(action_entry, 0, 5, 6, 7);
    ctx.r8.u64 = type;
    ctx.f1.f64 = 3;
    action_bytes = 0;
    testing_action = true;
    make_action(ctx, base);
    testing_action = false;
    CHECK(LoadBE32(base + action_entry, 12) == action_source);
    const auto kind = (LoadBE32(base + action_source, 0) - layout.action_vtable) / 32;
    CHECK(kind < 12);
    if (kind >= 12) continue;
    seen |= 1u << kind;
    const auto readable = [](uint32_t addr, uint32_t size) {
      return (addr == action_entry && size == 24) ||
             (addr == action_source && size <= action_bytes);
    };
    base[action_source + action_bytes - 1] = 0x5a;
    for (int mode : {0, 1}) {
      CHECK(pool.CloneAction(base, action_entry, layout.action_vtable, mode, 79, readable));
      for (int s = 1; s <= kSeats; ++s) {
        const auto handler = pool.Handler(s, mode, 79);
        CHECK(LoadBE32(base + pool.At(s).state[mode], 79 * 24 + 12) == handler);
        CHECK(std::equal(base + action_source, base + action_source + action_bytes, base + handler));
        base[handler + 88] = uint8_t(s + mode * kSeats);
      }
    }
    for (int mode : {0, 1})
      for (int s = 1; s <= kSeats; ++s)
        CHECK(base[pool.Handler(s, mode, 79) + 88] == s + mode * kSeats);
    CHECK(!base[action_source + 88]);
    CHECK(!pool.CloneAction(base, action_entry, layout.action_vtable + 1, 0, 0, readable));
  }
  CHECK(seen == 0xfff);
}
}  // namespace guest_test
