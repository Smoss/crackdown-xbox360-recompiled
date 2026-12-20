#pragma once

#include "mp16/replay.h"
#include <string>

namespace crackdown::mp16 {
// Pull by the first unconsumed tick. The response can be reordered or
// partially lost without stalling any current player's input stream.
namespace jip {
constexpr uint8_t pull = 32, page = 33, bundle = 34, snapshot = 35, proof = 36, grant = 37;
constexpr unsigned window = 16, page_bytes = 1200, max_ticks = 9000;
constexpr uint32_t opening = UINT32_MAX;

inline Bytes Header(uint8_t kind, uint32_t epoch, uint32_t tick) {
  Bytes data(9);
  data[0] = kind;
  StoreBE32(data.data(), 1, epoch);
  StoreBE32(data.data(), 5, tick);
  return data;
}

// An empty last seat is open to a newcomer. In a full launch the
// directory must identify the same player in the same vacated seat.
// Do not infer ownership from a name or a requested slot number.
struct LaunchRoster {
  uint16_t initial = 0;
  std::array<std::string, kSeats> players{};

  static uint16_t Full(int slots) {
    return Bit(slots) ? uint16_t(2u * Bit(slots) - 1) : 0;
  }
  static bool Eligible(int slots, uint16_t launch, int seat) {
    if (seat <= 1 || seat > slots || !Bit(slots)) return false;
    return launch == Full(slots) || (seat == slots && launch == Bit(slots)-1);
  }
  bool Allows(int slots, uint16_t active, int seat, const std::string& player) const {
    if (!Eligible(slots, initial, seat) || active != (initial & ~Bit(seat))) return false;
    return !(initial & Bit(seat)) || (!player.empty() && players[seat-1] == player);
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
  static std::optional<Admission> Decode(uint32_t epoch, std::span<const uint8_t> b) {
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
    if (!a.skills.Valid()) return {};
    return a;
  }
  void Apply(Start& start) const {
    start.mask |= Bit(slot);
    start.presets[slot-1] = preset;
    start.skills[slot-1] = skills;
    start.weapons[slot-1] = weapons;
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

struct History {
  Bytes manifest;
  ReplayCursor cursor;
  std::deque<Frame> pending;
  struct Pair { Bytes input, world; };
  std::vector<Pair> frames;
  bool valid = true;
  explicit History(const ReplayStart& start) : manifest(start.Encode()), cursor(start.settings) {
    valid = !manifest.empty();
  }
  void Input(const Frame& f) {
    if (pending.size() >= 16) valid = false;
    if (valid) pending.push_back(f);
  }
  void World(const Bytes& b) {
    if (!valid) return;
    const auto w = WorldFrame::Decode(1, cursor.epoch, b);
    if (pending.empty() || !w || frames.size() >= max_ticks || !cursor.Accept(pending.front(), *w)) {
      valid = false;
      return;
    }
    auto& pair = frames.emplace_back(pending.front().Bundle(cursor.epoch), b);
    pair.input[0] = bundle;
    pair.world[0] = snapshot;
    pending.pop_front();
  }
  template<class Send>
  void Respond(uint32_t first, const Send& send) const {
    if (!valid) return;
    if (first == opening) {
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
    for (size_t i = first; i < frames.size() && i-first < window; ++i) {
      send(frames[i].input);
      send(frames[i].world);
    }
  }
  std::optional<Admission> Verify(int from, Bytes b) const {
    if (b.size() < 31 || b.front() != proof) return {};
    const auto n = b.size()-20;
    WorldCheck check{LoadBE32(b.data(),5), LoadBE32(b.data(),n), LoadBE64(b.data(),n+4)};
    if (!Matches(check, LoadBE64(b.data(),n+12))) return {};
    b.resize(n);
    b.front() = grant;
    auto a = Admission::Decode(cursor.epoch, b);
    if (!a || a->slot != from || (cursor.mask & Bit(from))) return {};
    return a;
  }
  bool Matches(const WorldCheck& check, uint64_t hash) const {
    if (!valid || !check.frame || check.frame % 30 || check.frame >= frames.size() ||
        frames.size()-check.frame > 60) return false;
    const auto& pair = frames[check.frame];
    return check.count && check.count == LoadBE32(pair.world.data(), 19) &&
           check.sum == LoadBE64(pair.world.data(), 11) && hash == LoadBE64(pair.input.data(), 13);
  }
};

struct Receiver {
  Bytes manifest;
  unsigned pages = 0;
  std::optional<ReplayStart> start;
  std::optional<ReplayCursor> cursor;
  std::map<uint32_t, Frame> inputs;
  std::map<uint32_t, WorldFrame> samples;
  std::map<uint32_t, uint64_t> hashes;
  bool Receive(uint32_t epoch, Bytes b) {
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
        auto decoded = ReplayStart::Decode(manifest);
        if (!decoded || decoded->settings.epoch != epoch) return false;
        start = std::move(*decoded);
        cursor.emplace(start->settings);
      }
      return true;
    }
    if (!cursor || epoch != cursor->epoch) return false;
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
