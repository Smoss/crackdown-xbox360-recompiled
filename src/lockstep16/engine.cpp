#include "lockstep16/engine.h"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace crackdown::mp16 {
namespace {
constexpr uint8_t kStart = 2, kInput = 0x10, kRequest = 0x12, kRepair = 0x13;
constexpr uint8_t kWorldCheck = 0x14;
constexpr uint32_t kHistory = 256;
constexpr uint64_t kTimeout = 6000;
constexpr size_t kRaceBytes = 1 + 2 * kSeats;
static_assert(21 + kRaceBytes + kSeats * sizeof(Pad) <= 1400);

void Put(Bytes& b, uint64_t n, int size) {
  while (size--) b.push_back(uint8_t(n >> (8 * size)));
}
// Callers check exact packet lengths before reading fixed fields or pads.
uint64_t Get(std::span<const uint8_t> b, size_t offset, size_t size) {
  uint64_t value = 0;
  for (size_t i = 0; i < size; ++i) value = (value << 8) | b[offset + i];
  return value;
}
Bytes Header(uint8_t type, uint32_t epoch, uint32_t tick) {
  Bytes b{type};
  Put(b, epoch, 4);
  Put(b, tick, 4);
  return b;
}
}  // namespace

Bytes Frame::Bundle(uint32_t epoch) const {
  if ((launchers && !tag) || (tag && (!pvp || !(mask & Bit(tag))))) return {};
  if ((race.course && tag) || !race.Valid(mask)) return {};
  Bytes b = Header(kBundle, epoch, tick);
  Put(b, mask, 2);
  b.push_back(uint8_t(pvp | (tag << 1) | (launchers << 6) | (race.course ? 128 : 0)));
  b.push_back(bubbles);
  Put(b, checksum, 8);
  if (race.course) {
    b.push_back(race.course);
    b.insert(b.end(), race.progress.begin(), race.progress.end());
    b.insert(b.end(), race.order.begin(), race.order.end());
  }
  for (int i = 0; i < kSeats; ++i) {
    if (mask & Bit(i + 1)) b.insert(b.end(), pads[i].begin(), pads[i].end());
  }
  return b;
}

std::optional<Frame> Frame::Decode(uint32_t epoch, std::span<const uint8_t> b) {
  if (!epoch || b.size() < 21 || b[0] != kBundle || Get(b, 1, 4) != epoch ||
      ((b[11] >> 1) & 31) > kSeats || !b[12] || b[12] > kSeats) return {};
  const auto active = uint16_t(Get(b, 9, 2));
  const size_t extra = (b[11] & 128) ? kRaceBytes : 0;
  if (!(active & 1) || b.size() != 21 + extra + std::popcount(active) * sizeof(Pad)) return {};
  Frame f{uint32_t(Get(b, 5, 4)), active, (b[11] & 1) != 0, b[12], Get(b, 13, 8)};
  f.tag = (b[11] >> 1) & 31;
  f.launchers = (b[11] & 64) != 0;
  if (f.launchers && !f.tag) return {};
  if (f.tag && (!f.pvp || !(active & Bit(f.tag)))) return {};
  size_t offset = 21 + extra;
  if (extra) {
    f.race.course = b[21];
    std::copy_n(b.begin() + 22, kSeats, f.race.progress.begin());
    std::copy_n(b.begin() + 22 + kSeats, kSeats, f.race.order.begin());
    if (f.tag || !f.race.course || !f.race.Valid(active)) return {};
  }
  for (int i = 0; i < kSeats; ++i) {
    if (!(active & Bit(i + 1))) continue;
    std::copy_n(b.begin() + offset, sizeof(Pad), f.pads[i].begin());
    offset += sizeof(Pad);
  }
  return f;
}

bool Start::Valid() const {
  const bool profiles = HasSkills();
  for (int i = 0; i < kSeats; ++i) {
    if (profiles && (mask & Bit(i + 1))) {
      if (!skills[i].Valid()) return false;
    } else if (skills[i] != AgentSkills{} || weapons[i] != WeaponUnlocks{}) return false;
  }
  return !(keys && late_join) && epoch && (mask & 1) && std::popcount(mask) >= 2 && delay >= 1 && delay <= 12 &&
         bubbles >= 1 && bubbles <= kSeats &&
         std::all_of(presets.begin(), presets.end(), [](uint8_t p) { return p < 8; });
}

Bytes Start::Encode() const {
  if (!Valid()) return {};
  Bytes b = Header(kStart, epoch, seed);
  Put(b, mask, 2);
  b.insert(b.end(), {delay, bubbles, uint8_t(pvp | (late_join << 1) | (keys << 2))});
  b.insert(b.end(), presets.begin(), presets.end());
  static_assert(15 + kSeats * (1 + kProfileBytes) <= 1400);
  if (HasSkills()) {
    for (int i = 0; i < kSeats; ++i)
      if (mask & Bit(i + 1)) b.insert(b.end(), skills[i].data.begin(), skills[i].data.end());
    for (int i = 0; i < kSeats; ++i)
      if (mask & Bit(i + 1)) b.insert(b.end(), weapons[i].begin(), weapons[i].end());
  }
  return b;
}

