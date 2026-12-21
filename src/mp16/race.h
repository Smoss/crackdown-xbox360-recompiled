#pragma once

#include <optional>
#include "mp16/presence.h"
#include "mp16/world.h"

namespace crackdown::mp16 {
struct Course {
  bool rooftop = false;
  std::vector<Point> gates;
  bool Ready() const { return gates.size() >= 2 && gates.size() <= 255; }
};

// TU6 chassis forward is the third Havok basis vector. Positive
// bearings are left of the car, regardless of the local camera yaw.
inline std::optional<float> GateBearing(const Car& car, const Point& gate) {
  const auto& front = car.basis[2];
  const auto dx = gate[0] - car.position[0], dz = gate[2] - car.position[2];
  if (car.wreck || std::hypot(front[0], front[2]) < .1f || std::hypot(dx, dz) < .1f)
    return std::nullopt;
  return std::atan2(front[2]*dx - front[0]*dz, front[0]*dx + front[2]*dz);
}

struct RaceState16 {
  RaceBoard board{};
  std::array<uint32_t, kSeats> finish{};
  void Advance(uint8_t id, const Course& route, uint32_t tick, uint16_t mask,
               const std::array<Pose, kSeats>& racers) {
    if (!id || !route.Ready()) {
      *this = {};
      return;
    }
    if (board.course != id) {
      *this = {};
      board.course = id;
    }
    board.order.fill(0);
    std::array<float, kSeats> distance{};
    int count = 0;
    for (int i = 0; i < kSeats; ++i) {
      auto& step = board.progress[i];
      if (!(mask & Bit(i + 1))) {
        step = 0;
        finish[i] = 0;
        continue;
      }
      board.order[count++] = uint8_t(i + 1);
      if (step >= route.gates.size()) continue;
      const auto& p = racers[i];
      distance[i] = std::numeric_limits<float>::max();
      if (!p.Valid() || !p.health || p.driving == route.rooftop) continue;
      const Point here{p.x, p.y, p.z};
      distance[i] = Distance(here, route.gates[step]);
      if (distance[i] <= (route.rooftop ? 4.f : 9.f)) {
        if (++step == route.gates.size()) finish[i] = tick;
        else distance[i] = Distance(here, route.gates[step]);
      }
    }
    std::sort(board.order.begin(), board.order.begin() + count, [&](int a, int b) {
      --a;
      --b;
      if (board.progress[a] != board.progress[b]) return board.progress[a] > board.progress[b];
      if (finish[a] != finish[b]) return finish[a] < finish[b];
      if (board.progress[a] < route.gates.size() && distance[a] != distance[b]) return distance[a] < distance[b];
      return a < b;
    });
  }
};

// The guest copies TU6 checkpoint positions during script registration.
// The render thread sends only the host's standings, never guest pointers.
inline struct Races {
  std::mutex mutex;
  std::array<Course, 36> courses{};
  uint32_t session = 0;
  uint8_t requested = 0;
  RaceState16 host{};
  RaceBoard shown{};
  Pose local{};
  std::optional<float> bearing;
} races;
}  // namespace crackdown::mp16
