#pragma once

#include "mp16/join.h"
#include <sstream>

namespace crackdown::mp16::jip {
constexpr uint8_t checkpoint_pull = 39, checkpoint_page = 40, launch_expired = 41;
constexpr unsigned max_checkpoint_bytes = 256 * 1024;
constexpr unsigned checkpoint_window = 8;

// A checkpoint describes the launch roster and can cover one change.
// Successive admissions still need the complete history from launch.
inline bool CheckpointRoom(CampaignFormat format, int slots, uint16_t mask, bool keys) {
  return format.version == 6 && !keys && LaunchRoster::CanLaunch(slots, mask) &&
         std::popcount(mask) >= slots - 1;
}

// The host's untouched launch animation needs the transition flag added
// in ANI7. A moving launch can still use earlier, shorter captures.
struct CheckpointLaunch {
  std::optional<Pose> origin;
  bool moved = false;
  bool CanRestore(const Checkpoint& cp) const {
    const auto host = cp.animations.find(1);
    return moved || (host != cp.animations.end() && host->second.transition_bit5.has_value());
  }
  void Observe(uint32_t tick, const std::optional<Pose>& pose) {
    if (moved || tick < 30 || tick >= setup_ticks || !pose || !pose->Valid() ||
        pose->driving || !pose->health) return;
    if (!origin) origin = pose;
    moved = std::hypot(pose->x - origin->x, pose->z - origin->z) >= 1.f;
  }
};

// Local opt-in belongs to one room only. Probe older hosts with an
// ordinary manifest request when no checkpoint page has arrived.
struct CheckpointChoice {
  bool enabled = false, requested = false, expired = false;
  double fallback_at = 0;

  void Cancel() {
    requested = expired = false;
    fallback_at = 0;
  }
  bool Request(double now, bool partial) {
    if (!enabled) return false;
    if (!requested) {
      requested = true;
      fallback_at = now + 1;
    }
    if (partial || expired || now < fallback_at) return true;
    fallback_at = now + 1;
    return false;
  }
  bool Accept(CampaignFormat format, int slots, bool keys) const {
    return enabled && requested && format.version == 6 && slots >= 3 && slots <= kSeats && !keys;
  }
};

// Pin one immutable export for the duration of a join. New captures
// must not replace pages that a slow receiver is still requesting.
struct CheckpointSender {
  uint32_t tick = 0;
  // Keep both exports immutable. A guest already receiving the short
  // setup must never switch formats halfway through its page requests.
  std::string data, traffic_data;
  bool use_traffic = false;
  void Pin(const History& history) {
    use_traffic = !history.CanReplayVehicles(tick) && !traffic_data.empty();
  }

  // Once a full room loses a player, a reconnect must cross that
  // departure. The host can no longer advance the checkpoint past it.
  // A pinned transfer likewise cannot switch to a newer replay origin.
  uint32_t AdmissionLimit(const History& history, uint16_t initial, bool pinned) const {
    if (!history.rolling || (!pinned && history.cursor.mask == initial)) return history.Limit();
    return std::min(history.Limit(), tick + max_ticks);
  }

  bool CanOffer(const History& history) const {
    return tick && history.valid && (history.CanReplayVehicles(tick) || !traffic_data.empty()) && history.Find(tick);
  }

  bool Prepare(History& history) {
    if (!history.valid || !history.checkpoint || !history.joins.empty()) return false;
    const auto& cp = *history.checkpoint;
    const bool current_garage = history.rolling && cp.parked && cp.parked->stream_cursor &&
                                !cp.parked->cars.empty() && cp.tick + 1 == history.End();
    if ((!current_garage && !history.CanReplayVehicles(cp.tick)) || cp.tick <= settled_ticks ||
        !history.Find(cp.tick) || cp.tick >= history.Limit() ||
        cp.resume.settings.mask != history.cursor.mask || !cp.action_random || !cp.equipment ||
        cp.animations.empty() || SetupDuration(cp) != settled_ticks) return false;
    const auto start = ReplayStart::Decode(history.manifest, history.format);
    if (!start || start->settings.mask != history.cursor.mask) return false;
    SetupInputs prefix = history.prefix;
    for (uint32_t i = uint32_t(prefix.frames.size()); i < setup_ticks; ++i) {
      const auto* pair = history.Find(i);
      if (!pair) return false;
      auto bytes = pair->input;
      if (bytes.empty()) return false;
      bytes.front() = Frame::kBundle;
      const auto f = Frame::Decode(history.cursor.epoch, bytes);
      if (!f || !prefix.Append(*f, history.cursor.mask)) return false;
    }
    auto pair = *history.Find(cp.tick);
    if (pair.input.empty() || pair.world.empty()) return false;
    pair.input.front() = Frame::kBundle;
    pair.world.front() = WorldFrame::kType;
    const auto sample = WorldFrame::Decode(1, history.cursor.epoch, pair.world);
    if (!sample || !sample->blasts.empty() ||
        (!sample->cars.empty() && (!cp.parked || cp.parked->cars.size() != sample->cars.size() ||
                                  !cp.parked->Matches(*sample)))) return false;
    const auto encode = [&](const Checkpoint& capture) -> std::string {
      std::ostringstream out;
      if (!WriteTailStart(out, capture, prefix, cp.tick + max_ticks, start->campaign.records.empty()) ||
          !WriteRecord(out, pair.input) || !WriteRecord(out, pair.world) ||
          out.tellp() > max_checkpoint_bytes) return {};
      return std::move(out).str();
    };
    auto next = encode(cp);
    if (next.empty()) return false;
    // An ineligible capture must not displace the vehicle history for
    // the last usable export. A delayed capture may have missed motion.
    if (current_garage) {
      history.garage = *sample;
      history.driven_ids = {};
      history.settle_until = 0;
      history.wake_mask = 0;
    }
    data = std::move(next);
    traffic_data.clear();
    use_traffic = false;
    if (current_garage && history.idle_gap && !history.last_vehicle_motion &&
        prefix.MatchesIdleGap(cp)) {
      auto extended = cp;
      extended.simulate_idle = true;
      traffic_data = encode(extended);
    }
    tick = cp.tick;
    return true;
  }

