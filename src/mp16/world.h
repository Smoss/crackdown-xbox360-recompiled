#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>
#include <map>
#include <limits>
#include <set>
#include <tuple>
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

// At a checkpoint there is no preceding trajectory to smooth. Even a
// parked chassis can be several centimetres off after streaming back in.
inline bool NeedsMotionUpdate(const Car& goal, const Car& local, bool restoring) {
  if (restoring)
    return goal.position != local.position || goal.velocity != local.velocity ||
           goal.spin != local.spin || goal.basis != local.basis;
  if (Distance(goal.position, local.position) > .075f ||
      Distance(goal.velocity, local.velocity) > .5f || Distance(goal.spin, local.spin) > .15f)
    return true;
  for (int i = 0; i < 3; ++i)
    if (Distance(goal.basis[i], local.basis[i]) > .02f) return true;
  return false;
}

// Moving vehicles have separate simulation and presentation poses.
// Only settled, intact cars can use the chassis as their game pose.
inline bool BothParked(const Car& goal, const Car& local) {
  return !goal.wreck && !local.wreck && goal.velocity == Point{} && goal.spin == Point{} &&
         local.velocity == Point{} && local.spin == Point{};
}

inline bool CanCorrectSleepingPose(const Car& goal, const Car& local) {
  if (goal.type != local.type || !BothParked(goal, local) ||
      Distance(goal.origin, local.origin) > .5f || Distance(goal.position, local.position) > .001f)
    return false;
  for (int i = 0; i < 3; ++i)
    if (Distance(goal.basis[i], local.basis[i]) > .0001f) return false;
  return true;
}

inline bool CanPreloadParked(const Car& goal, const Car& local) {
  return goal.type == local.type && BothParked(goal, local) &&
         Distance(goal.origin, local.origin) <= .5f && Distance(goal.position, local.position) <= .5f;
}

// Multiple cars can enter through the same lane before either makes
// the replication budget. Compare live positions for equal origins,
// then use creation order so guest heap addresses never decide a tie.
inline bool PreferTrafficMatch(const Car& host, const Car& candidate, const Car& current) {
  const auto rank = [&](const Car& local) {
    return std::tuple{Distance(host.position, local.position), local.id != host.id, local.id};
  };
  return rank(candidate) < rank(current);
}

struct Blast {
  uint32_t id, frame, type, source;
  Point position;
  // Two TU6 entity arguments. Only stable seat references cross machines.
  uint8_t object = 0, instigator = 0;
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
      if (blast.source > 65535 || blast.object > 2 * kSeats || blast.instigator > 2 * kSeats) return {};
      put(blast.source | (uint32_t(blast.object) << 16) | (uint32_t(blast.instigator) << 24));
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
      const auto refs = get();
      blast.source = refs & 65535;
      blast.object = uint8_t(refs >> 16);
      blast.instigator = uint8_t(refs >> 24);
      point(blast.position);
      if (blast.id <= last || blast.type >= 16 || blast.object > 2 * kSeats || blast.instigator > 2 * kSeats ||
          result.frame - blast.frame > 120 || !Bounded(blast.position)) return {};
      last = blast.id;
    }
    return result;
  }
};
static_assert(23 + WorldFrame::kCars*97 + WorldFrame::kBlasts*28 <= 1400);

// TU6 checkpoint supplement. The live world packet stays unchanged.
// Only the four-wheel garage class has a verified layout here.
struct ParkedCar {
  static constexpr uint32_t type = 0xbd790;
  float stream_priority = 0;
  Point forward{}, previous{};
  std::array<float, 32> wheel_history{};
  std::optional<std::array<float, 4>> suspension;
  bool operator==(const ParkedCar&) const = default;

  bool CanRestoreSuspension(const std::array<float, 4>& current) const {
    if (!suspension) return false;
    for (size_t i = 0; i < current.size(); ++i)
      if (!(std::abs((*suspension)[i] - current[i]) < .01f)) return false;
    return true;
  }

  bool Valid() const {
    if (suspension && !std::all_of(suspension->begin(), suspension->end(),
                                [](float x) { return x >= 0.f && x < 2.f; })) return false;
    return std::abs(stream_priority) <= 1.f && Bounded(forward, 1.01f) && Bounded(previous, 1.01f) &&
           std::all_of(wheel_history.begin(), wheel_history.end(),
                       [](float x) { return std::abs(x) < 32768.f; });
  }
};

// Only a contiguous pair of recorded samples establishes a transition.
// The mask indexes the current packet, even when the next one is reordered.
inline uint16_t ParkedWakeMask(const WorldFrame& current, const WorldFrame& next) {
  if (current.frame == UINT32_MAX || next.frame != current.frame + 1 ||
      current.cars.size() > WorldFrame::kCars) return 0;
  uint16_t mask = 0;
  for (size_t i = 0; i < current.cars.size(); ++i) {
    const auto& car = current.cars[i];
    if (car.type != ParkedCar::type || !BothParked(car, car)) continue;
    for (const auto& after : next.cars) {
      if (after.id == car.id && after.type == car.type && after.origin == car.origin &&
          !after.wreck && !BothParked(car, after)) {
        mask |= uint16_t(1u << i);
        break;
      }
    }
  }
  return mask;
}

