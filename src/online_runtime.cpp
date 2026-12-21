#include "online_runtime.h"

#if !defined(_WIN32)
#include <csignal>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <random>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include <rex/logging/log_category.h>

#include "diagnostics.h"
#include "mp16/service.h"
#include "netplay/online_game_socket.h"
#include "netplay_setting.h"
#include "online/identity.h"
#include "online/instance.h"
#include "online/local_addresses.h"
#include "launcher_l10n.h"
#include "notice_overlay.h"
#include "online_log.h"
#include "online_refusal_text.h"
#include "online_setting.h"
#include "player_match.h"
#include "service_endpoints.h"
#include "save_compat.h"
#include "settings.h"

namespace crackdown {
namespace {

// Declared before the service, which taps it, so it is destroyed after.
netplay::OnlineGameSocket g_game_socket;
double g_next_bind_try = 0;
bool g_bind_failure_logged = false;

std::mutex g_mutex;
std::filesystem::path g_user_dir;
std::string g_guest = online::kGuestBase;
uint32_t g_content = 0;
bool g_configured = false;
std::atomic<bool> g_mp16{false};
bool g_stopped = false;
std::unique_ptr<online::OnlineService> g_service;
std::unique_ptr<online::InstanceLock> g_lock;
bool g_game_pumped = false;
bool g_runtime_signed_in = false;
LiveAnnouncer g_live_announcer;

// A launcher that held the lock in an earlier process may still be exiting.
constexpr double kLockWaitSeconds = 2.75;
constexpr double kBindRetrySeconds = 5.0;

double g_lock_deadline = 0;

std::string EnvironmentValue(const char* name);

// Asked once per retry from the presenting thread, which must not sleep here.
online::Identity ResolveIdentity() {
  if (!g_lock) g_lock = online::InstanceLock::TryAcquire(g_user_dir);
  if (!g_lock) {
    const bool named = !EnvironmentValue(kOnlineInstanceEnv).empty();
    if (online::ChooseWhenLocked(named, OnlineNowSeconds(), g_lock_deadline, kLockWaitSeconds) ==
        online::LockedOutChoice::kWait) {
      online::Identity pending;
      pending.pending = true;
      if (named && OnlineNowSeconds() >= g_lock_deadline) {
        pending.error = "Another Crackdown process is using this user folder.";
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) {
          CRACKDOWN_ONLINE_EVENT("[ONLINE]", "user folder in use by another process: waiting, no temporary identity");
        }
      }
      return pending;
    }
    CRACKDOWN_ONLINE_EVENT("[ONLINE]", "second instance on this user folder: temporary identity");
    return online::MakeEphemeralIdentity();
  }
  return online::LoadOrCreateIdentity(g_user_dir);
}

const char* PlatformName() {
#if defined(_WIN32)
  return "Windows";
#else
  return "Linux";
#endif
}

std::string EnvironmentValue(const char* name) {
#if defined(_WIN32)
  char* value = nullptr;
  size_t size = 0;
  const auto error = _dupenv_s(&value, &size, name);
  const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
  return error == 0 && value ? std::string(value) : std::string();
#else
  const char* value = std::getenv(name);
  return value ? std::string(value) : std::string();
#endif
}

online::ServiceConfig MakeConfig() {
  online::ServiceConfig config;
  if (const std::string url = EnvironmentValue(kOnlineServiceEnv); !url.empty() && !IsRetiredServiceUrl(url)) {
    config.url = url;
  }
  if (const std::string stun = EnvironmentValue(kStunServersEnv); !stun.empty()) config.stun = stun;
  if (const std::string upnp = EnvironmentValue(kUpnpEnv); !upnp.empty()) config.upnp = upnp != "0";
  config.guest = g_guest;
  config.build = g_mp16 ? online::kMp16Build : online::kOnlineBuild;
  if (g_mp16) {
    config.full_mesh = false;
    const bool relay_only = EnvironmentValue("CRACKDOWN_MP16_RELAY_ONLY") == "1";
    if (relay_only || mp16::TestEndpoint(config.url) == mp16::Endpoint::Local) config.stun = "off";
    config.upnp = false;
    if (relay_only) g_game_socket.SetDirectFilter([](const netplay::Endpoint&) { return false; });
  }
  config.content = g_content;
  config.version = CRACKDOWN_PORT_VERSION;
  config.platform = PlatformName();
  config.game_ports.assign(std::begin(kGameplayPorts), std::end(kGameplayPorts));
  config.game_ports.push_back(0);
  // A local test room can otherwise pick two different adapters for
  // opposite directions of one UDP link and discard the peer's packets.
  if (g_mp16 && mp16::TestEndpoint(config.url) == mp16::Endpoint::Local)
    config.lan = {"127.0.0.1"};
  else
    config.lan = online::LocalCandidates();
  config.game_socket = &g_game_socket;
  config.identity = ResolveIdentity;
  config.log = [](const std::string& line) {
    static LogBudget budget(60, 500);
    WriteOnlineLog(budget, "[ONLINE]", line, OnlineLogKind::kDetail);
  };
  config.invite_accepted = DeliverAcceptedInvite;
  config.refused = [](const std::string& code) { ShowOnlineRefusal(code); };
  config.invite_refused = [](const std::string& player, const std::string& code) { ShowInviteRefusal(player, code); };
  return config;
}

online::UserSettings SavedSettings() {
  online::UserSettings settings;
  settings.enabled = Settings().online_enabled.Get();
  settings.name = Settings().online_name.Get();
  settings.lobby_visible = Settings().online_lobby_visible.Get();
  return settings;
}

}  // namespace

