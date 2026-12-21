#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "netplay/online_game_socket.h"
#include "online/online_service.h"

namespace crackdown {

// Called once the user data folder and the guest are known; nothing connects before Online play is on.
// `guest` is online::kGuestBase or kGuestTu6, `content` the installed kContent* bits.
void ConfigureOnline(const std::filesystem::path& user_dir, const std::string& guest, uint32_t content);

// The launcher installed or removed content, which can also change the guest that Play will start.
void RefreshOnlineContent(const std::string& guest, uint32_t content);

// The process-wide service. Valid only after ConfigureOnline; it outlives the launcher so a lobby survives Play.
online::OnlineService& Online();

// Whether Online() was ever called, so code that runs with Online play off can avoid creating the service.
bool OnlineServiceCreated();

// The launcher's edited (not yet saved) settings, applied right away.
void TickOnline(const online::UserSettings& settings);

// Once per presented frame while the game runs, with the saved settings. A no-op until ConfigureOnline and after
// StopOnline.
void PumpOnlineService();

// Online play is on and the service is configured and not stopped: only then may the game's hooks use Online().
bool OnlineRunning();
bool Mp16Enabled();
std::filesystem::path Mp16CampaignPath();
std::filesystem::path Mp16ReplayPath();
unsigned Mp16RecordTicks();
bool Mp16ReplayTest();
unsigned Mp16ExportCheckpoint();
bool Mp16FastReplay();
bool Mp16StreamingTest();
char Mp16AutoRoom();
int Mp16AutoSeats();
bool Mp16StreetTest();
bool Mp16AudioProbe();
bool Mp16TagAvailable();
bool Mp16RaceTest();
bool Mp16RaceTie();
bool Mp16RoadTest();
bool Mp16RoadTie();
bool Mp16RoadCombat();
bool Mp16KeysTest();
bool Mp16KeysSmoke();
bool Mp16KeysDamage();
bool Mp16RetaliationTest();
bool Mp16AlertTest();
bool Mp16PatrolTest();
bool Mp16RapidPatrolTest();
bool Mp16BystanderTest();
bool Mp16KeysXp();
bool Mp16TagTest();
bool Mp16GangTest();
bool Mp16TrafficTest();
bool Mp16BubbleTest();
bool Mp16JoinTest();
bool Mp16CheckpointJoinTest();
bool Mp16IdleJoinTest();
bool Mp16DocksJoinTest();
bool Mp16MultiJoinTest();
bool Mp16SupplyJoinTest();
bool Mp16StaggerSupplyJoin();
bool Mp16OccupiedJoinTest();
bool Mp16ReconnectTest();
bool Mp16BossTest();
bool Mp16BossPairTest();
bool Mp16SupplyTest();
bool Mp16LeaveTest();
bool Mp16EndRoomTest();
bool Mp16SkillTest();
bool Mp16WeaponTest();
int Mp16OrbTest();  // 0 off, 1 agility, 2 hidden
int Mp16DocksSlot();
bool Mp16EncounterTest();
bool Mp16ProvokeTest();
bool Mp16SwapTest();
bool Mp16DriverTest();
bool Mp16TwoDriverJoinTest();
uint32_t Mp16DriverApproachTick();
bool Mp16TunnelTest();

// Clean shutdown: leaves any match and closes the service connection; the service is not pumped again.
void StopOnline();

double OnlineNowSeconds();

// The gameplay UDP socket, bound as soon as Online play is on (well before any session) so a firewall prompt comes
// early. It then stays bound for the whole process. False while the bind fails (retried every few seconds).
bool EnsureOnlineGameSocket();
netplay::OnlineGameSocket& GameSocket();

}  // namespace crackdown
