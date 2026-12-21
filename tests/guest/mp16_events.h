#pragma once

#include "check.h"
#include "guest/guest_world.h"
#include "mp16/member_events.h"

namespace guest_test {
// Use a separate pair of records so the private binder cannot repair
// the native state it is being compared with.
inline void CheckPrivateEvents(uint8_t* base, const crackdown::GuestLayout& layout,
                               uint32_t controller, uint32_t member, uint32_t table, uint32_t shared) {
  using namespace crackdown;
  constexpr uint32_t test_controller = kHeap + 0x7E0000, test_member = test_controller + 8192;
  StoreBE32(base + test_controller, layout.controller_member, 0);
  StoreBE32(base + test_member, layout.member_controller, 0);
  StoreBE32(base + test_controller, layout.controller_bank, 0);
  base[test_controller + layout.controller_bank + 4] = 1;
  unsigned observed = 0;
  mp16::BindRemoteEvents(base, layout, test_controller, test_member,
      [&](uint32_t key, uint32_t listener) {
        const auto head = LoadBE32(base + table, 40);
        auto node = LoadBE32(base + head, 4);
        while (node != head && LoadBE32(base + node, 12) != key)
          node = LoadBE32(base + node, key < LoadBE32(base + node, 12) ? 0 : 8);
        if (key != 25) listener = controller + (listener - test_controller);
        CHECK(node != head && LoadBE32(base + node, 16) == listener);
        ++observed;
      }, [shared] { return shared; });
  CHECK(observed == LoadBE32(base + table, 44));
  CHECK(LoadBE32(base + test_member, layout.member_controller) == test_controller);
  CHECK(LoadBE32(base + test_controller, layout.controller_member) == test_member);
  CHECK(LoadBE32(base + member, layout.member_controller) == controller);
  CHECK(LoadBE32(base + controller, layout.controller_member) == member);
  CHECK(LoadBE32(base + test_controller, layout.controller_bank) == LoadBE32(base + controller, layout.controller_bank));
  CHECK(base[test_controller + layout.controller_bank + 4] == base[controller + layout.controller_bank + 4]);
}
}  // namespace guest_test
