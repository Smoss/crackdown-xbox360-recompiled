#pragma once

#include "lockstep16/engine.h"
#include "mp16/playback.h"
#include "mp16/boss_notices.h"
#include "mp16/supply.h"
#include "mp16/orbs.h"
#include <atomic>

namespace crackdown::mp16 {
// The UI owns the network pump. Only the guest thread touches guest memory.
// The campaign HUD becomes visible after the opening movie.
// Enter shipped timing before the campaign loads. The renderer and
// lobby continue running while the gameplay simulation waits for peers.
inline std::atomic<bool> launching{false};
inline std::atomic<bool> keys_active{false};
// Stop the diagnostic's travel and firing after the first earned alert.
inline std::atomic<unsigned> patrol_alert{0};
inline constexpr unsigned kRapidPatrolEnd = 42000;
inline std::atomic<uint32_t> campaign_controller{0};
inline std::atomic<unsigned> hud_frames{0};
void ConfigureSpawn(const Start& settings, int slot, const OrbProfiles* orbs = nullptr, int room_slots = 0,
                    bool rolling = false);
bool OrbCollected(uint32_t pickup, int slot = 0);
struct CampaignWorld;
void PrepareCampaign(const CampaignWorld& world, int slot);
inline std::atomic<bool> campaign_error{false};
std::optional<AgentSkills> LoadedSkills(WeaponUnlocks& weapons, OrbProfile& orbs);
inline std::atomic<int> preview_slot{0};
inline std::atomic<int> preview_status{0};
inline std::atomic<uint16_t> physical_mask{0};
inline thread_local uint32_t routed_provider = 0;
uint32_t ControllerProvider(uint32_t controller);
inline std::atomic<bool> fixed_step{false};
enum class LeaveSave { Idle, Requested, Writing, Serialized, Complete, Failed };
inline std::atomic<LeaveSave> leave_save{LeaveSave::Idle};
inline std::atomic<bool> retired_campaign{false};
// The solo Regenerate action opens a local supply map and suspends the world.
inline std::atomic<bool> awaiting_respawn{false};
inline std::atomic<unsigned> respawn_ticks{0};
inline std::atomic<uint64_t> supply_flags{0};
inline SupplyPoints AvailableSupplies() {
  const auto flags = supply_flags.load();
  return {flags & ((uint64_t{1} << 40) - 1), uint8_t(flags >> 40)};
}
namespace jip { struct Admission; }
bool ResumeAgent(const Start& launch, const OrbProfiles& original, jip::Admission& admission);
void StageAdmission(const jip::Admission& admission, bool owner);
inline std::atomic<bool> catching_up{false};
void SetInputSession(uint32_t epoch, int seat = 0);
bool ReadLocalPad(Pad& pad);
bool QueueInputFrame(const Frame& frame);
uint32_t AppliedTicks();
inline BossNotices boss_notices;
}  // namespace crackdown::mp16
