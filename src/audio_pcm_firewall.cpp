#include "audio_pcm_firewall.h"

#include <rex/ppc/context.h>
#include <rex/memory/mapped_ptr.h>

#include "guest_memory.h"
#include "mp16/playback.h"

// Codegen midasm hook before the XAudioSubmitRenderDriverFrame call of the mixer callback.
void crackdown_audio_pcm_firewall(PPCRegister& samples) {
  uint8_t* base = crackdown::guest::Membase();
  uint8_t* frame = rex::memory::GuestPtr<uint8_t*>(base, samples.u32);
  const bool silent = crackdown::mp16::replay_ready.load(std::memory_order_relaxed) != 0;
  crackdown::PrepareMixerFrame(frame, silent);
  if (silent) crackdown::mp16::muted_frames.fetch_add(1, std::memory_order_relaxed);
}