  template<class Send>
  void Respond(uint32_t epoch, uint32_t offset, const Send& send) const {
    const auto& payload = use_traffic ? traffic_data : data;
    if (offset % page_bytes || offset >= payload.size()) return;
    for (unsigned n = 0; n < checkpoint_window && offset < payload.size(); ++n, offset += page_bytes) {
      auto page_data = Header(checkpoint_page, epoch, offset);
      page_data.resize(17);
      StoreBE32(page_data.data(), 9, tick);
      StoreBE32(page_data.data(), 13, uint32_t(payload.size()));
      const size_t count = std::min<size_t>(page_bytes, payload.size() - offset);
      page_data.insert(page_data.end(), payload.begin()+offset, payload.begin()+offset+count);
      send(page_data);
    }
  }
};

// Keep one input back until its following physics packet is in the
// channel. The game thread can then wake a sleeping island before the
// first moving sample, even across a page or pump boundary.
struct CheckpointInputs {
  std::optional<Frame> held;

  template<class Submit>
  bool Flush(Submit submit) {
    if (!held) return true;
    if (!submit(*held)) return false;
    held.reset();
    return true;
  }

  template<class Submit>
  bool Push(const Frame& frame, Submit submit) {
    if (held && (held->tick + 1 != frame.tick || !Flush(submit))) return false;
    held = frame;
    return true;
  }
};

struct CheckpointReceiver {
  uint32_t tick = 0, next = 0;
  Bytes data;
  std::vector<bool> received;
  std::optional<Checkpoint> capture;
  SetupInputs prefix;
  uint32_t setup = 0;

  bool Receive(uint32_t epoch, const Bytes& packet) {
    if (capture || packet.size() <= 17 || packet[0] != checkpoint_page ||
        LoadBE32(packet.data(), 1) != epoch) return false;
    const auto offset = LoadBE32(packet.data(), 5);
    const auto frame = LoadBE32(packet.data(), 9);
    const auto size = LoadBE32(packet.data(), 13);
    if (!size || size > max_checkpoint_bytes || offset >= size || offset % page_bytes ||
        frame <= settled_ticks || frame >= rolling_limit || frame % 30 ||
        packet.size() != 17 + std::min(size - offset, page_bytes) ||
        (tick && (frame != tick || size != data.size()))) return false;
    if (!tick) {
      tick = frame;
      data.resize(size);
      received.resize((size + page_bytes - 1) / page_bytes);
    }
    const auto index = offset / page_bytes;
    if (received[index]) return std::equal(packet.begin()+17, packet.end(), data.begin()+offset);
    std::copy(packet.begin()+17, packet.end(), data.begin()+offset);
    received[index] = true;
    while (next < size && received[next/page_bytes]) next += page_bytes;
    return true;
  }
  uint32_t Limit() const { return capture ? tick + max_ticks : max_ticks; }
  bool Complete() const { return tick && next >= data.size(); }

  bool Open(uint32_t epoch, Receiver& receiver) {
    if (!Complete() || receiver.start || capture) return false;
    std::istringstream in(std::string(data.begin(), data.end()));
    auto cp = Checkpoint::Decode(ReadRecord(in));
    const auto length = ReadRecord(in);
    if (!cp || cp->tick != tick || !cp->action_random || !cp->resume.settings.late_join ||
        cp->resume.settings.epoch != epoch || length.size() != 14 || length[4] > 1 ||
        LoadBE32(length.data(), 0) != tick + max_ticks || ReadTailData(in, length, *cp, prefix) ||
        !cp->equipment || SetupDuration(*cp) != (cp->simulate_idle ? traffic_setup_ticks : settled_ticks)) return false;
    const auto boundary = PreviewBoundary(in, *cp);
    if (!boundary || !boundary->blasts.empty() ||
        (cp->parked && !cp->parked->Matches(*boundary)) ||
        (!boundary->cars.empty() && (!cp->parked || cp->parked->cars.size() != boundary->cars.size()))) return false;
    auto input = Frame::Decode(epoch, ReadRecord(in));
    if (!input || ReadRecord(in).empty() || in.peek() != EOF) return false;
    receiver.start = cp->resume;
    if (length[4]) receiver.start->campaign.records.clear();
    receiver.cursor.emplace(receiver.start->settings);
    receiver.cursor->tick = tick;
    receiver.cursor->hash = cp->hash;
    receiver.inputs.emplace(tick, std::move(*input));
    receiver.samples.emplace(tick, *boundary);
    capture = std::move(cp);
    return true;
  }
};
}  // namespace crackdown::mp16::jip