void ConfigureOnline(const std::filesystem::path& user_dir, const std::string& guest, uint32_t content) {
#if !defined(_WIN32)
  // OpenSSL writes with plain write(), so a link the peer reset would otherwise end the process without a crash report.
  std::signal(SIGPIPE, SIG_IGN);
#endif
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_configured) return;
  const auto mode = EnvironmentValue("CRACKDOWN_MP16");
  const auto endpoint = mp16::TestEndpoint(EnvironmentValue(kOnlineServiceEnv));
  g_mp16 = endpoint != mp16::Endpoint::Disabled &&
           ((guest == online::kGuestTu6 && mode == "1") ||
            (guest == online::kGuestBase && mode == "base"));
  g_user_dir = user_dir;
  g_guest = guest;
  g_content = content & (online::kContentMask | online::kContentUnverified);
  g_configured = true;
}

void RefreshOnlineContent(const std::string& guest, uint32_t content) {
  online::OnlineService* service = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_configured) return;
    g_guest = guest;
    g_content = content & (online::kContentMask | online::kContentUnverified);
    service = g_service.get();
  }
  // Unlocked: the service may call back into Online() as it releases its own lock.
  if (service) service->SetCompatibility(guest, content & (online::kContentMask | online::kContentUnverified));
}

online::OnlineService& Online() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_service) g_service = std::make_unique<online::OnlineService>(MakeConfig());
  return *g_service;
}

bool OnlineServiceCreated() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_service != nullptr;
}

void TickOnline(const online::UserSettings& settings) {
  if (settings.enabled) EnsureOnlineGameSocket();
  online::OnlineService& service = Online();
  service.Apply(settings);
  service.Update(OnlineNowSeconds());
}

void PumpOnlineService() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_configured || g_stopped) return;
  }
  const online::UserSettings settings = SavedSettings();
  // Online play off never creates the service, so nothing connects.
  if (!settings.enabled && !g_service) return;
  if (!g_game_pumped && settings.enabled) {
    g_game_pumped = true;
    CRACKDOWN_ONLINE_EVENT("[ONLINE]", "runtime begin guest={} content={}", g_guest, g_content);
  }
  TickOnline(settings);
  Online().SetGameOpen(true);
  const bool signed_in = Online().SignedIn();
  if (signed_in != g_runtime_signed_in) {
    g_runtime_signed_in = signed_in;
    CRACKDOWN_ONLINE_EVENT("[ONLINE]", "runtime {}", signed_in ? "signed in" : "signed out");
  }
  if (const auto change = g_live_announcer.Update(signed_in, settings.enabled, OnlineNowSeconds())) {
    AnnounceLiveSignIn(*change);
  }
  if (signed_in) AnnounceFriendListChange();
}

