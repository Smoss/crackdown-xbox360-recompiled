#include <cstdint>
#include <cstring>

#include <rex/memory/mapped_ptr.h>

#include "achievements_input.h"
#include "cheat_menu_input.h"
#include "guest_hooks.h"
#include "mp16/input.h"
#include "mp16/menu_pad.h"

namespace crackdown {
namespace {

constexpr uint32_t kKeystrokeBytes = 8;
constexpr uint32_t kErrorEmpty = 0x10D2;
constexpr int kMostDroppedKeystrokes = 64;

// The cheat menu and the Guide share one gate, which stays shut until what was pressed in them is released.
bool OverlayHoldsInput() { return cheats::MenuInputOpen() || AchievementsHoldInput(); }

}  // namespace
}  // namespace crackdown

// The game's XInputGetKeystroke wrapper (user, flags, XINPUT_KEYSTROKE*). The frontend menus read keystrokes rather than
// the pad state, so while an overlay holds the controller every queued keystroke is taken and none reaches the game;
// otherwise presses made in the overlay would replay into the menu behind it once it closes.
void crackdown::hooks::FilterKeystroke(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!OverlayHoldsInput()) {
    const auto user = ctx.r3.u32, source = ctx.r4.u32, out = ctx.r5.u32;
    original(ctx, base);
    if (out && (source & 2) == 0 && ctx.r3.u32 == kErrorEmpty && (user == 0 || user == 255)) {
      if (auto key = mp16::menu_pad.Take()) {
        auto* p = rex::memory::GuestPtr<uint8_t*>(base, out);
        std::memset(p, 0, kKeystrokeBytes);
        p[0] = uint8_t(key >> 8);
        p[1] = uint8_t(key);
        p[5] = uint8_t(key >> 16);
        ctx.r3.u64 = 0;
      }
    }
    if (out && !ctx.r3.u32 && mp16::awaiting_respawn) {
      auto* p = rex::memory::GuestPtr<uint8_t*>(base, out);
      if (p[0] == 0x58 && p[1] == 0 && p[6] == 0 && !(p[5] & 2)) {
        std::memset(p, 0, kKeystrokeBytes);
        ctx.r3.u64 = kErrorEmpty;
      }
    }
    return;
  }
  const uint64_t user = ctx.r3.u64;
  const uint64_t flags = ctx.r4.u64;
  const uint64_t keystroke = ctx.r5.u64;
  for (int i = 0; i < kMostDroppedKeystrokes; ++i) {
    ctx.r3.u64 = user;
    ctx.r4.u64 = flags;
    ctx.r5.u64 = keystroke;
    original(ctx, base);
    if (ctx.r3.u32 != 0) break;
  }
  if (keystroke) std::memset(rex::memory::GuestPtr<uint8_t*>(base, uint32_t(keystroke)), 0, kKeystrokeBytes);
  ctx.r3.u64 = kErrorEmpty;
}
