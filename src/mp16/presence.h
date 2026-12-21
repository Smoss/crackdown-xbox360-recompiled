#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>

#include "lockstep16/engine.h"
#include "mp16/players.h"
#include "mp16/supply.h"

namespace crackdown::mp16 {
struct Pose {
  float x = 0, y = 0, z = 0;
  uint8_t health = 0;
  bool driving = false;
  uint32_t applied = 0;
  float yaw = 0;  // Rotation of the character's X axis in the horizontal XZ plane.
  bool Valid() const {
    return std::abs(x) < 32768 && std::abs(y) < 32768 && std::abs(z) < 32768 && health <= 100 &&
           std::abs(yaw) <= 3.141593f;
  }
};
// During bootstrap every campaign starts with the host character.
// Validate the common launch area before allocating the remaining seats.
inline bool SameLaunchArea(const Pose& a, const Pose& b) {
  return a.Valid() && b.Valid() && !a.driving && !b.driving && a.health && b.health &&
         std::hypot(a.x-b.x, a.z-b.z) <= 8.f && std::abs(a.y-b.y) <= 1.f;
}
// Peer models can be constructed only in the locally loaded area.
// Refuse coincident spawns instead of moving both peers to the same side
// of the orange pad and starting with a different world on every console.
inline bool CanPlacePeer(const Pose& self, const Pose& peer) {
  if (!self.Valid() || !peer.Valid() || self.driving || peer.driving || !self.health || !peer.health) return false;
  const auto distance = std::hypot(self.x - peer.x, self.z - peer.z);
  // Adjacent seats on a 3.5 m ring are 1.37 m apart at 16 seats.
  return distance >= 1.25f && distance <= 50 && std::abs(self.y - peer.y) <= 6;
}
// A late spawn uses the center of the original ring. All peers have
// the same simulated agents but different local controllers. A seated
// agent can keep the district loaded without being the one we spawn.
enum class AdmissionSite { Unavailable, Occupied, Clear };
inline AdmissionSite CheckAdmissionSite(const std::array<Pose, kSeats>& agents, const Pose& target) {
  if (!target.Valid() || !target.health || target.driving) return AdmissionSite::Unavailable;
  bool nearby = false;
  for (auto agent : agents) {
    if (!agent.health || !agent.Valid()) continue;
    if (std::abs(agent.y - target.y) <= 6 && std::hypot(agent.x-target.x, agent.z-target.z) < 1.25f)
      return AdmissionSite::Occupied;
    agent.driving = false;
    nearby |= CanPlacePeer(agent, target);
  }
  return nearby ? AdmissionSite::Clear : AdmissionSite::Unavailable;
}
inline bool CanPlaceAdmission(const std::array<Pose, kSeats>& agents, const Pose& target) {
  return CheckAdmissionSite(agents, target) == AdmissionSite::Clear;
}
// Keep the original admission position whenever possible. If an agent
// occupies it, try the same launch ring in slot order on every machine.
// Do not extend the loaded-area test to a different district.
inline std::optional<Spawn> AdmissionSpawn(const std::array<Pose, kSeats>& agents,
                                           const Pose& origin, const Spawn& seat) {
  const auto site = CheckAdmissionSite(agents, origin);
  if (site == AdmissionSite::Clear) return Spawn{seat.slot, seat.preset, 0, 0};
  if (site != AdmissionSite::Occupied) return {};
  Start ring{};
  ring.mask = UINT16_MAX;
  std::optional<Spawn> result;
  ForEachSpawn(ring, [&](Spawn point) {
    if (result) return;
    Pose candidate = origin;
    candidate.x += point.x_mm / 1000.f;
    candidate.z += point.z_mm / 1000.f;
    if (CanPlaceAdmission(agents, candidate))
      result = Spawn{seat.slot, seat.preset, point.x_mm, point.z_mm};
  });
  return result;
}
// When the launch area is empty, use an unlocked native respawn point
// near a live agent. Table order resolves equal distances on every peer.
inline std::optional<unsigned> AdmissionSupply(const std::array<Pose, kSeats>& agents,
                                               SupplyPoints unlocked, std::span<const Pose> points) {
  if (!unlocked.Valid() || points.size() != unlocked.count) return {};
  std::optional<unsigned> selected;
  float best = 0;
  for (unsigned i = 0; i < points.size(); ++i) {
    const auto& point = points[i];
    if (!unlocked.Open(i) || !CanPlaceAdmission(agents, point)) continue;
    float nearest = 51;
    bool blocked = false;
    for (const auto& agent : agents) {
      if (!agent.health || !agent.Valid() || std::abs(agent.y - point.y) > 6) continue;
      const float distance = std::hypot(agent.x - point.x, agent.z - point.z);
      if (agent.driving && distance < 5) blocked = true;
      nearest = std::min(nearest, distance);
    }
    if (!blocked && (!selected || nearest < best)) {
      selected = i;
      best = nearest;
    }
  }
  return selected;
}
// A peer may be ahead while this instance constructs cameras. Retain
// early reports until our matching frame instead of overwriting them
// with an even newer report on each network update.
struct EarlyReports {
  std::array<std::optional<Pose>, 128> samples{};
  std::optional<Pose> Match(uint32_t frame, const std::optional<Pose>& latest) {
    if (!latest) {
      samples = {};
      return {};
    }
    if (latest->applied > frame && latest->applied - frame < samples.size())
      samples[latest->applied % samples.size()] = latest;
    const auto& due = samples[frame % samples.size()];
    if (due && due->applied == frame) return due;
    return latest->applied <= frame ? latest : std::nullopt;
  }
};
// After a collision the sender and observer may settle at different
// positions. Only reconcile stationary, live agents on foot, using a
// recent matched frame and a small, bounded displacement.
struct FootCorrection {
  std::optional<Pose> previous;
  uint32_t cooldown = 0;
  std::optional<uint32_t> last_drive;
  bool Ready(const Pose& now, const Pose& sim, const Pose& sender) {
    const auto distance = [](const Pose& a, const Pose& b) {
      return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
    };
    const float error = distance(now, sender);
    if (sim.applied != sender.applied || now.applied - sim.applied > 12 ||
        !now.Valid() || !sim.Valid() || !sender.Valid() ||
        !now.health || !sim.health || !sender.health) {
      previous.reset();
      last_drive.reset();
      return false;
    }
    if (sim.driving && sender.driving) last_drive = sender.applied;
    // A wall impact can leave observers a car width apart. Allow one
    // larger ground-level correction just after a confirmed driver exit.
    const bool exiting = last_drive && sender.applied - *last_drive <= 150 &&
                         std::abs(now.y - sender.y) < 0.5f;
    if (now.driving || sim.driving || sender.driving || error < 0.20f ||
        error > (exiting ? 4.f : 2.f) || distance(now, sim) > 0.03f || now.applied < cooldown) {
      previous.reset();
      return false;
    }
    if (!previous || distance(*previous, sender) > 0.03f || sender.applied - previous->applied > 30) {
      previous = sender;
      return false;
    }
    if (sender.applied - previous->applied < 9) return false;
    previous.reset();
    last_drive.reset();
    cooldown = now.applied + 60;
    return true;
  }
};
using Poses = std::array<std::optional<Pose>, kSeats>;

// Guest and renderer exchange values only, never object addresses.
struct Camera {
  struct Vector { float x, y, z; };
  Vector right, up, axis, origin;
  struct Point { float x, y, metres; };
  // The title can reverse the viewing axis. Orient it towards the local agent.
  std::optional<Point> Project(const Pose& self, const Pose& other) const {
    auto dot = [&](Vector v, const Pose& p, float height) {
      return (p.x - origin.x) * v.x + (p.y + height - origin.y) * v.y + (p.z - origin.z) * v.z;
    };
    const float height = other.driving ? 2.5f : 2.1f;
    const float depth = dot(axis, other, height) * (dot(axis, self, 1.f) < 0 ? -1.f : 1.f);
    if (!(depth > 0.25f && depth < 150.f)) return {};
    const float x = dot(right, other, height) / depth;
    const float y = dot(up, other, height) / depth;
    if (!(std::abs(x) < 3.f && std::abs(y) < 2.f)) return {};
    return Point{x, y, std::hypot(self.x - other.x, self.z - other.z)};
  }
};
struct Presence {
  std::mutex mutex;
  std::optional<Pose> local;
  Poses remote;
  std::array<std::optional<float>, kSeats> peer_error{};
  std::optional<Camera> camera;
  std::atomic<bool> active{false};
  Poses Snapshot() {
    std::lock_guard guard(mutex);
    return remote;
  }
};
inline Presence presence;

// Guests can report only their own slot. Host snapshots replace the whole
// visible set, so a missing player disappears on the next update.
struct PoseFeed {
  static constexpr uint8_t kType = 7;
  Poses players;
  std::array<uint32_t, kSeats> last{};
  std::array<double, kSeats> seen{};
  uint32_t serial = 0;
  double next = 0;