struct ParkedFrame {
  uint32_t tick = 0;
  uint64_t checksum = 0;
  std::map<uint32_t, ParkedCar> cars;
  // Zero denotes the end sentinel. Other values are one-based ranks
  // in the guest's ordered class tree, never addresses.
  static constexpr uint32_t max_classes = 16;
  std::optional<uint32_t> stream_cursor{};
  bool operator==(const ParkedFrame&) const = default;

  bool Matches(const WorldFrame& boundary) const {
    if (tick != boundary.frame || checksum != boundary.checksum) return false;
    for (const auto& [id, state] : cars) {
      if (!std::any_of(boundary.cars.begin(), boundary.cars.end(), [&](const Car& car) {
            return car.id == id && car.type == ParkedCar::type && BothParked(car, car);
          })) return false;
    }
    return true;
  }

  Bytes Encode() const {
    if (!tick || tick % 30 || cars.empty() || cars.size() > WorldFrame::kCars) return {};
    const bool extended = cars.begin()->second.suspension.has_value();
    if (stream_cursor && (!extended || *stream_cursor > max_classes)) return {};
    Bytes b{'P','A','R',uint8_t(stream_cursor ? '4' : extended ? '3' : '1')};
    auto put = [&](uint32_t word) {
      const auto offset = b.size();
      b.resize(offset + 4);
      StoreBE32(b.data(), offset, word);
    };
    put(tick);
    put(uint32_t(checksum >> 32));
    put(uint32_t(checksum));
    if (stream_cursor) put(*stream_cursor);
    for (const auto& [id, state] : cars) {
      if (!id || !state.Valid() || state.suspension.has_value() != extended) return {};
      put(id);
      put(std::bit_cast<uint32_t>(state.stream_priority));
      for (auto point : {state.forward, state.previous})
        for (float x : point) put(std::bit_cast<uint32_t>(x));
      for (float x : state.wheel_history) put(std::bit_cast<uint32_t>(x));
      if (extended) for (float x : *state.suspension) put(std::bit_cast<uint32_t>(x));
    }
    return b;
  }

  static std::optional<ParkedFrame> Decode(std::span<const uint8_t> b) {
    if (b.size() <= 16) return {};
    const auto tag = LoadBE32(b.data(), 0);
    const bool cursor = tag == 0x50415234;
    if (tag != 0x50415231 && tag != 0x50415233 && !cursor) return {};
    const size_t stride = tag == 0x50415231 ? 40 * 4 : 44 * 4;
    const size_t header = cursor ? 20 : 16;
    if (b.size() <= header || b.size() > header + WorldFrame::kCars * stride ||
        (b.size() - header) % stride) return {};
    ParkedFrame result{LoadBE32(b.data(), 4), LoadBE64(b.data(), 8), {}};
    if (!result.tick || result.tick % 30) return {};
    if (cursor) {
      result.stream_cursor = LoadBE32(b.data(), 16);
      if (*result.stream_cursor > max_classes) return {};
    }
    b = b.subspan(header);
    while (!b.empty()) {
      const auto id = LoadBE32(b.data(), 0);
      if (!id || result.cars.contains(id)) return {};
      auto& state = result.cars[id];
      auto get = [&](size_t i) { return std::bit_cast<float>(LoadBE32(b.data(), 4*i)); };
      state.stream_priority = get(1);
      for (int i = 0; i < 3; ++i) {
        state.forward[i] = get(2+i);
        state.previous[i] = get(5+i);
      }
      for (size_t i = 0; i < state.wheel_history.size(); ++i) state.wheel_history[i] = get(8+i);
      if (tag != 0x50415231) {
        auto& suspension = state.suspension.emplace();
        for (size_t i = 0; i < suspension.size(); ++i) suspension[i] = get(40+i);
      }
      if (!state.Valid()) return {};
      b = b.subspan(stride);
    }
    return result;
  }
};

using TrafficRequest = std::array<uint8_t, 3>;

// TU6 subtracts existing vehicles from 32 at 82579114. Limit only
// ambient requests. Never evict a car or grow the native request.
inline TrafficRequest LimitTraffic(TrafficRequest wanted, uint16_t leaders, int slot, unsigned active, unsigned budget = 32) {
  const unsigned n = std::popcount(leaders);
  if (n < 2 || !(leaders & Bit(slot))) return wanted;
  const unsigned rank = std::popcount(unsigned(leaders & (Bit(slot)-1)));
  const unsigned share = budget/n + unsigned(rank < budget%n);
  const unsigned room = share > active ? share-active : 0;
  unsigned sum = wanted[0]+wanted[1]+wanted[2];
  while (sum > room) {
    --*std::max_element(wanted.begin(), wanted.end());
    --sum;
  }
  return wanted;
}

// The packet has room for 12 cars. Give occupied cars first claim,
// then distribute remaining places across the least served regions.
struct TrafficSelection {
  struct Candidate {
    Car car;
    unsigned region;
    float score;
    bool occupied;
  };
  std::array<Point, kSeats> centers{};
  uint16_t leaders = 0;
  std::array<unsigned, kSeats> available{}, selected{};
  std::vector<Candidate> candidates;

