#pragma once

#include <algorithm>
#include <bit>
#include <optional>
#include "mp16/campaign.h"

namespace crackdown::mp16 {
// Only the host can initiate a coordinated save. Repeating both signals
// in the ordered input stream gives them normal lockstep repair coverage.
struct RoomSave {
  static constexpr uint8_t request = 1, closed = 2;
  bool requested = false, active = false;
  uint16_t waiting = 0;

  uint8_t Signal(int slot, bool complete) const {
    if (slot == 1) return requested ? request : 0;
    return active && complete ? closed : 0;
  }
  bool Observe(const Frame& frame) {
    if (!active) {
      if (!(frame.mask & Bit(1)) || frame.pads[0][kRoomSave] != request) return false;
      active = true;
      waiting = frame.mask & ~Bit(1);
      return true;
    }
    // A disconnected seat stops blocking only at its synchronized removal.
    waiting &= frame.mask;
    for (int s = 2; s <= kSeats; ++s)
      if (frame.pads[s-1][kRoomSave] == closed) waiting &= ~Bit(s);
    return false;
  }
  bool CanLeave(int slot, bool complete) const {
    if (!complete) return false;
    if (slot == 1) return active && !waiting;
    return !active;
  }
};

// The directory owns membership. Only the host can freeze it and the
// settings for launch. Before launch each guest owns just its own row.
class Lobby {
 public:
  explicit Lobby(int local, CampaignFormat format = {}, bool keys_available = false)
      : local_(local), format_(format), keys_available_(keys_available && format.version == 6) {}
  bool KeysAvailable() const { return keys_available_; }

  // Mode is part of each ready vote. A delayed vote for a different
  // save policy must never let the host launch the room.
  void SelectKeys(bool enabled) {
    if (locked_ || local_ != 1 || (enabled && !keys_available_) || settings.keys == enabled) return;
    settings.keys = enabled;
    if (enabled) settings.late_join = false;
    ready = 0;
  }
  Start settings;
  uint16_t ready = 0;
  uint16_t loaded = 0;

  void Roster(uint16_t mask) {
    if (locked_) return;
    const auto removed = settings.mask & ~mask;
    for (int s = 1; s <= kSeats; ++s) if (removed & Bit(s)) settings.presets[s - 1] = 0;
    settings.mask = mask;
    ready &= mask;
  }
  void Select(uint8_t preset, bool is_ready) {
    if (preset >= 8 || locked_ || !(settings.mask & Bit(local_))) return;
    settings.presets[local_ - 1] = preset;
    if (is_ready && (!settings.keys || keys_available_)) ready |= Bit(local_);
    else ready &= ~Bit(local_);
  }
  const CampaignWorld& campaign() const { return campaign_; }
  bool Launch(uint32_t epoch, uint32_t seed, CampaignWorld world = {}) {
    if (local_ != 1 || locked_ || ready != settings.mask || !world.Valid(format_)) return false;
    if (settings.keys && (!keys_available_ || world != CampaignWorld{})) return false;
    campaign_ = std::move(world);
    settings.epoch = epoch;
    settings.seed = seed;
    locked_ = settings.Valid();
    return locked_;
  }
  void Adopt(const Start& start, const OrbProfiles& profiles) {
    settings = start;
    orbs_ = profiles;
    locked_ = true;
    ready = loaded = confirmed_ = received_orbs_ = start.mask;
  }
  bool locked() const { return locked_; }
  bool CanRun() const { return locked_ && settings.HasSkills() && confirmed_ == settings.mask; }
  const OrbProfiles& Orbs() const { return orbs_; }
  Bytes OrbPage(unsigned page) const {
    if (page > 1 || local_ != 1 || !settings.HasSkills()) return {};
    Bytes b{11, uint8_t(page), uint8_t(settings.mask >> 8), uint8_t(settings.mask)};
    b.resize(8);
    StoreBE32(b.data(), 4, settings.epoch);
    for (unsigned i = page*8; i < page*8 + 8; ++i)
      if (settings.mask & Bit(i+1))
        b.insert(b.end(), orbs_[i].bits.begin(), orbs_[i].bits.end());
    return b.size() == 8 ? Bytes{} : b;
  }
  void MarkLoaded(const AgentSkills& skills, WeaponUnlocks weapons = {}, const OrbProfile& orbs = {}) {
    if (!locked_ || (loaded & Bit(local_)) || !skills.Valid() || !format_.ValidUnlocks(weapons)) return;
    orbs_[local_-1] = orbs;
    AcceptSkills(local_, skills, weapons);
  }