std::optional<Start> Start::Decode(std::span<const uint8_t> b) {
  if (b.size() < 14 + kSeats || b[0] != kStart || b[13] > 5) return {};
  Start s{uint32_t(Get(b, 1, 4)), uint32_t(Get(b, 5, 4)), uint16_t(Get(b, 9, 2)), b[11], b[12], (b[13] & 1) != 0};
  s.keys = (b[13] & 4) != 0;
  s.late_join = (b[13] & 2) != 0;
  std::copy_n(b.begin() + 14, kSeats, s.presets.begin());
  b = b.subspan(14 + kSeats);
  if (!b.empty()) {
    if (b.size() != std::popcount(s.mask) * kProfileBytes) return {};
    for (int i = 0; i < kSeats; ++i) {
      if (!(s.mask & Bit(i + 1))) continue;
      std::copy_n(b.begin(), AgentSkills::bytes, s.skills[i].data.begin());
      b = b.subspan(AgentSkills::bytes);
    }
    for (int i = 0; i < kSeats; ++i) {
      if (!(s.mask & Bit(i + 1))) continue;
      std::copy_n(b.begin(), s.weapons[i].size(), s.weapons[i].begin());
      b = b.subspan(s.weapons[i].size());
    }
    if (!s.HasSkills()) return {};
  }
  if (!s.Valid()) return {};
  return s;
}

LockstepEngine16::LockstepEngine16(Start start, int slot, uint64_t now, uint32_t first_tick)
    : start_(start), slot_(slot), tick_(first_tick) {
  if (!start.Valid() || !(start.mask & Bit(slot))) throw std::invalid_argument("Invalid MP16 roster");
  last_.fill(now);
  for (uint32_t t = 0; t < start.delay; ++t) inputs_[tick_ + t].present = start.mask;
}

bool LockstepEngine16::ScheduleJoin(int slot, uint32_t tick) {
  if (joining_) return joining_ == slot && join_tick_ == tick;
  if (!Bit(slot) || (mask() & Bit(slot)) || tick < tick_ || tick-tick_ > 256) return false;
  joining_ = slot;
  join_tick_ = tick;
  return true;
}

void LockstepEngine16::Disconnect(int slot) {
  if (slot_ == 1 && slot > 1 && (mask() & Bit(slot)) && !evict_[slot - 1])
    evict_[slot - 1] = tick_ + start_.delay + 2;
}

void LockstepEngine16::Settings(bool pvp, uint8_t bubbles, uint8_t tag, bool launchers, RaceBoard race) {
  if (slot_ != 1 || !bubbles || bubbles > kSeats) return;
  tag_ = pvp && (mask() & Bit(tag)) ? tag : 0;
  launchers_ = tag_ && launchers;
  race_ = tag_ ? RaceBoard{} : race;
  start_.pvp = pvp;
  start_.bubbles = bubbles;
}

void LockstepEngine16::RecordWorld(WorldCheck check, const Send& send) {
  if (!check.frame || check.frame % 30 || check.frame > tick_ || !check.count || check.count > 65536) return;
  if (slot_ == 1) {
    world_checks_.try_emplace(check.frame, check);
    while (world_checks_.size() > 16) world_checks_.erase(world_checks_.begin());
    return;
  }
  auto b = Header(kWorldCheck, start_.epoch, check.frame);
  Put(b, check.count, 4);
  Put(b, check.sum, 8);
  send(1, b);
}

bool LockstepEngine16::Receive(int from, std::span<const uint8_t> b, uint64_t now, const Send& send) {
  if (b.size() < 9 || !(mask() & Bit(from)) || from == slot_ || Get(b, 1, 4) != start_.epoch) return false;
  const auto t = uint32_t(Get(b, 5, 4));
  if (slot_ == 1) {
    if (t < admitted_[from - 1]) return false;
    if (b[0] == kWorldCheck) {
      const auto it = world_checks_.find(t);
      if (b.size() != 21 || it == world_checks_.end() || evict_[from - 1]) return false;
      const auto count = Get(b, 9, 4);
      const auto sum = Get(b, 13, 8);
      if (!count || count > 65536) return false;
      if (!world_drift_ && (count != it->second.count || sum != it->second.sum))
        world_drift_ = Drift{t, from, it->second.sum, sum};
      // A diagnostic packet must never extend an input timeout.
      return true;
    }
    if (b[0] == kRepair) {
      if (b.size() != 9 + sizeof(Pad) || t != tick_ || evict_[from - 1]) return false;
      auto& pending = inputs_[t];
      if (!(pending.present & Bit(from))) {
        std::copy_n(b.begin() + 9, sizeof(Pad), pending.pads[from - 1].begin());
        pending.present |= Bit(from);
      }
      return true;
    }
    if (b[0] != kInput || b.size() != 17 + 3 * sizeof(Pad) || t > tick_ || tick_ - t >= kHistory ||
        evict_[from - 1]) return false;
    // The guest's next unconsumed tick doubles as a resend request.
    if (t < tick_) {
      const auto it = frames_.find(t);
      if (it == frames_.end()) return false;
      if (it->second.checksum != Get(b, 9, 8) && !drift_)
        drift_ = Drift{t, from, it->second.checksum, Get(b, 9, 8)};
      send(from, it->second.Bundle(start_.epoch));
    }
    for (uint32_t i = 0; i < 3 && i <= t; ++i) {
      const auto target = t + start_.delay - i;
      if (target < tick_) continue;
      auto& input = inputs_[target];
      if (input.present & Bit(from)) continue;
      std::copy_n(b.begin() + 17 + i * sizeof(Pad), sizeof(Pad), input.pads[from - 1].begin());
      input.present |= Bit(from);
    }
  } else {
    if (from == 1 && b[0] == kRequest && b.size() == 9) {
      const auto it = inputs_.find(t);
      if (it == inputs_.end() || !(it->second.present & Bit(slot_))) return false;
      Bytes repair = Header(kRepair, start_.epoch, t);
      const auto& pad = it->second.pads[slot_ - 1];
      repair.insert(repair.end(), pad.begin(), pad.end());
      send(1, repair);
      return true;
    }
    if (from != 1 || t < tick_ || t - tick_ > start_.delay) return false;
    auto f = Frame::Decode(start_.epoch, b);
    const auto permitted = mask() | (t >= join_tick_ ? Bit(joining_) : 0);
    if (!f || !(f->mask & Bit(slot_)) || (f->mask & ~permitted)) return false;
    frames_.try_emplace(t, *f);
  }
  last_[from - 1] = now;
  return true;
}

