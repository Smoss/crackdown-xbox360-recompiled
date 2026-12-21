#pragma once

#include <istream>
#include <ostream>
#include "mp16/campaign.h"
#include "mp16/world.h"

namespace crackdown::mp16 {
// The replay starts at the same barrier as a live launch. No local
// campaign suffix, controller pointer or machine identity is portable.
struct ReplayStart {
  Start settings;
  CampaignWorld campaign;
  OrbProfiles orbs{};
  CampaignFormat format{};
  // Preserve existing TU6 recordings, including those without world records.
  static uint8_t ManifestVersion(CampaignFormat f) { return f.version == 4 ? 2 : 1; }
  bool operator==(const ReplayStart&) const = default;

  Bytes Encode() const {
    if (settings.keys || !campaign.Valid(format) || !settings.HasSkills() || !format.ValidLoadouts(settings)) return {};
    const auto start = settings.Encode();
    if (start.empty()) return {};
    Bytes b{'M','P','1','6',ManifestVersion(format),0,0,campaign.supplies.count};
    StoreBE16(b.data(), 5, uint16_t(start.size()));
    b.resize(16);
    StoreBE64(b.data(), 8, campaign.supplies.mask);
    b.insert(b.end(), start.begin(), start.end());
    for (int i = 0; i < kSeats; ++i)
      if (settings.mask & Bit(i+1))
        b.insert(b.end(), orbs[i].bits.begin(), orbs[i].bits.end());
    b.insert(b.end(), campaign.records.begin(), campaign.records.end());
    return b;
  }
  static std::optional<ReplayStart> Decode(std::span<const uint8_t> b, CampaignFormat format = {}) {
    if (b.size() < 16 || LoadBE32(b.data(), 0) != 0x4d503136 || b[4] != ManifestVersion(format)) return {};
    const auto length = LoadBE16(b.data(), 5);
    if (length > b.size()-16) return {};
    const auto start = Start::Decode(b.subspan(16, length));
    if (!start || start->keys || !start->HasSkills() || !format.ValidLoadouts(*start)) return {};
    ReplayStart result;
    result.format = format;
    result.settings = *start;
    result.campaign.supplies = {LoadBE64(b.data(), 8), b[7]};
    b = b.subspan(16 + length);
    for (int i = 0; i < kSeats; ++i) {
      if (!(start->mask & Bit(i+1))) continue;
      auto& bits = result.orbs[i].bits;
      if (b.size() < bits.size()) return {};
      std::copy_n(b.begin(), bits.size(), bits.begin());
      b = b.subspan(bits.size());
    }
    if (b.size() != 0 && b.size() != format.WorldBytes()) return {};
    result.campaign.records.assign(b.begin(), b.end());
    if (!result.campaign.Valid(format)) return {};
    return result;
  }
};

// A physics sample belongs to the world *before* the corresponding pad
// bundle. Reject a gap or a mismatched pair before advancing either queue.
struct ReplayCursor {
  uint32_t epoch, tick = 0;
  uint16_t mask;
  uint64_t hash = 0;
  explicit ReplayCursor(const Start& start) : epoch(start.epoch), mask(start.mask) {}

  bool Accept(const Frame& f, const WorldFrame& sample) {
    if (f.tick != tick || sample.frame != tick || f.checksum != hash ||
        (f.mask & ~mask) || !(f.mask & 1) || (!tick && f.mask != mask) ||
        (tick && tick % 30 == 0 && !sample.counted)) return false;
    mask = f.mask;
    hash = f.NextHash();
    ++tick;
    return true;
  }
};

inline bool WriteRecord(std::ostream& out, const Bytes& bytes) {
  if (bytes.empty() || bytes.size() > 4096) return false;
  uint8_t length[2];
  StoreBE16(length, 0, uint16_t(bytes.size()));
  return bool(out.write(reinterpret_cast<const char*>(length), 2)
                 .write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}
inline Bytes ReadRecord(std::istream& in) {
  uint8_t length[2];
  if (!in.read(reinterpret_cast<char*>(length), 2)) return {};
  const auto n = LoadBE16(length, 0);
  if (!n || n > 4096) return {};
  Bytes b(n);
  if (!in.read(reinterpret_cast<char*>(b.data()), n)) return {};
  return b;
}
}  // namespace crackdown::mp16