  // One admission per room. Reserve the upper half of the sequence
  // space for that connection so delayed packets from the departed
  // guest cannot replace its successor's pose, even before it sends.
  void Admit(int self, int seat) {
    constexpr uint32_t boundary = 1u << 31;
    if (self == seat) serial = boundary;
    if (self == 1) {
      last[seat - 1] = boundary;
      players[seat - 1].reset();
    }
  }

  static constexpr size_t kRecord = 22;
  Bytes Encode(uint32_t epoch, uint16_t allowed) {
    Bytes b{kType};
    auto put = [&](uint32_t n) {
      for (int shift = 24; shift >= 0; shift -= 8) b.push_back(uint8_t(n >> shift));
    };
    put(epoch);
    put(++serial);
    for (int i = 0; i < kSeats; ++i) {
      if (!(allowed & Bit(i + 1)) || !players[i] || !players[i]->Valid()) continue;
      const auto& p = *players[i];
      b.push_back(uint8_t(i + 1));
      put(std::bit_cast<uint32_t>(p.x));
      put(std::bit_cast<uint32_t>(p.y));
      put(std::bit_cast<uint32_t>(p.z));
      b.push_back(p.health | (p.driving ? 128 : 0));
      put(p.applied);
      put(std::bit_cast<uint32_t>(p.yaw));
    }
    return b;
  }

