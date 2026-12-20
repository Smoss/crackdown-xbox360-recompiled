#pragma once

#include "be_bytes.h"
#include "guest_layout.h"

namespace crackdown::mp16 {
// Native spectator switching disables input and streaming on the old
// owner. Keep every controller live while selecting this seat's view.
template<class SelectPlayer, class SelectCamera>
void SelectLocalView(uint8_t* base, const GuestLayout& layout, uint32_t host,
                     uint32_t owner, uint32_t cameras, SelectPlayer player, SelectCamera camera) {
  base[owner + layout.controller_input_enabled] = 1;
  StoreBE32(base + layout.remote, 0, host);
  player(owner);
  camera(cameras);
}
}  // namespace crackdown::mp16
