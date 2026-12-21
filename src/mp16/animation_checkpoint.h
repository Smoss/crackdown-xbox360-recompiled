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

struct AgentMotion {
  AnimationPose skeleton, from, to, inactive;
  std::array<float, 2> clocks{};
  Point offset{};
  std::array<uint8_t, 2> prior{};
  uint8_t transition = 0;
  Point target{}, ground{}, contact{}, drift{}, blend{};
  float elapsed = 0, previous = 0;
  uint8_t variant = 0, contact_flag = 0;
  bool operator==(const AgentMotion&) const = default;
  bool Valid() const {
    return inactive.Valid() && std::abs(clocks[0]) <= 3600.f && std::abs(clocks[1]) <= 3600.f &&
           from.Valid() && to.Valid() && Bounded(offset, 100) &&
           prior[0] < 32 && prior[1] < 32 && (transition == 0 || transition == 2) &&
           skeleton.Valid() && (contact_flag == 0 || contact_flag == 4) &&
           Bounded(contact) && Bounded(drift, 500) && Bounded(blend, 3600) &&
           Bounded(target) && Bounded(ground) && std::abs(elapsed) <= 3600.f &&
           std::abs(previous) <= 3600.f;
  }
};

// TU6 retains the closest camera obstruction across frames even
// when the next collision query returns a more distant surface.
struct CameraHistory {
  float fraction = 1, clear_time = 0, collision = 0, blocked_time = 0;
  bool operator==(const CameraHistory&) const = default;
  bool Valid() const {
    return fraction >= 0 && fraction <= 1 && clear_time >= 0 && clear_time <= 86400 &&
           (collision == 0 || collision == 1) && blocked_time >= 0 && blocked_time <= 2;
  }
};

// One bounded record per occupied seat, separate from the checkpoint header.
// No clip pointers, allocator state or guest object identities cross runs.
struct AgentAnimation {
  AnimationPose upper, root;
  std::array<AnimationLayer, 6> layers{};
  std::optional<ActionPose> action;
  std::optional<AgentMotion> motion;
  std::optional<CameraHistory> camera;
  std::optional<uint32_t> idle_remaining;
  // TU6 action 15 retains these two selectors across regeneration.
  using Selectors = std::array<uint8_t, 2>;
  std::optional<Selectors> selectors;
  // TU6 includes bit 5 of the animation flags in the character checksum.
  std::optional<bool> transition_bit5;

  static constexpr size_t bytes = 17 + 2*48 + 6*72;
  static constexpr size_t extended_bytes = bytes + 48 + 4*12 + 4;
  static constexpr size_t motion_bytes = extended_bytes + 4*48 + 6*12 + 16 + 5;
  static constexpr size_t camera_bytes = motion_bytes + 4*4;
  static constexpr size_t idle_bytes = camera_bytes + 4;
  static constexpr size_t selector_bytes = idle_bytes + 2;
  static constexpr size_t flags_bytes = selector_bytes + 1;
  static bool KnownSelectors(Selectors pair) {
    return pair == Selectors{0, 4} || pair == Selectors{9, 3};
  }
  bool operator==(const AgentAnimation&) const = default;

  bool Valid() const {
    return (!transition_bit5 || selectors) && (!selectors || (idle_remaining && KnownSelectors(*selectors))) &&
           (!idle_remaining || (camera && *idle_remaining < 2000)) &&
           (!camera || (motion && camera->Valid())) &&
           (!motion || (action && motion->Valid())) && (!action || action->Valid()) && upper.Valid() && root.Valid() &&
           std::all_of(layers.begin(), layers.end(), [](const auto& layer) { return layer.Valid(); });
  }
  Bytes Encode(int seat, uint32_t tick, uint64_t hash) const {
    if (!Bit(seat) || !tick || !Valid()) return {};
    Bytes data(transition_bit5 ? flags_bytes : selectors ? selector_bytes : idle_remaining ? idle_bytes : camera ? camera_bytes :
               motion ? motion_bytes : action ? extended_bytes : bytes);
    StoreBE32(data.data(), 0, transition_bit5 ? 0x414e4937 : selectors ? 0x414e4936 : idle_remaining ? 0x414e4935 : camera ? 0x414e4934 :
              motion ? 0x414e4933 : action ? 0x414e4932 : 0x414e4931);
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
    if (motion) {
      pose(motion->inactive);
      for (float v : motion->clocks) put(std::bit_cast<uint32_t>(v));
      pose(motion->skeleton);
      pose(motion->from);
      pose(motion->to);
      for (float v : motion->offset) put(std::bit_cast<uint32_t>(v));
      for (auto v : motion->prior) data[offset++] = v;
      data[offset++] = motion->transition;
      for (auto point : {motion->target, motion->ground, motion->contact, motion->drift, motion->blend})
        for (float v : point) put(std::bit_cast<uint32_t>(v));
      put(std::bit_cast<uint32_t>(motion->elapsed));
      put(std::bit_cast<uint32_t>(motion->previous));
      data[offset++] = motion->variant;
      data[offset++] = motion->contact_flag;
    }
    if (camera) {
      for (float v : {camera->fraction, camera->clear_time, camera->collision, camera->blocked_time})
        put(std::bit_cast<uint32_t>(v));
    }
    if (idle_remaining) put(*idle_remaining);
    if (selectors) for (auto v : *selectors) data[offset++] = v;
    if (transition_bit5) data[offset++] = *transition_bit5;
    return data;
  }
  static std::optional<AgentAnimation> Decode(std::span<const uint8_t> data, int seat,
                                               uint32_t tick, uint64_t hash) {
    const bool has_flags = data.size() == flags_bytes;
    const bool has_selectors = has_flags || data.size() == selector_bytes;
    const bool has_idle = has_selectors || data.size() == idle_bytes;
    const bool has_camera = has_idle || data.size() == camera_bytes;
    const bool has_motion = has_camera || data.size() == motion_bytes;
    const bool extended = has_motion || data.size() == extended_bytes;
    if ((!extended && data.size() != bytes) || !Bit(seat) || !tick || data[16] != seat ||
        LoadBE32(data.data(), 0) != (has_flags ? 0x414e4937u : has_selectors ? 0x414e4936u : has_idle ? 0x414e4935u : has_camera ? 0x414e4934u :
                                    has_motion ? 0x414e4933u : extended ? 0x414e4932u : 0x414e4931u) ||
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
    if (has_motion) {
      auto& motion = result.motion.emplace();
      pose(motion.inactive);
      for (float& v : motion.clocks) v = number();
      pose(motion.skeleton);
      pose(motion.from);
      pose(motion.to);
      for (float& v : motion.offset) v = number();
      for (auto& v : motion.prior) v = data[offset++];
      motion.transition = data[offset++];
      for (auto* point : {&motion.target, &motion.ground, &motion.contact, &motion.drift, &motion.blend})
        for (float& v : *point) v = number();
      motion.elapsed = number();
      motion.previous = number();
      motion.variant = data[offset++];
      motion.contact_flag = data[offset++];
    }
    if (has_camera) result.camera = CameraHistory{number(), number(), number(), number()};
    if (has_idle) result.idle_remaining = get();
    if (has_selectors) result.selectors = Selectors{data[offset], data[offset+1]};
    if (has_flags) {
      if (data[offset+2] > 1) return {};
      result.transition_bit5 = data[offset+2] != 0;
    }
    if (!result.Valid()) return {};
    return result;
  }
};
}  // namespace crackdown::mp16::jip