  unsigned Region(const Point& position) const {
    unsigned region = 0;
    float nearest = std::numeric_limits<float>::infinity();
    for (unsigned i = 0; i < kSeats; ++i) {
      if (!(leaders & Bit(i+1))) continue;
      const auto distance = Distance(position, centers[i]);
      if (distance < nearest) {
        region = i;
        nearest = distance;
      }
    }
    return region;
  }

  void Add(const Car& car, bool occupied, uint32_t target) {
    if (!leaders) return;
    const auto region = Region(car.position);
    const auto nearest = Distance(car.position, centers[region]);
    ++available[region];
    const float score = nearest - (Distance(car.velocity,{}) > .1f ? 200.f : 0.f)
                                - (car.id == target ? 100.f : 0.f);
    candidates.push_back({car, region, score, occupied});
  }

  void Fill(WorldFrame& packet) {
    // Rotate the first choice when there are more drivers or districts
    // than packet slots. Use stable host IDs to break distance ties.
    const auto drivers = std::count_if(candidates.begin(), candidates.end(),
                                      [](const Candidate& c) { return c.occupied; });
    if (drivers > int(WorldFrame::kCars)) {
      std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.occupied != b.occupied ? a.occupied : a.car.id < b.car.id;
      });
      for (size_t i = 0; i < WorldFrame::kCars; ++i) {
        const auto& c = candidates[(packet.frame + i) % drivers];
        packet.cars.push_back(c.car);
        ++selected[c.region];
      }
      return;
    }
    const bool rotate = std::popcount(leaders) > int(WorldFrame::kCars);
    auto earlier = [&](const Candidate& a, const Candidate& b) {
      if (a.occupied != b.occupied) return a.occupied;
      if (selected[a.region] != selected[b.region]) return selected[a.region] < selected[b.region];
      if (rotate && a.region != b.region)
        return (a.region + packet.frame) % kSeats < (b.region + packet.frame) % kSeats;
      return a.score != b.score ? a.score < b.score : a.car.id < b.car.id;
    };
    while (!candidates.empty() && packet.cars.size() < WorldFrame::kCars) {
      auto it = std::min_element(candidates.begin(), candidates.end(), earlier);
      ++selected[it->region];
      packet.cars.push_back(it->car);
      *it = candidates.back();
      candidates.pop_back();
    }
  }
};

// Only value snapshots cross threads. The render thread owns transport.
// Retain future packets while slower clients complete their camera setup.
struct WorldChannel {
  std::mutex mutex;
  uint32_t epoch = 0;
  // Host-local occupancy sampled with the packet. Guest pointers and
  // the extra bookkeeping never enter the wire format.
  struct Update {
    Bytes packet;
    std::array<uint32_t, kSeats> occupied{};
  };
  std::deque<Update> outgoing;
  std::deque<WorldCheck> checks;
  std::map<uint32_t, WorldFrame> incoming;
  std::optional<ParkedFrame> parked;
  std::atomic<int> test{0};
  std::atomic<uint32_t> verified{0}, mismatch{0}, leaders{0};
  uint32_t waiting_frame = 0;
  double wait_until = 0;
  void Reset(uint32_t session) {
    std::lock_guard lock(mutex);
    epoch = session;
    waiting_frame = 0;
    outgoing.clear();
    checks.clear();
    incoming.clear();
    parked.reset();
    test = 0;
    verified = mismatch = leaders = 0;
  }
  void Receive(int from, uint32_t session, const Bytes& data, uint32_t frame) {
    auto packet = WorldFrame::Decode(from, session, data);
    if (!packet || packet->frame > frame + 128 || packet->frame + 12 < frame) return;
    std::lock_guard lock(mutex);
    if (session == epoch) incoming.try_emplace(packet->frame, std::move(*packet));
  }
  bool CanAdvance(uint32_t frame, size_t queued, double now) {
    std::lock_guard lock(mutex);
    if (incoming.contains(frame)) return true;
    // An input backlog can arrive one pump before the matching host
    // physics sample. A late sample cannot verify an already-run tick.
    if (frame && frame % 30 == 0) {
      if (waiting_frame != frame) {
        waiting_frame = frame;
        wait_until = now + .1;
      }
      if (now < wait_until) return false;
    }
    return queued >= 4 || (!incoming.empty() && incoming.rbegin()->first > frame);
  }
  std::optional<WorldFrame> Take(uint32_t frame, uint16_t* wake_mask = nullptr) {
    if (wake_mask) *wake_mask = 0;
    std::lock_guard lock(mutex);
    auto end = incoming.upper_bound(frame);
    if (end == incoming.begin()) return {};
    auto packet = std::move(std::prev(end)->second);
    if (wake_mask && packet.frame == frame && end != incoming.end())
      *wake_mask = ParkedWakeMask(packet, end->second);
    incoming.erase(incoming.begin(), end);
    if (frame - packet.frame > 12) return {};
    return packet;
  }
};
inline WorldChannel world;
}  // namespace crackdown::mp16