std::optional<Frame> LockstepEngine16::Poll(uint64_t now, const Pad& pad, uint64_t checksum, const Send& send) {
  if (drift_ || host_lost_) return {};
  if (joining_ && tick_ == join_tick_) {
    start_.mask |= Bit(joining_);
    last_[joining_-1] = now;
    evict_[joining_-1] = 0;
    admitted_[joining_-1] = tick_;
    // The new controller cannot have submitted any pre-admission inputs.
    // Prime only its delay window. Preserve every existing seat's pads.
    for (unsigned i = 0; i < start_.delay; ++i) {
      auto& input = inputs_[tick_+i];
      input.pads[joining_-1] = {};
      input.present |= Bit(joining_);
    }
    joining_ = 0;
  }
  auto& capture = inputs_[tick_ + start_.delay];
  if (!(capture.present & Bit(slot_))) {
    capture.pads[slot_ - 1] = pad;
    capture.present |= Bit(slot_);
  }
  Frame f;
  if (slot_ == 1) {
    auto& input = inputs_[tick_];
    for (int i = 1; i < kSeats; ++i) {
      if (!(mask() & Bit(i + 1))) continue;
      if (now - last_[i] >= kTimeout) Disconnect(i + 1);
      if (!evict_[i]) continue;
      if (tick_ >= evict_[i]) start_.mask &= ~Bit(i + 1);
      input.pads[i] = {};
      input.present |= Bit(i + 1);
    }
    if ((input.present & mask()) != mask()) {
      if (now >= retry_) {
        for (int s = 2; s <= kSeats; ++s) {
          if ((mask() & Bit(s)) && !(input.present & Bit(s))) send(s, Header(kRequest, start_.epoch, tick_));
        }
        retry_ = now + 80;
      }
      return {};
    }
    f = Frame{tick_, mask(), start_.pvp, start_.bubbles, checksum, input.pads};
    f.launchers = launchers_;
    if (race_.Valid(f.mask)) f.race = race_;
    if (tag_) f.tag = (mask() & Bit(tag_)) ? tag_ : 1;
    frames_.emplace(tick_, f);
    const Bytes bytes = f.Bundle(start_.epoch);
    for (int s = 2; s <= kSeats; ++s) if (mask() & Bit(s)) send(s, bytes);
  } else {
    if (now - last_[0] >= kTimeout * 2) {
      host_lost_ = true;
      return {};
    }
    if (now >= retry_) {
      Bytes b = Header(kInput, start_.epoch, tick_);
      Put(b, checksum, 8);
      for (uint32_t i = 0; i < 3; ++i) {
        // Late seats with one tick of delay have no pre-join sample.
        const auto it = inputs_.find(tick_ + start_.delay - i);
        const Pad previous = i <= tick_ && it != inputs_.end() ? it->second.pads[slot_ - 1] : Pad{};
        b.insert(b.end(), previous.begin(), previous.end());
      }
      send(1, b);
      retry_ = now + 80;
    }
    auto it = frames_.find(tick_);
    if (it == frames_.end() || (it->second.mask & ~mask())) return {};
    f = it->second;
    if (checksum != f.checksum) {
      drift_ = Drift{tick_, slot_, f.checksum, checksum};
      return {};
    }
    start_.mask = f.mask;
    start_.pvp = f.pvp;
    start_.bubbles = f.bubbles;
    frames_.erase(it);
    retry_ = 0;
  }
  ++tick_;
  if (tick_ >= kHistory) frames_.erase(tick_ - kHistory);
  if (tick_ > kHistory) inputs_.erase(tick_ - kHistory - 1);
  return f;
}
}  // namespace crackdown::mp16
