#pragma once

#include "be_bytes.h"
#include "guest_layout.h"

namespace crackdown::mp16 {
// Both native binders index the remote map with bank 1. Give each extra
// controller its own map while retaining the build's listener offsets.
// Only TU6 registers the extra remote listener for event 25.
template<class Insert, class Shared>
void BindRemoteEvents(uint8_t* base, const GuestLayout& layout, uint32_t controller,
                      uint32_t member, Insert insert, Shared shared) {
  StoreBE32(base + controller, layout.controller_member, member);
  StoreBE32(base + member, layout.member_controller, controller);
  StoreBE32(base + controller, layout.controller_bank, 1);
  base[controller + layout.controller_bank + 4] = 0;
  insert(3, controller + layout.controller_skills);
  insert(16, controller + layout.controller_event16);
  if (auto listener = shared()) insert(25, listener);
}
}  // namespace crackdown::mp16
