#pragma once

#include "mp16/replay.h"
#include "mp16/animation_checkpoint.h"
#include "mp16/equipment_checkpoint.h"
#include "mp16/presence.h"
#include <string>

namespace crackdown::mp16 {
// Pull by the first unconsumed tick. The response can be reordered or
// partially lost without stalling any current player's input stream.
namespace jip {
constexpr uint8_t pull = 32, page = 33, bundle = 34, snapshot = 35, proof = 36, grant = 37, prior_join = 38;
constexpr unsigned window = 16, page_bytes = 1200, max_ticks = 9000;
// Leave room for lookahead and admission deadlines before tick wrap.
constexpr uint32_t rolling_limit = UINT32_MAX - max_ticks;
constexpr uint32_t opening = UINT32_MAX;

inline Bytes Header(uint8_t kind, uint32_t epoch, uint32_t tick) {
  Bytes data(9);
  data[0] = kind;
  StoreBE32(data.data(), 1, epoch);
  StoreBE32(data.data(), 5, tick);
  return data;
}

// Fill trailing empty seats in order. In a full launch the
// directory must identify the same player in the same vacated seat.
// Do not infer ownership from a name or a requested slot number.
struct LaunchRoster {
  uint16_t initial = 0;
  std::array<std::string, kSeats> players{};

  static uint16_t Full(int slots) {
    return Bit(slots) ? uint16_t(2u * Bit(slots) - 1) : 0;
  }
  static bool CanLaunch(int slots, uint16_t launch) {
    return slots >= 3 && slots <= kSeats && launch >= 3 && launch <= Full(slots) &&
           !(launch & (launch + 1));
  }
  static bool Eligible(int slots, uint16_t launch, int seat) {
    if (seat <= 1 || seat > slots || !Bit(slots)) return false;
    return CanLaunch(slots, launch) && (launch == Full(slots) || !(launch & Bit(seat)));
  }
  bool Allows(int slots, uint16_t active, int seat, const std::string& player) const {
    if (!Eligible(slots, initial, seat)) return false;
    if (initial != Full(slots)) return active == Bit(seat) - 1;
    return active == (initial & ~Bit(seat)) && !player.empty() && players[seat-1] == player;
  }
};

struct Admission {
  uint32_t tick = 0;
  int slot = 0;
  uint8_t preset = 0;
  AgentSkills skills;
  WeaponUnlocks weapons{};
  OrbProfile orbs;
  bool operator==(const Admission&) const = default;
  Bytes Encode(uint32_t epoch) const {
    auto b = Header(grant, epoch, tick);
    b.push_back(uint8_t(slot));
    b.push_back(preset);
    b.insert(b.end(), skills.data.begin(), skills.data.end());
    b.insert(b.end(), weapons.begin(), weapons.end());
    b.insert(b.end(), orbs.bits.begin(), orbs.bits.end());
    return b;
  }
  static std::optional<Admission> Decode(uint32_t epoch, std::span<const uint8_t> b,
                                         CampaignFormat format = {}) {
    Admission a;
    if (b.size() != 11 + kProfileBytes + a.orbs.bits.size() || b[0] != grant ||
        LoadBE32(b.data(), 1) != epoch || b[9] <= 1 || !Bit(b[9]) || b[10] >= 8) return {};
    a.tick = LoadBE32(b.data(), 5);
    a.slot = b[9];
    a.preset = b[10];
    auto p = b.begin()+11;
    std::copy_n(p, AgentSkills::bytes, a.skills.data.begin());
    std::copy_n(p+AgentSkills::bytes, a.weapons.size(), a.weapons.begin());
    std::copy_n(p+kProfileBytes, a.orbs.bits.size(), a.orbs.bits.begin());
    if (!a.skills.Valid() || !format.ValidUnlocks(a.weapons)) return {};
    return a;
  }
  void Apply(Start& start) const {
    start.mask |= Bit(slot);
    start.presets[slot-1] = preset;
    start.skills[slot-1] = skills;
    start.weapons[slot-1] = weapons;
  }
};

// One reconnect per full room. A newer local save takes precedence if
// either half of its XP / pickup state differs from the launch profile.
// Preset and weapon unlocks always come from the returning player.
struct DepartedAgent {
  uint32_t epoch = 0;
  int slot = 0;
  AgentSkills skills;
  OrbProfile orbs;

