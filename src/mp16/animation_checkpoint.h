#pragma once

#include "mp16/world.h"

namespace crackdown::mp16::jip {
// TU6 checks six distinct animation layers. The final
// layer retains its own transform even after leaving a district.
struct AnimationPose {
  std::array<Point, 4> columns{};
  bool operator==(const AnimationPose&) const = default;
  bool Valid() const {
    const auto& [a, b, c, position] = columns;
    if (!Bounded(position)) return false;
    for (int i = 0; i < 3; ++i)
      if (!(std::abs(Distance(columns[i], {}) - 1.f) < .005f)) return false;
    const Point cross{a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    return Distance(cross, c) < .005f;
  }
};

struct AnimationLayer {
  AnimationPose pose;
  uint32_t clip = UINT32_MAX;
  float previous = 0, current = 0, rate = 1;
  uint64_t events = 0;
  bool operator==(const AnimationLayer&) const = default;
  bool Valid() const {
    return pose.Valid() && std::abs(previous) <= 3600.f &&
           std::abs(current) <= 3600.f && std::abs(rate) <= 32.f;
  }
  bool CanResume(uint32_t local) const { return clip != UINT32_MAX && clip == local; }
};

// Action 12 keeps the previous district's pose and sample points.
// Only the three spatial components of each padded vector are portable.
struct ActionPose {
  AnimationPose transform;
  std::array<Point, 4> samples{};
  float height = 0;
  bool operator==(const ActionPose&) const = default;
  bool Valid() const {
    return transform.Valid() && std::abs(height) < 32768.f &&
           std::all_of(samples.begin(), samples.end(), [](const Point& p) { return Bounded(p); });
  }
};

// One bounded record per occupied seat, separate from the CP17 header.
// No clip pointers, allocator state or guest object identities cross runs.
struct AgentAnimation {
  AnimationPose upper, root;
  std::array<AnimationLayer, 6> layers{};
  std::optional<ActionPose> action;
  static constexpr size_t bytes = 17 + 2*48 + 6*72;
  static constexpr size_t extended_bytes = bytes + 48 + 4*12 + 4;
  bool operator==(const AgentAnimation&) const = default;

  bool Valid() const {
    return (!action || action->Valid()) && upper.Valid() && root.Valid() &&
           std::all_of(layers.begin(), layers.end(), [](const auto& layer) { return layer.Valid(); });
  }
  Bytes Encode(int seat, uint32_t tick, uint64_t hash) const {
    if (!Bit(seat) || !tick || !Valid()) return {};
    Bytes data(action ? extended_bytes : bytes);
    StoreBE32(data.data(), 0, action ? 0x414e4932 : 0x414e4931);  // ANI2 / ANI1
    StoreBE32(data.data(), 4, tick);
    StoreBE64(data.data(), 8, hash);
    data[16] = uint8_t(seat);
    size_t offset = 17;
    auto put = [&](uint32_t word) {
      StoreBE32(data.data(), offset, word);
      offset += 4;
    };
    auto pose = [&](const AnimationPose& p) {
      for (const auto& column : p.columns)
        for (float v : column) put(std::bit_cast<uint32_t>(v));
    };
    pose(upper);
    pose(root);
    for (const auto& layer : layers) {
      pose(layer.pose);
      put(layer.clip);
      for (float v : {layer.previous, layer.current, layer.rate}) put(std::bit_cast<uint32_t>(v));
      put(uint32_t(layer.events >> 32));
      put(uint32_t(layer.events));
    }
    if (action) {
      pose(action->transform);
      for (const auto& sample : action->samples)
        for (float v : sample) put(std::bit_cast<uint32_t>(v));
      put(std::bit_cast<uint32_t>(action->height));
    }
    return data;
  }
  static std::optional<AgentAnimation> Decode(std::span<const uint8_t> data, int seat,
                                               uint32_t tick, uint64_t hash) {
    const bool extended = data.size() == extended_bytes;
    if ((!extended && data.size() != bytes) || !Bit(seat) || !tick || data[16] != seat ||
        LoadBE32(data.data(), 0) != (extended ? 0x414e4932u : 0x414e4931u) ||
        LoadBE32(data.data(), 4) != tick ||
        LoadBE64(data.data(), 8) != hash) return {};
    size_t offset = 17;
    auto get = [&]() {
      const auto word = LoadBE32(data.data(), offset);
      offset += 4;
      return word;
    };
    auto number = [&]() { return std::bit_cast<float>(get()); };
    auto pose = [&](AnimationPose& p) {
      for (auto& column : p.columns)
        for (float& v : column) v = number();
    };
    AgentAnimation result;
    pose(result.upper);
    pose(result.root);
    for (auto& layer : result.layers) {
      pose(layer.pose);
      layer.clip = get();
      layer.previous = number();
      layer.current = number();
      layer.rate = number();
      layer.events = uint64_t(get()) << 32;
      layer.events |= get();
    }
    if (extended) {
      auto& action = result.action.emplace();
      pose(action.transform);
      for (auto& sample : action.samples)
        for (float& v : sample) v = number();
      action.height = number();
    }
    if (!result.Valid()) return {};
    return result;
  }
};
}  // namespace crackdown::mp16::jip
