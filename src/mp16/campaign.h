#pragma once

#include <algorithm>
#include "lockstep16/engine.h"
#include "mp16/supply.h"
#include "mp16/orbs.h"

namespace crackdown::mp16 {
// TU6's writer caps the complete container at 0x19000 bytes.
constexpr size_t kCampaignLimit = 0x19000;
constexpr size_t kRecordHeader = 20;
// TU6 type 17 writes the unlock byte of each 88-byte catalog entry,
// then three big-endian equipment selections.
struct Armory {
  static constexpr size_t count = 24;
  std::array<uint8_t, count + 12> data{};
  WeaponUnlocks Unlocks() const {
    WeaponUnlocks result{};
    for (size_t i = 0; i < count; ++i)
      if (data[i]) result[i/8] |= uint8_t(1u << (i%8));
    return result;
  }
  static bool Valid(std::span<const uint8_t> bytes) {
    return bytes.size() == count + 12 &&
           std::all_of(bytes.begin(), bytes.begin() + count, [](auto b) { return b <= 1; });
  }
};

// TU6's guest-save switch at 825B90F4 keeps these six world records
// ahead of the personal records. No agent records are sent to peers.
struct CampaignWorld {
  Bytes records;
  SupplyPoints supplies;
  bool operator==(const CampaignWorld&) const = default;
  static constexpr size_t max_bytes = 714;
  static constexpr std::array<unsigned, 6> types{4, 5, 6, 15, 19, 8};

  static bool ValidRecord(unsigned type, std::span<const uint8_t> value) {
    switch (type) {
      case 4: return value.size() == 2 && value[0] <= 1 && value[1] <= 1;
      case 5: return value.size() == 150;
      case 6: return value.size() == 8;
      case 15:
        // 826E65A8 reads 21 pairs of flags with two 64-bit values
        // per boss, followed by one more flag per boss in TU6.
        if (value.size() != 399) return false;
        for (size_t i = 0; i < 21; ++i)
          if (value[18*i] > 1 || value[18*i+1] > 1 || value[378+i] > 1) return false;
        return true;
      case 19: // 82469AB8 reads at most sixteen big-endian shorts.
        return value.size() >= 2 && !value[0] && value[1] <= 16 && value.size() == 2u + 2u*value[1];
      case 8: return value.size() == 1 && value[0] <= 1;
      default: return false;
    }
  }

  // Accept an empty world for a new campaign. A nonempty packet has
  // exactly one of each supported record, in native writer order.
  bool Valid() const {
    if (!supplies.Valid()) return false;
    if (records.empty()) return true;
    if (records.size() > max_bytes) return false;
    size_t pos = 0;
    for (const auto type : types) {
      if (records.size() - pos < kRecordHeader) return false;
      const auto p = records.data() + pos;
      const auto size = LoadBE32(p, 16);
      pos += kRecordHeader;
      if (LoadBE32(p, 0) != 0x4352414B || LoadBE32(p, 4) != 6 || LoadBE32(p, 8) != type ||
          size > records.size() - pos) return false;
      const auto value = std::span(records).subspan(pos, size);
      if (!ValidRecord(type, value)) return false;
      uint32_t check = 0;
      for (auto b : value) check ^= b;
      if (check != LoadBE32(p, 12)) return false;
      pos += size;
    }
    return pos == records.size();
  }

  // Extract only world data from a local save. The same walk lets a
  // guest replace the prefix without assuming a fixed offset to skills.
  static std::optional<CampaignWorld> Read(std::span<const uint8_t> save) {
    if (save.size() > kCampaignLimit) return {};
    CampaignWorld world;
    bool personal = false;
    bool weapons = false;
    for (size_t pos = 0; pos + kRecordHeader <= save.size();) {
      const auto p = save.data() + pos;
      const auto type = LoadBE32(p, 8), size = LoadBE32(p, 16);
      if (LoadBE32(p, 0) != 0x4352414B || LoadBE32(p, 4) != 6 ||
          size > save.size() - pos - kRecordHeader) return {};
      pos += kRecordHeader + size;
      if (type == 1) {
        if (size || pos != save.size() || !world.Valid()) return {};
        return world;
      }
      if (type == 10) {
        if (world.supplies.count || !world.supplies.Read({p + kRecordHeader, size})) return {};
        uint32_t check = 0;
        for (auto byte : save.subspan(pos - size, size)) check ^= byte;
        if (check != LoadBE32(p, 12)) return {};
      }
      if (type == 17) {
        if (weapons || !Armory::Valid({p + kRecordHeader, size})) return {};
        weapons = true;
        uint32_t check = 0;
        for (auto byte : save.subspan(pos - size, size)) check ^= byte;
        if (check != LoadBE32(p, 12)) return {};
      }
      if (std::find(types.begin(), types.end(), type) == types.end()) personal = true;
      else {
        if (personal || pos > max_bytes) return {};
        world.records.insert(world.records.end(), p, p + kRecordHeader + size);
      }
    }
    return {};
  }