  bool Receive(int self, int from, uint32_t epoch, uint16_t roster, const Bytes& b, double now) {
    if (from == self || !(roster & Bit(from)) || (self != 1 && from != 1) ||
        b.size() < 9 || b[0] != kType || (b.size() - 9) % kRecord || b.size() > 9 + kSeats * kRecord) return false;
    auto get = [&](size_t i) {
      return uint32_t(b[i]) << 24 | uint32_t(b[i+1]) << 16 | uint32_t(b[i+2]) << 8 | b[i+3];
    };
    if (get(1) != epoch || get(5) <= last[from - 1]) return false;
    Poses packet{};
    for (size_t i = 9; i < b.size(); i += kRecord) {
      const int s = b[i];
      if (!(roster & Bit(s)) || (from != 1 && s != from) || packet[s - 1]) return false;
      const uint8_t status = b[i + 13];
      Pose p{std::bit_cast<float>(get(i+1)), std::bit_cast<float>(get(i+5)), std::bit_cast<float>(get(i+9)),
             uint8_t(status & 127), bool(status & 128), get(i+14), std::bit_cast<float>(get(i+18))};
      if (!p.Valid()) return false;
      packet[s - 1] = p;
    }
    last[from - 1] = get(5);
    for (int i = 0; i < kSeats; ++i) {
      if (i + 1 == self || (from != 1 && i + 1 != from)) continue;
      players[i] = packet[i];
      seen[i] = now;
    }
    return true;
  }

  void Expire(uint16_t mask, double now) {
    for (int i = 0; i < kSeats; ++i)
      if (!(mask & Bit(i + 1)) || now - seen[i] > 1.5) players[i].reset();
  }
};
}  // namespace crackdown::mp16
