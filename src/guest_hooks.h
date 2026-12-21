#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace crackdown::hooks {

using GuestFunction = void (*)(PPCContext&, uint8_t*);

// Replacements for guest functions. The host code behind them is the same in every recompiled guest; the bindings in
// guest_bindings_base.cpp and guest_bindings_tu6.cpp say which guest function each one replaces, and `original` is that
// function's own code.
void FilterPadState(PPCContext&, uint8_t*, GuestFunction original);
void FilterKeystroke(PPCContext&, uint8_t*, GuestFunction original);
void CameraConstructed(PPCContext&, uint8_t*, GuestFunction original);
void AudioBarrier(PPCContext&, uint8_t*, GuestFunction original);
void AudioResetEvent(PPCContext&, uint8_t*);
void AudioMixerCallback(PPCContext&, uint8_t*, GuestFunction original);
void WaveInstanceSetup(PPCContext&, uint8_t*, GuestFunction original);
void AudioReleaseHandle(PPCContext&, uint8_t*, GuestFunction original);

void DamageEntry(PPCContext&, uint8_t*, GuestFunction original);
void FireWeaponTracked(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CharacterImpulse(PPCContext&, uint8_t*, GuestFunction original);
void Mp16WaterHeight(PPCContext&, uint8_t*, GuestFunction original);
void Mp16TrafficDriver(PPCContext&, uint8_t*, GuestFunction);
void Mp16VehicleTick(PPCContext&, uint8_t*, GuestFunction);
void Mp16CrowdNodes(PPCContext&, uint8_t*, GuestFunction);
void Mp16SpatialQuery(PPCContext&, uint8_t*, GuestFunction);
void Mp16CrowdGrid(PPCContext&, uint8_t*, GuestFunction);
void Mp16GridInsert(PPCContext&, uint8_t*, GuestFunction);
void Mp16LeaderboardRows(PPCContext&, uint8_t*, GuestFunction);
void Mp16KeysActivate(PPCContext&, uint8_t*, GuestFunction);
void Mp16KeysLaunch(PPCContext&, uint8_t*, GuestFunction);
void Mp16RaceGate(PPCContext&, uint8_t*, GuestFunction);
void Mp16Blast(PPCContext&, uint8_t*, GuestFunction);
void VehicleDamage(PPCContext&, uint8_t*, GuestFunction original);
void EngineTorque(PPCContext&, uint8_t*, GuestFunction original);
void WalkVelocity(PPCContext&, uint8_t*, GuestFunction original);
void JumpLaunch(PPCContext&, uint8_t*, GuestFunction original);

void CrtMemcpy(PPCContext&, uint8_t*, GuestFunction original);
void CrtMemmove(PPCContext&, uint8_t*, GuestFunction original);
void CrtMemset(PPCContext&, uint8_t*, GuestFunction original);

void EntityDestroyed(PPCContext&, uint8_t*, GuestFunction original);

void FrameLoop(PPCContext&, uint8_t*, GuestFunction original);
void SimulationUpdate(PPCContext&, uint8_t*, GuestFunction original);
void FrameDelta(PPCContext&, uint8_t*);
void TimingUpdate(PPCContext&, uint8_t*, GuestFunction original);
void FrameTimer(PPCContext&, uint8_t*, GuestFunction original);
void PresentInterval(PPCContext&, uint8_t*, GuestFunction original);
void SwapPacket(PPCContext&, uint8_t*, GuestFunction original);
void SwapCallback(PPCContext&, uint8_t*, GuestFunction original);
void SwapBuilder(PPCContext&, uint8_t*, GuestFunction original);

void GpuFence(PPCContext&, uint8_t*, GuestFunction original);
void GpuPoll(PPCContext&, uint8_t*, GuestFunction original);

void MenuPopupOpen(PPCContext&, uint8_t*, GuestFunction original);
void MenuPopupYes(PPCContext&, uint8_t*, GuestFunction original);
void MenuPopupNo(PPCContext&, uint8_t*, GuestFunction original);
void MenuPopupDestroyed(PPCContext&, uint8_t*, GuestFunction original);
void MenuStringById(PPCContext&, uint8_t*, GuestFunction original);
void MenuBlockDestroyed(PPCContext&, uint8_t*, GuestFunction original);

void AimUpdate(PPCContext&, uint8_t*, GuestFunction original);
void CameraUpdate(PPCContext&, uint8_t*, GuestFunction original);

void Mp16ControllerUpdate(PPCContext&, uint8_t*, GuestFunction original);
void Mp16ReadProvider(PPCContext&, uint8_t*, GuestFunction original);
void Mp16ControllerProvider(PPCContext&, uint8_t*, GuestFunction original);
void Mp16ReleaseController(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CostumePool(PPCContext&, uint8_t*, GuestFunction original);
void Mp16DistrictSpawn(PPCContext&, uint8_t*, GuestFunction original);
void Mp16UnregisterEntity(PPCContext&, uint8_t*, GuestFunction original);
void Mp16StreamContains(PPCContext&, uint8_t*, GuestFunction original);
void Mp16StreamContainsOther(PPCContext&, uint8_t*, GuestFunction original);
void Mp16StreamFade(PPCContext&, uint8_t*, GuestFunction original);
void Mp16StreamPriority(PPCContext&, uint8_t*, GuestFunction original);
void Mp16AiTrackerOwner(PPCContext&, uint8_t*, GuestFunction original);
void Mp16NearestAgent(PPCContext&, uint8_t*, GuestFunction original);
void Mp16IndexedAgent(PPCContext&, uint8_t*, GuestFunction original);
void Mp16GangEvent(PPCContext&, uint8_t*, GuestFunction original);
void Mp16UnlockSupply(PPCContext&, uint8_t*, GuestFunction original);
void Mp16LoadWorld(PPCContext&, uint8_t*, GuestFunction original);
void Mp16ReadCampaign(PPCContext&, uint8_t*, GuestFunction original);
void Mp16OrbCollected(PPCContext&, uint8_t*, GuestFunction original);
void Mp16BossDossier(PPCContext&, uint8_t*, GuestFunction original);
void Mp16BossDeathCamera(PPCContext&, uint8_t*, GuestFunction original);
void Mp16BossPresentation(PPCContext&, uint8_t*, GuestFunction original);
void Mp16BossKilled(PPCContext&, uint8_t*, GuestFunction original);
void Mp16FinishCampaign(PPCContext&, uint8_t*, GuestFunction original);
void Mp16SaveCompleted(PPCContext&, uint8_t*, GuestFunction original);
void Mp16RequestSave(PPCContext&, uint8_t*, GuestFunction original);
void Mp16SaveSkills(PPCContext&, uint8_t*, GuestFunction original);
void Mp16GangDecay(PPCContext&, uint8_t*, GuestFunction original);
void Mp16SquadCandidate(PPCContext&, uint8_t*, GuestFunction original);
void Mp16TrafficOccupant(PPCContext&, uint8_t*, GuestFunction original);
void Mp16GangVehicle(PPCContext&, uint8_t*, GuestFunction original);
void Mp16DistrictSkill(PPCContext&, uint8_t*, GuestFunction original);
void Mp16GangRating(PPCContext&, uint8_t*, GuestFunction original);
void Mp16InitialRoute(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CrowdCandidate(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CityVehicleFlag(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CityVehicleState(PPCContext&, uint8_t*, GuestFunction original);
void Mp16SpawnTransform(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CharacterPool(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CameraProperties(PPCContext&, uint8_t*, GuestFunction original);
void Mp16PerceptionProfile(PPCContext&, uint8_t*, GuestFunction original);
void Mp16PlayerPool(PPCContext&, uint8_t*, GuestFunction original);
void Mp16Register(PPCContext&, uint8_t*, GuestFunction original);
void Mp16BindMember(PPCContext&, uint8_t*, GuestFunction original);
void Mp16Input(PPCContext&, uint8_t*, GuestFunction original);
void GameplayInput(PPCContext&, uint8_t*, GuestFunction original);

void TargetingInput(PPCContext&, uint8_t*, GuestFunction original);
void TargetLock(PPCContext&, uint8_t*, GuestFunction original);
void AimRay(PPCContext&, uint8_t*, GuestFunction original);
void FindBestTarget(PPCContext&, uint8_t*, GuestFunction original);

void EngineMovie(PPCContext&, uint8_t*, GuestFunction original);
void Mp16Dossier(PPCContext&, uint8_t*, GuestFunction original);
void Mp16CampaignVideo(PPCContext&, uint8_t*, GuestFunction original);
void PlayVideo(PPCContext&, uint8_t*, GuestFunction original);
void SequenceFrame(PPCContext&, uint8_t*, GuestFunction original);

void ApplyLanguage(PPCContext&, uint8_t*, GuestFunction original);
void DlcDigestCheck(PPCContext&, uint8_t*, GuestFunction original);
void MusicSliderShown(PPCContext&, uint8_t*, GuestFunction original);
void VoiceSliderShown(PPCContext&, uint8_t*, GuestFunction original);
void VehicleAction(PPCContext&, uint8_t*, GuestFunction original);
void SystemLinkHandlerBound(PPCContext&, uint8_t*, GuestFunction original);

void OrbConstructed(PPCContext&, uint8_t*, GuestFunction original);
void OrbDestroyed(PPCContext&, uint8_t*, GuestFunction original);
void OrbMapViewConstructed(PPCContext&, uint8_t*, GuestFunction original);
void OrbMapViewDestroyed(PPCContext&, uint8_t*, GuestFunction original);
void OrbFrontendScreenConstructed(PPCContext&, uint8_t*, GuestFunction original);
void OrbFrontendScreenDestroyed(PPCContext&, uint8_t*, GuestFunction original);
void OrbListDescriptorShown(PPCContext&, uint8_t*, GuestFunction original);
void OrbListDescriptorPosition(PPCContext&, uint8_t*, GuestFunction original);
void OrbMinimapProjection(PPCContext&, uint8_t*, GuestFunction original);

// Online play: the title's Xbox LIVE profile and session wrappers (online_live_hooks.cpp).
void LiveSigninState(PPCContext&, uint8_t*, GuestFunction original);
void LiveCheckPrivilege(PPCContext&, uint8_t*, GuestFunction original);
void LiveGetXuid(PPCContext&, uint8_t*, GuestFunction original);
void LiveGetName(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionCreate(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionDelete(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionLeave(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionStart(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionEnd(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionSearch(PPCContext&, uint8_t*, GuestFunction original);
void LiveSessionSearchById(PPCContext&, uint8_t*, GuestFunction original);
void LiveInviteAcceptedInfo(PPCContext&, uint8_t*, GuestFunction original);
void LiveShowFriends(PPCContext&, uint8_t*, GuestFunction original);
void LiveInviteSend(PPCContext&, uint8_t*, GuestFunction original);
void LiveShowGamercard(PPCContext&, uint8_t*, GuestFunction original);
void LiveSetContext(PPCContext&, uint8_t*, GuestFunction original);
void LiveSetProperty(PPCContext&, uint8_t*, GuestFunction original);
void LiveProfileState(PPCContext&, uint8_t*, GuestFunction original);
void LiveStoragePath(PPCContext&, uint8_t*, GuestFunction original);
void LiveStoragePathByXuid(PPCContext&, uint8_t*, GuestFunction original);
void LiveStorageDownload(PPCContext&, uint8_t*, GuestFunction original);
void LiveStorageUpload(PPCContext&, uint8_t*, GuestFunction original);
void LiveMarketplaceCounts(PPCContext&, uint8_t*, GuestFunction original);
void LiveFriendsEnumerator(PPCContext&, uint8_t*, GuestFunction original);
void LiveMuteListQuery(PPCContext&, uint8_t*);
void NetworkErrorRaised(PPCContext&, uint8_t*, GuestFunction original);
void LiveEnumerate(PPCContext&, uint8_t*, GuestFunction original);
void StartupScreenStep(PPCContext&, uint8_t*, GuestFunction original);
void StartupSaveStep(PPCContext&, uint8_t*, GuestFunction original);

// Online play: the title's XNet and socket imports (online_net_hooks.cpp).
void NetCreateKey(PPCContext&, uint8_t*, GuestFunction original);
void NetKeyRegistration(PPCContext&, uint8_t*, GuestFunction original);
void NetXnAddrToInAddr(PPCContext&, uint8_t*, GuestFunction original);
void NetInAddrToXnAddr(PPCContext&, uint8_t*, GuestFunction original);
void NetConnect(PPCContext&, uint8_t*, GuestFunction original);
void NetConnectStatus(PPCContext&, uint8_t*, GuestFunction original);
void NetTitleXnAddr(PPCContext&, uint8_t*, GuestFunction original);
void NetQosListen(PPCContext&, uint8_t*, GuestFunction original);
void NetQosLookup(PPCContext&, uint8_t*, GuestFunction original);
void NetQosRelease(PPCContext&, uint8_t*, GuestFunction original);
void SockSocket(PPCContext&, uint8_t*, GuestFunction original);
void SockClose(PPCContext&, uint8_t*, GuestFunction original);
void SockShutdown(PPCContext&, uint8_t*, GuestFunction original);
void SockIoctl(PPCContext&, uint8_t*, GuestFunction original);
void SockSetOption(PPCContext&, uint8_t*, GuestFunction original);
void SockGetOption(PPCContext&, uint8_t*, GuestFunction original);
void SockGetName(PPCContext&, uint8_t*, GuestFunction original);
void SockGetPeerName(PPCContext&, uint8_t*, GuestFunction original);
void SockBind(PPCContext&, uint8_t*, GuestFunction original);
void SockConnect(PPCContext&, uint8_t*, GuestFunction original);
void SockListen(PPCContext&, uint8_t*, GuestFunction original);
void SockAccept(PPCContext&, uint8_t*, GuestFunction original);
void SockSelect(PPCContext&, uint8_t*, GuestFunction original);
void SockRecv(PPCContext&, uint8_t*, GuestFunction original);
void SockRecvFrom(PPCContext&, uint8_t*, GuestFunction original);
void SockSend(PPCContext&, uint8_t*, GuestFunction original);
void SockSendTo(PPCContext&, uint8_t*, GuestFunction original);
void SockEventSelect(PPCContext&, uint8_t*, GuestFunction original);
void SockLastError(PPCContext&, uint8_t*, GuestFunction original);
void SockWaitForEvents(PPCContext&, uint8_t*, GuestFunction original);

// Guest functions the hooks call that no hook replaces; each build's bindings supply their own (GuestImage::calls).
struct GuestCalls {
  GuestFunction movie_singleton;
  GuestFunction sequence_advance;
  GuestFunction session_options;  // the game's options singleton; +92 holds the session privacy option
  GuestFunction option_value;     // reads that option
  // Title Update 6 only, null in the base game: the DLC feature singleton and its rule (object, features in use,
  // resources) that every feature in use has its resources.
  GuestFunction dlc_features;
  GuestFunction dlc_covers;
  // The menus' show/hide of an XUI element (r3 its handle, r4 shown), and the address of the host/join menu's System Link
  // click handler, which the menu attaches through SystemLinkHandlerBound.
  GuestFunction element_show;
  uint32_t system_link_handler;
  GuestFunction local_provider = nullptr;
  GuestFunction read_action = nullptr;
  GuestFunction make_provider = nullptr;
  GuestFunction make_bank = nullptr;
  GuestFunction bind_bank = nullptr;
  GuestFunction apply_pad = nullptr;
  GuestFunction make_member = nullptr;
  GuestFunction reset_member = nullptr;
  GuestFunction create_controller = nullptr;
  GuestFunction spawn_controller = nullptr;
  GuestFunction position_agent = nullptr;
  GuestFunction activate_agent = nullptr;
  GuestFunction display_agent = nullptr;
  GuestFunction insert_event = nullptr;
  GuestFunction dispatch_member = nullptr;
  GuestFunction make_camera = nullptr;
  GuestFunction link_camera = nullptr;
  GuestFunction load_camera = nullptr;
  GuestFunction tick_tracker = nullptr;
  GuestFunction make_tracker = nullptr;
  GuestFunction bind_tracker = nullptr;
  GuestFunction release_tracker = nullptr;
  GuestFunction destroy_tracker = nullptr;
  GuestFunction destroy_tree = nullptr;
  GuestFunction allocate_node = nullptr;
  GuestFunction set_skill = nullptr;
  GuestFunction write_campaign_bytes = nullptr;
  GuestFunction set_streaming = nullptr;
  GuestFunction shared_listener = nullptr;
  GuestFunction move_body = nullptr;
  GuestFunction wreck_vehicle = nullptr;
  GuestFunction point_blast = nullptr;
  GuestFunction recompute_checksum = nullptr;
  GuestFunction checksum_object = nullptr;
  GuestFunction respawn_agent = nullptr;
  GuestFunction select_player = nullptr;
  GuestFunction select_camera = nullptr;
  GuestFunction remove_entity = nullptr;
  GuestFunction district_at = nullptr;
  GuestFunction tracker_contains = nullptr;
  GuestFunction target_lock = nullptr;
  GuestFunction forget_tracked_entity = nullptr;
  GuestFunction nearest_agent = nullptr;
  GuestFunction crowd_candidate = nullptr;
  GuestFunction indexed_agent = nullptr;
  GuestFunction gang_transition = nullptr;
  GuestFunction gang_event = nullptr;
  GuestFunction unlock_supply = nullptr;
  GuestFunction save_manager = nullptr;
  GuestFunction request_save = nullptr;
  GuestFunction save_reason = nullptr;
  GuestFunction skip_save = nullptr;
  GuestFunction reveal_boss = nullptr;
  GuestFunction boss_presentation = nullptr;
  GuestFunction boss_killed = nullptr;
  GuestFunction find_weapon_profile = nullptr;
  GuestFunction give_tag_weapon = nullptr;
  GuestFunction stash_tag_weapons = nullptr;
  GuestFunction clear_tag_weapons = nullptr;
  GuestFunction restore_tag_weapons = nullptr;
  GuestFunction make_save_stream = nullptr;
  GuestFunction destroy_save_stream = nullptr;
  GuestFunction open_save_record = nullptr;
  GuestFunction close_save_record = nullptr;
  GuestFunction insert_damage_entry = nullptr;
  GuestFunction set_parked_transform = nullptr;
  GuestFunction wake_body = nullptr;
  GuestFunction bind_agent_animation = nullptr;
};

}  // namespace crackdown::hooks
