#pragma once

#include <optional>
#include "mp16/world.h"

namespace crackdown::mp16 {

// TU6 8227E9B8 mirrors the world X axis when filling the X3DAudio emitter.
// Compare against the listener in that same space. Keep unknown positions audible.
inline std::optional<float> WaveDistance(Point source, const Point& listener) {
  if (source == Point{} || listener == Point{} || !Bounded(source) || !Bounded(listener)) return {};
  source[0] = -source[0];
  return Distance(source, listener);
}

inline bool DisposableWave(unsigned behavior, unsigned loop, unsigned spatial_mode) {
  return (behavior == 1 || behavior == 3) && !loop && spatial_mode == 0;
}

}  // namespace crackdown::mp16