  // Repeated at 5 Hz until the game's first input. An acknowledgement
  // includes the epoch so old packets cannot start another match.
  Bytes Announcement() const {
    if (local_ == 1) {
      if (locked_) {
        auto b = settings.HasSkills() ? settings.Encode() : Opening();
        b.push_back(CanRun());
        return b;
      }
      Bytes b{1, uint8_t(settings.mask >> 8), uint8_t(settings.mask), uint8_t(ready >> 8), uint8_t(ready),
              settings.bubbles, uint8_t(settings.pvp | (settings.keys << 1))};
      b.insert(b.end(), settings.presets.begin(), settings.presets.end());
      return b;
    }
    if (!(settings.mask & Bit(local_))) return {};
    if (locked_) {
      auto b = settings.Encode();
      if (!settings.HasSkills() && (loaded & Bit(local_))) {
        b = Opening();
        b[0] = 5;
        const auto& row = collected_[local_ - 1].data;
        b.insert(b.end(), row.begin(), row.end());
        const auto& weapons = unlocks_[local_ - 1];
        b.insert(b.end(), weapons.begin(), weapons.end());
        const auto& bits = orbs_[local_ - 1].bits;
        b.insert(b.end(), bits.begin(), bits.end());
        return b;
      }
      b[0] = 4;
      b.push_back(settings.HasSkills() && received_orbs_ == settings.mask);
      return b;
    }
    return {3, settings.presets[local_ - 1], uint8_t(bool(ready & Bit(local_)) | (settings.keys << 1))};
  }
  bool Receive(int from, Bytes b) {
    if (from == local_ || !(settings.mask & Bit(from)) || b.empty()) return false;
    if (local_ == 1) {
      if (!locked_) {
        if (b.size() != 3 || b[0] != 3 || b[1] >= 8 || (b[2] >> 1) != settings.keys) return false;
        settings.presets[from - 1] = b[1];
        if (b[2] & 1) ready |= Bit(from);
        else ready &= ~Bit(from);
        return true;
      }
      if (b[0] == 5 && !settings.HasSkills()) {
        const auto launch = Opening();
        if (b.size() != launch.size() + kProfileBytes + sizeof(OrbProfile) ||
            !std::equal(launch.begin() + 1, launch.end(), b.begin() + 1)) return false;
        AgentSkills row;
        std::copy_n(b.begin() + launch.size(), AgentSkills::bytes, row.data.begin());
        WeaponUnlocks weapons;
        std::copy_n(b.begin() + launch.size() + AgentSkills::bytes, weapons.size(), weapons.begin());
        OrbProfile orbs;
        std::copy_n(b.begin() + launch.size() + kProfileBytes, orbs.bits.size(), orbs.bits.begin());
        if (!row.Valid() || !format_.ValidUnlocks(weapons) || ((loaded & Bit(from)) &&
            (collected_[from - 1] != row || unlocks_[from - 1] != weapons || orbs_[from-1] != orbs))) return false;
        orbs_[from-1] = orbs;
        AcceptSkills(from, row, weapons);
        return true;
      }
      if (!settings.HasSkills() || b[0] != 4 || b.back() != 1) return false;
      b.pop_back();
      if (b.empty()) return false;
      b[0] = 2;
      if (settings.Encode() != b) return false;
      confirmed_ |= Bit(from);
      return true;
    }
    if (from != 1) return false;
    if (b[0] == 11) {
      if (!locked_ || !(loaded & Bit(local_)) || b.size() < 8 || b[1] > 1 ||
          b[2]*256 + b[3] != settings.mask || LoadBE32(b.data(), 4) != settings.epoch) return false;
      const uint16_t seats = settings.mask & (b[1] ? 0xff00 : 0xff);
      if (!seats || b.size() != 8 + std::popcount(seats)*sizeof(OrbProfile)) return false;
      auto next = orbs_;
      size_t pos = 8;
      for (int s = 1; s <= kSeats; ++s) {
        if (!(seats & Bit(s))) continue;
        auto& bits = next[s-1].bits;
        std::copy_n(b.begin()+pos, bits.size(), bits.begin());
        if ((s == local_ || (received_orbs_ & Bit(s))) && next[s-1] != orbs_[s-1]) return false;
        pos += bits.size();
      }
      orbs_ = next;
      received_orbs_ |= seats;
      return true;
    }
    if (!locked_ && b[0] == 1 && b.size() == 7 + kSeats) {
      if ((b[1] * 256 + b[2]) != settings.mask || !b[5] || b[5] > kSeats || b[6] > 3) return false;
      if (std::any_of(b.begin() + 7, b.end(), [](uint8_t p) { return p >= 8; })) return false;
      ready = (ready & Bit(local_)) | ((b[3] * 256 + b[4]) & settings.mask & ~Bit(local_));
      settings.bubbles = b[5];
      settings.pvp = (b[6] & 1) != 0;
      const bool keys = (b[6] & 2) != 0;
      if (keys != settings.keys) ready &= ~Bit(local_);
      settings.keys = keys;
      for (int s = 1; s <= kSeats; ++s) if (s != local_) settings.presets[s - 1] = b[6 + s];
      return true;
    }
    if ((b[0] != 2 && b[0] != OpeningType()) || b.back() > 1 || !(ready & Bit(local_))) return false;
    const bool run = b.back() != 0;
    if (run && received_orbs_ != settings.mask) return false;
    b.pop_back();
    const bool opening = !b.empty() && b[0] == OpeningType();
    CampaignWorld received;
    if (opening) {
      constexpr size_t header = 14 + kSeats;
      if (run || b.size() < header + 6 || b.size() > header + 6 + CampaignWorld::max_bytes) return false;
      received.supplies.count = b.back();
      b.pop_back();
      for (int i = 0; i < 5; ++i) {
        received.supplies.mask = (received.supplies.mask << 8) | b.back();
        b.pop_back();
      }
      received.records.assign(b.begin() + header, b.end());
      if (!received.Valid(format_) || (locked_ && received != campaign_)) return false;
      b.resize(header);
      b[0] = 2;
    }
    auto start = Start::Decode(b);
    if (!start || start->mask != settings.mask || start->presets[local_ - 1] != settings.presets[local_ - 1])
      return false;
    if (start->keys != settings.keys || (start->keys && (!keys_available_ || received != CampaignWorld{})))
      return false;
    if (start->HasSkills()) {
      if (!format_.ValidLoadouts(*start) || !locked_ || !(loaded & Bit(local_)) ||
          start->skills[local_ - 1] != collected_[local_ - 1] ||
          start->weapons[local_ - 1] != unlocks_[local_ - 1])
        return false;
      Start expected = settings;
      if (!expected.HasSkills()) {
        expected.skills = start->skills;
        expected.weapons = start->weapons;
      }
      if (*start != expected) return false;
    } else {
      if (!opening || (locked_ && settings != *start)) return false;
      campaign_ = std::move(received);
    }
    settings = *start;
    ready = settings.mask;
    locked_ = true;
    if (run) confirmed_ = loaded = settings.mask;
    return true;
  }

