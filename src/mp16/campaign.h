#pragma once

#include <algorithm>
#include "lockstep16/engine.h"

namespace crackdown::mp16 {
// TU6's writer caps the complete container at 0x19000 bytes.
constexpr size_t kCampaignLimit = 0x19000;
constexpr size_t kRecordHeader = 20;

// The old container includes the end record. The new writer is sampled
// just before it appends that record. Keep the title-generated checksum
// and version with the skill payload. No other chunk belongs to this edit.
inline std::optional<size_t> SkillRecord(std::span<const uint8_t> data, bool complete) {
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

inline bool UpdateGuestSkills(Bytes& campaign, std::span<const uint8_t> pending) {
  const auto dst = SkillRecord(campaign, true), src = SkillRecord(pending, false);
  if (!dst || !src) return false;
  const auto record = pending.data() + *src;
  AgentSkills profile;
  std::copy_n(record + kRecordHeader, AgentSkills::bytes, profile.data.begin());
  if (!profile.Valid()) return false;
  std::copy_n(record, kRecordHeader + AgentSkills::bytes, campaign.data() + *dst);
  return true;
}
}  // namespace crackdown::mp16
