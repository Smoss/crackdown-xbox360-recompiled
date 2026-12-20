#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>
#include <set>
#include "lockstep16/engine.h"

namespace crackdown::mp16 {
using Point = std::array<float, 3>;
inline float Distance(const Point& a, const Point& b) {
  return std::hypot(a[0]-b[0], a[1]-b[1], a[2]-b[2]);
}
inline bool Bounded(const Point& p, float limit = 32768.f) {
  return std::all_of(p.begin(), p.end(), [=](float x) { return std::abs(x) < limit; });
}

struct Car {
  uint32_t id = 0, type = 0;
  Point origin{};
  std::array<Point, 3> basis{};
  Point position{}, velocity{}, spin{};
  float health = 0;
  bool wreck = false;
  bool Valid() const {
    if (!id || !type || !Bounded(origin) || !Bounded(position) || !Bounded(velocity, 500) ||
        !Bounded(spin, 200) || !(std::abs(health) < 1.e7f)) return false;
    const auto& [a,b,c] = basis;
    Point cross{a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    for (auto& axis : basis) if (!(std::abs(Distance(axis, {})-1) < .005f)) return false;
    return Distance(cross,c) < .005f;
  }
  bool operator==(const Car&) const = default;
};
struct Blast {
  uint32_t id, frame, type, source;
  Point position;
  bool operator==(const Blast&) const = default;
};
// Both host and observers consume the same ordered batch. Repeated
// announcements tolerate packet loss without detonating a grenade twice.
struct BlastCursor {
  uint32_t last = 0;
  bool Accept(uint32_t id) {
    if (id <= last) return false;
    last = id;
    return true;
  }
};
struct WorldFrame {
  static constexpr uint8_t kType = 6;
  static constexpr size_t kCars = 12, kBlasts = 6;
  uint32_t frame = 0;
  // The TU6 manager sum belongs to this applied physics frame, not to
  // the render thread's next outgoing input tick.
  uint64_t checksum = 0;
  uint32_t counted = 0;
  std::vector<Car> cars;
  std::vector<Blast> blasts;
  bool operator==(const WorldFrame&) const = default;

  Bytes Encode(uint32_t epoch) const {
    if (cars.size() > kCars || blasts.size() > kBlasts) return {};
    Bytes out{kType, uint8_t(cars.size()), uint8_t(blasts.size())};
    auto put = [&](uint32_t n) {
      for (int i = 24; i >= 0; i -= 8) out.push_back(uint8_t(n >> i));
    };
    auto point = [&](const Point& v) { for (auto f : v) put(std::bit_cast<uint32_t>(f)); };
    put(epoch);
    put(frame);
    put(uint32_t(checksum >> 32));
    put(uint32_t(checksum));
    put(counted);
    for (auto& car : cars) {
      put(car.id);
      put(car.type);
      point(car.origin);
      for (auto& axis : car.basis) point(axis);
      point(car.position);
      point(car.velocity);
      point(car.spin);
      put(std::bit_cast<uint32_t>(car.health));
      out.push_back(car.wreck);
    }
    for (auto& blast : blasts) {
      put(blast.id);
      put(blast.frame);
      put(blast.type);
      put(blast.source);
      point(blast.position);
    }
    return out;
  }
  static std::optional<WorldFrame> Decode(int from, uint32_t epoch, const Bytes& b) {
    if (from != 1 || !epoch || b.size() < 23 || b[0] != kType || b[1] > kCars || b[2] > kBlasts ||
        b.size() != 23u + b[1]*97u + b[2]*28u) return {};
    size_t offset = 3;
    auto get = [&]() {
      uint32_t n = 0;
      for (int i = 0; i < 4; ++i) n = n*256 + b[offset++];
      return n;
    };
    auto point = [&](Point& p) { for (auto& f : p) f = std::bit_cast<float>(get()); };
    if (get() != epoch) return {};
    WorldFrame result;
    result.frame = get();
    result.checksum = uint64_t(get()) << 32;
    result.checksum |= get();
    result.counted = get();
    if (result.counted > 65536 || (!result.counted && result.checksum)) return {};
    std::set<uint32_t> ids;
    for (int i = 0; i < b[1]; ++i) {
      auto& car = result.cars.emplace_back();
      car.id = get();
      car.type = get();
      point(car.origin);
      for (auto& axis : car.basis) point(axis);
      point(car.position);
      point(car.velocity);
      point(car.spin);
      car.health = std::bit_cast<float>(get());
      if (b[offset] > 1 || !car.Valid() || !ids.insert(car.id).second) return {};
      car.wreck = b[offset++] != 0;
    }
    uint32_t last = 0;
    for (int i = 0; i < b[2]; ++i) {
      auto& blast = result.blasts.emplace_back();
      blast.id = get();
      blast.frame = get();
      blast.type = get();
      blast.source = get();
      point(blast.position);
      if (blast.id <= last || blast.type >= 16 || blast.source > 65535 ||
          result.frame - blast.frame > 120 || !Bounded(blast.position)) return {};
      last = blast.id;
    }
    return result;
  }
};
static_assert(23 + WorldFrame::kCars*97 + WorldFrame::kBlasts*28 <= 1400);

// Only value snapshots cross threads. The render thread owns transport.
// Retain future packets while slower clients complete their camera setup.
struct WorldChannel {
  std::mutex mutex;
  uint32_t epoch = 0;
  std::deque<Bytes> outgoing;
  std::deque<WorldCheck> checks;
  std::map<uint32_t, WorldFrame> incoming;
  std::atomic<int> test{0};
  std::atomic<uint32_t> verified{0}, mismatch{0}, leaders{0};
  void Reset(uint32_t session) {
    std::lock_guard lock(mutex);
    epoch = session;
    outgoing.clear();
    checks.clear();
    incoming.clear();
    test = 0;
    verified = mismatch = leaders = 0;
  }
  void Receive(int from, uint32_t session, const Bytes& data, uint32_t frame) {
    auto packet = WorldFrame::Decode(from, session, data);
    if (!packet || packet->frame > frame + 128 || packet->frame + 12 < frame) return;
    std::lock_guard lock(mutex);
    if (session == epoch) incoming.try_emplace(packet->frame, std::move(*packet));
  }
  bool Available(uint32_t frame) {
    std::lock_guard lock(mutex);
    return !incoming.empty() && incoming.rbegin()->first >= frame;
  }
  std::optional<WorldFrame> Take(uint32_t frame) {
    std::lock_guard lock(mutex);
    auto end = incoming.upper_bound(frame);
    if (end == incoming.begin()) return {};
    auto packet = std::move(std::prev(end)->second);
    incoming.erase(incoming.begin(), end);
    if (frame - packet.frame > 12) return {};
    return packet;
  }
};
inline WorldChannel world;
}  // namespace crackdown::mp16
