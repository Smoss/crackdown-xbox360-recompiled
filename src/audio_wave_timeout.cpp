#include "audio_wave_timeout.h"

#include <rex/ppc/hook.h>

#include "frame_pacing.h"
#include "guest_hooks.h"
#include "guest_checked_memory.h"
#include "guest_layout.h"
#include "guest_memory.h"
#include "mp16/audio.h"
#include "mp16/input.h"
#include "online_log.h"
#include "online_runtime.h"

namespace {

crackdown::WaveTimeoutClock g_clock;

}  // namespace

// Wave instance setup: r3 is the pooled instance.
void crackdown::hooks::WaveInstanceSetup(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  g_clock.Reset(ctx.r3.u32);
  original(ctx, base);
}

// Codegen hook after the `addi r11,r11,1` that advances a wave instance's elapsed count: r11 is the count and r30 the
// instance. The compare against the deadline and the stop stay as shipped.
void crackdown_audio_wave_timeout_tick(PPCRegister& elapsed, PPCRegister& instance) {
  elapsed.u64 = elapsed.u32 - 1u + g_clock.Tick(instance.u32, crackdown::OriginalStepsPerUpdate());
}

// TU6 82275270: immediately after loading bank readiness, before taking a
// reference or touching the instance. Never divert an already active voice.
bool crackdown_mp16_wave_distance(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step || ctx.r10.u32 != 2 || ctx.r9.u32 != 0) return false;
  auto* base = guest::Membase();
  if (!base) return false;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  auto readable = [&](uint32_t p, unsigned size) {
    return guest::Plausible(p) && mem.Readable(p, size);
  };
  const auto entry = ctx.r31.u32;
  if (!readable(entry, 101)) return false;
  if (!guest::Load8(base, entry + 100)) return false;
  const auto cue = guest::Load32(base, entry + 32);
  const auto params = guest::Load32(base, entry + 48);
  if (!readable(cue, 128) || !readable(params, 48)) return false;
  const auto emitter = guest::Load32(base, cue + 84);
  const auto group = guest::Load32(base, cue + 124);
  if (!readable(emitter, 209) || !readable(group, 652) ||
      !mp16::DisposableWave(guest::Load8(base, entry + 40), guest::Load8(base, params + 47),
                            guest::Load8(base, emitter + 208))) return false;
  // Validate ownership of the first spatial voice (822750C0, 8227E878).
  if (guest::Load32(base, group) != cue || !guest::Load8(base, group + 4) ||
      guest::Load32(base, group + 16 + 560) != emitter || !mem.Readable(Layout().listener_position, 12)) return false;
  auto point = [&](uint32_t p) -> mp16::Point {
    return {guest::LoadFloat(base, p), guest::LoadFloat(base, p + 4), guest::LoadFloat(base, p + 8)};
  };
  const auto source = point(group + 16 + 624);
  const auto listener = point(Layout().listener_position);
  auto distance = mp16::WaveDistance(source, listener);
  if (!distance) return false;
  // A loopback test can move the listener for one decision only. Do not
  // modify X3DAudio or the guest camera, even during this probe.
  bool probe = false;
  if (*distance <= 250.f && Mp16AudioProbe()) {
    static std::atomic<bool> used{false};
    if (!used.exchange(true)) {
      auto remote = listener;
      remote[0] += 600.f;
      distance = mp16::WaveDistance(source, remote);
      if (!distance) return false;
      probe = true;
    }
  }
  const bool skip = *distance > 250.f;
  if (Mp16StreamingTest()) {
    static std::atomic<unsigned> samples[2]{};
    if (samples[skip].fetch_add(1) < 3)
      CRACKDOWN_ONLINE_EVENT("[MP16]", "audio wave distance={} skip={} probe={}", *distance, skip, probe);
  }
  // 822755A4 advances the cue, reports completion and returns the entry
  // to its free list. With state r9 == 0 it never decrements a bank reference.
  return skip;
}
