#pragma once

#include <imgui.h>

namespace crackdown::mp16 {
// TU6 seats are one-based. Keep the number readable without relying on hue.
inline ImU32 SlotColor(int slot) {
  static constexpr ImU32 colors[] = {
      IM_COL32(130,240,255,255), IM_COL32(255,185,90,255), IM_COL32(159,247,132,255), IM_COL32(255,146,203,255),
      IM_COL32(196,166,255,255), IM_COL32(255,245,125,255), IM_COL32(98,229,186,255), IM_COL32(255,139,126,255),
      IM_COL32(151,191,255,255), IM_COL32(223,255,153,255), IM_COL32(247,162,255,255), IM_COL32(255,214,168,255),
      IM_COL32(127,255,226,255), IM_COL32(239,211,255,255), IM_COL32(255,187,189,255), IM_COL32(238,244,255,255)};
  return slot >= 1 && slot <= 16 ? colors[slot - 1] : IM_COL32_WHITE;
}
}  // namespace crackdown::mp16