bool Mp16DriverTest() {
  static const bool driver = EnvironmentValue("CRACKDOWN_MP16_DRIVER") == "1";
  return driver && Mp16StreamingTest();
}

bool Mp16TwoDriverJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_TWO_DRIVERS") == "1";
  return enabled && Mp16DriverTest() && Mp16CheckpointJoinTest() && Mp16JoinTest();
}

uint32_t Mp16DriverApproachTick() {
  // Leave the driver standing through the chosen on-foot capture.
  static const bool rolling = EnvironmentValue("CRACKDOWN_MP16_DRIVER_ROLLING") == "1";
  if (!Mp16CheckpointJoinTest()) return 300;
  return rolling ? 10950 : 1050;
}

bool Mp16TunnelTest() {
  static const bool tunnel = EnvironmentValue("CRACKDOWN_MP16_TUNNEL") == "1";
  return tunnel && Mp16StreamingTest();
}

bool Mp16EncounterTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_ENCOUNTER") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom() && Mp16AutoSeats() == 4;
}

bool Mp16ProvokeTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_PROVOKE") == "1";
  return enabled && Mp16EncounterTest();
}

bool Mp16SwapTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_SWAP") == "1";
  return enabled && Mp16EncounterTest() && Mp16DocksSlot() > 2;
}

int Mp16DocksSlot() {
  static const auto seat = EnvironmentValue("CRACKDOWN_MP16_DOCKS_SLOT");
  if (!Mp16StreetTest()) return 2;
  if (seat == "6" && Mp16BubbleTest()) return 6;
  return seat == "4" ? 4 : seat == "3" ? 3 : 2;
}

bool Mp16StreetTest() {
  static const bool street = EnvironmentValue("CRACKDOWN_MP16_STREET") == "1";
  return street && Mp16StreamingTest();
}

bool Mp16TagAvailable() {
  std::lock_guard lock(g_mutex);
  constexpr auto packs = online::kContentFreeForAll | online::kContentGettingBusy;
  return g_guest == online::kGuestTu6 && (g_content & (packs | online::kContentUnverified)) == packs;
}

bool Mp16KeysTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_KEYS_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom() && Mp16TagAvailable();
}

bool Mp16KeysSmoke() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_KEYS_SMOKE") == "1";
  return enabled && Mp16KeysTest();
}

bool Mp16KeysXp() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_KEYS_XP") == "1";
  return enabled && Mp16KeysTest() && Mp16AutoSeats() == 4 && !Mp16KeysSmoke();
}

bool Mp16KeysDamage() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_KEYS_DAMAGE") == "1";
  return enabled && Mp16KeysSmoke() && Mp16AutoSeats() == 4 && Mp16DocksSlot() == 3;
}

bool Mp16RetaliationTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RETALIATION") == "1";
  return enabled && (Mp16KeysDamage() || (Mp16EncounterTest() && Mp16DocksSlot() == 3));
}

bool Mp16AlertTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_ALERT") == "1";
  return enabled && Mp16RetaliationTest();
}

bool Mp16RapidPatrolTest() {
  static const bool rapid = EnvironmentValue("CRACKDOWN_MP16_PATROL") == "2";
  return rapid;
}

bool Mp16PatrolTest() {
  static const bool enabled = Mp16RapidPatrolTest() || EnvironmentValue("CRACKDOWN_MP16_PATROL") == "1";
  return enabled && Mp16RetaliationTest() && Mp16KeysDamage() && !Mp16AlertTest() && !Mp16GangTest();
}

bool Mp16BystanderTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_BYSTANDER") == "1";
  return enabled && Mp16AlertTest();
}

bool Mp16RoadTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RACE_TEST") == "2";
  return enabled && Mp16DriverTest() && Mp16AutoRoom();
}

bool Mp16RoadCombat() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RACE_TEST") == "5";
  return enabled && Mp16DriverTest() && Mp16AutoRoom() && Mp16AutoSeats() == 4;
}

bool Mp16RoadTie() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RACE_TEST") == "4";
  if (Mp16RoadCombat()) return true;
  return enabled && Mp16DriverTest() && Mp16AutoRoom() && Mp16AutoSeats() == 4;
}