  std::optional<Bytes> ForGuest(std::span<const uint8_t> local) const {
    if (!Valid()) return {};
    Bytes result = records;
    if (local.empty()) {
      const auto end = result.size();
      result.resize(end + kRecordHeader);
      StoreBE32(result.data() + end, 0, 0x4352414B);
      StoreBE32(result.data() + end, 4, 6);
      StoreBE32(result.data() + end, 8, 1);
    } else {
      const auto prior = Read(local);
      if (!prior) return {};
      local = local.subspan(prior->records.size());
      if (local.size() > kCampaignLimit - result.size()) return {};
      // Read validated every length above. A fresh host must get TU6's
      // starting unlocks even on a machine with a late-game save.
      while (!local.empty()) {
        const auto chunk = local.first(kRecordHeader + LoadBE32(local.data(), 16));
        local = local.subspan(chunk.size());
        if (LoadBE32(chunk.data(), 8) != 10) {
          result.insert(result.end(), chunk.begin(), chunk.end());
          continue;
        }
        if (!supplies.count || prior->supplies.count != supplies.count) continue;
        const auto start = result.size();
        result.insert(result.end(), chunk.begin(), chunk.end());
        auto* header = result.data() + start;
        for (unsigned i = 0; i < supplies.count; ++i)
          header[kRecordHeader + 2*i] = uint8_t(supplies.Open(i));
        uint32_t check = 0;
        for (size_t i = kRecordHeader; i < chunk.size(); ++i) check ^= header[i];
        StoreBE32(header, 12, check);
      }
    }
    return result;
  }
};

// The old container includes the end record. The new writer is sampled
// just before it appends that record. Keep the title-generated checksum
// and version with the skill payload. No other chunk belongs to this edit.
inline std::optional<size_t> SkillRecord(std::span<const uint8_t> data, bool complete,
                                         bool* missing = nullptr) {
  if (missing) *missing = false;
  if (data.size() > kCampaignLimit) return {};
  std::optional<size_t> found;
  for (size_t pos = 0; pos < data.size();) {
    if (data.size() - pos < kRecordHeader) return {};
    auto header = data.data() + pos;
    if (LoadBE32(header, 0) != 0x4352414B || LoadBE32(header, 4) != 6) return {};
    const auto type = LoadBE32(header, 8), length = LoadBE32(header, 16);
    if (length > data.size() - pos - kRecordHeader) return {};
    if (type == 1) {
      if (!complete || length || pos + kRecordHeader != data.size()) return {};
      if (missing) *missing = !found;
      return found;
    }
    if (type == 3) {
      if (found || length != AgentSkills::bytes) return {};
      found = pos;
    }
    pos += kRecordHeader + length;
  }
  return complete ? std::nullopt : found;
}

// Normalize native availability for both load passes. The logical masks
// are exchanged before frame zero and restored only in the local save.
inline bool TransferOrbs(std::span<uint8_t> campaign, OrbProfile& profile, bool loading) {
  bool found = false;
  while (!campaign.empty()) {
    if (campaign.size() < kRecordHeader) return false;
    auto p = campaign.data();
    const auto length = LoadBE32(p, 16);
    if (length > campaign.size() - kRecordHeader) return false;
    if (LoadBE32(p, 8) == 12) {
      if (found || length != 4*OrbProfile::count) return false;
      found = true;
      auto data = campaign.subspan(kRecordHeader, length);
      uint32_t check = 0;
      if (loading) {
        for (auto byte : data) check ^= byte;
        if (check != LoadBE32(p, 12) || !profile.Read(data)) return false;
        OrbProfile{}.Write(data.data());
        check = 0;
      } else {
        profile.Write(data.data());
        for (auto byte : data) check ^= byte;
      }
      StoreBE32(p, 12, check);
    }
    campaign = campaign.subspan(kRecordHeader + length);
  }
  return found || loading;
}

// Reading a type 3 record triggers a second stat refresh (82567928)
// even when it holds the defaults. Stage it outside both native load
// passes so new agents and returning agents run identical initialization.
inline bool StageSkills(Bytes& campaign, std::optional<AgentSkills>& saved) {
  saved.reset();
  bool missing = false;
  const auto offset = SkillRecord(campaign, true, &missing);
  if (!offset) return missing;
  const auto record = campaign.data() + *offset;
  AgentSkills profile;
  std::copy_n(record + kRecordHeader, AgentSkills::bytes, profile.data.begin());
  uint32_t check = 0;
  for (auto b : profile.data) check ^= b;
  if (!profile.Valid() || check != LoadBE32(record, 12)) return false;
  saved = profile;
  auto start = campaign.begin() + *offset;
  campaign.erase(start, start + kRecordHeader + AgentSkills::bytes);
  return true;
}

// A first-time guest has no file for the native guest-save reader to
// copy. Restore the starting bank captured before sharing host unlocks.
inline bool RestoreStartingSupplies(std::span<uint8_t> pending, std::span<const uint8_t> starting) {
  SupplyPoints points;
  if (!points.Read(starting) || !SkillRecord(pending, false)) return false;
  uint8_t* target = nullptr;
  while (!pending.empty()) {
    const auto length = LoadBE32(pending.data(), 16);
    if (LoadBE32(pending.data(), 8) == 10) {
      if (target || length != starting.size()) return false;
      target = pending.data();
    }
    pending = pending.subspan(kRecordHeader + length);
  }
  if (!target) return false;
  std::copy(starting.begin(), starting.end(), target + kRecordHeader);
  uint32_t check = 0;
  for (auto b : starting) check ^= b;
  StoreBE32(target, 12, check);
  return true;
}

inline bool UpdateGuestSkills(Bytes& campaign, std::span<const uint8_t> pending) {
  const auto dst = SkillRecord(campaign, true), src = SkillRecord(pending, false);
  if (!dst || !src) return false;
  const auto record = pending.data() + *src;
  AgentSkills profile;
  std::copy_n(record + kRecordHeader, AgentSkills::bytes, profile.data.begin());
  uint32_t check = 0;
  for (auto b : profile.data) check ^= b;
  if (!profile.Valid() || check != LoadBE32(record, 12)) return false;
  std::copy_n(record, kRecordHeader + AgentSkills::bytes, campaign.data() + *dst);
  return true;
}

// TU6 registers the armory on the first native controller only. Add
// the local catalog to the guest writer before its type 1 terminator.
inline bool UpdateGuestWeapons(Bytes& pending, const Armory& armory) {
  if (!SkillRecord(pending, false) || !Armory::Valid(armory.data)) return false;
  size_t target = pending.size();
  for (size_t pos = 0; pos < pending.size();) {
    const auto p = pending.data() + pos;
    const auto size = LoadBE32(p, 16);
    if (LoadBE32(p, 8) == 17) {
      if (target != pending.size() || size != armory.data.size()) return false;
      target = pos;
    }
    pos += kRecordHeader + size;
  }
  if (target == pending.size()) {
    if (target > kCampaignLimit - 2*kRecordHeader - armory.data.size()) return false;
    pending.resize(target + kRecordHeader + armory.data.size());
  }
  auto p = pending.data() + target;
  StoreBE32(p, 0, 0x4352414B);
  StoreBE32(p, 4, 6);
  StoreBE32(p, 8, 17);
  uint32_t check = 0;
  for (auto byte : armory.data) check ^= byte;
  StoreBE32(p, 12, check);
  StoreBE32(p, 16, uint32_t(armory.data.size()));
  std::copy(armory.data.begin(), armory.data.end(), p + kRecordHeader);
  return true;
}
}  // namespace crackdown::mp16
