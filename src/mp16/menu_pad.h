#pragma once

#include "lockstep16/engine.h"
#include <atomic>
#include <chrono>
#include <cstdint>

namespace crackdown::mp16 {
// One local controller per isolated window. The MP16 panel is the only
// producer. Short presses are latched across guest polls and expire on load.
class MenuPad {
 public:
  enum Motion : uint32_t { Forward = 1, Reverse = 2, Left = 4, Right = 8, Accelerate = 16, Brake = 32, PanLeft = 64, PanRight = 128, TiltUp = 256, TiltDown = 512 };
  // The upper half carries optional stick travel for scripted driving.
  // Panel buttons leave it zero for a full deflection.
  static uint16_t Stick(uint32_t motion) {
    const uint16_t travel = motion >> 16 ? uint16_t(motion >> 16) : 32767;
    return motion & Left ? uint16_t(-travel) : travel;
  }
  // TU6 8245F728 registers Map and the five Keys menu actions.
  static void ApplyKeys(Pad& pad, uint16_t buttons) {
    if (buttons & 32) pad[59] = 1;
    for (unsigned i = 0; i < 4; ++i)
      if (buttons & (1u << i)) pad[73 + i] = 1;
    if (buttons & 32768) pad[77] = 1;
  }
  // Exercise the native TU6 menu through ordinary lockstep actions.
  static uint16_t KeysXpButtons(unsigned tick, int slot) {
    if (slot != 4 || tick < 240 || tick >= 300 || tick % 15 >= 4) return 0;
    constexpr uint16_t actions[] = {32, 2, 32768, 32};
    return actions[(tick - 240) / 15];
  }
  // Seat three revisits Keys after the other player's smoke sequence.
  // Raise Firearms four times and enable Infinite Ammo for long patrols.
  static uint16_t PatrolButtons(unsigned tick, int slot) {
    if (slot != 3 || tick < 2070 || tick >= 2310 || tick % 15 >= 4) return 0;
    const unsigned step = (tick - 2070) / 15;
    if (step == 0 || step == 15) return 32;
    if ((step >= 7 && step <= 10) || step == 14) return 32768;
    return 2;
  }
  static uint16_t KeysSmokeButtons(unsigned tick, int slot, int seats, bool damage = false) {
    // Repeat the same menu action under fire to turn God Mode back off.
    if (damage && slot == 3 && tick >= 1200) tick -= 1080;
    if (tick < 120 || (tick - 120) % 15 >= 4) return 0;
    const unsigned step = (tick - 120) / 15;
    if (slot == 3) return step == 0 || step == 2 ? 32 : step == 1 ? 32768 : 0;
    if (slot != seats || step > 24) return 0;
    if (step == 0 || step == 24) return 32;
    // Fast Skill Development, Agency Supercar, Explosive Barrel.
    return step == 2 || step == 15 || step == 23 ? 32768 : 2;
  }
  void Move(uint32_t motion, int duration) {
    motion_ = motion;
    motion_until_ = Now() + duration;
  }
  uint32_t Moving() const { return motion_until_ && Now() < motion_until_ ? motion_.load() : 0; }
  static int64_t Now() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
  }
  void Press(uint16_t key, uint16_t buttons) {
    buttons_ = buttons;
    until_ = Now() + 160;
    stroke_ = key | 0x10000u;
  }
  uint16_t Buttons() const { return until_ && Now() < until_ ? buttons_.load() : 0; }
  uint32_t Take() {
    auto value = stroke_.load();
    if (!value) return 0;
    const auto left = until_.load() - Now();
    if (left > 0 && value >> 16 == 2) return 0;
    const auto next = left > 0 ? (value & 0xffffu) | 0x20000u : 0u;
    return stroke_.compare_exchange_strong(value, next) && left > -500 ? value : 0;
  }
 private:
  std::atomic<int64_t> motion_until_{0};
  std::atomic<uint32_t> motion_{0};
  std::atomic<uint16_t> buttons_{0};
  std::atomic<int64_t> until_{0};
  std::atomic<uint32_t> stroke_{0};
};
inline MenuPad menu_pad;
}  // namespace crackdown::mp16