  bool Resume(const Start& launch, const OrbProfiles& original, Admission& a) const {
    if (!epoch || epoch != launch.epoch || !launch.late_join || launch.keys ||
        slot <= 1 || !(launch.mask & Bit(slot)) || slot != a.slot || !skills.Valid()) return false;
    const auto i = slot - 1;
    if (a.skills != launch.skills[i] || a.orbs != original[i]) return false;
    for (size_t j = 0; j < orbs.bits.size(); ++j)
      if (original[i].bits[j] & ~orbs.bits[j]) return false;
    a.skills = skills;
    a.orbs = orbs;
    return true;
  }
};

inline Bytes Proof(uint32_t epoch, Admission a, WorldCheck check, uint64_t hash) {
  a.tick = check.frame;
  auto b = a.Encode(epoch);
  b[0] = proof;
  auto n = b.size();
  b.resize(n + 20);
  StoreBE32(b.data(), n, check.count);
  StoreBE64(b.data(), n+4, check.sum);
  StoreBE64(b.data(), n+12, hash);
  return b;
}

struct AgentCombat {
  float health = 0, capacity = 0;
  uint32_t last_damage = 0;
  Point view{};
  bool operator==(const AgentCombat&) const = default;
  bool Valid(uint8_t percent, uint32_t now) const {
    if (!(health > 0 && capacity > 0 && capacity < 1.e7f && health <= capacity) ||
        !Bounded(view) || last_damage > now) return false;
    return percent == uint8_t(std::clamp(100.f * health / capacity, 1.f, 100.f));
  }
};
struct CheckpointCombat {
  uint32_t milliseconds = 0;
  std::array<AgentCombat, kSeats> seats{};
  bool operator==(const CheckpointCombat&) const = default;
  bool CanAdvance(uint32_t now, uint32_t skipped) const {
    // The fixed-step timer uses 33 ms per update on both builds.
    return milliseconds >= now && milliseconds - now == 33ull * skipped;
  }
};

// The TU6 damage history retains two 16-bit values after a damage
// source expires. Live weak references cannot be moved between worlds.
struct ExpiredDamage {
  static constexpr size_t capacity = 10;
  using Entries = std::vector<uint32_t>;
  std::array<Entries, kSeats> seats{};
  bool operator==(const ExpiredDamage&) const = default;

  Bytes Encode(uint16_t mask, uint32_t tick, uint64_t hash) const {
    if (!mask || !tick) return {};
    Bytes data(18);
    StoreBE32(data.data(), 0, 0x444d4731);  // DMG1
    StoreBE32(data.data(), 4, tick);
    StoreBE64(data.data(), 8, hash);
    StoreBE16(data.data(), 16, mask);
    bool any = false;
    for (int i = 0; i < kSeats; ++i) {
      const auto& entries = seats[i];
      if (entries.size() > capacity || (!entries.empty() && !(mask & Bit(i+1)))) return {};
      if (!(mask & Bit(i+1))) continue;
      data.push_back(uint8_t(entries.size()));
      for (auto value : entries) {
        any = true;
        data.resize(data.size() + 4);
        StoreBE32(data.data(), data.size()-4, value);
      }
    }
    if (!any) return {};
    return data;
  }