 private:
  // Distinguish new campaigns too, before any versioned records exist.
  uint8_t OpeningType() const { return format_.version == 4 ? 12 : 10; }
  OrbProfiles orbs_{};
  uint16_t received_orbs_ = 0;
  // Only the initial launch and its skill reply carry the world. The
  // final sixteen-profile packet remains below the datagram limit.
  Bytes Opening() const {
    static_assert(14 + kSeats + CampaignWorld::max_bytes + 6 + kProfileBytes + sizeof(OrbProfile) <= 1400);
    auto packet = settings.Encode();
    packet[0] = OpeningType();
    packet.insert(packet.end(), campaign_.records.begin(), campaign_.records.end());
    for (int i = 0; i < 5; ++i) packet.push_back(uint8_t(campaign_.supplies.mask >> (8 * i)));
    packet.push_back(campaign_.supplies.count);
    return packet;
  }
  CampaignWorld campaign_;
  void AcceptSkills(int seat, const AgentSkills& skills, WeaponUnlocks weapons) {
    collected_[seat - 1] = skills;
    unlocks_[seat - 1] = weapons;
    loaded |= Bit(seat);
    if (local_ == 1 && loaded == settings.mask) {
      settings.skills = collected_;
      settings.weapons = unlocks_;
      confirmed_ = Bit(1);
    }
  }
  std::array<AgentSkills, kSeats> collected_{};
  std::array<WeaponUnlocks, kSeats> unlocks_{};
  uint16_t confirmed_ = 0;
  int local_;
  CampaignFormat format_;
  bool keys_available_ = false;
  bool locked_ = false;
};
}  // namespace crackdown::mp16