bool Mp16RaceTie() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RACE_TEST") == "3";
  return enabled && Mp16StreetTest() && Mp16AutoRoom() && Mp16AutoSeats() == 4;
}

bool Mp16RaceTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_RACE_TEST") == "1";
  return Mp16RoadTest() || Mp16RoadTie() || Mp16RaceTie() || (enabled && (Mp16StreetTest() || Mp16DriverTest()) && Mp16AutoRoom());
}

bool Mp16TagTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_TAG_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16AudioProbe() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_AUDIO_PROBE") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16EndRoomTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_END_ROOM_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16LeaveTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_LEAVE_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16SupplyTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_SUPPLY_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16TrafficTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_TRAFFIC_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom() && Mp16AutoSeats() == 4;
}

bool Mp16BubbleTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_BUBBLE_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom() && Mp16AutoSeats() == 6;
}

bool Mp16ReconnectTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_JOIN_TEST") == "2";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16MultiJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_JOIN_TEST") == "3";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16StaggerSupplyJoin() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_STAGGER_SUPPLY") == "1";
  return enabled && Mp16SupplyJoinTest();
}

bool Mp16SupplyJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_SUPPLY_JOIN") == "1";
  return enabled && Mp16JoinTest() && Mp16AutoSeats() == 4;
}

bool Mp16OccupiedJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_OCCUPIED_JOIN") == "1";
  return enabled && Mp16MultiJoinTest() && Mp16AutoSeats() == 4;
}

bool Mp16IdleJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_IDLE_JOIN") == "1";
  return enabled && Mp16CheckpointJoinTest() && Mp16AutoSeats() == 4 && !Mp16ReconnectTest();
}

bool Mp16DocksJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_DOCKS_JOIN") == "1";
  return enabled && (Mp16CheckpointJoinTest() || Mp16ReplayTest()) &&
         Mp16AutoSeats() == 4 && !Mp16ReconnectTest();
}

bool Mp16CheckpointJoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_CHECKPOINT_JOIN") == "1";
  return enabled && Mp16JoinTest() && !Mp16MultiJoinTest() &&
         (!Mp16ReconnectTest() || Mp16AutoSeats() == 4);
}

bool Mp16JoinTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_JOIN_TEST") == "1";
  return Mp16ReconnectTest() || Mp16MultiJoinTest() || (enabled && Mp16StreetTest() && Mp16AutoRoom());
}

bool Mp16BossPairTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_BOSS_PAIR") == "1";
  return enabled && Mp16BossTest() && Mp16AutoSeats() == 4;
}

bool Mp16BossTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_BOSS_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

bool Mp16GangTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_GANG_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

int Mp16OrbTest() {
  static const auto mode = EnvironmentValue("CRACKDOWN_MP16_ORB_TEST");
  if (!Mp16StreetTest() || !Mp16AutoRoom()) return 0;
  return mode == "2" ? 2 : mode == "1" ? 1 : 0;
}

bool Mp16WeaponTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_WEAPON_TEST") == "1";
  return enabled && Mp16SkillTest();
}

bool Mp16SkillTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_SKILL_TEST") == "1";
  return enabled && Mp16StreetTest() && Mp16AutoRoom();
}

int Mp16AutoSeats() {
  static const auto six = EnvironmentValue("CRACKDOWN_MP16_AUTO_SEATS") == "6";
  return six ? 6 : 4;
}

char Mp16AutoRoom() {
  static const auto label = EnvironmentValue("CRACKDOWN_MP16_AUTO_ROOM");
  return label.size() == 1 && label[0] >= 'a' && label[0] < 'a' + Mp16AutoSeats() && Mp16StreamingTest()
      ? label[0] : 0;
}

bool Mp16StreamingTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_STREAM_TEST") == "1" &&
      mp16::TestEndpoint(EnvironmentValue(kOnlineServiceEnv)) == mp16::Endpoint::Local;
  return enabled && Mp16Enabled();
}