  static std::optional<ExpiredDamage> Decode(std::span<const uint8_t> data, uint16_t mask,
                                             uint32_t tick, uint64_t hash) {
    if (!mask || !tick || data.size() < 18 || LoadBE32(data.data(), 0) != 0x444d4731 ||
        LoadBE32(data.data(), 4) != tick || LoadBE64(data.data(), 8) != hash ||
        LoadBE16(data.data(), 16) != mask) return {};
    data = data.subspan(18);
    ExpiredDamage out;
    bool any = false;
    for (int i = 0; i < kSeats; ++i) {
      if (!(mask & Bit(i+1))) continue;
      if (data.empty()) return {};
      const auto count = data.front();
      data = data.subspan(1);
      if (count > capacity || data.size() < 4u*count) return {};
      for (unsigned j = 0; j < count; ++j) {
        any = true;
        out.seats[i].push_back(LoadBE32(data.data(), 0));
        data = data.subspan(4);
      }
    }
    if (!any || !data.empty()) return {};
    return out;
  }
};

// Captured on the simulation thread immediately before applying tick.
// A campaign save alone cannot reproduce in-flight Havok or crowd state.
// Keep the launch manifest until a restore passes the same world checks.
struct Checkpoint {
  uint32_t tick = 0;
  uint64_t hash = 0;
  ReplayStart resume;
  Poses agents;
  std::optional<CheckpointCombat> combat{};
  // Stored separately to keep the launch and checkpoint headers bounded.
  std::optional<ParkedFrame> parked{};
  std::map<int, AgentAnimation> animations{};
  std::optional<Equipment> equipment{};
  ExpiredDamage damage{};
  std::optional<uint32_t> action_random{};
  bool simulate_idle = false;  // Tail metadata only, never part of the campaign save.
  bool Valid() const {
    if (action_random && (!combat || resume.format.version != 6)) return false;
    const AnimationPose* inactive = nullptr;
    for (const auto& [seat, animation] : animations) {
      if (!animation.motion) continue;
      if (inactive && *inactive != animation.motion->inactive) return false;
      inactive = &animation.motion->inactive;
    }
    if (!tick || tick % 30 || !resume.settings.HasSkills() ||
        resume.campaign.records.size() != resume.format.WorldBytes() ||
        !resume.campaign.supplies.count || resume.Encode().empty()) return false;
    for (int i = 0; i < kSeats; ++i) {
      const auto& p = agents[i];
      if (bool(resume.settings.mask & Bit(i+1)) != bool(p)) return false;
      if (combat && p && !combat->seats[i].Valid(p->health, combat->milliseconds)) return false;
      if (p && (!p->Valid() || p->applied != tick || !p->health || p->driving)) return false;
    }
    return true;
  }
  bool Matches(const Frame& frame) const {
    const auto& settings = resume.settings;
    return frame.tick == tick && frame.checksum == hash && frame.mask == settings.mask &&
           frame.pvp == settings.pvp && frame.bubbles == settings.bubbles &&
           !frame.tag && !frame.launchers && !frame.race.course;
  }
  // Big-endian values only. The manifest already identifies the
  // occupied seats, so positions follow in ascending slot order.
  Bytes Encode() const {
    if (!Valid()) return {};
    const auto manifest = resume.Encode();
    Bytes b(18);
    StoreBE32(b.data(), 0, action_random ? 0x43503138 : combat ? 0x43503137 : 0x43503136);
    StoreBE32(b.data(), 4, tick);
    StoreBE64(b.data(), 8, hash);
    StoreBE16(b.data(), 16, uint16_t(manifest.size()));
    b.insert(b.end(), manifest.begin(), manifest.end());
    for (const auto& p : agents) {
      if (!p) continue;
      for (float value : {p->x, p->y, p->z, p->yaw}) {
        const auto n = b.size();
        b.resize(n + 4);
        StoreBE32(b.data(), n, std::bit_cast<uint32_t>(value));
      }
      b.push_back(p->health);
    }
    if (combat) {
      auto append = [&](uint32_t word) {
        const auto n = b.size();
        b.resize(n + 4);
        StoreBE32(b.data(), n, word);
      };
      append(combat->milliseconds);
      for (int i = 0; i < kSeats; ++i) {
        if (!agents[i]) continue;
        const auto& state = combat->seats[i];
        append(std::bit_cast<uint32_t>(state.health));
        append(std::bit_cast<uint32_t>(state.capacity));
        append(state.last_damage);
        for (float value : state.view) append(std::bit_cast<uint32_t>(value));
      }
      if (action_random) append(*action_random);
    }
    if (b.size() > 4096) return {};
    return b;
  }
  static std::optional<Checkpoint> Decode(std::span<const uint8_t> b, CampaignFormat format = {}) {
    if (b.size() < 18 || b.size() > 4096) return {};
    const auto magic = LoadBE32(b.data(), 0);
    const bool has_random = magic == 0x43503138;
    if (magic != 0x43503136 && magic != 0x43503137 && !has_random) return {};
    const auto size = LoadBE16(b.data(), 16);
    if (size > b.size()-18) return {};
    auto manifest = ReplayStart::Decode(b.subspan(18, size), format);
    if (!manifest) return {};
    Checkpoint result{LoadBE32(b.data(), 4), LoadBE64(b.data(), 8), std::move(*manifest), {}};
    b = b.subspan(18 + size);
    for (int i = 0; i < kSeats; ++i) {
      if (!(result.resume.settings.mask & Bit(i+1))) continue;
      if (b.size() < 17) return {};
      auto value = [&](size_t offset) { return std::bit_cast<float>(LoadBE32(b.data(), offset)); };
      result.agents[i] = Pose{value(0), value(4), value(8), b[16], false, result.tick, value(12)};
      b = b.subspan(17);
    }
    if (magic == 0x43503137 || has_random) {
      if (b.size() != (has_random ? 8u : 4u) + 24u * std::popcount(result.resume.settings.mask)) return {};
      auto& combat = result.combat.emplace();
      combat.milliseconds = LoadBE32(b.data(), 0);
      b = b.subspan(4);
      for (int i = 0; i < kSeats; ++i) {
        if (!result.agents[i]) continue;
        auto value = [&](size_t offset) { return std::bit_cast<float>(LoadBE32(b.data(), offset)); };
        combat.seats[i] = {value(0), value(4), LoadBE32(b.data(), 8),
                           {value(12), value(16), value(20)}};
        b = b.subspan(24);
      }
      if (has_random) {
        result.action_random = LoadBE32(b.data(), 0);
        b = b.subspan(4);
      }
    }
    if (!b.empty() || !result.Valid()) return {};
    return result;
  }
};
// Recreate initial movement and streaming with a fixed five-second
// input prefix. Older offline tails used neutral controls throughout.
inline constexpr unsigned setup_ticks = 150;
inline constexpr unsigned settled_ticks = setup_ticks + 180;
// Bound local reconstruction to the first regular garage checkpoint.
inline constexpr unsigned traffic_setup_ticks = 900;

// TU6 on-foot idle clip. Give the native controller six seconds of
// neutral input to leave the launch movement before resuming idle.
inline unsigned SetupDuration(const Checkpoint& cp) {
  if (cp.tick < settled_ticks || cp.animations.empty() ||
      cp.animations.size() != size_t(std::popcount(cp.resume.settings.mask))) return setup_ticks;
  for (const auto& [seat, animation] : cp.animations)
    if (!(Bit(seat) & cp.resume.settings.mask) || animation.layers[0].clip != 2001) return setup_ticks;
  if (cp.simulate_idle) return traffic_setup_ticks;
  return settled_ticks;
}
struct SetupInputs {
  std::vector<Frame> frames;
  uint64_t hash = 0;
  bool Append(const Frame& f, uint16_t mask) {
    if (frames.size() >= setup_ticks || f.tick != frames.size() || f.mask != mask ||
        f.checksum != hash || f.tag || f.launchers || f.race.course) return false;
    frames.push_back(f);
    hash = f.NextHash();
    return true;
  }
  // Rebuild the idle gap locally. Even a valid parked snapshot cannot
  // substitute for the native ticks that precede later traffic creation.
  bool MatchesIdleGap(const Checkpoint& cp) const {
    if (cp.tick != traffic_setup_ticks || frames.size() != setup_ticks ||
        !cp.parked || !cp.parked->stream_cursor || cp.parked->cars.empty()) return false;
    const auto& s = cp.resume.settings;
    if (frames.back().pvp != s.pvp || frames.back().bubbles != s.bubbles) return false;
    Frame neutral{setup_ticks, s.mask, s.pvp, s.bubbles, hash};
    for (; neutral.tick < cp.tick; ++neutral.tick) neutral.checksum = neutral.NextHash();
    return neutral.checksum == cp.hash;
  }
  bool Complete(const Checkpoint& cp) const {
    return frames.size() == setup_ticks && cp.tick >= setup_ticks &&
           (cp.tick != setup_ticks || cp.hash == hash);
  }
};
// Use the same checkpoint records for a host recording and a replay
// export. Only logical values are written, followed by the launch inputs.
inline bool WriteTailStart(std::ostream& out, const Checkpoint& capture, const SetupInputs& prefix,
                           uint32_t limit, bool fresh) {
  if (capture.tick >= limit || !prefix.Complete(capture) ||
      prefix.frames.front().mask != capture.resume.settings.mask) return false;
  const auto parked = capture.parked ? capture.parked->Encode() : Bytes{};
  if (capture.parked && (capture.parked->tick != capture.tick || parked.empty())) return false;
  const auto mask = capture.resume.settings.mask;
  if (!capture.animations.empty()) {
    if (capture.animations.size() != size_t(std::popcount(mask))) return false;
    for (const auto& [seat, animation] : capture.animations)
      if (!(Bit(seat) & mask)) return false;
  }
  const auto damage = capture.damage.Encode(capture.resume.settings.mask, capture.tick, capture.hash);
  Bytes length(13);
  const uint8_t extras = (parked.empty() ? 0 : 1) | (capture.animations.empty() ? 0 : 2) |
                         (capture.equipment ? 4 : 0) | (damage.empty() ? 0 : 8) | (capture.simulate_idle ? 16 : 0);
  if (capture.simulate_idle && !prefix.MatchesIdleGap(capture)) return false;
  if (extras) length.push_back(extras);
  StoreBE32(length.data(), 0, limit);
  // A new campaign and a loaded save can have identical campaign
  // records but different vehicle activation and agent initialization.
  length[4] = fresh;
  StoreBE64(length.data(), 5, prefix.hash);
  if (!WriteRecord(out, capture.Encode()) || !WriteRecord(out, length)) return false;
  if (!parked.empty() && !WriteRecord(out, parked)) return false;
  for (const auto& [seat, animation] : capture.animations)
    if (!WriteRecord(out, animation.Encode(seat, capture.tick, capture.hash))) return false;
  if (capture.equipment && !WriteRecord(out, capture.equipment->Encode(
      capture.resume.settings.mask, capture.tick, capture.hash))) return false;
  if (!damage.empty() && !WriteRecord(out, damage)) return false;
  for (const auto& input : prefix.frames)
    if (!WriteRecord(out, input.Bundle(capture.resume.settings.epoch))) return false;
  return true;
}

// Both disk and network recovery decode the same bounded records.
inline const char* ReadTailData(std::istream& file, const Bytes& length, Checkpoint& cp, SetupInputs& prefix) {
  if (length.size() != 5 && length.size() != 13 && length.size() != 14) return "invalid-header";
  if (length.size() == 14) {
    const auto extras = length[13];
    if (!extras || extras > 31 || cp.resume.format.version != 6 || !cp.combat) return "invalid-extras";
    cp.simulate_idle = (extras & 16) != 0;
    if (extras & 1) {
      cp.parked = ParkedFrame::Decode(ReadRecord(file));
      if (!cp.parked || cp.parked->tick != cp.tick) return "invalid-parked";
    }
    if (extras & 2) {
      for (int seat = 1; seat <= kSeats; ++seat) {
        if (!(cp.resume.settings.mask & Bit(seat))) continue;
        auto animation = jip::AgentAnimation::Decode(ReadRecord(file), seat, cp.tick, cp.hash);
        if (!animation) return "invalid-animation";
        cp.animations.emplace(seat, *animation);
      }
    }
    if (extras & 4) {
      cp.equipment = jip::Equipment::Decode(ReadRecord(file), cp.resume.settings.mask,
                                              cp.tick, cp.hash);
      if (!cp.equipment) return "invalid-equipment";
    }
    if (extras & 8) {
      auto damage = jip::ExpiredDamage::Decode(ReadRecord(file), cp.resume.settings.mask,
                                               cp.tick, cp.hash);
      if (!damage) return "invalid-damage";
      cp.damage = std::move(*damage);
    }
  }
  if (length.size() >= 13) {
    for (unsigned i = 0; i < jip::setup_ticks; ++i) {
      const auto f = Frame::Decode(cp.resume.settings.epoch, ReadRecord(file));
      if (!f || !prefix.Append(*f, cp.resume.settings.mask)) return "invalid-prefix";
    }
    if (!prefix.Complete(cp) || prefix.hash != LoadBE64(length.data(), 5) ||
        (cp.simulate_idle && !prefix.MatchesIdleGap(cp)))
      return "invalid-prefix";
  }
  return cp.Valid() ? nullptr : "invalid-checkpoint";
}

// Inspect the first authoritative pair before simulating setup. Leave
// both records in the stream for the regular replay and world checks.
inline std::optional<WorldFrame> PreviewBoundary(std::istream& file, const Checkpoint& cp) {
  const auto offset = file.tellg();
  ReplayCursor preview(cp.resume.settings);
  preview.tick = cp.tick;
  preview.hash = cp.hash;
  const auto input = Frame::Decode(preview.epoch, ReadRecord(file));
  auto sample = WorldFrame::Decode(1, preview.epoch, ReadRecord(file));
  if (!input || !sample || !cp.Matches(*input) || !preview.Accept(*input, *sample) ||
      !file.seekg(offset)) return {};
  return sample;
}
bool StageRestore(const Checkpoint& checkpoint, std::vector<Car> cars);
std::optional<Checkpoint> TakeCheckpoint(uint32_t epoch, uint32_t through);

// Ordinary replays may only lose seats. A live catch-up can grow by
// exactly one seat when the matching admission is present on that tick.
inline bool AcceptHistory(ReplayCursor& cursor, const Frame& f, const WorldFrame& w, const Admission* join) {
  if (!join) return cursor.Accept(f, w);
  if (!cursor.tick || join->tick != cursor.tick || !Bit(join->slot) ||
      cursor.mask != Bit(join->slot)-1 || f.mask != (cursor.mask | Bit(join->slot))) return false;
  auto expanded = cursor;
  expanded.mask = f.mask;
  if (!expanded.Accept(f, w)) return false;
  cursor = expanded;
  return true;
}

struct History {
  Bytes manifest;
  CampaignFormat format;
  ReplayCursor cursor;
  std::deque<Frame> pending;
  struct Pair { Bytes input, world; };
  std::deque<Pair> frames;
  uint32_t first_tick = 0;
  bool rolling = false;
  uint32_t last_vehicle_motion = 0;
  bool idle_gap = true;
  // A PAR4 boundary can survive a suspension wake. Compare every packet
  // to the original pose so slow drift cannot accumulate unnoticed.
  std::optional<WorldFrame> garage;
  std::array<uint32_t, kSeats> driven_ids{};
  uint32_t settle_until = 0;
  uint16_t wake_mask = 0;  // indexed by the captured order, not packet order
  bool TrackGarage(const WorldFrame& current, const std::array<uint32_t, kSeats>& occupied) {
    const auto& parked = *garage;
    if (!current.blasts.empty() || current.cars.size() != parked.cars.size()) return false;
    // Each seat can enter one distinct captured car. Keep its assignment
    // until the next snapshot so an exit or swap invalidates this replay.
    int remaining = 0;
    for (int i = 0; i < kSeats; ++i) {
      if (driven_ids[i] && driven_ids[i] != occupied[i]) return false;
      if (!occupied[i]) continue;
      if (occupied[i] == UINT32_MAX || !(cursor.mask & Bit(i+1)) ||
          std::find(occupied.begin(), occupied.begin()+i, occupied[i]) != occupied.begin()+i)
        return false;
      ++remaining;
    }
    for (const auto& car : current.cars) {
      const auto it = std::find_if(parked.cars.begin(), parked.cars.end(),
          [&](const Car& prior) { return prior.id == car.id; });
      if (it == parked.cars.end() || car.type != ParkedCar::type || it->type != car.type ||
          it->origin != car.origin || car.wreck || it->health != car.health) return false;
      if (car.id && std::find(occupied.begin(), occupied.end(), car.id) != occupied.end()) {
        if (Distance(car.position, it->position) > 32.f) return false;
        --remaining;
        continue;
      }
      const float speed = Distance(car.velocity, {}), spin = Distance(car.spin, {});
      // Garage cars wake together when an agent approaches. Only a car
      // observed waking inside the original tolerance can settle farther
      // away. Never rebase the position or let slow drift earn this margin.
      static_assert(WorldFrame::kCars <= 16);
      const auto bit = uint16_t(1u << (it - parked.cars.begin()));
      const auto offset = Distance(car.position, it->position);
      if (offset > ((wake_mask & bit) ? .2f : .1f) || speed > .8f || spin > .16f) return false;
      if (speed > .25f || spin > .1f) {
        wake_mask |= bit;
        settle_until = current.frame + 30;
      }
      for (int axis = 0; axis < 3; ++axis)
        if (Distance(car.basis[axis], it->basis[axis]) > .02f) return false;
    }
    if (remaining) return false;
    driven_ids = occupied;
    return true;
  }
  bool CanReplayVehicles(uint32_t tick) const {
    return tick > last_vehicle_motion || (garage && garage->frame == tick && cursor.tick > settle_until);
  }
  SetupInputs prefix;
  uint32_t End() const { return first_tick + uint32_t(frames.size()); }
  uint32_t Limit() const { return rolling ? rolling_limit : max_ticks; }
  const Pair* Find(uint32_t tick) const {
    return tick >= first_tick && tick < End() ? &frames[tick - first_tick] : nullptr;
  }
  std::map<uint32_t, Admission> joins;
  void RecordJoin(const Admission& a) {
    if (!valid || a.tick < cursor.tick || a.tick >= Limit() ||
        !Bit(a.slot) || cursor.mask != Bit(a.slot)-1 || !joins.emplace(a.tick, a).second) valid = false;
  }
  std::optional<Checkpoint> checkpoint;
  bool Retain(Checkpoint capture) {
    if (!valid || capture.resume.format != format || capture.resume.settings.epoch != cursor.epoch || !Find(capture.tick) ||
        (checkpoint && capture.tick <= checkpoint->tick) || !capture.Valid()) return false;
    const auto& pair = *Find(capture.tick);
    if (LoadBE16(pair.input.data(), 9) != capture.resume.settings.mask ||
        LoadBE64(pair.input.data(), 13) != capture.hash || !LoadBE32(pair.world.data(), 19)) return false;
    if (capture.parked) {
      auto bytes = pair.world;
      bytes[0] = WorldFrame::kType;
      const auto sample = WorldFrame::Decode(1, cursor.epoch, bytes);
      if (!sample || !capture.parked->Matches(*sample)) return false;
    }
    checkpoint = std::move(capture);
    return true;
  }
  bool valid = true;
  explicit History(const ReplayStart& start, bool roll = false)
      : manifest(start.Encode()), format(start.format), cursor(start.settings), rolling(roll) {
    valid = !manifest.empty();
  }
  void Input(const Frame& f) {
    if (pending.size() >= 16) valid = false;
    if (valid) pending.push_back(f);
  }
  void World(const Bytes& b, const std::array<uint32_t, kSeats>& occupied = {}) {
    if (!valid) return;
    const auto w = WorldFrame::Decode(1, cursor.epoch, b);
    const auto event = joins.find(cursor.tick);
    if (pending.empty() || !w || cursor.tick >= Limit() ||
        !AcceptHistory(cursor, pending.front(), *w, event == joins.end() ? nullptr : &event->second)) {
      valid = false;
      return;
    }
    // Keep the recorded startup actions independently of the sliding
    // world history. Never renumber ticks or rebase the input hash.
    if (rolling) {
      if (w->frame < setup_ticks) prefix.Append(pending.front(), cursor.mask);
      if (idle_gap && w->frame < traffic_setup_ticks) {
        const auto& f = pending.front();
        if (!w->blasts.empty() || occupied != std::array<uint32_t, kSeats>{} ||
            (w->frame >= setup_ticks && (prefix.frames.size() != setup_ticks ||
                f != Frame{w->frame, prefix.frames.back().mask, prefix.frames.back().pvp,
                           prefix.frames.back().bubbles, f.checksum})))
          idle_gap = false;
      }
      // A parked checkpoint does not reproduce the traffic generator's
      // history. Stop allowing the wake exception at the first deviation.
      if (garage && !TrackGarage(*w, occupied)) garage.reset();
      for (const auto& car : w->cars) {
        if (car.velocity != Point{} || car.spin != Point{}) {
          last_vehicle_motion = w->frame;
          break;
        }
      }
    }
    if (frames.size() == max_ticks) {
      joins.erase(first_tick);
      frames.pop_front();
      ++first_tick;
      if (checkpoint && checkpoint->tick < first_tick) checkpoint.reset();
      if (garage && garage->frame < first_tick) garage.reset();
    }
    auto& pair = frames.emplace_back(pending.front().Bundle(cursor.epoch), b);
    pair.input[0] = bundle;
    pair.world[0] = snapshot;
    pending.pop_front();
  }
  template<class Send>
  void Respond(uint32_t first, const Send& send, uint32_t until = rolling_limit) const {
    if (!valid) return;
    if (first == opening) {
      if (first_tick) return;
      for (size_t offset = 0; offset < manifest.size(); offset += page_bytes) {
        auto data = Header(page, cursor.epoch, uint32_t(offset));
        data.resize(11);
        StoreBE16(data.data(), 9, uint16_t(manifest.size()));
        data.insert(data.end(), manifest.begin()+offset,
                    manifest.begin()+std::min(offset+page_bytes, manifest.size()));
        send(data);
      }
      return;
    }
    if (first < first_tick) return;
    for (uint32_t i = first; i < End() && i < until && i-first < window; ++i) {
      if (auto it = joins.find(uint32_t(i)); it != joins.end()) {
        auto event = it->second.Encode(cursor.epoch);
        event.front() = prior_join;
        send(event);
      }
      const auto& pair = frames[i - first_tick];
      send(pair.input);
      send(pair.world);
    }
  }
  std::optional<Admission> Verify(int from, Bytes b) const {
    if (b.size() < 31 || b.front() != proof) return {};
    const auto n = b.size()-20;
    WorldCheck check{LoadBE32(b.data(),5), LoadBE32(b.data(),n), LoadBE64(b.data(),n+4)};
    if (!Matches(check, LoadBE64(b.data(),n+12))) return {};
    b.resize(n);
    b.front() = grant;
    auto a = Admission::Decode(cursor.epoch, b, format);
    if (!a || a->slot != from || (cursor.mask & Bit(from))) return {};
    return a;
  }
  bool Matches(const WorldCheck& check, uint64_t hash) const {
    if (!valid || !check.frame || check.frame % 30 || !Find(check.frame) ||
        End()-check.frame > 60) return false;
    const auto& pair = *Find(check.frame);
    return check.count && check.count == LoadBE32(pair.world.data(), 19) &&
           check.sum == LoadBE64(pair.world.data(), 11) && hash == LoadBE64(pair.input.data(), 13);
  }
};

struct Receiver {
  Bytes manifest;
  unsigned pages = 0;
  std::optional<ReplayStart> start;
  std::optional<ReplayCursor> cursor;
  std::map<uint32_t, Admission> joins;
  std::map<uint32_t, Frame> inputs;
  std::map<uint32_t, WorldFrame> samples;
  std::map<uint32_t, uint64_t> hashes;
  bool Receive(uint32_t epoch, Bytes b, CampaignFormat format = {}) {
    if (b.size() < 9 || b.size() > 1400) return false;
    if (b[0] == page) {
      if (start || b.size() <= 11 || LoadBE32(b.data(), 1) != epoch) return false;
      const auto offset = LoadBE32(b.data(), 5);
      const unsigned size = LoadBE16(b.data(), 9);
      if (!size || size > 4096 || offset >= size || offset % page_bytes ||
          b.size() != 11 + std::min(size-offset, page_bytes) ||
          (!manifest.empty() && manifest.size() != size)) return false;
      manifest.resize(size);
      std::copy(b.begin()+11, b.end(), manifest.begin()+offset);
      pages |= 1u << (offset/page_bytes);
      if (pages == (1u << ((size+page_bytes-1)/page_bytes))-1) {
        auto decoded = ReplayStart::Decode(manifest, format);
        if (!decoded || decoded->settings.epoch != epoch) return false;
        start = std::move(*decoded);
        cursor.emplace(start->settings);
      }
      return true;
    }
    if (!cursor || epoch != cursor->epoch) return false;
    if (b[0] == prior_join) {
      b[0] = grant;
      const auto a = Admission::Decode(epoch, b, format);
      if (!a || a->tick-cursor->tick >= window || a->tick >= max_ticks) return false;
      auto [it, inserted] = joins.try_emplace(a->tick, *a);
      return inserted || it->second == *a;
    }
    if (b[0] == bundle) {
      b[0] = Frame::kBundle;
      auto f = Frame::Decode(epoch, b);
      if (!f || f->tick-cursor->tick >= window) return false;
      inputs.try_emplace(f->tick, *f);
    } else if (b[0] == snapshot) {
      b[0] = WorldFrame::kType;
      auto w = WorldFrame::Decode(1, epoch, b);
      if (!w || w->frame-cursor->tick >= window) return false;
      samples.try_emplace(w->frame, std::move(*w));
    } else return false;
    return true;
  }
};
}  // namespace jip
}  // namespace crackdown::mp16
