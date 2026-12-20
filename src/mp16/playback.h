#pragma once

#include <atomic>
#include <cstdint>

namespace crackdown::mp16 {
// Highest exclusive input tick paired with an authoritative world packet
// for accelerated local replay. Live simulation always leaves this at zero.
inline std::atomic<uint32_t> replay_ready{0};
inline std::atomic<uint64_t> muted_frames{0};
void SetReplayReady(uint32_t tick);
}  // namespace crackdown::mp16