bool Mp16Enabled() { return g_mp16.load(); }
std::filesystem::path Mp16ReplayPath() {
  std::lock_guard lock(g_mutex);
  return g_user_dir / "mp16.replay";
}
unsigned Mp16RecordTicks() {
  static const auto value = EnvironmentValue("CRACKDOWN_MP16_RECORD");
  if (Mp16AutoRoom() != 'a' || !Mp16StreetTest() || value.size() > 5) return 0;
  unsigned ticks = 0;
  for (char c : value) {
    if (c < '0' || c > '9') return 0;
    ticks = ticks*10 + (c-'0');
  }
  return ticks <= 18000 && ticks % 30 == 0 ? ticks : 0;
}
unsigned Mp16ExportCheckpoint() {
  static const auto value = EnvironmentValue("CRACKDOWN_MP16_EXPORT_CHECKPOINT");
  if ((!Mp16ReplayTest() && !Mp16RecordTicks()) || value.size() > 5) return 0;
  unsigned tick = 0;
  for (char c : value) {
    if (c < '0' || c > '9') return 0;
    tick = tick*10 + (c-'0');
  }
  return tick >= 150 && tick < 18000 && !(tick % 30) ? tick : 0;
}
bool Mp16FastReplay() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_FAST_REPLAY") == "1";
  return enabled && Mp16ReplayTest();
}
bool Mp16ReplayTest() {
  static const bool enabled = EnvironmentValue("CRACKDOWN_MP16_REPLAY") == "1";
  return enabled && Mp16AutoRoom() == 'a' && Mp16StreetTest();
}
std::filesystem::path Mp16CampaignPath() {
  std::lock_guard lock(g_mutex);
  return CampaignSavePath(g_user_dir);
}

bool OnlineRunning() {
  if (!Settings().online_enabled.Get()) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_configured && !g_stopped && g_service;
}

void StopOnline() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool running = !g_stopped && g_service;
    g_stopped = true;
    if (!running) return;
  }
  online::UserSettings off = SavedSettings();
  off.enabled = false;
  g_service->SetGameOpen(false);
  g_service->Apply(off);
  g_service->Update(OnlineNowSeconds());
  CRACKDOWN_ONLINE_EVENT("[ONLINE]", "runtime stopped");
}

void WriteOnlineLog(LogBudget& budget, std::string_view prefix, std::string_view text, OnlineLogKind kind) {
  static const uint64_t salt = std::random_device{}() * 0x9E3779B97F4A7C15ull ^ std::random_device{}();
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  uint32_t dropped = 0;
  if (!budget.Take(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()), dropped)) return;
  std::string line = RedactOnlineLogLine(text, salt);
  if (dropped > 0) line += std::format(" (+{} similar lines not logged)", dropped);
  REXLOG_INFO("{} {}", prefix, line);
  if (kind == OnlineLogKind::kEvent) {
    RecordDiagnosticEvent(DiagnosticCategory::kOnline, std::format("{} {}", prefix, line).c_str());
  }
}

double OnlineNowSeconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

bool EnsureOnlineGameSocket() {
  if (g_game_socket.is_open()) return true;
  const double now = OnlineNowSeconds();
  if (now < g_next_bind_try) return false;
  // A second instance on this PC finds the first port taken and takes the next; the advertised endpoint says which.
  const bool loopback = g_mp16 && mp16::TestEndpoint(EnvironmentValue(kOnlineServiceEnv)) == mp16::Endpoint::Local;
  if (g_game_socket.Open({kGameplayPorts[0], kGameplayPorts[1], kGameplayPorts[2], kGameplayPorts[3], 0}, loopback)) {
    CRACKDOWN_ONLINE_LOG("[XNET]", "udp socket bound local={}:{} phase={}", loopback ? "127.0.0.1" : "0.0.0.0",
                         g_game_socket.bound_port(),
                         g_game_pumped ? "game" : "launcher");
    return true;
  }
  g_next_bind_try = now + kBindRetrySeconds;
  if (!g_bind_failure_logged) {
    g_bind_failure_logged = true;
    CRACKDOWN_ONLINE_EVENT("[XNET]", "udp socket bind failed");
  }
  return false;
}

netplay::OnlineGameSocket& GameSocket() { return g_game_socket; }

}  // namespace crackdown
