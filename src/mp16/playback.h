#pragma once

#include <atomic>
#include <cstdint>

namespace crackdown::mp16 {
// Highest exclusive input tick paired with an authoritative world packet
// for accelerated local replay. Live simulation always leaves this at zero.
inline std::atomic<uint32_t> replay_ready{0};
// A large relocation can enqueue a district's traffic assets at once.
// Let the guest limiter run while the loader catches up, without
// restoring output or changing the simulation step.
inline thread_local bool replay_streaming = false;
inline std::atomic<uint64_t> muted_frames{0};
void SetReplayReady(uint32_t tick);
}  // namespace crackdown::mp16
