#include "mp16/input.h"
#include "mp16/local_view.h"
#include "mp16/member_events.h"
#include "visibility_grid_guard.h"
#include "mp16/join.h"
#include "mp16/ai.h"
#include "mp16/campaign.h"
#include "mp16/combat.h"
#include "mp16/race.h"

#include <atomic>
#include <cmath>
#include <deque>
#include <cstring>
#include <mutex>
#include <limits>
#include <utility>
#include <unordered_map>
#include <rex/kernel/heap.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/kernel/title_runtime.h>

#include "guest_checked_memory.h"
#include "guest_image.h"
#include "guest_layout.h"
#include "guest_memory.h"
#include "mp16/players.h"
#include "lockstep_timing.h"
#include "mp16/presence.h"
#include "mp16/world_guest.h"
#include "online_log.h"
#include "online_runtime.h"

namespace crackdown::mp16 {
namespace {
std::mutex mutex;
std::atomic<uint32_t> epoch{0};
std::optional<Pad> local;
std::atomic<int> local_slot{0};
uint32_t local_controller = 0, local_provider = 0;
std::deque<Frame> pending;
std::atomic<uint32_t> applied{0};
PlayerRegistry16 registry;
InputPool pool;
// The game uses member index 1 for non-local input, but has only one
// remote event map and one remote streaming tracker. Keep those indices
// unchanged and give each additional controller its own backing objects.
struct Remote {
  uint32_t storage = 0;
  uint32_t controller = 0;
  uint32_t session = 0;
  int index = 0;
  bool extra = false;
  bool bound = false;
  bool tracking = false;
  uint32_t spawned = 0;
  uint32_t member() const { return storage; }
  uint32_t tracker() const { return storage + 496; }
  uint32_t event_manager() const { return storage + 656; }
  uint32_t events() const { return event_manager() + 36; }
  uint32_t temp() const { return storage + 736; }
  uint32_t idle() const { return storage + 768; }
  static constexpr uint32_t kGridOffset = 768 + InputPool::kStride;
  static constexpr uint32_t kGridBytes = 6;
  uint32_t grid() const { return storage + kGridOffset; }
};
std::array<Remote, kSeats> remotes;
thread_local Remote* creating = nullptr;
uint16_t queued = 0;
// The level loads its player cameras before the MP16 roster exists.
// Preserve a bounded copy of their property records for later spawns.
std::mutex properties_mutex;
std::vector<uint8_t> camera_properties;

uint32_t Call(PPCContext& ctx, uint8_t* base, hooks::GuestFunction fn,
              uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
  auto call = ctx;
  call.r3.u64 = a;
  call.r4.u64 = b;
  call.r5.u64 = c;
  call.r6.u64 = d;
  fn(call, base);
  return call.r3.u32;
}

// TU6's cMiniGame participant stores its controller at +4 and a vector
// of unequipped weapon pointers at +16. Provide room-owned storage for
// the vector so no active player ever shares another player's inventory.
struct TagEquipment {
  static constexpr uint32_t stride = 96, bytes = kSeats * stride;
  uint32_t participant = 0, controller = 0, body = 0, original = 0;
  bool equipped = false;

  void Restore(PPCContext& ctx, uint8_t* base, int slot) {
    if (!participant) return;
    const auto mem = guest::CheckedMemory::ForGuestThread();
    const auto& calls = *SelectedGuest().calls;
    if (mem.Load32(controller + 292) == body + 32 && mem.Load32(body + 3184) == controller &&
        mem.Readable(body, 7073) && mem.Readable(controller, 7515)) {
      Call(ctx, base, calls.clear_tag_weapons, participant);
      // TU6 selects the last firearm added. Return the selected gun last.
      const auto begin = participant + 32;
      const auto end = guest::Load32(base, participant + 24);
      if (original && end > begin && end <= participant + stride) {
        for (auto p = begin; p + 4 < end; p += 4) {
          if (guest::Load32(base, p) != original) continue;
          guest::Store32(base, p, guest::Load32(base, end - 4));
          guest::Store32(base, end - 4, original);
          break;
        }
      }
      Call(ctx, base, calls.restore_tag_weapons, participant);
      const auto restored = guest::Load32(base, body + Layout().character_primary_equipment);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "tag restore seat={} original={} empty={}", slot,
          restored == original, guest::Load32(base, participant + 20) == guest::Load32(base, participant + 24));
    }
    *this = {};
  }

  void Equip(PPCContext& ctx, uint8_t* base, int slot, uint32_t storage, uint32_t owner, uint32_t character,
             uint32_t profile) {
    if (!owner || !character || participant || !profile) return;
    const auto mem = guest::CheckedMemory::ForGuestThread();
    if (!mem.Readable(character, 7073) || !mem.Readable(owner, 8064) ||
        mem.Load32(character + 3184) != owner || mem.Load32(owner + 292) != character + 32 ||
        guest::Load32(base, character + 3648) > 14 || guest::Load32(base, owner + 8060)) return;
    const auto& calls = *SelectedGuest().calls;
    participant = storage;
    controller = owner;
    body = character;
    original = guest::Load32(base, body + Layout().character_primary_equipment);
    std::memset(base + storage, 0, stride);
    guest::Store32(base, storage + 4, owner);
    guest::Store32(base, storage + 20, storage + 32);
    guest::Store32(base, storage + 24, storage + 32);
    guest::Store32(base, storage + 28, storage + stride);
    Call(ctx, base, calls.stash_tag_weapons, storage);
    auto call = ctx;
    call.r7.u64 = 0;
    const auto weapon = Call(call, base, calls.give_tag_weapon, owner, profile, 1, 0);
    equipped = guest::Plausible(weapon) && mem.Load32(weapon + 152) == profile;
    CRACKDOWN_ONLINE_EVENT("[MP16]", "tag launcher seat={} equipped={} saved={} primary={}", slot, equipped,
        (guest::Load32(base, storage + 24) - storage - 32) / 4,
        weapon && weapon == guest::Load32(base, body + Layout().character_primary_equipment));
    if (!equipped) {
      Restore(ctx, base, slot);
      return;
    }
    // Same equipment lock as 82229AC8. clear_tag_weapons removes both.
    guest::Store8(base, body + 7072, guest::Load8(base, body + 7072) | 16);
    guest::Store8(base, owner + 7514, 1);
  }
};

// Sample the same list as the city loop, independently of the synthetic
// nearest-player and recycling queries. Proximity alone is not a target.
void ObserveCityPopulation(uint8_t* base, const CombatRoster& roster, uint32_t frame) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto manager = mem.Load32(Layout().city_characters).value_or(0);
  if (!guest::Plausible(manager)) return;
  const auto head = manager + 276;
  auto node = mem.Load32(head + 4).value_or(0);
  const auto slot = Mp16SwapTest() && frame < 480 ? 2 : Mp16DocksSlot();
  const auto agent = roster.characters[slot - 1];
  if (!agent || !mem.Readable(agent, 332)) return;
  if (frame == 450) {
    // A player can have an AI actor and a valid world position yet be
    // absent from every guard's perception matrix. Check the list links.
    const auto linked = PlayerPerceptionMask(roster, [&](uint32_t address) {
      return mem.Load32(address).value_or(0);
    });
    CRACKDOWN_ONLINE_EVENT("[MP16]", "perception frame={} linked={}", frame, linked);
  }
  unsigned nearby = 0, visited = 0;
  while (node != head && guest::Plausible(node) && visited < 512 && mem.Readable(node, 16)) {
    ++visited;
    const auto controller = guest::Load32(base, node + 12);
    node = guest::Load32(base, node + 4);
    if (!guest::Plausible(controller) || roster.Slot(controller)) continue;
    const auto link = mem.Load32(controller + 292).value_or(0);
    if (!guest::Plausible(link)) continue;
    const auto body = link - 32;
    if (!mem.Readable(body, Layout().character_owner + 4) ||
        guest::Load32(base, body + Layout().character_owner) != controller + Layout().owner_bias ||
        !(guest::LoadFloat(base, body + 400) > 0)) continue;
    float distance = 0;
    for (uint32_t offset : {320u, 324u, 328u}) {
      const float d = guest::LoadFloat(base, body + offset) - guest::LoadFloat(base, agent + offset);
      distance += d * d;
    }
    if (distance < 120.f * 120.f) ++nearby;
  }
  CRACKDOWN_ONLINE_EVENT("[MP16]", "city population frame={} slot={} complete={} nearby={}",
      frame, slot, node == head, nearby);
}

// Test controllers with independent inline character positions. The
// fixture never enters TU6's lists and cannot despawn an actual pedestrian.
constexpr uint32_t kProbeBytes = 128 + CrowdPool::capacity * 3200;
void ProbeAi(PPCContext& ctx, uint8_t* base, const CombatRoster& roster,
             uint32_t list, uint32_t frame) {
  const auto& calls = *SelectedGuest().calls;
  if (!calls.nearest_agent || !calls.crowd_candidate || !roster.HasExternalTracker()) return;
  if (Mp16StreetTest()) ObserveCityPopulation(base, roster, frame);
  probing_ai = true;
  if (calls.indexed_agent) {
    uint16_t occupied = 0, indexed = 0;
    auto lookup = ctx;
    lookup.lr = 0;
    for (int i = 0; i < kSeats; ++i) {
      const auto actual = Call(lookup, base, calls.indexed_agent, i);
      if (roster.controllers[i]) occupied |= Bit(i + 1);
      if (actual == roster.controllers[i]) indexed |= Bit(i + 1);
    }
    const bool bounded = !Call(lookup, base, calls.indexed_agent, kSeats) &&
                         !Call(lookup, base, calls.indexed_agent, UINT32_MAX);
    lookup.lr = Layout().district_owner_return;
    const int owner = roster.Slot(Call(lookup, base, calls.indexed_agent, 1));
    CRACKDOWN_ONLINE_EVENT("[MP16]", "indexed probe frame={} occupied={} matched={} bounded={} owner={} leaders={} tick={}",
        frame, occupied, indexed, bounded, owner, roster.leaders, AppliedTicks());
  }
  uint16_t alive = 0, matched = 0;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  for (int i = 0; i < kSeats; ++i) {
    const auto body = roster.characters[i];
    if (!body || !mem.Readable(body, 404) || !(guest::LoadFloat(base, body + 400) > 0)) continue;
    alive |= Bit(i + 1);
    const auto nearest = Call(ctx, base, calls.nearest_agent, body + kCharacterPositionOffset);
    if (nearest == roster.controllers[i]) matched |= Bit(i + 1);
  }
  bool protected_agent = false;
  if (alive & Bit(3)) {
    // One candidate at slot 3, one 30 m away. Reverse order every second
    // to distinguish distance selection from the first-entry fallback.
    const auto near_agent = list + 128, away = near_agent + 3200;
    const bool reverse = (frame / 30) % 2;
    guest::Store32(base, list + 16, list + 40);
    guest::Store32(base, list + 32, reverse ? away : near_agent);
    guest::Store32(base, list + 36, reverse ? near_agent : away);
    const auto xyz = roster.characters[2] + kCharacterPositionOffset;
    for (auto controller : {near_agent, away}) {
      const auto body = controller + 2720;
      guest::Store32(base, controller + 292, body + 32);
      guest::Store8(base, controller + Layout().crowd_eligible, 1);
      std::memcpy(base + body + kCharacterPositionOffset, base + xyz, 12);
      if (controller == away)
        guest::StoreFloat(base, body + kCharacterPositionOffset, guest::LoadFloat(base, xyz) + 30);
    }
    protected_agent = Call(ctx, base, calls.crowd_candidate, list) == away;
  }
  if (Mp16BubbleTest() && roster.leaders == 63 && (alive & 5) == 5) {
    // One pedestrian 60 m from agent one, 17 less than 20 m from
    // agent three. The last one is ineligible. A distance-only
    // recycler would evict the sole pedestrian near agent one.
    guest::Store32(base, list + 16, list + 32 + 4 * CrowdPool::capacity);
    for (unsigned i = 0; i < CrowdPool::capacity; ++i) {
      const auto controller = list + 128 + 3200 * i;
      const auto body = controller + 2720;
      const auto xyz = roster.characters[i ? 2 : 0] + kCharacterPositionOffset;
      guest::Store32(base, list + 32 + 4*i, controller);
      guest::Store32(base, controller + 292, body + 32);
      guest::Store8(base, controller + Layout().crowd_eligible, i < CrowdPool::capacity - 1);
      std::memcpy(base + body + kCharacterPositionOffset, base + xyz, 12);
      guest::StoreFloat(base, body + kCharacterPositionOffset, guest::LoadFloat(base, xyz) + (i ? float(i) : 60.f));
    }
    const auto victim = Call(ctx, base, calls.crowd_candidate, list);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "crowd quota frame={} balanced={}", frame,
        victim == list + 128 + (CrowdPool::capacity-2)*3200);
  }
  probing_ai = false;
  CRACKDOWN_ONLINE_EVENT("[MP16]", "ai probe frame={} alive={} matched={} protected={}",
      frame, alive, matched, protected_agent);
}

Remote* FindRemote(uint32_t controller) {
  if (creating && creating->controller == controller) return creating;
  const auto s = registry.Slot(controller);
  return s ? &remotes[s - 1] : nullptr;
}

bool PrepareEvents(PPCContext& ctx, uint8_t* base, const Remote& r) {
  const auto& calls = *SelectedGuest().calls;
  // Use the title's 24-byte tree node allocator. The sentinel is
  // destroyed by the title's tree destructor on member detach.
  PPCContext alloc = ctx;
  alloc.r3.u64 = 24;
  alloc.r4.u64 = 4;
  alloc.r5.u64 = 3;
  alloc.r6.u64 = alloc.r7.u64 = alloc.r8.u64 = 0;
  alloc.r9.u64 = 454;
  calls.allocate_node(alloc, base);
  const auto sentinel = alloc.r3.u32;
  if (!guest::Plausible(sentinel)) return false;
  for (int off : {0, 4, 8}) guest::Store32(base, sentinel + off, sentinel);
  guest::Store8(base, sentinel + 20, 1);
  guest::Store8(base, sentinel + 21, 1);
  guest::Store32(base, r.events() + 4, sentinel);
  guest::Store32(base, r.events() + 8, 0);
  return true;
}

void ClearEvents(PPCContext& ctx, uint8_t* base, Remote& r) {
  if (!r.bound) return;
  Call(ctx, base, SelectedGuest().calls->destroy_tree, r.events());
  guest::Store32(base, r.member() + Layout().member_controller, 0);
  guest::Store32(base, r.controller + Layout().controller_member, 0);
  r.bound = false;
}

// Mirror the two passes in TU6 level startup. The dispatcher looks up
// ordinary remote handlers at +36 and shared handlers at +60. Use the
// member's own tree and a read-only view of the shared tree. Never swap
// the game's event manager. Offline members normally have no saved events.
void DispatchMember(PPCContext& ctx, uint8_t* base, const Remote& r) {
  if (!r.bound || !guest::Load8(base, r.member() + Layout().member_ready)) return;
  const auto data = guest::Load32(base, r.member() + Layout().member_data);
  const auto bytes = guest::Load32(base, r.member() + Layout().member_data + 4);
  const auto manager = guest::Load32(base, Layout().event_manager);
  const auto mem = guest::CheckedMemory::ForGuestThread();
  if (!bytes || !guest::Plausible(data) || !mem.Readable(data, bytes) ||
      !guest::Plausible(manager) || !mem.Readable(manager + 60, 12)) return;
  for (int pass = 0; pass < 2; ++pass) {
    if (RunningBuild() == content::GuestBuild::kTitleUpdate6)
      std::memcpy(base + r.event_manager() + 60, base + manager + 60, 12);
    auto call = ctx;
    call.r7.u64 = 1;
    Call(call, base, SelectedGuest().calls->dispatch_member, r.event_manager(), data, bytes, pass);
  }
}

void RegisterExtra(PPCContext& ctx, uint8_t* base, Remote& r) {
  const auto& calls = *SelectedGuest().calls;
  const auto controller = r.controller;
  const auto tracker = r.tracker();
  Call(ctx, base, calls.make_tracker, tracker);
  // The streaming manager installs its derived vtable after the base
  // constructor. Its sector query at +24 is pure on the base tracker.
  const auto streaming = guest::Load32(base, Layout().streaming);
  ConfigureTracker(base, streaming, tracker, r.index);
  std::memset(base + r.grid(), 0, Remote::kGridBytes);
  Call(ctx, base, calls.bind_tracker, tracker, controller, 0, 0);
  // Attach controller's intrusive reference to the tracker, exactly as
  // the title does after allocating a tracker from the two-element list.
  const auto ref = controller + Layout().controller_tracker - 12;
  const auto head = tracker + 4;
  const auto first = guest::Load32(base, head + 4);
  guest::Store32(base, ref + 12, tracker);
  guest::Store32(base, ref + 8, head);
  guest::Store32(base, ref + 4, first);
  guest::Store32(base, head + 4, ref);
  guest::Store32(base, first + 8, ref);
  guest::Store8(base, tracker + 144, 1);
  r.tracking = true;
  const auto character = guest::Load32(base, controller + 292) - 32;
  std::memcpy(base + tracker + 96, base + character + 320, 12);
  if (guest::Load32(base, guest::Load32(base, character) + Layout().skill_virtual) == Layout().get_skills) {
    for (int i = 0; i < 5; ++i)
      Call(ctx, base, calls.set_skill, character + Layout().character_skills, i, guest::Load8(base, Layout().skill_defaults + i), 0);
  }
  guest::Store32(base, ctx.r3.u32, guest::Load32(base, Layout().register_result));
}
thread_local uint32_t spawning = 0, source_transform = 0;
thread_local Pose spawn_pose;
thread_local uint8_t spawn_preset = 0;
std::optional<Spawn> planned;
uint32_t prepared_controller = 0;
std::array<uint8_t, kSeats> presets{};
std::array<Spawn, kSeats> formation{};
unsigned reserved_costumes = 0;
std::optional<AgentSkills> loaded_skills;
WeaponUnlocks loaded_weapons{};
OrbProfile loaded_orbs;
struct PickupTable {
  uint32_t session = 0;
  std::array<uint32_t, OrbProfile::count> objects{};
  std::unordered_map<uint32_t, size_t> index;
  OrbProfiles profiles{};
};
std::mutex pickup_mutex;
PickupTable pickups;
thread_local int collecting_slot = 0;
thread_local uint32_t collecting_controller = 0;

uint32_t BossInfo(unsigned id) {
  if (id >= 21) return 0;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto manager = mem.Load32(Layout().gang_manager).value_or(0);
  // RetBossInfoByID indexes the fixed global table at word 52.
  // The count at +204 belongs to an individual gang, not the manager.
  if (!guest::Plausible(manager)) return 0;
  const auto boss = mem.Load32(manager + 208 + 4*id).value_or(0);
  if (!guest::Plausible(boss) || !mem.Readable(boss, 164) || mem.Load32(boss + 32) != id) return 0;
  return boss;
}

// Discovery is stored inline. Defeats use the low word of the
// statistics object's big-endian 64-bit mask.
uint16_t CreditBoss(uint8_t* base, const CombatRoster& roster, unsigned id, bool killed) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  uint16_t credited = 0;
  for (int i = 0; i < kSeats; ++i) {
    const auto controller = roster.controllers[i];
    if (!controller) continue;
    const auto stats = killed ? mem.Load32(controller + Layout().boss_stats).value_or(0) : controller;
    if (!guest::Plausible(stats)) continue;
    const auto word = stats + (killed ? Layout().boss_defeat : Layout().boss_discovery);
    if (!mem.Writable(word, 4)) continue;
    guest::Store32(base, word, guest::Load32(base, word) | (1u << id));
    credited |= Bit(i+1);
  }
  return credited;
}

bool BindPickups(uint8_t* base, uint32_t session) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto manager = guest::Load32(base, Layout().orbs);
  if (!guest::Plausible(manager) || !mem.Readable(manager, 4016)) return false;
  const auto count = guest::Load32(base, manager + 4012);
  if (count < OrbProfile::count || count > 1000) return false;
  PickupTable next;
  next.session = session;
  for (unsigned i = 0; i < count; ++i) {
    const auto object = guest::Load32(base, manager + 12 + 4*i);
    if (!guest::Plausible(object) || !mem.Readable(object, 290)) return false;
    if (guest::Load32(base, object + 264) == 5) continue;
    const auto id = next.index.size();
    if (id >= next.objects.size() || guest::Load32(base, object) != Layout().orb_pickup_vtable ||
        !next.index.emplace(object, id).second) return false;
    next.objects[id] = object;
  }
  if (next.index.size() != OrbProfile::count) return false;
  std::lock_guard guard(pickup_mutex);
  if (session != epoch || session != pickups.session) return false;
  next.profiles = pickups.profiles;
  pickups = std::move(next);
  return true;
}

void WriteOrbs(std::span<uint8_t> data, int slot) {
  std::lock_guard guard(pickup_mutex);
  if (Bit(slot) && pickups.session && pickups.session == epoch)
    TransferOrbs(data, pickups.profiles[slot-1], false);
}
std::optional<Armory> ReadArmory(uint8_t* base, int test_slot = 0) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto manager = guest::Load32(base, Layout().armory);
  const auto stride = Layout().weapon_stride;
  Armory result{{Layout().campaign_version}};
  const auto count = result.format.Weapons();
  if (!guest::Plausible(manager) || !mem.Readable(manager, 36)) return {};
  const auto start = guest::Load32(base, manager + 12);
  const auto end = guest::Load32(base, manager + 16);
  if (!guest::Plausible(start) || end <= start || end - start != count * stride ||
      !mem.Readable(start, end - start)) return {};
  if (test_slot >= 1 && test_slot <= 4 && Mp16WeaponTest()) {
    const auto flag = start + stride * (2 + test_slot) + 9;
    if (mem.Writable(flag, 1)) guest::Store8(base, flag, 1);
  }
  for (unsigned i = 0; i < count; ++i)
    result.data[i] = guest::Load8(base, start + stride*i + 9);
  std::copy_n(base + manager + 24, 12, result.data.begin() + count);
  if (!Armory::Valid(result.Payload(), result.format)) return {};
  return result;
}
std::optional<AgentSkills> saved_skills;
std::optional<CampaignWorld> session_campaign;
// Catch-up simulates seat one, but the local campaign still belongs to the joiner.
int campaign_owner = 0;
std::optional<Start> checkpoint_start;
bool rolling_checkpoints = false;
std::optional<jip::Checkpoint> pending_checkpoint, staged_restore;
std::vector<Car> staged_cars;
SupplyPoints last_supplies;
Bytes starting_supplies;
bool new_agent = false;
uint32_t SupplyTable(uint8_t* base, unsigned& count) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto table = guest::Load32(base, Layout().orb_supply_points);
  if (!guest::Plausible(table) || !mem.Writable(table, 2696)) return 0;
  count = guest::Load32(base, table + 8);
  return count && count <= SupplyPoints::capacity ? table : 0;
}

void PublishSupplies(uint8_t* base, uint32_t table, SupplyPoints points) {
  for (unsigned i = 0; i < points.count; ++i) {
    const auto open = uint8_t(points.Open(i));
    guest::Store8(base, table + 2616 + i, open);
    guest::Store8(base, table + 2656 + i, open);
  }
  supply_flags = (uint64_t(points.count) << 40) | points.mask;
}
struct GuestSave {
  uint32_t writer = 0;
  Bytes prior;
};
thread_local GuestSave guest_save;
std::array<AgentSkills, kSeats> launch_skills{};

uint32_t SkillsOf(uint32_t controller) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto link = mem.Load32(controller + 292).value_or(0);
  if (!guest::Plausible(link)) return 0;
  const auto body = link - 32;
  const auto vtable = mem.Load32(body).value_or(0);
  if (!guest::Plausible(vtable) || mem.Load32(vtable + Layout().skill_virtual) != Layout().get_skills ||
      !mem.Writable(body + Layout().character_skills, 342)) return 0;
  return body + Layout().character_skills;
}

void ApplySkills(PPCContext& ctx, uint8_t* base, uint32_t controller, int slot, const AgentSkills& profile) {
  const auto skills = SkillsOf(controller);
  const bool ok = skills && profile.Apply(base + skills, [&](int i, uint8_t level) {
    Call(ctx, base, SelectedGuest().calls->set_skill, skills, i, level, 1);
  });
  CRACKDOWN_ONLINE_EVENT("[MP16]", "skills slot={} applied={} levels={},{},{},{},{}",
      slot, ok, profile.data[2], profile.data[12], profile.data[22], profile.data[32], profile.data[42]);
}
}  // namespace

bool OrbCollected(uint32_t pickup, int slot) {
  if (!fixed_step) return false;
  if (!slot) slot = local_slot;
  std::lock_guard guard(pickup_mutex);
  if (!Bit(slot) || !pickups.session || pickups.session != epoch) return false;
  const auto it = pickups.index.find(pickup);
  return it != pickups.index.end() && pickups.profiles[slot-1].Has(it->second);
}

std::optional<AgentSkills> LoadedSkills(WeaponUnlocks& weapons, OrbProfile& orbs) {
  std::lock_guard lock(mutex);
  if (campaign_error) return {};
  weapons = loaded_weapons;
  orbs = loaded_orbs;
  return loaded_skills;
}

void PrepareCampaign(const CampaignWorld& campaign, int slot) {
  std::lock_guard lock(mutex);
  session_campaign = campaign;
  campaign_owner = slot;
  campaign_error = false;
  CRACKDOWN_ONLINE_EVENT("[MP16]", "host campaign slot={} bytes={}", slot, campaign.records.size());
}

void ConfigureSpawn(const Start& settings, int slot, const OrbProfiles* orbs, int room_slots, bool rolling) {
  std::lock_guard lock(mutex);
  planned.reset();
  // Each future player can choose a distinct preset. A full room may
  // reconnect once with a different preset. Keep the eight-model cap.
  reserved_costumes = settings.late_join ? std::max(1, room_slots - std::popcount(settings.mask)) : 0;
  if (slot == 1 && orbs && !catching_up && (settings.late_join || Mp16ReplayTest() || Mp16RecordTicks())) {
    checkpoint_start = settings;
    rolling_checkpoints = rolling && settings.late_join && Layout().campaign_version == 6;
  }
  presets = settings.presets;
  launch_skills = settings.skills;
  if (orbs) {
    // Preserve the submitted collection even if the native catalog
    // cannot be indexed on frame zero.
    std::lock_guard guard(pickup_mutex);
    pickups = {};
    pickups.session = settings.epoch;
    pickups.profiles = *orbs;
  }
  if (settings.HasSkills() && Mp16StreamingTest()) {
    for (int s = 1; s <= kSeats; ++s) {
      if (!(settings.mask & Bit(s))) continue;
      const auto& w = settings.weapons[s-1];
      CRACKDOWN_ONLINE_EVENT("[MP16]", "weapon manifest seat={} mask={}", s, w[0] | w[1]<<8 | w[2]<<16);
    }
  }
  formation = {};
  ForEachSpawn(settings, [&](Spawn s) {
    formation[s.slot - 1] = s;
    if (s.slot == slot) planned = s;
  });
}

static jip::DepartedAgent departed_agent;

static void TraceReconnection(uint8_t* base, uint32_t controller, int seat, bool departing) {
  if (!Mp16ReconnectTest() || !Mp16OrbTest()) return;
  const auto skills = SkillsOf(controller);
  if (!skills) return;
  const auto profile = AgentSkills::Read(base + skills);
  std::lock_guard guard(pickup_mutex);
  const auto& orbs = pickups.profiles[seat-1];
  std::string state;
  for (auto b : profile.data) state += std::format("{:02X}", b);
  for (auto b : orbs.bits) state += std::format("{:02X}", b);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "reconnect agent seat={} departing={} frame={} state={}",
      seat, departing, AppliedTicks(), state);
}

bool ResumeAgent(const Start& launch, const OrbProfiles& original, jip::Admission& admission) {
  std::lock_guard lock(mutex);
  return epoch == launch.epoch && departed_agent.Resume(launch, original, admission);
}

static std::optional<jip::Admission> staged_join;
static bool joining_owner = false;
void StageAdmission(const jip::Admission& admission, bool owner) {
  std::lock_guard lock(mutex);
  // A launch checkpoint cannot describe a roster changed by admission.
  checkpoint_start.reset();
  pending_checkpoint.reset();
  staged_join = admission;
  joining_owner = owner;
}

void SetInputSession(uint32_t next, int seat) {
  if (epoch == next && next) return;
  std::lock_guard lock(mutex);
  if (!next) {
    checkpoint_start.reset();
    pending_checkpoint.reset();
    staged_restore.reset();
    staged_cars.clear();
    last_supplies = {};
    staged_join.reset();
    catching_up = false;
    SetReplayReady(0);
    // A cancelled Keys deployment can leave the DLC world resident
    // even before the input clock starts. Keep it read-only on exit.
    if (keys_active) retired_campaign = true;
    keys_active = false;
    launching = false;
    prepared_controller = 0;
    campaign_controller = 0;
    hud_frames = 0;
    loaded_skills.reset();
    loaded_orbs = {};
    saved_skills.reset();
    session_campaign.reset();
    campaign_owner = 0;
    starting_supplies.clear();
    new_agent = false;
    campaign_error = false;
    launch_skills = {};
    planned.reset();
  }
  if (epoch == next) return;
  departed_agent = {};
  boss_notices.Reset();
  if (!next && applied) retired_campaign = true;
  fixed_step = false;
  leave_save = LeaveSave::Idle;
  PublishRegions(nullptr, {});
  awaiting_respawn = false;
  respawn_ticks = 0;
  supply_flags = 0;
  local_slot = seat;
  pending.clear();
  local.reset();
  preview_slot = 0;
  preview_status = 0;
  applied = 0;
  world.Reset(next);
  epoch = next;
  std::lock_guard poses(presence.mutex);
  presence.local.reset();
  presence.camera.reset();
  presence.peer_error = {};
  presence.remote = {};
  presence.active = next != 0;
}

bool ReadLocalPad(Pad& pad) {
  std::lock_guard lock(mutex);
  if (!local) return false;
  pad = *local;
  return true;
}

bool QueueInputFrame(const Frame& frame) {
  std::lock_guard lock(mutex);
  if (pending.size() >= 128) return false;
  pending.push_back(frame);
  return true;
}

uint32_t AppliedTicks() { return applied.load(); }

std::optional<Pose> SamplePose(uint8_t* base, uint32_t controller = 0) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto& layout = Layout();
  if (!controller) controller = guest::Load32(base, layout.player_controller);
  if (!guest::Plausible(controller)) return {};
  const auto link = mem.Load32(controller + 292).value_or(0);
  if (!guest::Plausible(link) || !guest::Plausible(link - 32)) return {};
  const auto character = link - 32;
  if (!mem.Readable(character, std::max({412u, layout.character_vehicle_flags + 1, layout.character_vehicle + 4})))
    return {};
  const auto xyz = character + kCharacterPositionOffset;
  Pose p{guest::LoadFloat(base, xyz), guest::LoadFloat(base, xyz + 4), guest::LoadFloat(base, xyz + 8)};
  const auto yaw = std::atan2(guest::LoadFloat(base, character + 280),
                              guest::LoadFloat(base, character + 272));
  if (std::isfinite(yaw)) p.yaw = yaw;
  const float full = guest::LoadFloat(base, character + 404) * guest::LoadFloat(base, character + 408);
  const float health = guest::LoadFloat(base, character + 400);
  if (!p.Valid() || !std::isfinite(health) || !std::isfinite(full) || full <= 0) return {};
  p.health = uint8_t(std::clamp(100.f * health / full, health > 0 ? 1.f : 0.f, 100.f));
  p.driving = (guest::Load8(base, character + layout.character_vehicle_flags) & 0x18) == 0x18 &&
              guest::Plausible(guest::Load32(base, character + layout.character_vehicle));
  p.applied = applied.load();
  return p;
}

// TU6 825B8E28 walks the two world maps at +4 and +16 before
// visiting personal records. Use the same registered interfaces and
// record framing, with an isolated writer and no storage coordinator.
static bool SerializeWorld(PPCContext& ctx, uint8_t* base, uint32_t writer, CampaignWorld& campaign,
                           const CampaignWorld* restore) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  auto get = [&](uint32_t p) { return mem.Load32(p).value_or(0); };
  const auto save_registry = get(Layout().event_manager);
  if (!guest::Plausible(save_registry)) return false;
  const auto& calls = *SelectedGuest().calls;
  const auto shadow = writer + 96;
  const CampaignFormat format{Layout().campaign_version};
  const auto bytes = format.WorldBytes();
  const auto& writers = Layout().world_writers;
  static_assert(kLayoutBase.world_writers.size() == CampaignWorld::types.size());
  for (size_t i = 0; i < campaign.types.size(); ++i) {
    const auto type = campaign.types[i];
    const auto head = get(save_registry + (type == 8 ? 16 : 4));
    if (!guest::Plausible(head)) return false;
    auto node = get(head + 4);
    uint32_t object = 0;
    for (int depth = 0; depth < 8 && node != head; ++depth) {
      if (!guest::Plausible(node) || !mem.Readable(node, 20)) return false;
      const auto key = get(node + 12);
      if (key == type) {
        object = get(node + 16);
        break;
      }
      node = get(node + (type < key ? 0 : 8));
    }
    if (!guest::Plausible(object) || get(get(object) + 4) != writers[i]) return false;
    if (type == 6 && restore) {
      // The type 6 reader copies exactly eight bytes at receiver+32. Loading
      // before neutral setup would advance this counter a second time.
      constexpr auto offset = 3 * kRecordHeader + 2 + 150;
      if (!restore->Valid(format) || restore->records.size() != bytes ||
          get(get(object)) != Layout().campaign_time_reader || !mem.Writable(object + 32, 8)) return false;
      std::memcpy(base + object + 32, restore->records.data() + offset, 8);
    }
    auto* write = rex::ppc::ResolveFunction(writers[i]);
    if (!write) return false;
    // The two boss writers refresh cached flags on their receiver.
    // Preserve the live objects even if a later record fails.
    if (type == 15 || type == 19) {
      const unsigned size = type == 15 ? (format.version == 4 ? 392 : 413) : 15;
      if (!mem.Readable(object, size)) return false;
      std::memcpy(base + shadow, base + object, size);
      object = shadow;
    }
    Call(ctx, base, calls.open_save_record, writer, type);
    Call(ctx, base, write, object, writer);
    if (!guest::Load8(base, writer + Layout().writer_valid) || !guest::Plausible(get(writer + Layout().writer_data)) ||
        get(writer + Layout().writer_size) > bytes) return false;
    Call(ctx, base, calls.close_save_record, writer);
  }
  const auto data = get(writer + Layout().writer_data);
  if (get(writer + Layout().writer_size) != bytes || !mem.Readable(data, bytes)) return false;
  campaign.records.assign(base + data, base + data + bytes);
  return campaign.Valid(format);
}

static bool SampleCampaign(PPCContext& ctx, uint8_t* base, CampaignWorld& campaign,
                           const CampaignWorld* restore = nullptr) {
  auto* runtime = REX_RUNTIME();
  if (!runtime) return false;
  auto& heap = runtime->GetGuestHeap();
  // Type 8 calls OnSave and registers a Lua object even in memory-only mode.
  const auto& calls = *SelectedGuest().calls;
  const auto writer = heap.SystemHeapAlloc(512);
  if (!writer) return false;
  Call(ctx, base, calls.make_save_stream, writer, Layout().campaign_version);
  const bool ok = SerializeWorld(ctx, base, writer, campaign, restore);
  Call(ctx, base, calls.destroy_save_stream, writer);
  heap.SystemHeapFree(writer);
  return ok;
}

// The damage handler stamps level->clock->milliseconds. The frame
// counter alone does not advance the level clock.
static uint32_t CheckpointClock(uint8_t* base) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto level = guest::Load32(base, Layout().level);
  const auto clock = guest::Plausible(level) ? mem.Load32(level + 628).value_or(0) : 0;
  return guest::Plausible(clock) && mem.Writable(clock, 36) ? clock : 0;
}

// Both builds embed the animation controller 192 bytes after the
// state machine. Check both back-pointers before binding a late Agent.
static bool OwnsAnimationController(uint8_t* base, uint32_t body, bool write) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto offset = Layout().character_animation;
  const auto bytes = Layout().character_animation_map + 8;
  return guest::Plausible(body) && (write ? mem.Writable(body, bytes) : mem.Readable(body, bytes)) &&
         guest::Load32(base, body + offset - 192 + 16) == body &&
         guest::Load32(base, body + offset + 20) == body;
}

// Checkpoint capture and restore still require the TU6 action layout.
static bool AnimationOwner(uint8_t* base, uint32_t body, bool write) {
  return Layout().campaign_version == 6 && OwnsAnimationController(base, body, write);
}

// The table has a vacant slot before action 12. Its owner is the
// embedded action controller, not the character itself.
template<unsigned Id>
static uint32_t AgentAction(uint8_t* base, uint32_t body, bool write) {
  static_assert(Id == 2 || Id == 12 || Id == 15);
  constexpr auto table = Id == 2 ? kTu6Action2Vtable : Id == 12 ? kTu6Action12Vtable : kTu6Action15Vtable;
  constexpr auto size = Id == 2 ? 45u : Id == 12 ? 176u : 114u;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  constexpr auto index = Id == 2 ? Id : Id + 1;
  const auto p = guest::Load32(base, body + 3228 + 4*index);
  if (!guest::Plausible(p) || !(write ? mem.Writable(p, size) : mem.Readable(p, size)) ||
      guest::Load32(base, p) != table || guest::Load32(base, p + 16) != body + 3200 ||
      (guest::Load32(base, p + 24) >> 16) != Id) return 0;
  return p;
}

constexpr std::array<uint32_t, 3> kBlendOffsets{5768, 5772, 5780};

struct MotionLinks {
  uint32_t movement, contact, drift, skeleton, action, inactive;
  std::array<uint32_t, 2> clocks;
};

static std::optional<MotionLinks> AgentMovement(uint8_t* base, uint32_t body, bool write) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto p = guest::Load32(base, body + Layout().position_body);
  auto accessible = [&](uint32_t ptr, uint32_t size) {
    return guest::Plausible(ptr) && (write ? mem.Writable(ptr, size) : mem.Readable(ptr, size));
  };
  if (!accessible(p, 644) || guest::Load32(base, p + 304) != body ||
      !accessible(body, 6976)) return {};
  const auto contact = guest::Load32(base, p + 460);
  const auto drift = guest::Load32(base, p + 448);
  const auto skeleton = guest::Load32(base, body + 4568);
  const auto action = AgentAction<15>(base, body, write);
  if (!action || !accessible(contact, 572) || guest::Load32(base, contact + 4) != body ||
      !accessible(drift, 44) || guest::Load32(base, drift) != kTu6AgentDriftVtable ||
      !accessible(skeleton, 128)) return {};
  // The first layer owns the skeleton. Inactive layers share a fallback
  // pose. Never treat a different active layer's track as the fallback.
  if (guest::Load32(base, body + 4768) != skeleton) return {};
  const auto inactive = guest::Load32(base, body + 4944);
  if (inactive == skeleton || !accessible(inactive, 128)) return {};
  for (unsigned layer : {1u, 2u, 3u, 5u}) {
    const auto track = body + 4768 + layer*176;
    if (guest::Load32(base, track) != inactive || guest::Load32(base, track + 4) != UINT32_MAX) return {};
  }
  const auto manager = guest::Load32(base, Layout().animation_manager);
  if (!guest::Plausible(manager) || !mem.Readable(manager, 4040)) return {};
  const auto active = guest::Load32(base, manager + 4032);
  const auto index = guest::Load32(base, body + 4564);
  if (active > 1 || index >= 1024) return {};
  std::array<uint32_t, 2> clocks{};
  for (unsigned j = 0; j < 2; ++j) {
    const auto buffer = guest::Load32(base, manager + 364 + 4*(active ^ j));
    if (!guest::Plausible(buffer) || !accessible(buffer, 40*(index+1))) return {};
    const auto entry = buffer + index*40;
    if (guest::Load32(base, entry + 36) != body + 4712) return {};
    clocks[j] = entry + 8;
  }
  if (clocks[0] == clocks[1]) return {};
  return MotionLinks{p, contact, drift, skeleton, action, inactive, clocks};
}

constexpr std::array<uint32_t, 4> kActionSamples{48, 128, 144, 160};

// The ordinary on-foot camera has a separate obstruction filter
// for each controller. Skip other modes and detached cameras.
static uint32_t AgentCamera(uint8_t* base, uint32_t body, bool write) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto controller = mem.Load32(body + 3184).value_or(0);
  if (!guest::Plausible(controller) || mem.Load32(controller + 292) != body + 32) return 0;
  const auto camera = mem.Load32(controller + Layout().controller_camera).value_or(0);
  if (!guest::Plausible(camera) || !mem.Readable(camera, Layout().camera_allocation) ||
      (write && !mem.Writable(camera, Layout().camera_allocation)) ||
      guest::Load32(base, camera + Layout().camera_controller) != controller ||
      !guest::Load8(base, camera + Layout().camera_player_flag) ||
      guest::Load32(base, camera + Layout().camera_state) != 0) return 0;
  return camera;
}

static std::optional<jip::AgentAnimation> CaptureAnimation(uint8_t* base, uint32_t body) {
  if (!AnimationOwner(base, body, false)) return {};
  jip::AgentAnimation result;
  auto read = [&](jip::AnimationPose& pose, uint32_t address) {
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 3; ++j)
        pose.columns[i][j] = guest::LoadFloat(base, address + 16*i + 4*j);
  };
  if (const auto p = AgentAction<12>(base, body, false)) {
    jip::ActionPose action;
    read(action.transform, p + 64);
    for (size_t i = 0; i < action.samples.size(); ++i)
      for (int j = 0; j < 3; ++j)
        action.samples[i][j] = guest::LoadFloat(base, p + kActionSamples[i] + 4*j);
    action.height = guest::LoadFloat(base, body + 3604);
    if (action.Valid()) result.action = action;
  }
  if (result.action) {
    if (auto links = AgentMovement(base, body, false)) {
      const auto [movement, contact, drift, skeleton, action, inactive, clocks] = *links;
      jip::AgentMotion motion;
      read(motion.inactive, inactive + 64);
      for (int j = 0; j < 2; ++j) motion.clocks[j] = guest::LoadFloat(base, clocks[j]);
      read(motion.skeleton, skeleton + 64);
      read(motion.from, body + 5792);
      read(motion.to, body + 5856);
      motion.prior = {guest::Load8(base, body + 6929), guest::Load8(base, body + 6931)};
      motion.transition = guest::Load8(base, body + 6972) & 2;
      motion.contact_flag = guest::Load8(base, movement + 642) & 4;
      for (int j = 0; j < 3; ++j) {
        motion.offset[j] = guest::LoadFloat(base, body + 5968 + 4*j);
        motion.contact[j] = guest::LoadFloat(base, contact + 560 + 4*j);
        motion.drift[j] = guest::LoadFloat(base, drift + 32 + 4*j);
        motion.blend[j] = guest::LoadFloat(base, body + kBlendOffsets[j]);
        motion.target[j] = guest::LoadFloat(base, body + 3088 + 4*j);
        motion.ground[j] = guest::LoadFloat(base, movement + 592 + 4*j);
      }
      motion.previous = guest::LoadFloat(base, movement + 312);
      motion.elapsed = guest::LoadFloat(base, movement + 316);
      motion.variant = guest::Load8(base, action + 113);
      if (motion.Valid()) result.motion = motion;
    }
  }
  if (result.motion) {
    if (const auto camera = AgentCamera(base, body, false)) {
      jip::CameraHistory history{guest::LoadFloat(base, camera + 6572), guest::LoadFloat(base, camera + 7064),
                                 guest::LoadFloat(base, camera + 7068), guest::LoadFloat(base, camera + 7464)};
      if (history.Valid()) result.camera = history;
    }
  }
  // The guest triggers the idle variation strictly after the deadline.
  // Preserve that relative delay without moving the shared world clock.
  if (result.camera) {
    const auto idle = AgentAction<2>(base, body, false);
    if (idle && guest::Load8(base, idle + 44) == 1) {
      const auto remaining = guest::Load32(base, idle + 36) - guest::Load32(base, kTu6IdleClock);
      if (remaining < 2000) {
        result.idle_remaining = remaining;
        const auto action = AgentAction<15>(base, body, false);
        if (!action) return {};
        const jip::AgentAnimation::Selectors pair{guest::Load8(base, action + 110),
                                                  guest::Load8(base, action + 111)};
        if (!jip::AgentAnimation::KnownSelectors(pair)) return {};
        result.selectors = pair;
        result.transition_bit5 = (guest::Load8(base, body + 6972) & 32) != 0;
      }
    }
  }
  read(result.upper, body + 1184);
  read(result.root, body + 4464);
  uint32_t address = body + 4704;
  for (auto& layer : result.layers) {
    read(layer.pose, address + 96);
    layer.clip = guest::Load32(base, address + 68);
    layer.previous = guest::LoadFloat(base, address + 72);
    layer.current = guest::LoadFloat(base, address + 76);
    layer.rate = guest::LoadFloat(base, address + 80);
    layer.events = uint64_t(guest::Load32(base, address + 160)) << 32;
    layer.events |= guest::Load32(base, address + 164);
    address += 176;
  }
  if (!result.Valid()) return {};
  return result;
}

static bool RestoreAnimation(uint8_t* base, uint32_t body, const jip::AgentAnimation& saved,
                             unsigned& resumed) {
  if (!AnimationOwner(base, body, true) || !saved.Valid()) return false;
  const auto camera = saved.camera ? AgentCamera(base, body, true) : 0;
  if (saved.camera && !camera) return false;
  const auto idle = saved.idle_remaining ? AgentAction<2>(base, body, true) : 0;
  if (saved.idle_remaining && (!idle || guest::Load8(base, idle + 44) != 1)) return false;
  auto write = [&](const jip::AnimationPose& pose, uint32_t address) {
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 3; ++j)
        guest::StoreFloat(base, address + 16*i + 4*j, pose.columns[i][j]);
  };
  if (saved.action) {
    const auto p = AgentAction<12>(base, body, true);
    if (!p) return false;
    write(saved.action->transform, p + 64);
    for (size_t i = 0; i < saved.action->samples.size(); ++i)
      for (int j = 0; j < 3; ++j)
        guest::StoreFloat(base, p + kActionSamples[i] + 4*j, saved.action->samples[i][j]);
    guest::StoreFloat(base, body + 3604, saved.action->height);
  }
  if (saved.motion) {
    const auto links = AgentMovement(base, body, true);
    if (!links) return false;
    const auto [movement, contact, drift, skeleton, action, inactive, clocks] = *links;
    const auto& motion = *saved.motion;
    write(motion.inactive, inactive + 64);
    if (saved.layers[0].CanResume(guest::Load32(base, body + 4772))) {
      for (int j = 0; j < 2; ++j) guest::StoreFloat(base, clocks[j], motion.clocks[j]);
    }
    write(motion.skeleton, skeleton + 64);
    write(motion.from, body + 5792);
    write(motion.to, body + 5856);
    // The two previous state bytes are updated on a transition. Preserve
    // the live state and its resource links.
    guest::Store8(base, body + 6929, motion.prior[0]);
    guest::Store8(base, body + 6931, motion.prior[1]);
    auto transition = (guest::Load8(base, body + 6972) & ~2u) | motion.transition;
    if (saved.transition_bit5) transition = (transition & ~32u) | (*saved.transition_bit5 ? 32u : 0u);
    guest::Store8(base, body + 6972, uint8_t(transition));
    const auto flags = guest::Load8(base, movement + 642);
    guest::Store8(base, movement + 642, (flags & ~4u) | motion.contact_flag);
    for (int j = 0; j < 3; ++j) {
      guest::StoreFloat(base, body + 5968 + 4*j, motion.offset[j]);
      guest::StoreFloat(base, contact + 560 + 4*j, motion.contact[j]);
      guest::StoreFloat(base, drift + 32 + 4*j, motion.drift[j]);
      guest::StoreFloat(base, body + kBlendOffsets[j], motion.blend[j]);
      guest::StoreFloat(base, body + 3088 + 4*j, motion.target[j]);
      guest::StoreFloat(base, movement + 592 + 4*j, motion.ground[j]);
    }
    guest::StoreFloat(base, movement + 312, motion.previous);
    guest::StoreFloat(base, movement + 316, motion.elapsed);
    if (saved.selectors) {
      guest::Store8(base, action + 110, (*saved.selectors)[0]);
      guest::Store8(base, action + 111, (*saved.selectors)[1]);
    }
    guest::Store8(base, action + 113, motion.variant);
  }
  if (saved.camera) {
    guest::StoreFloat(base, camera + 6572, saved.camera->fraction);
    guest::StoreFloat(base, camera + 7064, saved.camera->clear_time);
    guest::StoreFloat(base, camera + 7068, saved.camera->collision);
    guest::StoreFloat(base, camera + 7464, saved.camera->blocked_time);
  }
  if (saved.idle_remaining)
    guest::Store32(base, idle + 36, guest::Load32(base, kTu6IdleClock) + *saved.idle_remaining);
  write(saved.upper, body + 1184);
  write(saved.root, body + 4464);
  uint32_t address = body + 4704;
  for (const auto& layer : saved.layers) {
    write(layer.pose, address + 96);
    // The guest owns the clip and resource pointer. Never transplant
    // timing or event bits to a different clip.
    if (layer.CanResume(guest::Load32(base, address + 68))) {
      guest::StoreFloat(base, address + 72, layer.previous);
      guest::StoreFloat(base, address + 76, layer.current);
      guest::StoreFloat(base, address + 80, layer.rate);
      guest::Store32(base, address + 160, uint32_t(layer.events >> 32));
      guest::Store32(base, address + 164, uint32_t(layer.events));
      ++resumed;
    }
    address += 176;
  }
  return true;
}

// Resolve equipped and stowed weapons through the character. The tail contains
// profile identifiers, never guest pointers or inventory list links.
struct EquipmentView {
  jip::Equipment state;
  std::array<std::array<uint32_t, 3>, kSeats> weapons{};

  bool Read(uint8_t* base, int i, uint32_t body) {
    const auto mem = guest::CheckedMemory::ForGuestThread();
    if (!AnimationOwner(base, body, false)) return false;
    state.next = std::bit_cast<int32_t>(guest::Load32(base, kTu6OfflineSerial));
    // Only handle the two-firearm list plus a separate thrown weapon.
    // A respawn can move these nodes within the embedded inventory.
    const auto inventory = body + 3616;
    const auto head = guest::Load32(base, inventory + 24);
    const auto tail = guest::Load32(base, inventory + 28);
    auto node = [&](uint32_t p) {
      return p >= inventory + 144 && p < inventory + 312 && (p - inventory) % 12 == 0;
    };
    if (guest::Load32(base, inventory + 32) != 2 || !node(head) || !node(tail) ||
        guest::Load32(base, head) || guest::Load32(base, head + 4) != tail ||
        guest::Load32(base, tail) != head || guest::Load32(base, tail + 4)) return false;
    const auto primary = guest::Load32(base, body + Layout().character_primary_equipment);
    const auto secondary = guest::Load32(base, body + Layout().character_secondary_equipment);
    const auto first = guest::Load32(base, head + 8), last = guest::Load32(base, tail + 8);
    if (primary != first && primary != last) return false;
    int j = 0;
    for (auto p : {primary, secondary, primary == first ? last : first}) {
      if (!guest::Plausible(p) || !mem.Readable(p, 200) || !mem.Writable(p + 192, 4) ||
          guest::Load32(base, p + 160) != body || guest::Load32(base, p + 196)) return false;
      const auto profile = guest::Load32(base, p + 152);
      if (!guest::Plausible(profile) || !mem.Readable(profile, 24)) return false;
      auto& item = state.seats[i][j];
      item.serial = std::bit_cast<int32_t>(guest::Load32(base, p + 192));
      for (int k = 0; k < 4; ++k) item.profile[k] = guest::Load32(base, profile + 8 + 4*k);
      weapons[i][j++] = p;
    }
    return true;
  }

  bool Restore(uint8_t* base, const jip::Equipment& saved, uint16_t mask) const {
    if (!saved.CanRestore(state, mask) ||
        !guest::CheckedMemory::ForGuestThread().Writable(kTu6OfflineSerial, 4)) return false;
    guest::Store32(base, kTu6OfflineSerial, uint32_t(saved.next));
    unsigned changed = 0;
    for (int i = 0; i < kSeats; ++i) {
      for (int j = 0; j < 3; ++j) {
        const auto serial = saved.seats[i][j].serial;
        if (serial == state.seats[i][j].serial) continue;
        guest::Store32(base, weapons[i][j] + 192, uint32_t(serial));
        ++changed;
      }
    }
    CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint equipment changed={} next={}", changed, saved.next);
    return true;
  }
};

static jip::ExpiredDamage::Entries ExpiredEntries(uint8_t* base, uint32_t body) {
  jip::ExpiredDamage::Entries entries;
  const auto begin = body + 2464;
  const auto end = guest::Load32(base, body + 2448);
  if (end < begin || end - begin > 20*jip::ExpiredDamage::capacity || (end - begin) % 20) return {};
  for (auto p = begin; p < end; p += 20) {
    if (guest::Load32(base, p + 12)) return {};
    entries.push_back(guest::Load32(base, p + 16));
  }
  return entries;
}

static bool RestoreExpired(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t body,
                           const jip::ExpiredDamage::Entries& entries) {
  if (entries.empty()) return true;
  const auto insert = SelectedGuest().calls->insert_damage_entry;
  if (!insert || entries.size() > jip::ExpiredDamage::capacity || !AnimationOwner(base, body, true))
    return false;
  // Append only to an empty list. Never detach a live source or re-link
  // a weak reference from the recording.
  const auto list = body + 2448;
  auto end = list + 16;
  if (guest::Load32(base, list) != end) return ExpiredEntries(base, body) == entries;
  std::memset(base + scratch, 0, 20);
  for (auto value : entries) {
    guest::Store32(base, scratch + 16, value);
    Call(ctx, base, insert, list, end, scratch);
    end += 20;
    if (guest::Load32(base, list) != end) return false;
  }
  return ExpiredEntries(base, body) == entries;
}

static bool CaptureCheckpoint(PPCContext& ctx, uint8_t* base, const Frame& f, const CombatRoster& roster) {
  if (f.tick < 150 || f.tick % 30 || f.tag || f.race.course || catching_up) return false;
  const auto supplies = AvailableSupplies();
  jip::Checkpoint cp;
  {
    std::lock_guard lock(mutex);
    if (f.tick >= jip::max_ticks && !rolling_checkpoints && !Mp16ReplayTest() && !Mp16RecordTicks()) return false;
    if (!checkpoint_start || roster.session != epoch || checkpoint_start->mask != f.mask ||
        (f.tick != 150 && f.tick != Mp16ExportCheckpoint() && f.tick % 900 && supplies == last_supplies)) return false;
    cp.resume.settings = *checkpoint_start;
  }
  cp.resume.format = {Layout().campaign_version};
  cp.resume.settings.pvp = f.pvp;
  cp.resume.settings.bubbles = f.bubbles;
  cp.resume.campaign.supplies = supplies;
  cp.tick = f.tick;
  cp.hash = f.checksum;
  const auto clock = CheckpointClock(base);
  if (!clock) return false;
  auto& saved = cp.combat.emplace();
  saved.milliseconds = guest::Load32(base, clock + 32);
  EquipmentView equipment;
  const bool exporting = Layout().campaign_version == 6 &&
      (Mp16ExportCheckpoint() == f.tick || (!Mp16ReplayTest() && cp.resume.settings.late_join));
  bool capture_equipment = exporting;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  if (exporting) cp.action_random = mem.Load32(kTu6ActionRandom);
  for (int i = 0; i < kSeats; ++i) {
    if (!(f.mask & Bit(i+1))) continue;
    const auto controller = roster.controllers[i];
    if (!controller) return false;
    auto pose = SamplePose(base, controller);
    const auto skills = SkillsOf(controller);
    if (!pose || !pose->health || pose->driving || !skills) return false;
    const auto body = roster.characters[i];
    const auto offset = Layout().character_last_damage;
    if (!guest::Plausible(body) || !mem.Readable(body, offset + 16) ||
        guest::Load32(base, controller + 292) != body + 32) return false;
    auto& state = saved.seats[i];
    state.health = guest::LoadFloat(base, body + 400);
    state.capacity = guest::LoadFloat(base, body + 404) * guest::LoadFloat(base, body + 408);
    state.last_damage = guest::Load32(base, body + offset);
    for (int j = 0; j < 3; ++j)
      state.view[j] = guest::LoadFloat(base, body + offset + 4 + 4*j);
    if (exporting) {
      cp.damage.seats[i] = ExpiredEntries(base, body);
      if (capture_equipment) capture_equipment = equipment.Read(base, i, body);
      if (auto animation = CaptureAnimation(base, body)) cp.animations.emplace(i+1, *animation);
    }
    cp.agents[i] = *pose;
    cp.resume.settings.skills[i] = AgentSkills::Read(base + skills);
  }
  {
    std::lock_guard guard(pickup_mutex);
    if (pickups.session != roster.session) return false;
    cp.resume.orbs = pickups.profiles;
  }
  const bool ok = SampleCampaign(ctx, base, cp.resume.campaign);
  const auto record = ok ? cp.Encode() : Bytes{};
  auto restored = jip::Checkpoint::Decode(record, cp.resume.format);
  const bool valid = restored && restored->Encode() == record;
  CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint capture tick={} mask={} bytes={} supplies={} valid={} hash={:016X}",
      f.tick, f.mask, cp.resume.campaign.records.size(), supplies.mask, valid, cp.hash);
  if (!valid) return false;
  std::lock_guard lock(mutex);
  if (epoch != roster.session || !checkpoint_start) return false;
  last_supplies = supplies;
  if (cp.animations.size() == size_t(std::popcount(f.mask)))
    restored->animations = std::move(cp.animations);
  if (capture_equipment && equipment.state.Valid(f.mask)) restored->equipment = equipment.state;
  restored->damage = std::move(cp.damage);
  pending_checkpoint = std::move(*restored);
  return exporting;
}

bool jip::StageRestore(const Checkpoint& checkpoint, std::vector<Car> cars) {
  std::lock_guard lock(mutex);
  if ((!Mp16ReplayTest() && !(catching_up && Layout().campaign_version == 6 && checkpoint.action_random &&
                            checkpoint.resume.settings.late_join && !checkpoint.resume.settings.keys)) ||
      checkpoint.resume.settings.epoch != epoch ||
      !checkpoint.Valid() || staged_restore || applied || !pending.empty()) return false;
  staged_restore = checkpoint;
  staged_cars = std::move(cars);
  checkpoint_start.reset();
  return true;
}

std::optional<jip::Checkpoint> jip::TakeCheckpoint(uint32_t session, uint32_t through) {
  std::optional<Checkpoint> result;
  {
    std::lock_guard lock(mutex);
    if (session != epoch || !pending_checkpoint || pending_checkpoint->tick > through) return {};
    result = std::exchange(pending_checkpoint, {});
  }
  // Only pair the input snapshot with the completed world step of
  // the same session. Never consume another checkpoint's suspension.
  std::lock_guard guard(world.mutex);
  if (session != world.epoch) return {};
  if (world.parked && world.parked->tick == result->tick)
    result->parked = std::exchange(world.parked, {});
  return result;
}

// Explicit local four-window stress test. Select three distinct supply
// points from TU6's own map, separated by more than one streaming radius.
// All processes execute the same moves on the input timeline.
std::optional<Pose> StreamingDestination(uint8_t* base, Pose origin, int seat) {
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto table = guest::Load32(base, Layout().orb_supply_points);
  if (!guest::Plausible(table)) return {};
  const auto count = mem.Load32(table + 8).value_or(0);
  if (!count || count > 64 || !mem.Readable(table, count * 64 + 12)) return {};
  std::array<Pose, 6> selected{origin};
  if (seat < 2 || seat > int(selected.size())) return {};
  // Pick the point farthest from its nearest existing leader. The
  // table is geographically ordered, so taking adjacent rows would
  // only exercise a single island. Break ties in table order.
  for (int used = 1; used < seat; ++used) {
    float best = 350.f * 350.f;
    bool found = false;
    for (unsigned i = 0; i < count; ++i) {
      const auto addr = table + (i + 1) * 64;
      Pose p{guest::LoadFloat(base, addr), guest::LoadFloat(base, addr + 4),
             guest::LoadFloat(base, addr + 8)};
      if (!p.Valid() || p.x <= 0 || p.z >= 0 || p.y < 0 || p.y > 500) continue;
      // Keep the tracker exercise away from street combat. The street
      // variant also covers the heavily defended docks and regeneration.
      if (p.y < 40 && !Mp16StreetTest()) continue;
      float nearest = std::numeric_limits<float>::max();
      for (int j = 0; j < used; ++j) {
        const float dx = selected[j].x - p.x, dz = selected[j].z - p.z;
        nearest = std::min(nearest, dx * dx + dz * dz);
      }
      if (nearest > best) {
        selected[used] = p;
        best = nearest;
        found = true;
      }
    }
    if (!found) return {};
  }
  return selected[seat - 1];
}

void AfterInput(PPCContext& ctx, uint8_t* base, uint32_t manager) {
  // The input pump runs on the title's main thread. Guest pointers stay here
  // and are never used from the presenting thread.
  static uint32_t block = 0, current = 0, initial_transform = 0;
  static Pose origin{};
  static std::array<TagEquipment, kSeats> gear{};
  static uint32_t launcher_profile = 0;
  static std::array<RespawnTimer, kSeats> respawns{};
  static int seat = 0;
  static bool placed = false;
  static uint32_t next_spawn_frame = 0;
  static uint16_t admissions = 0;
  static std::array<Spawn, kSeats> ring{};
  const uint32_t wanted = epoch;
  auto* runtime = REX_RUNTIME();
  if (!runtime) return;
  if (current != wanted && block) {
    for (int i = 0; i < kSeats; ++i) gear[i].Restore(ctx, base, i + 1);
    launcher_profile = 0;
    combat.store(CombatRoster{});
    observations.Clear();
    ResetWorld();
    queued = 0;
    physical_mask = 0;
    for (auto& remote : remotes) remote.session = 0;
    runtime->GetGuestHeap().SystemHeapFree(block);
    block = current = initial_transform = 0;
    seat = 0;
    placed = false;
    next_spawn_frame = 0;
    admissions = 0;
    ring = {};
    respawns = {};
  }
  if (!wanted) {
    // SimulationUpdate clears the suspend byte before each input pump
    // and checks it immediately afterwards. Hold the first ready campaign
    // here, including when another machine is still in its intro movie.
    if (launching && campaign_controller && hud_frames >= 15 &&
        !guest::Load32(base, Layout().coop_session)) {
      const auto timing = guest::Load32(base, Layout().timing_object);
      if (guest::Plausible(timing))
        guest::Store8(base, timing + lockstep::kSuspendedOffset, 1);
      std::lock_guard lock(mutex);
      if (!loaded_skills && planned && launching) {
        const auto skills = SkillsOf(campaign_controller);
        if (skills) {
          const auto armory = ReadArmory(base, campaign_owner);
          if (!armory) {
            if (!campaign_error.exchange(true))
              CRACKDOWN_ONLINE_EVENT("[MP16]", "unsupported weapon catalog");
            return;
          }
          loaded_weapons = armory->Unlocks();
          auto profile = saved_skills.value_or(AgentSkills::Read(base + skills));
          if (Mp16SkillTest()) {
            profile.data[1] = profile.data[2] = uint8_t(campaign_owner);
            StoreBE32(profile.data.data(), 3, std::bit_cast<uint32_t>(campaign_owner * .25f));
          }
          CRACKDOWN_ONLINE_EVENT("[MP16]", "campaign skills slot={} valid={} mode={} levels={},{},{},{},{}",
              campaign_owner, profile.Valid(), profile.data[0], profile.data[2], profile.data[12],
              profile.data[22], profile.data[32], profile.data[42]);
          if (profile.Valid()) loaded_skills = profile;
        }
      }
    }
    return;
  }
  const uint32_t count = guest::Load32(base, Layout().action_count);
  if (!count || count > kActions) return;
  const auto& calls = *SelectedGuest().calls;
  auto invoke = [&](hooks::GuestFunction fn, auto... args) {
    return Call(ctx, base, fn, args...);
  };
  if (!block) {
    const uint32_t addr = runtime->GetGuestHeap().SystemHeapAlloc(
        InputPool::kBytes + 320 + TagEquipment::bytes + (Mp16StreamingTest() ? kProbeBytes : 0));
    if (!pool.Bind(addr)) {
      if (addr) runtime->GetGuestHeap().SystemHeapFree(addr);
      return;
    }
    block = addr;
    current = wanted;
    pool.Initialize([&](auto p) { invoke(calls.make_provider, p); },
                    [&](auto p) { invoke(calls.make_bank, p); },
                    [&](auto... args) { invoke(calls.bind_bank, args...); });
    // 82411D88 and 82460A68 populate the two stock network banks.
    const auto memory = guest::CheckedMemory::ForGuestThread();
    int handlers = 0;
    for (int mode = 0; mode < 2; ++mode) {
      for (uint32_t i = 0; i < count; ++i) {
        const auto entry = manager + 7712 + mode * 1920 + i * 24;
        handlers += pool.CloneAction(base, entry, Layout().action_vtable, mode, i,
            [&](uint32_t address, uint32_t bytes) {
              return guest::Plausible(address) && memory.Readable(address, bytes);
            });
      }
    }
    CRACKDOWN_ONLINE_EVENT("[MP16]", "guest input pool initialized actions={} handlers={}", count, handlers);
  }
  const auto scratch = block + InputPool::kBytes;
  if (!initial_transform && !guest::Load32(base, Layout().coop_session)) {
    const auto player = guest::Load32(base, Layout().player_controller);
    const auto pose = SamplePose(base, player);
    if (pose && pose->health && !pose->driving) {
      const auto character = guest::Load32(base, player + 292) - 32;
      const auto mem = guest::CheckedMemory::ForGuestThread();
      // A strafe turns the visible character but leaves the camera facing
      // the launch direction. Use the pad's original basis for remote
      // controllers so a subsequent forward input has the same heading.
      origin = *pose;
      initial_transform = scratch;
      std::memcpy(base + initial_transform, base + character + 272, 64);
      std::optional<Spawn> offset;
      AgentSkills host_skills;
      {
        std::lock_guard lock(mutex);
        if (wanted != epoch) return;
        if (prepared_controller == player && planned) {
          // The stock campaign character is older than every additional
          // agent. Give it the same seat on every machine.
          seat = planned->slot;
          ring = formation;
          host_skills = launch_skills[0];
          offset = ring[0];
          CRACKDOWN_ONLINE_EVENT("[MP16]", "costume slot=1 selected={} actual={} info={:08X}",
              ring[0].preset, guest::Load8(base, player + Layout().controller_preset), guest::Load32(base, character + 152));
        }
        prepared_controller = 0;
        planned.reset();
      }
      if (offset) ApplySkills(ctx, base, player, 1, host_skills);
      // The opening sequence overrides earlier placement. Apply the
      // frozen roster once, after Start, using the physics-aware setter
      // at character vtable +164 (also used by 822E7818).
      const auto vt = guest::Load32(base, character);
      if (offset && mem.Readable(character, Layout().position_bytes) &&
          mem.Load32(vt + 164).value_or(0) == Layout().position_agent &&
          guest::Plausible(guest::Load32(base, character + Layout().position_body))) {
        const auto xyz = scratch + 64;
        guest::StoreFloat(base, xyz, pose->x + offset->x_mm / 1000.f);
        guest::StoreFloat(base, xyz + 4, pose->y);
        guest::StoreFloat(base, xyz + 8, pose->z + offset->z_mm / 1000.f);
        guest::StoreFloat(base, xyz + 12, 1.f);
        invoke(calls.position_agent, character, xyz);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "ring placement slot={} offset={},{} mm",
                               offset->slot, offset->x_mm, offset->z_mm);
      }
    }
  }
  // Schedule creation on the guest timeline. The presentation thread
  // can see frame 15 a tick later on one client, changing character age.
  if (!placed && seat && applied == 15) {
    const auto peers = presence.Snapshot();
    bool ready = true;
    uint16_t members = 0;
    for (const auto& spot : ring) {
      if (!spot.slot || spot.slot == seat) continue;
      members |= Bit(spot.slot);
      const auto& peer = peers[spot.slot - 1];
      if (!peer || !SameLaunchArea(origin, *peer)) ready = false;
    }
    if (ready || Mp16ReplayTest() || catching_up) {
      preview_slot.fetch_or(members);
      placed = true;
    }
  }
  // Publish the new controller on the guest timeline, even when a
  // render pump has queued several bundles past the agreed boundary.
  {
    std::lock_guard lock(mutex);
    if (staged_join && applied == staged_join->tick && !pending.empty() &&
        pending.front().tick == staged_join->tick) {
      const auto& a = *staged_join;
      const int i = a.slot - 1;
      formation[i] = ring[i] = Spawn{a.slot, a.preset, 0, 0};
      presets[i] = a.preset;
      launch_skills[i] = a.skills;
      {
        std::lock_guard guard(pickup_mutex);
        pickups.profiles[i] = a.orbs;
      }
      if (joining_owner) {
        local_slot = seat = a.slot;
        catching_up = false;
      }
      admissions |= Bit(a.slot);
      preview_slot.fetch_or(Bit(a.slot));
      staged_join.reset();
    }
  }
  // Everyone creates seats 2..N in ascending order. On a client the
  // request for the host means that we still need its own playable body.
  uint16_t requests = preview_slot.exchange(0) & ~physical_mask.load();
  if (requests & Bit(1)) requests = (requests & ~Bit(1)) | Bit(seat);
  if (requests) placed = true;
  queued |= requests;
  queued &= ~Bit(1);
  // An empty network queue can make the pump run several times on
  // one logical frame. Allocate only one body per applied update.
  const int request = queued && applied.load() >= next_spawn_frame ? std::countr_zero(queued) + 1 : 0;
  if (Bit(request)) {
    queued &= ~Bit(request);
    next_spawn_frame = applied.load() + 1;
    const auto& point = ring[request - 1];
    if (point.slot != request) return;
    spawn_pose = origin;
    spawn_pose.x += point.x_mm / 1000.f;
    spawn_pose.z += point.z_mm / 1000.f;
    const bool joining = admissions & Bit(request);
    if (joining) {
      admissions &= ~Bit(request);
      const auto roster = combat.load();
      std::array<Pose, kSeats> agents{};
      if (roster.session == wanted) {
        for (int i = 0; i < kSeats; ++i) {
          if (i+1 == request || !roster.controllers[i]) continue;
          if (auto p = SamplePose(base, roster.controllers[i])) agents[i] = *p;
        }
      }
      const auto selected = AdmissionSpawn(agents, origin, point);
      if (selected) {
        ring[request - 1] = *selected;
        spawn_pose.x = origin.x + selected->x_mm / 1000.f;
        spawn_pose.z = origin.z + selected->z_mm / 1000.f;
        CRACKDOWN_ONLINE_EVENT("[MP16]", "join placement slot={} frame={} offset={},{} mm",
            request, applied.load(), selected->x_mm, selected->z_mm);
      } else {
        unsigned supply_count = 0;
        const auto table = SupplyTable(base, supply_count);
        std::array<Pose, SupplyPoints::capacity> points{};
        if (!table) supply_count = 0;
        for (unsigned i = 0; i < supply_count; ++i) {
          const auto xyz = table + 64 * (i + 1);
          points[i] = {guest::LoadFloat(base, xyz), guest::LoadFloat(base, xyz + 4),
                       guest::LoadFloat(base, xyz + 8), 100};
        }
        const auto unlocked = AvailableSupplies();
        const auto index = AdmissionSupply(agents, unlocked, std::span(points).first(supply_count));
        if (!index) {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "join placement unavailable slot={} frame={}", request, applied.load());
          return;
        }
        // Keep the original formation for respawn choice zero.
        spawn_pose = points[*index];
        CRACKDOWN_ONLINE_EVENT("[MP16]", "join supply slot={} frame={} point={} mask={} xyz={},{},{}",
            request, applied.load(), *index + 1, unlocked.mask, spawn_pose.x, spawn_pose.y, spawn_pose.z);
      }
    } else {
      const auto self = SamplePose(base);
      if (!self || !CanPlacePeer(*self, spawn_pose)) return;
    }
    if (wanted != epoch) return;
    const auto preset = point.preset;
    const auto mem = guest::CheckedMemory::ForGuestThread();
    const auto network = guest::Load32(base, Layout().network);
    const auto level = guest::Load32(base, Layout().level);
    const auto streaming = guest::Load32(base, Layout().streaming);
    const auto player = remotes[0].session == wanted ? remotes[0].controller :
        guest::Load32(base, Layout().player_controller);
    const auto character = guest::Load32(base, player + 292) - 32;
    auto& remote = remotes[request - 1];
    const auto previous = guest::Load32(base, Layout().remote);
    // After the local camera switch, a guest's remote pointer names the
    // host even when slot 2 has left and TU6's second tracker is vacant.
    // Temporarily restore the original launch conditions for its factory.
    const bool restore_host = request == 2 && previous && previous == player &&
                              registry.Slot(previous) == 1 && remotes[0].session == wanted;
    const auto extra = !restore_host && previous && registry.Slot(previous);
    const auto coop = guest::Load32(base, Layout().coop_session);
    if (guest::Plausible(network) && mem.Readable(network, 1292) &&
        guest::Plausible(streaming) && mem.Readable(streaming, 617)) {
      CRACKDOWN_ONLINE_EVENT("[MP16]", "members={:08X},{:08X} self={:08X} count={} coop={:08X} trackers={} flags={:02X}",
          guest::Load32(base, network + 1048), guest::Load32(base, network + 1052),
          guest::Load32(base, network + 1240), guest::Load8(base, network + 763), coop,
          guest::Load8(base, streaming + 616), guest::Load8(base, streaming + 584));
    }
    // The native attachment routine can run out of free cameras. A
    // subsequent controller tick assumes it succeeded. Check its free
    // list before constructing any persistent game objects.
    const auto manager_addr = guest::Load32(base, Layout().camera_manager);
    const auto head = mem.Load32(manager_addr + 260).value_or(0);
    auto node = mem.Load32(head).value_or(0);
    int cameras = 0;
    for (int n = 0; node != head && guest::Plausible(node) && n < 64; ++n) {
      const auto camera = mem.Load32(node + 8).value_or(0);
      if (guest::Plausible(camera) && mem.Readable(camera + Layout().camera_player_flag, 28) &&
          guest::Load8(base, camera + Layout().camera_player_flag) && !guest::Load32(base, camera + Layout().camera_controller)) {
        ++cameras;
      }
      node = mem.Load32(node).value_or(0);
    }
    CRACKDOWN_ONLINE_EVENT("[MP16]", "slot={} extra={} free cameras={}", request, extra, cameras);
    // Use the camera constructor and the same list insertion as the
    // property loader. The controller spawn path resets and attaches it.
    if (!cameras && initial_transform && extra && !coop && !remote.controller && node == head &&
        guest::Plausible(head) && mem.Readable(head, 12) && mem.Readable(manager_addr, 484)) {
      const auto model = mem.Load32(previous + Layout().controller_camera).value_or(0);
      const auto camera = invoke(calls.make_camera);
      if (guest::Plausible(camera) && mem.Readable(camera, Layout().camera_allocation) &&
          guest::Plausible(model) && guest::Load32(base, camera) == mem.Load32(model).value_or(0)) {
        // Start with a valid orthonormal basis even before tracking begins.
        std::memcpy(base + camera + 272, base + initial_transform, 64);
        std::vector<uint8_t> settings;
        {
          std::lock_guard lock(properties_mutex);
          settings = camera_properties;
        }
        if (!settings.empty()) {
          auto& heap = runtime->GetGuestHeap();
          const auto properties = heap.SystemHeapAlloc(uint32_t(settings.size()));
          if (!properties) return;
          std::memcpy(base + properties, settings.data(), settings.size());
          invoke(calls.load_camera, camera, properties);
          heap.SystemHeapFree(properties);
        }
        guest::Store8(base, camera + Layout().camera_player_flag, 1);
        guest::Store32(base, camera + Layout().camera_controller, 0);
        if (mem.Load32(guest::Load32(base, head + 4) + 8).value_or(0) != camera) {
          guest::Store32(base, scratch + 144, camera);
          invoke(calls.link_camera, manager_addr + 256, head, scratch + 144);
        }
        const auto tail = guest::Load32(base, head + 4);
        cameras = mem.Load32(tail + 8).value_or(0) == camera;
      }
      CRACKDOWN_ONLINE_EVENT("[MP16]", "camera instance={:08X} linked={}", camera, cameras);
    }
    const bool can_spawn = cameras && mem.Readable(player, Layout().controller_preset + 1) && !coop &&
        !remote.controller && guest::Plausible(network) && mem.Readable(network, 1292) &&
        guest::Plausible(level) && mem.Readable(level, 200) && !guest::Load32(base, level + 196) && guest::Plausible(streaming) &&
        mem.Readable(streaming, 617) && (!previous || extra || restore_host) &&
        guest::Load32(base, network + 1048) == guest::Load32(base, network + 1240) &&
        guest::Load32(base, network + 1240) == guest::Load32(base, player + Layout().controller_member) &&
        guest::Plausible(guest::Load32(base, network + 1240)) &&
        !guest::Load32(base, network + 1052) &&
        (extra ? guest::Load8(base, streaming + 616) == 2 :
                  guest::Load8(base, streaming + 616) == 1 && !(guest::Load8(base, streaming + 584) & 8));
    CRACKDOWN_ONLINE_EVENT("[MP16]", "preview check slot={} safe={} net={:08X} level={:08X} stream={:08X} local={:08X} remote={:08X}",
                            request, can_spawn, network, level, streaming, player, guest::Load32(base, Layout().remote));
    // The UI can draw while the guest allocates a camera and costume.
    // Only report failure once an attempt actually exits without a body.
    preview_status = 0;
    struct SpawnAttempt {
      ~SpawnAttempt() {
        int loading = 0;
        preview_status.compare_exchange_strong(loading, -1);
      }
    } attempt;
    if (can_spawn) {
      // Create the extra member without changing the local Xbox session tables.
      // Mirror 82405B00, not the online join path which needs a live XSession.
      // The title owns the controller, so keep its backing member across
      // lobby changes until the controller is destroyed.
      if (!remote.storage) {
        remote.storage = runtime->GetGuestHeap().SystemHeapAlloc(Remote::kGridOffset + Remote::kGridBytes);
        if (!remote.storage) return;
        invoke(calls.make_member, remote.member());
        const auto idle = remote.idle();
        invoke(calls.make_provider, idle);
        invoke(calls.make_bank, idle + 1932);
        invoke(calls.bind_bank, idle, idle + 1932, 0);
      }
      const auto member = remote.member();
      remote.extra = extra;
      // Streaming sectors use one bit per tracker. An out-of-order
      // release must not let the next allocation reuse a live bit.
      uint16_t occupied = 3;
      for (const auto& r : remotes)
        if (r.tracking) occupied |= Bit(r.index + 1);
      remote.index = extra ? std::countr_one(occupied) : 1;
      if (remote.index >= kSeats) return;
      if (extra && !PrepareEvents(ctx, base, remote)) return;
      invoke(calls.reset_member, member);
      guest::Store8(base, member + 312, 1);
      auto* name = base + member + Layout().member_name;
      std::memset(name, 0, 32);
      name[1] = 'P';
      name[3] = uint8_t('0' + request / 10);
      name[5] = uint8_t('0' + request % 10);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "preview member={:08X}", member);
      creating = &remote;
      if (restore_host) guest::Store32(base, Layout().remote, 0);
      const auto controller = invoke(calls.create_controller, level, 1, member, member + Layout().member_name);
      guest::Store32(base, Layout().remote, restore_host ? 0 : previous);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "preview controller={:08X}", controller);
      if (guest::Plausible(controller) && guest::Load32(base, member + Layout().member_controller) == controller) {
        guest::Store8(base, member + 315, preset);
        spawn_preset = preset;
        // Use the level's complete spawn sequence, including tracker,
        // player count and remote camera ownership.
        // The factory publishes a controller before it owns a character.
        // Resource priority immediately reads remote->character
        // during the model load. Defer publication to tracker registration, which runs
        // after the level attaches the character.
        const auto old_camera = guest::Load32(base, manager_addr + 480);
        spawning = controller;
        source_transform = initial_transform ? initial_transform : character + 272;
        invoke(calls.spawn_controller, scratch + 160, level, controller, 0);
        if (extra || restore_host) guest::Store32(base, manager_addr + 480, old_camera);
        spawning = source_transform = 0;
        const auto link = guest::Load32(base, controller + 292);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "preview character link={:08X}", link);
        if (guest::Plausible(link)) {
          const auto tracker = guest::Load32(base, controller + Layout().controller_tracker);
          if (registry.Attach(request, {controller, link - 32, tracker})) {
            remote.controller = controller;
            remote.session = wanted;
            remote.spawned = applied.load();
            CRACKDOWN_ONLINE_EVENT("[MP16]", "costume slot={} selected={} actual={} info={:08X}", request,
                preset, guest::Load8(base, controller + Layout().controller_preset), guest::Load32(base, link - 32 + 152));
            if (extra) DispatchMember(ctx, base, remote);
            // A controller built after level startup can have a skeleton
            // and render object but no animation maps. Finish the native
            // character setup before the first action is evaluated.
            const auto body = link - 32;
            const auto maps = body + Layout().character_animation_map;
            if (joining && calls.bind_agent_animation && OwnsAnimationController(base, body, true) &&
                guest::Plausible(guest::Load32(base, body + Layout().character_animation + 8)) &&
                !guest::Load32(base, maps) && !guest::Load32(base, maps + 4) &&
                guest::Plausible(guest::Load32(base, body + 368))) {
              invoke(calls.bind_agent_animation, body);
              CRACKDOWN_ONLINE_EVENT("[MP16]", "join animation slot={} frame={} maps={:08X}/{:08X}",
                  request, remote.spawned, guest::Load32(base, maps), guest::Load32(base, maps + 4));
            }
            AgentSkills profile;
            {
              std::lock_guard lock(mutex);
              profile = launch_skills[request - 1];
            }
            ApplySkills(ctx, base, controller, request, profile);
            TraceReconnection(base, controller, request, false);
            if (request != seat) physical_mask.fetch_or(Bit(request));
            preview_status = 1;
            CRACKDOWN_ONLINE_EVENT("[MP16]", "slot={} camera={:08X} private events={}", request,
                guest::Load32(base, controller + Layout().controller_camera), extra ? guest::Load32(base, remote.events() + 8) : 0);
            CRACKDOWN_ONLINE_EVENT("[MP16]", "preview registered slot={} tracker={:08X} frame={}",
                                   request, tracker, applied.load());
          }
        }
      }
      if (restore_host) guest::Store32(base, Layout().remote, previous);
    }
    creating = nullptr;
  }
  if (seat > 1 && !queued && remotes[seat - 1].session == wanted && remotes[0].session != wanted) {
    const auto owner = remotes[seat - 1].controller;
    const auto host = guest::Load32(base, Layout().player_controller);
    const auto cameras = guest::Load32(base, Layout().camera_manager);
    const auto camera = guest::Load32(base, owner + Layout().controller_camera);
    const auto tracker = guest::Load32(base, host + Layout().controller_tracker);
    const auto link = guest::Load32(base, host + 292);
    const auto mem = guest::CheckedMemory::ForGuestThread();
    // Mirror the game's local-player switch without toggling the Xbox
    // session or replacing the streaming manager's two embedded trackers.
    if (host != owner && guest::Plausible(link) && guest::Plausible(cameras) &&
        mem.Load32(camera + Layout().camera_controller) == owner && guest::Load8(base, camera + Layout().camera_player_flag) &&
        registry.Attach(1, {host, link - 32, tracker})) {
      remotes[0].controller = host;
      remotes[0].session = wanted;
      remotes[0].spawned = applied.load();
      SelectLocalView(base, Layout(), host, owner, cameras,
                      [&](auto p) { invoke(calls.select_player, p); },
                      [&](auto p) { invoke(calls.select_camera, p); });
      physical_mask.fetch_or(Bit(1));
      CRACKDOWN_ONLINE_EVENT("[MP16]", "slot=1 camera={:08X} private events=0",
                             guest::Load32(base, host + Layout().controller_camera));
      CRACKDOWN_ONLINE_EVENT("[MP16]", "registered slot=1 tracker={:08X}", tracker);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "local view slot={} camera={:08X} expected={:08X}",
                             seat, guest::Load32(base, cameras + 272), camera);
    }
  }
  std::optional<Pad> capture;
  const auto provider = invoke(calls.local_provider, manager);
  // 8245C230 indexes physical device actions from +492 in steps of
  // 20. Playback providers use the 8245BA58 layout instead.
  const bool playback = provider == manager + 19264 || provider == manager + 21200;
  const auto first = playback ? 12u : 492u;
  const auto stride = playback ? 24u : 20u;
  if (guest::Plausible(provider) && guest::CheckedMemory::ForGuestThread().Readable(provider, first + stride * count)) {
    capture.emplace();
    for (uint32_t i = 0; i < count; ++i) {
      (*capture)[i] = uint8_t(invoke(calls.read_action, provider + first + stride * i));
    }
  }
  int current_slot = 0;
  Poses corrections{}, vitality{};
  std::array<bool, kSeats> respawn{};
  std::deque<Frame> batch;
  {
    std::lock_guard lock(mutex);
    if (wanted != epoch) return;
    current_slot = local_slot;
    local = capture;
    std::lock_guard poses(presence.mutex);
    presence.local = SamplePose(base);
    // Compare the simulated agent with the sender at the same applied
    // frame count. Comparing the latest samples would include network lag.
    for (int remote_slot = 1; remote_slot <= kSeats; ++remote_slot) {
      const auto i = remote_slot - 1;
      if (remote_slot == current_slot || remotes[i].session != wanted) continue;
      static std::array<std::array<std::optional<Pose>, 128>, kSeats> histories;
      static std::array<uint32_t, kSeats> sessions{}, reports{};
      static std::array<bool, kSeats> dead{};
      static std::array<FootCorrection, kSeats> recovery{};
      static std::array<EarlyReports, kSeats> early{};
      auto& history = histories[i];
      auto& last_report = reports[i];
      auto& error = presence.peer_error[i];
      if (sessions[i] != wanted) {
        history = {};
        dead[i] = false;
        recovery[i] = {};
        early[i] = {};
        sessions[i] = wanted;
        last_report = 0;
      }
      const auto* player = registry.Find(remote_slot);
      const auto report = early[i].Match(applied.load(), presence.remote[i]);
      if (player) history[applied.load() % history.size()] = SamplePose(base, player->controller);
      if (!presence.remote[i]) error.reset();
      else if (report && report->applied > last_report) {
        const auto& sim = history[report->applied % history.size()];
        if (sim && sim->applied == report->applied) {
          error = std::hypot(sim->x - report->x, sim->y - report->y, sim->z - report->z);
          if (report->applied / 150 != last_report / 150) {
            CRACKDOWN_ONLINE_EVENT("[MP16]", "slot={} applied={} error={:.2f}m driving={}/{} hp={}/{}",
                remote_slot, report->applied, *error, sim->driving, report->driving,
                sim->health, report->health);
          }
          const auto& now = history[applied.load() % history.size()];
          if (now && now->applied == applied) {
            if (recovery[i].Ready(*now, *sim, *report)) corrections[i] = *report;
            // TU6 can spare a remote agent that the owning campaign
            // kills in the same blast. Reconcile only the roster's
            // local replica and never a vehicle or an unrelated NPC.
            if (now->applied - report->applied <= 12 && !now->driving && !report->driving &&
                sim->health != report->health && now->health != report->health && *error < 12.f) {
              vitality[i] = *report;
              respawn[i] = dead[i] && report->health && !now->health;
              if (bool(now->health) != bool(report->health) && *error > .2f)
                corrections[i] = *report;
            }
          }
          if (applied.load() - report->applied <= 12)
            dead[i] = !report->health;
          last_report = report->applied;
        }
      }
    }
    // The solo branch of the TU6 sync gate (82359B40) ends with
    // this input pump. Use the same suspend byte as the co-op branch
    // when a complete tick is not available. Continue polling the device.
    const auto timing = guest::Load32(base, Layout().timing_object);
    fixed_step = presence.local && capture && Bit(local_slot) && guest::Plausible(timing) &&
                 !guest::Load32(base, Layout().coop_session);
    if (!fixed_step) awaiting_respawn = false;
    if (fixed_step) {
      launching = false;
      local_controller = guest::Load32(base, Layout().player_controller);
      local_provider = pool.At(local_slot).address;
      // Let the host finish this physics sample before consuming its
      // matching input. Never stall indefinitely on a lost datagram.
      // A network pump may have queued the boundary after the spawn
      // pass above. Retry it before advancing the guest clock.
      if (pending.empty() || (staged_join && staged_join->tick == applied) || (current_slot != 1 &&
          !world.CanAdvance(applied.load(), pending.size(), OnlineNowSeconds()))) {
        guest::Store8(base, timing + lockstep::kSuspendedOffset, 1);
      } else {
        batch.push_back(std::move(pending.front()));
        pending.pop_front();
      }
    } else {
      batch.swap(pending);
    }
    if (capture && !batch.empty() && std::any_of(capture->begin(), capture->end(), [](auto v){ return v != 0; })) {
      static uint32_t last_tick = 0;
      if (batch.back().tick - last_tick >= 30) {
        last_tick = batch.back().tick;
        CRACKDOWN_ONLINE_EVENT("[MP16]", "active input tick={} device={:08X}", last_tick, provider);
      }
    }
  }
  // Guest calls must run outside the locks protecting the network feed.
  if (fixed_step && wanted == epoch && leave_save == LeaveSave::Requested) {
    const auto coordinator = invoke(calls.save_manager);
    auto expected = LeaveSave::Requested;
    if (guest::Plausible(coordinator) && guest::CheckedMemory::ForGuestThread().Readable(coordinator + 4, 1) &&
        !guest::Load8(base, coordinator + 4) &&
        leave_save.compare_exchange_strong(expected, LeaveSave::Writing)) {
      CRACKDOWN_ONLINE_EVENT("[MP16]", "leave save requested slot={} frame={}", current_slot, applied.load());
      invoke(calls.request_save, coordinator, 2);
    }
  }
  for (int i = 0; i < kSeats; ++i) {
    if ((!corrections[i] && !vitality[i]) || wanted != epoch || remotes[i].session != wanted) continue;
    const auto link = guest::Load32(base, remotes[i].controller + 292);
    if (!guest::Plausible(link) || !guest::CheckedMemory::ForGuestThread().Writable(link-32,412)) continue;
    if (vitality[i]) {
      const auto body = link - 32;
      const auto full = guest::LoadFloat(base,body+404) * guest::LoadFloat(base,body+408);
      if (full > 0 && std::isfinite(full)) {
        const auto hp = vitality[i]->health;
        if (respawn[i]) {
          // A position write alone leaves the replica in its death state.
          // Deliver the character event with a complete aligned transform.
          const auto transform = scratch + 64;
          const auto event = scratch + 128;
          // The corpse's orientation can differ from the supply point.
          // Rebuild an upright orthonormal basis from the owner's heading.
          const float c = std::cos(vitality[i]->yaw), s = std::sin(vitality[i]->yaw);
          std::memset(base + transform, 0, 64);
          guest::StoreFloat(base, transform, c);
          guest::StoreFloat(base, transform + 8, s);
          guest::StoreFloat(base, transform + 20, 1.f);
          guest::StoreFloat(base, transform + 32, -s);
          guest::StoreFloat(base, transform + 40, c);
          guest::StoreFloat(base, transform + 48, vitality[i]->x);
          guest::StoreFloat(base, transform + 52, vitality[i]->y);
          guest::StoreFloat(base, transform + 56, vitality[i]->z);
          guest::StoreFloat(base, transform + 60, 1.f);
          guest::Store32(base, event, guest::Load32(base, Layout().respawn_event));
          guest::Store32(base, event + 4, transform);
          invoke(calls.respawn_agent, body + 24, event);
          remotes[i].spawned = applied.load();
          corrections[i].reset();
          CRACKDOWN_ONLINE_EVENT("[MP16]", "supply respawn slot={} frame={} yaw={}", i+1, vitality[i]->applied, vitality[i]->yaw);
          if (guest::Load32(base, remotes[i].controller + 292) != link) continue;
        }
        guest::StoreFloat(base,body+400,full*(hp / 100.f));
        CRACKDOWN_ONLINE_EVENT("[MP16]", "owner health slot={} frame={} hp={}", i+1, vitality[i]->applied, hp);
      }
    }
    if (!corrections[i]) continue;
    const auto& target = *corrections[i];
    const auto xyz = scratch + 64;
    guest::StoreFloat(base, xyz, target.x);
    guest::StoreFloat(base, xyz + 4, target.y);
    guest::StoreFloat(base, xyz + 8, target.z);
    guest::StoreFloat(base, xyz + 12, 1.f);
    invoke(calls.position_agent, link - 32, xyz);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "reconciled stationary agent slot={} frame={}", i + 1, target.applied);
  }
  for (const auto& f : batch) {
    bool restoring = false;
    const bool preload = f.tick == 30;
    if (fixed_step && (preload || applied == jip::setup_ticks || applied == jip::settled_ticks ||
                       applied == jip::traffic_setup_ticks) &&
        (Mp16ReplayTest() || catching_up)) {
      std::optional<jip::Checkpoint> cp;
      std::vector<Car> cars;
      {
        std::lock_guard lock(mutex);
        if (preload) {
          cp = staged_restore;
          cars.swap(staged_cars);
        } else if (staged_restore && applied == jip::SetupDuration(*staged_restore)) {
          cp = std::exchange(staged_restore, {});
        }
      }
      // Give the suspension and wheel contacts the same settling time
      // as the district trackers. Checks still use the actual boundary.
      if (cp && !cars.empty()) PreloadParked(ctx, base, scratch + 256, wanted, cars);
      unsigned resumed = 0;
      uint32_t restore_clock = 0;
      if (cp && !preload) {
        CampaignWorld actual;
        actual.supplies = AvailableSupplies();
        const bool same = SampleCampaign(ctx, base, actual, &cp->resume.campaign) &&
                          actual == cp->resume.campaign;
        CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint campaign tick={} matched={}", f.tick, same);
        if (!same || !cp->Matches(f)) {
          campaign_error = true;
          return;
        }
        if (cp->combat) {
          restore_clock = CheckpointClock(base);
          const auto now = restore_clock ? guest::Load32(base, restore_clock + 32) : 0;
          if (!restore_clock || !cp->combat->CanAdvance(now, f.tick - jip::SetupDuration(*cp)) ||
              (cp->action_random && guest::CheckedMemory::ForGuestThread().Load32(Layout().gang_clock) != now)) {
            campaign_error = true;
            return;
          }
        }
      }
      EquipmentView equipment;
      if (cp) {
        for (int i = 0; i < kSeats; ++i) {
          if (!cp->agents[i]) continue;
          const auto controller = i == 0 ? local_controller : remotes[i].controller;
          const auto pose = controller ? SamplePose(base, controller) : std::nullopt;
          if (!pose || pose->driving || !pose->health) {
            campaign_error = true;
            return;
          }
          const auto& target = *cp->agents[i];
          // Give the stream trackers four seconds to load remote districts.
          if (preload && std::hypot(target.x - pose->x, target.z - pose->z) < 80.f) continue;
          const auto body = guest::Load32(base, controller + 292) - 32;
          const auto xyz = scratch + 64;
          guest::StoreFloat(base, xyz, target.x);
          guest::StoreFloat(base, xyz+4, target.y);
          guest::StoreFloat(base, xyz+8, target.z);
          guest::StoreFloat(base, xyz+12, 1.f);
          if (pose->x != target.x || pose->y != target.y || pose->z != target.z)
            invoke(calls.position_agent, body, xyz);
          const auto full = guest::LoadFloat(base,body+404) * guest::LoadFloat(base,body+408);
          if (preload) continue;
          if (!RestoreExpired(ctx, base, scratch + 128, body, cp->damage.seats[i]) ||
              (cp->equipment && !equipment.Read(base, i, body))) {
            campaign_error = true;
            return;
          }
          if (auto it = cp->animations.find(i+1); it != cp->animations.end()) {
            if (guest::Load32(base, controller + 292) != body + 32 ||
                !RestoreAnimation(base, body, it->second, resumed)) {
              campaign_error = true;
              return;
            }
          }
          if (cp->combat) {
            const auto& state = cp->combat->seats[i];
            const auto offset = Layout().character_last_damage;
            if (full != state.capacity || guest::Load32(base, controller + 292) != body + 32 ||
                !guest::CheckedMemory::ForGuestThread().Writable(body, offset + 16)) {
              campaign_error = true;
              return;
            }
            guest::StoreFloat(base, body + 400, state.health);
            guest::Store32(base, body + offset, state.last_damage);
            for (int j = 0; j < 3; ++j)
              guest::StoreFloat(base, body + offset + 4 + 4*j, state.view[j]);
          } else if (target.health != pose->health) {
            guest::StoreFloat(base, body + 400, full * (target.health / 100.f));
          }
        }
      }
      if (cp && !preload) {
        if (cp->equipment && !equipment.Restore(base, *cp->equipment, f.mask)) {
          campaign_error = true;
          return;
        }
        const auto timing = guest::Load32(base, Layout().timing_object);
        const auto tick = lockstep::LogicalTick(base, Layout());
        if (!cp->animations.empty())
          CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint animation tick={} agents={} resumed={}",
              f.tick, cp->animations.size(), resumed);
        if (cp->combat) {
          // TU6 823C900C advances the global simulation milliseconds and
          // copies them to the level clock. Restore both or a late spawn
          // inherits the setup time on the very next update.
          if (cp->action_random && !guest::CheckedMemory::ForGuestThread().Store32(
                  Layout().gang_clock, cp->combat->milliseconds)) {
            campaign_error = true;
            return;
          }
          guest::Store32(base, restore_clock + 32, cp->combat->milliseconds);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint combat tick={} ms={}",
              f.tick, cp->combat->milliseconds);
        }
        // Restore the shared action stream once, after all seat setup.
        if (cp->action_random && (Layout().campaign_version != 6 ||
            !guest::CheckedMemory::ForGuestThread().Store32(kTu6ActionRandom, *cp->action_random))) {
          campaign_error = true;
          return;
        }
        guest::Store32(base, timing + lockstep::kLogicalTickOffset, tick + f.tick - jip::SetupDuration(*cp));
        applied = f.tick;
        restoring = true;
        CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint restored tick={} setup={} mask={} hash={:016X}",
            f.tick, jip::SetupDuration(*cp), f.mask, f.checksum);
      }
    }
    if (fixed_step && !f.tick) {
      const auto ok = BindPickups(base, wanted);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "orb catalog bound={} slot={}", ok, current_slot);
    }
    unsigned count_points = 0;
    const auto table = fixed_step ? SupplyTable(base, count_points) : 0;
    if (table && !supply_flags) {
      std::lock_guard lock(mutex);
      if (wanted != epoch) return;
      auto points = session_campaign ? session_campaign->supplies : SupplyPoints{};
      if (!points.count) {
        points.count = uint8_t(count_points);
        for (unsigned i = 0; i < count_points; ++i)
          if (guest::Load8(base, table + 2616 + i)) points.mask |= uint64_t{1} << i;
      }
      if (points.count == count_points) {
        if (new_agent && local_slot > 1 && guest::CheckedMemory::ForGuestThread().Readable(table, 2796)) {
          // TU6 initializes bank zero even when no personal save exists.
          starting_supplies.resize(2 * count_points + 4);
          for (unsigned i = 0; i < count_points; ++i) {
            starting_supplies[2*i] = guest::Load8(base, table + 2616 + i);
            starting_supplies[2*i+1] = guest::Load8(base, table + 2712 + 2*i);
          }
          StoreBE32(starting_supplies.data(), 2 * count_points, guest::Load32(base, table + 2792));
        }
        PublishSupplies(base, table, points);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "supply start count={} mask={}", count_points, points.mask);
      }
    }
    const bool supply_test = Mp16SupplyTest() && f.mask == 15;
    if (supply_test && table && count_points >= 2 && f.tick == 240) {
      // Exercise the native bank-one setter with two distinct owners.
      const auto roster = combat.load();
      for (unsigned index = 0; index < 2; ++index) {
        const auto owner = roster.controllers[2 + index];
        if (!owner) continue;
        auto call = ctx;
        call.lr = Layout().supply_unlock_return;
        call.r28.u64 = owner;
        Call(call, base, calls.unlock_supply, table, guest::Load32(base, owner + Layout().controller_bank), index);
      }
    }
    for (int s = 1; s <= kSeats; ++s) {
      auto& r = remotes[s - 1];
      if (!f.launchers || !(f.mask & Bit(s))) gear[s-1].Restore(ctx, base, s);
      if (!(f.mask & Bit(s))) respawns[s-1] = {};
      if ((f.mask & Bit(s)) || r.session != wanted) continue;
      r.session = 0;
      physical_mask.fetch_and(uint16_t(~Bit(s)));
      if (r.tracking) invoke(calls.set_streaming, r.tracker(), 0);
      // Only remove controllers created by this session. The stock campaign
      // controller and the current camera owner must survive a roster change.
      // TU6 deregisters the camera, destroys the attached character and
      // invokes Mp16ReleaseController for our private tables and tracker.
      const auto controller = r.controller;
      const auto mem = guest::CheckedMemory::ForGuestThread();
      if (s > 1 && s != current_slot && controller != local_controller && r.storage &&
          registry.Slot(controller) == s && mem.Load32(controller + Layout().controller_member) == r.member() &&
          mem.Load32(r.member() + Layout().member_controller) == controller) {
        TraceReconnection(base, controller, s, true);
        // Save before the guest destroys the character. Only the host
        // issues grants, after the directory has verified the identity.
        if (current_slot == 1 && !catching_up) {
          const auto skills = SkillsOf(controller);
          std::lock_guard lock(mutex);
          if (skills && epoch == wanted && checkpoint_start && checkpoint_start->late_join) {
            std::lock_guard guard(pickup_mutex);
            if (pickups.session == wanted)
              departed_agent = {wanted, s, AgentSkills::Read(base + skills), pickups.profiles[s-1]};
          }
        }
        invoke(calls.remove_entity, controller);
      }
      CRACKDOWN_ONLINE_EVENT("[MP16]", "departure slot={} frame={} detached={} tracking={} bound={}",
          s, applied.load(), !registry.Slot(controller), r.tracking, r.bound);
    }
    const bool driver = Mp16DriverTest();
    const bool road_tie = Mp16RoadTie();
    const bool tunnel = Mp16TunnelTest();
    const bool profiling = Mp16BubbleTest();
    const unsigned interval = profiling ? 150 : 300;
    // With the DLC crowd the dock fight can last beyond frame 1200.
    const unsigned regroup = profiling ? 1050 : Mp16TagTest() ? 1260 : 1200;
    const bool returning = f.tick == regroup;
    const bool keys_damage = Mp16KeysDamage();
    // Campaign agents have no Keys protection. Leave the landing
    // before the guards' first lethal burst.
    const unsigned roadside_tick = keys_damage ? 900 : 690;
    const bool patrol = Mp16PatrolTest();
    const bool roadside = f.tick == roadside_tick && Mp16AlertTest();
    // Keep the first encounter identical. On the shorter route the
    // district unloads for four seconds and the roof loads for four.
    const bool rapid = patrol && Mp16RapidPatrolTest();
    const auto patrol_tick = rapid ? f.tick % 420 : f.tick % 780;
    const bool retreat = patrol && (rapid ? f.tick >= 780 && patrol_tick == 360
                                          : f.tick >= 900 && patrol_tick == 120);
    const bool roof = patrol && (rapid ? f.tick == 300 || (f.tick >= 900 && patrol_tick == 60)
                                       : patrol_tick == 300);
    const bool landing = patrol && (rapid ? f.tick >= 1020 && patrol_tick == 180 : patrol_tick == 480);
    const bool approach = roadside || retreat || roof || landing ||
                          (f.tick == 480 && (Mp16EncounterTest() || keys_damage));
    const bool move_agent = driver ? f.tick == 300
                                  : tunnel ? (returning || (f.tick <= 900 && f.tick % 60 == 0))
                                           : returning || approach || f.tick % interval == 0;
    // Loopback staging moves the chassis only. The normal physics update
    // carries the driver inside the registered scoring radius.
    const unsigned stage_interval = road_tie ? 45 : 60;
    const unsigned last_stage = road_tie ? 1845 : Mp16RoadTest() ? 540 : 660;
    if (fixed_step && placed && f.mask == 15 && driver && Mp16RaceTest() &&
        f.tick >= 540 && f.tick <= last_stage && (f.tick - 540) % stage_interval == 0) {
      const unsigned index = (f.tick - 540) / stage_interval;
      std::optional<Point> gate;
      {
        std::lock_guard guard(races.mutex);
        const auto& route = races.courses[(Mp16RoadTest() || road_tie) ? 9 : 14];
        if (index < route.gates.size()) gate = route.gates[index];
      }
      for (int s = 1; gate && s <= 4; ++s) {
        if (!road_tie && s != 3) continue;
        const auto c = s == current_slot ? local_controller : remotes[s - 1].controller;
        const auto pose = c ? SamplePose(base, c) : std::nullopt;
        if (!pose || !pose->driving) continue;
        const auto body = guest::Load32(base, c + 292) - 32;
        const auto car = guest::Load32(base, body + Layout().character_vehicle);
        auto lane = *gate;
        if (road_tie) lane[0] += (s - 2.5f) * 3.2f;
        const bool moved = StageRaceCar(ctx, base, scratch, car, lane);
        if (road_tie) {
          static LogBudget staged(256, 10);
          WriteOnlineLog(staged, "[MP16]", std::format(
              "road tie tick={} seat={} gate={} car={:08X} moved={}", f.tick, s, index+1, car, moved),
              OnlineLogKind::kDetail);
        } else {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "road driver tick={} slot=3 gate={} moved={} xyz={},{},{}",
              f.tick, index + 1, moved, lane[0], lane[1], lane[2]);
        }
      }
    }
    // Loopback only. Stagger four physical Agents along the registered rooftop course.
    if (fixed_step && placed && f.mask == 15 && Mp16RaceTest() && !driver && f.tick >= 150 && f.tick < 720) {
      for (int s = 1; s <= 4; ++s) {
        // Keep the staggered approach through checkpoint 16. In the tie
        // test all four bodies cross the last gate on the same guest tick.
        const bool together = Mp16RaceTie() && f.tick >= 630;
        const auto elapsed = f.tick - 150 + (together ? 0 : (s - 1) * 6);
        if (elapsed < 18 || (elapsed - 18) % 30) continue;
        const auto gate = (elapsed - 18) / 30;
        Point point;
        {
          std::lock_guard guard(races.mutex);
          const auto& course = races.courses[16];
          if (gate >= course.gates.size()) continue;
          point = course.gates[gate];
        }
        const auto c = s == current_slot ? local_controller : remotes[s - 1].controller;
        if (!c || !SamplePose(base, c)) continue;
        const auto xyz = scratch + 64;
        guest::StoreFloat(base, xyz, point[0] + (s & 1 ? -1.f : 1.f));
        guest::StoreFloat(base, xyz + 4, point[1] + .5f);
        guest::StoreFloat(base, xyz + 8, point[2] + (s <= 2 ? -1.f : 1.f));
        guest::StoreFloat(base, xyz + 12, 1.f);
        invoke(calls.position_agent, guest::Load32(base, c + 292) - 32, xyz);
      }
    }
    const bool keys_xp = Mp16KeysXp();
    const bool approach_orb = keys_xp ? (f.tick == 180 || f.tick == 360)
        : Mp16OrbTest() && (f.tick == 180 || f.tick == 270 || f.tick == 360);
    if (fixed_step && placed && f.mask == 15 && approach_orb) {
      const int s = keys_xp ? (f.tick == 180 ? 2 : 3) : (f.tick == 270 ? 4 : 3);
      const auto controller = s == current_slot ? local_controller : remotes[s - 1].controller;
      uint32_t object = 0;
      float best = std::numeric_limits<float>::max();
      {
        std::lock_guard guard(pickup_mutex);
        if (pickups.session == wanted && !pickups.index.empty()) for (auto p : pickups.objects) {
          const float dx = guest::LoadFloat(base, p + 272) - origin.x;
          const float dy = guest::LoadFloat(base, p + 276) - origin.y;
          const float dz = guest::LoadFloat(base, p + 280) - origin.z;
          const float d = dx*dx + dy*dy + dz*dz;
          const auto type = guest::Load32(base, p + 264);
          if (d < best && (Mp16OrbTest() == 2 ? type == 4 : type <= 3)) {
            best = d;
            object = p;
          }
        }
      }
      if (object && controller) {
        const auto body = guest::Load32(base, controller + 292) - 32;
        const auto xyz = scratch + 64;
        std::memcpy(base + xyz, base + object + 272, 16);
        guest::StoreFloat(base, xyz + 4, guest::LoadFloat(base, xyz + 4) - .6f);
        invoke(calls.position_agent, body, xyz);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "orb approach slot={} frame={} object={:08X}", s, f.tick, object);
      }
    }
    // The neutral interval after the recorded prefix is for animation
    // settling only. A loopback fixture move here would teleport a client
    // to a past encounter before we restore the checkpoint.
    bool settling = false;
    if ((Mp16ReplayTest() || catching_up) && move_agent && f.tick >= jip::setup_ticks && f.tick < jip::traffic_setup_ticks) {
      std::lock_guard lock(mutex);
      settling = staged_restore.has_value();
    }
    // Exercise traffic that appears after the checkpoint. Run the same
    // move on the original timeline and the joining guest's replay.
    // Stage seat three first, then seat two and finally the host.
    const int rooftop_seat = Mp16StaggerSupplyJoin() && f.tick >= 300 && f.tick <= 600 && !(f.tick % 150)
        ? 5 - int(f.tick / 150) : 0;
    const bool supply_join = (f.tick == 600 || rooftop_seat) && f.mask == 7 && Mp16SupplyJoinTest();
    const bool docks_join = f.tick == 1050 && f.mask == 7 && Mp16DocksJoinTest();
    const bool stream_move = !settling && f.mask == (profiling ? 63 : 15) && Mp16StreamingTest() &&
        (!Mp16KeysTest() || keys_damage) && !Mp16JoinTest() && (driver || !Mp16RaceTest()) &&
        !supply_test && !Mp16OrbTest() && f.tick >= interval && move_agent &&
        (f.tick <= regroup || (patrol && approach && !patrol_alert && f.tick < (rapid ? kRapidPatrolEnd : 6000u)));
    // Replay the same door approach on the late machine before the
    // ordinary vehicle-entry actions in the recorded input stream.
    const bool driver_join = driver && Mp16JoinTest() && f.mask == 7 &&
                             f.tick == Mp16DriverApproachTick();
    if (fixed_step && placed && (supply_join || docks_join || driver_join || stream_move)) {
      // Load the same crowd as the slot 2 control before changing players.
      const bool swap = Mp16SwapTest();
      const int docks = swap && f.tick < 480 ? 2 : Mp16DocksSlot();
      for (int s = (road_tie || supply_join) ? 1 : 2; s <= (supply_join ? 3 : profiling ? 6 : 4); ++s) {
        // Keep the physical destinations and frame schedule fixed while
        // swapping which controller faces the defenders at the docks.
        const bool bystander = roadside && s == 4 && Mp16BystanderTest();
        if ((keys_damage || Mp16AlertTest()) && !bystander &&
            (s != docks || (!approach && f.tick != interval))) continue;
        const int route = s == docks ? 2 : s == 2 ? docks : s;
        // In the six-seat pressure run, load the busy docks last.
        const int order = profiling ? s : route;
        const bool withdraw = retreat || (approach && swap && s == 2);
        if (docks_join || supply_join) {
          if ((docks_join && s != 2) || (rooftop_seat && s != rooftop_seat)) continue;
        } else if (approach) {
          if (s != docks && !withdraw && !bystander) continue;
        } else if (driver || tunnel) {
          if (!road_tie && s != 3 && !(s == 2 && Mp16TwoDriverJoinTest())) continue;
        } else if (!returning && order != 1 + int(f.tick / interval)) continue;
        const auto controller = supply_join ? combat.load().controllers[s-1] :
            s == current_slot ? local_controller : remotes[s - 1].controller;
        const auto pose = controller ? SamplePose(base, controller) : std::nullopt;
        auto target = (returning || withdraw || tunnel || driver) ? std::optional<Pose>(origin) : StreamingDestination(base, origin, supply_join ? 3 : route);
        if (supply_join && target && table && pose) {
          // Open this rooftop with the same native setter as the supply
          // test, then move all three existing agents clear of its center.
          if (s == 1) {
            for (unsigned i = 0; i < count_points; ++i) {
              const auto xyz = table + 64 * (i + 1);
              if (guest::LoadFloat(base, xyz) != target->x || guest::LoadFloat(base, xyz + 8) != target->z) continue;
              auto call = ctx;
              call.lr = Layout().supply_unlock_return;
              call.r28.u64 = controller;
              Call(call, base, calls.unlock_supply, table, guest::Load32(base, controller + Layout().controller_bank), i);
              break;
            }
          }
          if (s != 3) target->x -= 2.5f;
          if (s != 2) target->z -= 2.5f;
        } else if (target && roadside) {
          // Leave the landing for the curb beside the gang traffic lane.
          target->x = bystander ? 2727.f : 2732.f;
          target->y = 16.f;
          // In campaign the first car can push the owner west along the road.
          target->z = !bystander && !keys_damage ? -221.f : -215.f;
        } else if (target && approach && !withdraw && !roof) {
          // Put the player on the lower landing, beside the guards.
          // Only the player moves. The game chooses all NPC actions.
          target->x = 2732.f;
          target->y = 20.f;
          target->z = -187.f;
        } else if (road_tie || (s == 2 && Mp16TwoDriverJoinTest())) {
          constexpr Point doors[] = {{1928.f,10.92f,-1783.f}, {1932.6f,10.92f,-1784.2f},
                                     {1936.9f,10.92f,-1786.1f}, {1940.4f,10.92f,-1789.8f}};
          const auto& door = doors[s-1];
          target->x = door[0];
          target->y = door[1];
          target->z = door[2];
        } else if (driver) {
          target->x = 1928.f;
          target->y = 10.92f;
          target->z = -1783.f;
        } else if (tunnel && !returning) {
          // Follow the Door 1 curve in short steps so the road loads under the Agent.
          constexpr float road[][3] = {
              {1746.945f, -13.397f, -1702.188f}, {1732.56f, -17.077f, -1693.749f},
              {1719.977f, -20.131f, -1686.381f}, {1708.67f, -22.557f, -1679.781f},
              {1698.525f, -24.254f, -1673.841f}, {1689.755f, -25.209f, -1668.653f},
              {1676.253f, -25.44f, -1660.355f}, {1666.012f, -24.034f, -1653.288f},
              {1654.889f, -25.628f, -1638.577f}, {1642.265f, -26.505f, -1621.802f},
              {1636.509f, -30.585f, -1602.046f}};
          const auto& point = road[(f.tick - 300) / 60];
          target->x = point[0];
          target->y = point[1];
          target->z = point[2];
        }
        if (!pose || !pose->health || pose->driving || !target) {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "stream test unavailable slot={} frame={}", s, f.tick);
          continue;
        }
        if (returning || withdraw) {
          target->x += ring[s - 1].x_mm / 1000.f;
          target->z += ring[s - 1].z_mm / 1000.f;
          if (Mp16TagTest() && s == 4) {
            // Face the host along the garage camera's initial heading.
            target->x = origin.x + ring[0].x_mm / 1000.f - 3.078f;
            target->z = origin.z + ring[0].z_mm / 1000.f - 3.94f;
          }
        }
        const auto body = guest::Load32(base, controller + 292) - 32;
        const auto xyz = scratch + 64;
        guest::StoreFloat(base, xyz, target->x);
        guest::StoreFloat(base, xyz + 4, target->y + 0.5f);
        guest::StoreFloat(base, xyz + 8, target->z);
        guest::StoreFloat(base, xyz + 12, 1.f);
        invoke(calls.position_agent, body, xyz);
        if (withdraw) {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "guard withdrawal slot={} frame={} xyz={},{},{}",
              s, f.tick, target->x, target->y, target->z);
        } else if (approach && !roof) {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "guard approach slot={} frame={} xyz={},{},{}",
              s, f.tick, target->x, target->y, target->z);
        } else {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "stream move slot={} frame={} xyz={},{},{}",
              s, f.tick, target->x, target->y, target->z);
        }
      }
    }
    // The campaign regeneration menu suspends only its owner's world.
    // Deliver the native respawn event on the same simulation step for
    // each copy of a fallen Agent. The owner chooses via lockstep input.
    if (fixed_step && placed && initial_transform) {
      for (int i = 0; i < kSeats; ++i) {
        if (!(f.mask & Bit(i + 1)) || !ring[i].slot) continue;
        auto& r = remotes[i];
        if (i + 1 != current_slot && r.session != wanted) continue;
        const auto controller = i + 1 == current_slot ? local_controller : r.controller;
        if (respawns[i].event_tick && guest::Plausible(controller)) {
          const auto mem = guest::CheckedMemory::ForGuestThread();
          const auto state = controller + Layout().controller_spawn_state;
          const auto phase = mem.Load32(state);
          const auto age = f.tick - respawns[i].event_tick;
          if (phase == 2) {
            // Both builds use level->clock->milliseconds at +628/+32.
            const auto level = guest::Load32(base, Layout().level);
            const auto clock = guest::Plausible(level) ? mem.Load32(level + 628).value_or(0) : 0;
            if (guest::Plausible(clock)) {
              if (auto now = mem.Load32(clock + 32))
                mem.Store32(state + 4, RespawnTimer::ActivationStart(*now, age));
            }
          } else if (phase && *phase != 1) {
            if (Mp16StreamingTest())
              CRACKDOWN_ONLINE_EVENT("[MP16]", "respawn active seat={} tick={} age={} state={}", i+1, f.tick, age, *phase);
            respawns[i].event_tick = 0;
          }
        }
        auto pose = SamplePose(base, controller);
        if (supply_test && f.tick == 300 && i >= 2 && pose && pose->health && !pose->driving) {
          const auto body = guest::Load32(base, controller + 292) - 32;
          guest::StoreFloat(base, body + 400, 0.f);
          pose->health = 0;
          CRACKDOWN_ONLINE_EVENT("[MP16]", "supply test down slot={} frame={}", i+1, f.tick);
        }
        if (driver && !Mp16JoinTest() && !road_tie && !Mp16RoadTest() && f.mask == 15 && f.tick == 900 && i == 2 && pose && pose->driving) {
          // Local fixture only. Reproduce a dead Agent still seated in a wreck.
          const auto body = guest::Load32(base, controller + 292) - 32;
          const auto car = guest::Load32(base, body + Layout().character_vehicle);
          guest::StoreFloat(base, car + 400, 0.f);
          invoke(calls.wreck_vehicle, car, 0, 0, 0);
          guest::StoreFloat(base, body + 400, 0.f);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "driver wreck slot=3 frame={}", f.tick);
        }
        // A dead driver can remain seated indefinitely. The native character
        // respawn handles the transition back to a standing Agent.
        const auto duration = Mp16StreamingTest() ? RespawnTimer::delay : 240u;
        const bool due = respawns[i].Advance(pose && !pose->health, duration);
        if (i + 1 == current_slot) {
          awaiting_respawn = pose && !pose->health;
          respawn_ticks = awaiting_respawn ? duration - respawns[i].down : 0;
        }
        if (!due) continue;
        const auto body = guest::Load32(base, controller + 292) - 32;
        const auto transform = scratch + 64;
        const auto event = scratch + 128;
        std::memcpy(base + transform, base + initial_transform, 64);
        guest::StoreFloat(base, transform + 48, origin.x + ring[i].x_mm / 1000.f);
        guest::StoreFloat(base, transform + 52, origin.y + .05f);
        guest::StoreFloat(base, transform + 56, origin.z + ring[i].z_mm / 1000.f);
        const auto choice = f.pads[i][kRespawnChoice];
        if (table && choice && choice <= count_points && AvailableSupplies().Open(choice - 1)) {
          const auto entry = table + 16 + 64 * (choice - 1);
          const Pose destination{guest::LoadFloat(base, entry + 48), guest::LoadFloat(base, entry + 52),
                                 guest::LoadFloat(base, entry + 56)};
          if (destination.Valid()) {
            std::memcpy(base + transform, base + entry, 64);
            guest::StoreFloat(base, transform + 52, destination.y + .05f);
            CRACKDOWN_ONLINE_EVENT("[MP16]", "supply selected slot={} frame={} point={} xyz={},{},{}",
                i+1, f.tick, choice, destination.x, destination.y, destination.z);
          }
        }
        guest::Store32(base, event, guest::Load32(base, Layout().respawn_event));
        guest::Store32(base, event + 4, transform);
        invoke(calls.respawn_agent, body + 24, event);
        r.spawned = applied.load();
        respawns[i].event_tick = f.tick;
        CRACKDOWN_ONLINE_EVENT("[MP16]", "ring respawn slot={} frame={} state={}",
            i+1, applied.load(), guest::Load32(base, controller + Layout().controller_spawn_state));
      }
    }
    // Mirror the end of the title's spawn transition for offline members.
    // Controller state 1/2 belongs to the normal loading sequence.
    for (int s = 1; s <= kSeats; ++s) {
      const auto& r = remotes[s - 1];
      if (r.session != wanted) continue;
      const auto age = applied.load() - r.spawned;
      const bool spawning_now = age == 2 || age == 120 || age == 300;
      const bool inspect = Mp16StreamingTest() && f.tick % 150 == 0;
      if (!spawning_now && !inspect) continue;
      const auto link = guest::Load32(base, r.controller + 292);
      if (!guest::Plausible(link)) continue;
      const auto body = link - 32;
      const auto state = guest::Load32(base, r.controller + Layout().controller_spawn_state);
      const auto flags = guest::Load8(base, body + 187);
      // 822C5068 resolves the character's model via +152/+512.
      // Calling display while its streaming handles are pending can
      // pass a null resource to the in-place fixups at 823F88B8.
      const auto mem = guest::CheckedMemory::ForGuestThread();
      const auto info = mem.Load32(body + 152).value_or(0);
      const auto model = info ? mem.Load32(info + 512).value_or(0) : 0;
      const bool loaded = guest::Plausible(model) && mem.Readable(model, 3) && guest::Load8(base, model);
      if (inspect) {
        const auto tracker = guest::Load32(base, r.controller + Layout().controller_tracker);
        // Accelerated catch-up can inspect several full rosters in one
        // second. Keep the last seats visible in the parity log.
        static LogBudget sectors(256, 100);
        WriteOnlineLog(sectors, "[MP16]", std::format(
            "sector slot={} frame={} flags={:02X} display={} members={} xyz={},{},{}",
            s, f.tick, flags, guest::Load32(base, body + 240), guest::Load32(base, body + 244),
            guest::LoadFloat(base, tracker + 96), guest::LoadFloat(base, tracker + 100),
            guest::LoadFloat(base, tracker + 104)), OnlineLogKind::kDetail);
      }
      if (!spawning_now) continue;
      if (!loaded && model && mem.Readable(model,3))
        CRACKDOWN_ONLINE_EVENT("[MP16]", "waiting costume slot={} flags={}/{}/{}", s,
            guest::Load8(base,model),guest::Load8(base,model+1),guest::Load8(base,model+2));
      if (!state && loaded) {
        if (!(flags & 1)) invoke(calls.activate_agent, body);
        if (!(flags & 2)) invoke(calls.display_agent, body, 30);
      }
      CRACKDOWN_ONLINE_EVENT("[MP16]", "slot={} age={} state={} flags={:02X}/{:02X} loaded={} visible={} model={:08X} actor={:08X}",
          s, age, state, flags, guest::Load8(base, body + 187), loaded, guest::Load8(base, body + Layout().character_visible),
          guest::Load32(base, body + Layout().character_model), guest::Load32(base, body + Layout().character_actor));
    }
    const auto previous = combat.load();
    uint16_t region_mask = previous.session == wanted ? previous.leaders & f.mask : 0;
    // Build the live set once per slot, including the campaign tracker.
    if (fixed_step && physical_mask && f.tick % 10 == 0) {
      PlayerRegistry16 active;
      for (int s = 1; s <= kSeats; ++s) {
        if (!(f.mask & Bit(s))) continue;
        const auto& r = remotes[s - 1];
        if (s != current_slot && r.session != wanted) continue;
        const auto controller = s == current_slot ? local_controller : r.controller;
        const auto pose = SamplePose(base, controller);
        if (!pose) continue;
        const auto tracker = guest::Load32(base, controller + Layout().controller_tracker);
        if (!guest::Plausible(tracker) || !guest::CheckedMemory::ForGuestThread().Readable(tracker, 160)) continue;
        active.Attach(s, {controller, 0, tracker, int32_t(pose->x), int32_t(pose->z)});
      }
      const auto leaders = active.Cluster(f.bubbles).leaders;
      const auto updated = active.UpdateStreaming(base, f.bubbles, [&](uint32_t tracker, bool enabled) {
        invoke(calls.set_streaming, tracker, enabled);
      });
      world.leaders = updated ? std::popcount(leaders) : 0;
      region_mask = updated ? leaders : 0;
      const auto* thread = rex::kernel::ThreadState::Get();
      if (Mp16StreamingTest() && thread && thread->GetAddressSpace()) {
        // Same disjoint heaps as GuestAddressSpace::PlotProfile. The A/C/E
        // physical views alias the backing heap and must not be added.
        auto& space = *thread->GetAddressSpace();
        auto committed = [](const auto* heap) {
          return uint64_t(heap->GetCommittedPages()) * heap->GetPageSize();
        };
        uint64_t virt = 0;
        for (uint32_t address : {0u, 0x40000000u, 0x80000000u, 0x90000000u})
          virt += committed(space.LookupHeap(address));
        const auto phys = committed(space.GetPhysicalHeap());
        static LogBudget memory_samples(180, 200);
        WriteOnlineLog(memory_samples, "[MP16]", std::format(
            "memory frame={} leaders={} title={} budget={} virtual={} physical={} clamps={}",
            f.tick, region_mask, uint64_t(space.GetTitlePages()) * 4096,
            uint64_t(space.GetBudgetPages()) * 4096, virt, phys, visibility_grid_clamps.load()), OnlineLogKind::kDetail);
      }
      if (Mp16StreamingTest() && f.tick % 30 == 0) {
        uint16_t streaming = 0;
        for (int s = 1; s <= kSeats; ++s) {
          const auto* p = active.Find(s);
          if (!p) continue;
          if ((guest::Load8(base, p->tracker + 136) & 14) == 14) streaming |= Bit(s);
          if (s == current_slot && f.tick % 150 == 0) {
            const auto body = guest::Load32(base, p->controller + 292) - 32;
            const auto pose = SamplePose(base, p->controller);
            const auto camera = guest::Load32(base, p->controller + Layout().controller_camera);
            // TU6 double-buffers each render object's transform and
            // visibility (823E3A00). Compare both against the camera.
            const auto render = guest::Load32(base, body + 368);
            if (guest::Plausible(render) && guest::CheckedMemory::ForGuestThread().Readable(render, 1808)) {
              const auto asset = guest::Load32(base, render + 1684);
              const auto ready = guest::Plausible(asset) && guest::CheckedMemory::ForGuestThread().Readable(asset, 1) &&
                                 guest::Load8(base, asset);
              CRACKDOWN_ONLINE_EVENT("[MP16]", "skin seat={} tick={} ready={} mesh={:08X}/{:08X} alpha={}/{} detail={}/{} data={:08X}/{:08X}",
                  s, f.tick, ready, guest::Load32(base, render + 796), guest::Load32(base, render + 1628),
                  guest::Load8(base, render + 819), guest::Load8(base, render + 1651),
                  guest::Load32(base, render + 824), guest::Load32(base, render + 1656),
                  guest::Load32(base, render + 828), guest::Load32(base, render + 1660));
              CRACKDOWN_ONLINE_EVENT("[MP16]", "render seat={} tick={} obj={:08X} resource={:08X} depth={} d2={} flags={}/{}/{} buf={}/{} xyz={},{},{} other={},{},{}",
                  s, f.tick, render, guest::Load32(base, render + 1684), guest::LoadFloat(base, render + 1768),
                  guest::LoadFloat(base, render + 1764), guest::Load8(base, render + 1738),
                  guest::Load8(base, render + 1739), guest::Load8(base, render + 1740),
                  guest::Load8(base, render + 817), guest::Load8(base, render + 1649),
                  guest::LoadFloat(base, render + 64), guest::LoadFloat(base, render + 68),
                  guest::LoadFloat(base, render + 72), guest::LoadFloat(base, render + 896),
                  guest::LoadFloat(base, render + 900), guest::LoadFloat(base, render + 904));
            }
            if (pose && guest::CheckedMemory::ForGuestThread().Readable(camera, 6544))
              CRACKDOWN_ONLINE_EVENT("[MP16]", "stream owner={} frame={} xyz={},{},{} visible={} model={:08X} camera={},{},{} state={} nearest={} lod={}",
                  s, f.tick, pose->x, pose->y, pose->z, guest::Load8(base, body + Layout().character_visible),
                  guest::Load32(base, body + Layout().character_model), guest::LoadFloat(base, camera + 320),
                  guest::LoadFloat(base, camera + 324), guest::LoadFloat(base, camera + 328),
                  guest::Load32(base, camera + Layout().camera_state), guest::LoadFloat(base, body + Layout().character_distance),
                  guest::Load8(base, body + Layout().character_lod));
          }
        }
        CRACKDOWN_ONLINE_EVENT("[MP16]", "stream check frame={} leaders={} enabled={} updated={}",
            f.tick, leaders, streaming, updated);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "ai check frame={} queries={} targets={} recycled={}",
            f.tick, observations.queries.exchange(0), observations.targets.exchange(0),
            observations.recycled.exchange(0));
        CRACKDOWN_ONLINE_EVENT("[MP16]", "regions frame={} pedestrian={} character={} vehicle={} entity={} center={} owner={} selected={}",
            f.tick, observations.regions[0].exchange(0), observations.regions[1].exchange(0),
            observations.regions[2].exchange(0), observations.regions[3].exchange(0),
            observations.regions[4].exchange(0), observations.regions[5].exchange(0),
            observations.selected.exchange(0));
        CRACKDOWN_ONLINE_EVENT("[MP16]", "district frame={} prepare={} traffic={} population={} crowd={}",
            f.tick, observations.districts[0].exchange(0), observations.districts[1].exchange(0),
            observations.districts[2].exchange(0), observations.crowd_sources.exchange(0));
      }
    }
    if (fixed_step && wanted == epoch) {
      uint32_t driven = 0;
      if (current_slot == 1 && world.test == 3) {
        for (int s = 1; s <= kSeats; ++s) {
          const auto& r = remotes[s - 1];
          if (!(f.mask & Bit(s)) || (s != current_slot && r.session != wanted)) continue;
          const auto controller = s == current_slot ? local_controller : r.controller;
          const auto pose = SamplePose(base, controller);
          if (!pose || !pose->driving) continue;
          const auto body = guest::Load32(base, controller + 292) - 32;
          driven = guest::Load32(base, body + Layout().character_vehicle);
          break;
        }
      }
      if (previous.session != wanted || previous.pvp != f.pvp)
        CRACKDOWN_ONLINE_EVENT("[MP16]", "combat tick={} pvp={}",f.tick,f.pvp);
      CombatRoster roster{wanted, f.pvp};
      roster.leaders = region_mask;
      roster.host = current_slot == 1 && !catching_up && !Mp16ReplayTest();
      roster.tick = f.tick;
      roster.tag = f.tag;
      if (previous.tag != roster.tag)
        CRACKDOWN_ONLINE_EVENT("[MP16]", "rocket tag local={} tick={} owner={} pvp={}",
                               current_slot, f.tick, f.tag, f.pvp);
      // Until the final controller is created, every machine still
      // controls the campaign Agent. Using the eventual local seat here
      // would omit that seat's body from priority and physics queries.
      const int owner_slot = remotes[0].session == wanted ? current_slot : 1;
      {
        for (int s = 1; s <= kSeats; ++s) {
          const auto& r = remotes[s - 1];
          if (!(f.mask & Bit(s)) || (s != owner_slot && r.session != wanted)) continue;
          const auto controller = s == owner_slot ? local_controller : r.controller;
          const auto link = guest::Load32(base, controller + 292);
          if (guest::Plausible(link)) {
            roster.controllers[s - 1] = controller;
            roster.characters[s - 1] = link - 32;
          }
        }
      }
      combat.store(roster);
      if (Mp16ReconnectTest()) {
        // Observe the returning player's first scripted run before
        // a later manual move can conceal a stalled input handoff.
        for (int i = 1; i < kSeats; ++i) {
          const auto start = remotes[i].spawned;
          const auto age = f.tick - start;
          if (!roster.controllers[i] || start <= 30 || age < 150 || age > 300 || age % 5) continue;
          const auto body = roster.characters[i];
          if ((age == 150 || age == 180 || age == 300) && OwnsAnimationController(base, body, false)) {
            const auto mem = guest::CheckedMemory::ForGuestThread();
            const auto animation_manager = guest::Load32(base, Layout().animation_manager);
            const auto index = guest::Load32(base, body + Layout().character_animation + 4);
            const auto objects = mem.Load32(animation_manager + 4020).value_or(0);
            const auto render = guest::Load32(base, body + 368);
            const bool bound = guest::Plausible(render) && guest::Plausible(objects) &&
                index < 1024 && mem.Load32(objects + index * 4) == render;
            static LogBudget animation(16, 1);
            WriteOnlineLog(animation, "[MP16]", std::format(
                "reconnect animation seat={} frame={} age={} bound={} clip={}",
                i+1, f.tick, age, bound, guest::Load32(base, body + Layout().character_animation_clip)), OnlineLogKind::kDetail);
          }
          const auto pose = SamplePose(base, roster.controllers[i]);
          const auto& pad = f.pads[i];
          static LogBudget movement(64, 1);
          if (pose) WriteOnlineLog(movement, "[MP16]", std::format(
              "reconnect movement seat={} frame={} age={} forward={},{},{} xyz={},{},{}",
              i+1, f.tick, age, pad[3], pad[44], pad[60], pose->x, pose->y, pose->z), OnlineLogKind::kDetail);
        }
      }
      if (Mp16BystanderTest() && f.tick >= roadside_tick && f.tick % 30 == 0) {
        for (int i : {2, 3}) {
          if (!roster.controllers[i]) continue;
          if (auto p = SamplePose(base, roster.controllers[i])) {
            static LogBudget samples(256, 5);
            WriteOnlineLog(samples, "[MP16]", std::format(
                "roadside frame={} seat={} hp={} xyz={},{},{}", f.tick, i + 1,
                p->health, p->x, p->y, p->z), OnlineLogKind::kDetail);
          }
        }
      }
      if (Mp16KeysTest() && f.tick % 30 == 0) {
        const auto mem = guest::CheckedMemory::ForGuestThread();
        unsigned god = 0, menu_god = 0, menu_fast = 0, opened = 0, valid = 0;
        for (int i = 0; i < kSeats; ++i) {
          const auto c = roster.controllers[i], body = roster.characters[i];
          if (!(f.mask & Bit(i + 1)) || !c || !body || !mem.Readable(c, 7496) ||
              !mem.Readable(body, 7073)) continue;
          valid |= Bit(i + 1);
          const auto flags = guest::Load8(base, body + 7072);
          if (keys_damage && i == 2)
            CRACKDOWN_ONLINE_EVENT("[MP16]", "Keys health tick={} local={} seat=3 hp={} god={}",
                f.tick, current_slot, guest::LoadFloat(base, body + 400), bool(flags & 32));
          if (flags & 32) god |= Bit(i + 1);
          if (guest::Load8(base, c + 6116)) menu_god |= Bit(i + 1);
          if (guest::Load8(base, c + 6580)) menu_fast |= Bit(i + 1);
          if (guest::Load8(base, c + 7488)) opened |= Bit(i + 1);
        }
        // TU6 82570958 selects the room-wide fast skill table. Compare
        // the local pointers here, never their allocator-specific addresses.
        constexpr uint32_t skills = kTu6KeysSkillTable;
        const auto skill_table = guest::Load32(base, skills);
        const auto fast = skill_table && skill_table == guest::Load32(base, skills + 8);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "Keys tick={} local={} valid={} open={} god={} fast={} menu_god={} menu_fast={}",
            f.tick, current_slot, valid, opened, god, int(fast), menu_god, menu_fast);
      }
      const bool capture_parked = current_slot == 1 && fixed_step && CaptureCheckpoint(ctx, base, f, roster);

      {
        std::lock_guard guard(races.mutex);
        if (races.session != wanted) {
          races.session = wanted;
          races.requested = 0;
          races.host = {};
          races.shown = {};
        }
        if (Mp16RaceTest() && f.mask == 15 && f.tick < 900)
          races.requested = f.tick < 90 ? 0 : driver ? ((Mp16RoadTest() || road_tie) ? 9 : 14) : f.tick < 720 ? 16 : 14;
        const auto id = races.requested;
        const auto& route = races.courses[id];
        if (races.shown != f.race && Mp16RaceTest()) {
          static LogBudget results(300, 10);
          WriteOnlineLog(results, "[MP16]", std::format(
              "race board tick={} course={} order={},{},{},{} progress={},{},{},{}", f.tick,
              f.race.course, f.race.order[0], f.race.order[1], f.race.order[2], f.race.order[3],
              f.race.progress[0], f.race.progress[1], f.race.progress[2], f.race.progress[3]),
              OnlineLogKind::kEvent);
        }
        races.shown = f.race;
        races.bearing.reset();
        if (f.race.course) races.local = SamplePose(base, local_controller).value_or(Pose{});
        if (Mp16RoadCombat() && f.tick >= 1890 && f.tick <= 3300 && f.tick % 15 == 0) {
          static LogBudget snapshots(500, 5);
          for (int i = 0; i < 4; ++i) {
            const auto controller = roster.controllers[i];
            if (!controller) continue;
            if (auto p = SamplePose(base, controller))
              WriteOnlineLog(snapshots, "[MP16]", std::format(
                  "road combat tick={} seat={} hp={} driving={} xyz={},{},{}",
                  f.tick, i+1, p->health, p->driving, p->x, p->y, p->z), OnlineLogKind::kDetail);
          }
        }
        if (road_tie && !Mp16RoadCombat() && f.tick >= 1950 && f.tick <= 2010 && f.tick % 15 == 0) {
          const auto& p = races.local;
          CRACKDOWN_ONLINE_EVENT("[MP16]", "road exit tick={} local={} driving={} xyz={},{},{}",
                                 f.tick, current_slot, p.driving, p.x, p.y, p.z);
        }
        if (roster.host) {
          std::array<Pose, kSeats> racers{};
          if (id) for (int i = 0; i < kSeats; ++i)
            if (auto c = roster.controllers[i]) racers[i] = SamplePose(base, c).value_or(Pose{});
          races.host.Advance(id, route, f.tick, f.mask, racers);
          if (road_tie && id == 9 && f.tick == 1890) {
            const auto& times = races.host.finish;
            CRACKDOWN_ONLINE_EVENT("[MP16]", "road finish ticks={},{},{},{}",
                                   times[0], times[1], times[2], times[3]);
          }
          if (Mp16RaceTie() && id == 16 && f.tick == 690) {
            const auto& times = races.host.finish;
            CRACKDOWN_ONLINE_EVENT("[MP16]", "rooftop finish ticks={},{},{},{}",
                                   times[0], times[1], times[2], times[3]);
          }
        }
      }
      if (f.launchers && !launcher_profile && Mp16TagAvailable()) {
        const auto profiles = guest::Load32(base, kTu6ProfileManager);
        const auto kind = guest::Load32(base, kTu6WeaponProfileType);
        if (guest::Plausible(profiles) && guest::Plausible(kind))
          launcher_profile = invoke(calls.find_weapon_profile, profiles, kTu6TagLauncherName, kind);
      }
      if (f.launchers && launcher_profile) {
        for (int i = 0; i < kSeats; ++i)
          gear[i].Equip(ctx, base, i + 1, scratch + 320 + i * TagEquipment::stride,
                        roster.controllers[i], roster.characters[i], launcher_profile);
      }
      if (roster.host && f.mask == 15 && roster.tag && Mp16TagTest()) {
        // Use the live controller links, with controlled scoring events so
        // the test can exercise seats 3 and 4 independently of auto-aim.
        auto hit = [&](int shooter, int victim, unsigned type) {
          combat.Hit(roster, roster.controllers[shooter-1], roster.characters[victim-1], type, 1.f);
        };
        if (f.tick == 120) hit(4, 1, 7);
        if (f.tick == 140 || f.tick == 180) hit(3, 4, 9);
        if (f.tick == 240) hit(2, 3, 7);
      }
      if (Mp16BossTest() && f.mask == 15 && (f.tick == 180 || f.tick == 300)) {
        // Deliberately dispatch the higher ID first to exercise HUD tie breaking.
        for (unsigned id : {7u, 0u}) {
          if (id && !Mp16BossPairTest()) continue;
          const auto boss = BossInfo(id);
          const auto hud = boss ? guest::Load32(base, boss + 156) : 0;
          CRACKDOWN_ONLINE_EVENT("[MP16]", "boss probe frame={} found={} hud={} revealed={} dead={} id={}",
              f.tick, bool(boss), bool(hud), boss ? guest::Load8(base, boss + 144) : 0,
              boss ? guest::Load8(base, boss + 148) : 0, id);
          if (boss && !guest::Load8(base, boss + 148)) {
            if (f.tick == 180) invoke(calls.boss_presentation, 0, 2, 0, id);
            else if (guest::Plausible(hud) && guest::CheckedMemory::ForGuestThread().Readable(hud, 4))
              invoke(calls.boss_killed, boss, 0, roster.characters[id ? 3 : 2]);
          }
        }
      }
      PublishRegions(base, roster);
      if (Mp16StreamingTest() && f.mask == 15 && (f.tick == 30 || f.tick == 300 || f.tick == 1800 ||
          (keys_xp && f.tick % 60 == 0 && f.tick <= 900))) {
        for (int i = 0; i < 4; ++i) {
          const auto skills = SkillsOf(roster.controllers[i]);
          if (!skills) continue;
          const auto profile = AgentSkills::Read(base + skills);
          static LogBudget skill_samples(128, 100);
          WriteOnlineLog(skill_samples, "[MP16]", std::format(
              "skill sample frame={} seat={} valid={} base={} level={} xp={}",
              f.tick, i + 1, profile.Valid(), profile.data[1], profile.data[2],
              std::bit_cast<float>(LoadBE32(profile.data.data(), 3))), OnlineLogKind::kEvent);
        }
      }
      if (Mp16StreamingTest() && f.tick >= 30 && f.tick % 30 == 0 &&
          (f.mask == 15 || (profiling && f.mask == 63)))
        ProbeAi(ctx, base, roster, scratch + 320 + TagEquipment::bytes, f.tick);
      // A held LT can retain an existing lock without a new lock request.
      // Use the native unlock path on the same PvP transition on every peer
      // so TU6 clears the reference and posts TargetUnLocked to listeners.
      if (previous.session == wanted && previous.pvp && !roster.pvp) {
        for (auto character : roster.characters) {
          if (!character) continue;
          const auto targeting = guest::Load32(base, character + Layout().character_targeting);
          if (!guest::Plausible(targeting) || guest::Load32(base, targeting + 4) != character) continue;
          const auto locked = guest::Load32(base, targeting + Layout().targeting_locked);
          if (!roster.PreventLock(character, locked)) continue;
          invoke(calls.target_lock, targeting, 0);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "unlock tick={} from={} to={} cleared={}", f.tick,
              roster.Slot(character), roster.Slot(locked - 32),
              guest::Load32(base, targeting + Layout().targeting_locked) == 0);
        }
      }
      static uint32_t first_tick = 0;
      const auto tick = lockstep::LogicalTick(base, Layout());
      const auto frame = applied.load();
      if (!frame) first_tick = tick;
      if (restoring || frame == 0 || frame == 30 || frame % 300 == 0)
        CRACKDOWN_ONLINE_EVENT("[MP16]", "clock slot={} frame={} guest={} elapsed={} input={}",
                               current_slot, frame, tick, tick - first_tick, f.tick);
      // The first 64 bytes hold the immutable launch transform. Havok
      // movement and blast replay need a separate aligned workspace.
      StepWorld(ctx, base, scratch + 256, wanted, current_slot, frame, driven, roster.leaders, roster.characters,
                restoring, capture_parked);
    }
    pool.Apply(base, f, [&](auto... args) { invoke(calls.apply_pad, args...); });
    std::lock_guard lock(mutex);
    if (wanted != epoch) return;
    ++applied;
  }
}
uint32_t ControllerProvider(uint32_t controller) {
  if (fixed_step && controller == local_controller) return local_provider;
  const int slot = registry.Slot(controller);
  if (!slot) return 0;
  auto& r = remotes[slot - 1];
  if (!r.session || r.session != epoch) return r.storage ? r.idle() : 0;
  return pool.At(slot).address;
}

void ForgetController(PPCContext& ctx, uint8_t* base, uint32_t controller) {
  const auto slot = registry.Slot(controller);
  if (!slot) return;
  auto& r = remotes[slot - 1];
  if (r.tracking) {
    const auto& calls = *SelectedGuest().calls;
    Call(ctx, base, calls.set_streaming, r.tracker(), 0);
    Call(ctx, base, calls.release_tracker, r.tracker());
    Call(ctx, base, calls.destroy_tracker, r.tracker());
    r.tracking = false;
  }
  ClearEvents(ctx, base, r);
  registry.Detach(controller);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "controller released slot={} frame={}", slot, applied.load());
  physical_mask.fetch_and(uint16_t(~Bit(slot)));
  r.controller = r.session = 0;
  preview_status = 0;
}
}  // namespace crackdown::mp16

void crackdown::hooks::Mp16BindMember(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto controller = ctx.r3.u32;
  const auto member = ctx.r4.u32;
  auto* r = mp16::creating;
  if (!r || !member || r->member() != member) r = mp16::FindRemote(controller);
  if (!r || !r->extra) return original(ctx, base);
  mp16::ClearEvents(ctx, base, *r);
  if (!member) return;
  if (member != r->member()) return original(ctx, base);
  if (!guest::Load32(base, r->events() + 4) && !mp16::PrepareEvents(ctx, base, *r)) return;
  r->controller = controller;
  const auto& calls = *SelectedGuest().calls;
  auto add = [&](uint32_t key, uint32_t listener) {
    guest::Store32(base, r->temp(), key);
    guest::Store32(base, r->temp() + 4, listener);
    mp16::Call(ctx, base, calls.insert_event, r->temp() + 16, r->events(), r->temp());
  };
  mp16::BindRemoteEvents(base, Layout(), controller, member, add, [&] {
    return calls.shared_listener ? mp16::Call(ctx, base, calls.shared_listener) : 0u;
  });
  r->bound = true;
}

// TU6 allocates separate player and pedestrian wrapper arrays. Expand
// the first before TU6 sizes its backing storage. Preserve the NPC count.
void crackdown::hooks::Mp16CharacterPool(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!Mp16Enabled()) return original(ctx, base);
  const auto manager = ctx.r3.u32;
  const auto count = guest::Load32(base, manager + 15640);
  const auto pedestrians = guest::Load32(base, manager + 15644);
  if (count == 2 && pedestrians == 150) {
    guest::Store32(base, manager + 15640, mp16::kSeats);
    if (guest::Load32(base, manager + 4) == count + pedestrians)
      guest::Store32(base, manager + 4, mp16::kSeats + pedestrians);
  }
  original(ctx, base);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "character pool players={} pedestrians={} total={}",
      guest::Load32(base, manager + 15640), pedestrians, guest::Load32(base, manager + 4));
}

void crackdown::hooks::Mp16CameraProperties(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto camera = ctx.r3.u32;
  const auto records = ctx.r4.u32;
  original(ctx, base);
  if (!Mp16Enabled() || !guest::Load8(base, camera + Layout().camera_player_flag)) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  constexpr uint32_t limit = 64 * 1024;
  for (uint32_t size = 0; size <= limit - 8;) {
    const auto length = mem.Load32(records + size);
    if (!length || *length > limit - size) return;
    if (!*length) {
      if (!mem.Readable(records, size + 8)) return;
      std::lock_guard lock(mp16::properties_mutex);
      mp16::camera_properties.assign(base + records, base + records + size + 8);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "saved player camera properties bytes={}", size + 8);
      return;
    }
    if (*length < 8) return;
    size += *length;
  }
}

// Player actors and their perception memberships use separate pools.
// Size the profile before its list and the per-observer matrices are built.
void crackdown::hooks::Mp16PerceptionProfile(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (Mp16Enabled() && ctx.r6.u32 == 2) {
    const auto name = ctx.r5.u32;
    const auto mem = guest::CheckedMemory::ForGuestThread();
    if (mem.Readable(name, sizeof(mp16::kPlayerProfile)) &&
        !std::memcmp(base + name, mp16::kPlayerProfile, sizeof(mp16::kPlayerProfile)))
      ctx.r6.u64 = mp16::kSeats;
  }
  original(ctx, base);
}

// Each controller claims a Player object from the AI system. Its
// initializer unconditionally reads the three handles through +2520.
// Grow the dynamic vector at construction, before any object is claimed.
void crackdown::hooks::Mp16PlayerPool(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!Mp16Enabled()) return original(ctx, base);
  const auto pool = ctx.r3.u32;
  const auto count = guest::Load32(base, pool + 96);
  if (count == 2) guest::Store32(base, pool + 96, mp16::kSeats);
  original(ctx, base);
  const auto begin = guest::Load32(base, pool + 132);
  const auto end = guest::Load32(base, pool + 136);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "AI player pool default={} created={}", count, (end - begin) / 8);
}

void crackdown::hooks::Mp16Register(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  auto* r = mp16::creating;
  if (r && r->extra && r->controller == ctx.r4.u32 && !ctx.r5.u8)
    return mp16::RegisterExtra(ctx, base, *r);
  original(ctx, base);
}

// TU6 allocates the slot records and the render buffers together. Grow
// only the Agent render pool before either allocation. Otherwise switching
// local cameras evicts the first costume to make room for the second.
void crackdown::hooks::Mp16CostumePool(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!Mp16Enabled() || !mp16::launching) return original(ctx, base);
  constexpr char name[] = "Ren_cCwTransCharacter";
  const auto pool = ctx.r3.u32;
  for (size_t i = 0; i < sizeof(name); ++i) {
    const auto at = pool + 12 + uint32_t(i * 2);
    if (guest::Load8(base, at) || guest::Load8(base, at + 1) != name[i])
      return original(ctx, base);
  }
  uint32_t count = 0;
  {
    std::lock_guard lock(mp16::mutex);
    count = std::min(8u, mp16::CostumeCount(mp16::formation) + mp16::reserved_costumes);
  }
  const auto stock = ctx.r4.u32;
  ctx.r4.u64 = std::max(stock, count);
  original(ctx, base);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "costume pool stock={} presets={} slots={} bytes/slot={}",
      stock, count, guest::Load32(base, pool + 4), guest::Load32(base, pool + 8));
}

// Run in TU6's streaming pass before its activation queues drain.
// An active remote region needs to visit the vehicle class before a
// newly spawned car can be culled without ever getting a physics body.
void crackdown_mp16_stream_step(PPCContext& ctx) {
  using namespace crackdown;
  if (!mp16::fixed_step) return;
  auto* base = guest::Membase();
  const auto session = mp16::epoch.load();
  const auto manager = RunningBuild() == content::GuestBuild::kTitleUpdate6 ? ctx.r28.u32 : ctx.r31.u32;
  if (!base || !session || !manager || manager != guest::Load32(base, Layout().streaming)) return;
  const auto end = guest::Load32(base, manager + 276);
  for (const auto& r : mp16::remotes) {
    if (r.session != session || !r.tracking) continue;
    const auto p = r.tracker();
    const bool enabled = (guest::Load8(base, p + 136) & 14) == 14;
    // +140 walks the manager's class list. Stop at the sentinel and
    // bound work if the list stalls or cycles. Inactive trackers only
    // need one update to keep their position and membership current.
    constexpr int maxClassSteps = 16;
    for (int i = 0; i < maxClassSteps; ++i) {
      const auto cursor = guest::Load32(base, p + 140);
      mp16::Call(ctx, base, SelectedGuest().calls->tick_tracker, p);
      const auto next = guest::Load32(base, p + 140);
      if (!enabled || next == end || next == cursor) break;
    }
  }
}

// 82140918 zeroes 18 bytes at grid+61952. The radius is at +61970.
// 82137358 and 82148090 compute grid+61952+6*id before reading or updating the
// previous cell and its four bounds. Give every external tracker its own
// record, preserving its ID for the sector membership bit operations.
void crackdown_mp16_grid_cache(PPCRegister& tracker, PPCRegister& record) {
  using namespace crackdown;
  if (!mp16::fixed_step) return;
  record.u64 = mp16::TrackerGridRecord(mp16::remotes, tracker.u32, record.u32);
}

void crackdown::hooks::Mp16DistrictSpawn(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // Host disconnect ends lockstep before the game releases the remote trackers.
  // The city still ticks during that interval, including in unloaded sectors.
  if (mp16::fixed_step || mp16::registry.HasPlayers()) {
    // The game reads the first district's spawn list and passes the second
    // district to the random selector. Either lookup can return null
    // when a tracker crosses into a sector that has not streamed in yet.
    const auto manager = guest::Load32(base, Layout().district_manager);
    if (!manager) return;
    const auto map = guest::Load32(base, manager + 260);
    if (!map) return;
    auto loaded = [&](uint32_t tracker) {
      auto query = ctx;
      query.r3.u64 = map;
      query.f1.f64 = guest::LoadFloat(base, tracker + 96);
      query.f2.f64 = guest::LoadFloat(base, tracker + 104);
      SelectedGuest().calls->district_at(query, base);
      return query.r3.u32 != 0;
    };
    if (!loaded(ctx.r9.u32)) ctx.r5.u64 = 0;
    if (!loaded(ctx.r10.u32)) ctx.r7.u64 = 0;
    // r9 points at the active district tracker. Its real ID survives
    // the temporary remap of the native count and density banks.
    const auto roster = mp16::combat.load();
    if (mp16::fixed_step && std::popcount(roster.leaders) > 1) {
      const auto mem = guest::CheckedMemory::ForGuestThread();
      for (int s = 1; s <= mp16::kSeats; ++s) {
        if (!(roster.leaders & mp16::Bit(s)) || !roster.controllers[s-1] ||
            mem.Load32(roster.controllers[s-1] + Layout().controller_tracker).value_or(0) != ctx.r9.u32) continue;
        const auto active = mp16::ActiveTraffic(roster.session, s);
        const mp16::TrafficRequest wanted{ctx.r5.u8, ctx.r6.u8, ctx.r7.u8};
        const unsigned budget = Mp16TrafficTest() ? 8 : 32;
        const auto allowed = mp16::LimitTraffic(wanted, roster.leaders, s, active, budget);
        if (allowed != wanted) {
          ctx.r5.u64 = allowed[0];
          ctx.r6.u64 = allowed[1];
          ctx.r7.u64 = allowed[2];
          if (Mp16StreamingTest()) {
            static LogBudget caps(1200, 10);
            WriteOnlineLog(caps, "[WORLD]", std::format(
                "traffic cap tick={} slot={} leaders={} active={} budget={} requested={} allowed={}",
                mp16::AppliedTicks(), s, roster.leaders, active, budget, wanted[0]+wanted[1]+wanted[2],
                allowed[0]+allowed[1]+allowed[2]), OnlineLogKind::kDetail);
          }
        }
        break;
      }
    }
  }
  original(ctx, base);
}

namespace crackdown::mp16 {
namespace {
// TU6's query walks two inline pointers at manager +608. The following
// byte is the count, so extending the array in place would overwrite it.
// Use the same +12 virtual for each live external tracker on a miss.
void StreamContains(PPCContext& ctx, uint8_t* base, hooks::GuestFunction original, uint32_t except) {
  const auto list = ctx.r3.u32, point = ctx.r4.u32;
  original(ctx, base);
  if (ctx.r3.u8 || !fixed_step || list != guest::Load32(base, Layout().streaming) + 288) return;
  const auto session = epoch.load();
  if (!session) return;
  for (const auto& r : remotes) {
    if (!r.tracking || r.session != session || r.tracker() == except) continue;
    if (Call(ctx, base, SelectedGuest().calls->tracker_contains, r.tracker(), point)) {
      ctx.r3.u64 = 1;
      return;
    }
  }
}
}  // namespace
}  // namespace crackdown::mp16

// TU6 unregisters an object from just the two embedded tracker trees
// before clearing +244. Disabled external trackers also retain members.
// Remove their entries while the key interface at entity +24 is alive,
// otherwise enabling a new cluster can queue an already freed object.
void crackdown::hooks::Mp16UnregisterEntity(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::fixed_step) {
    const auto entity = ctx.r4.u32;
    const auto membership = guest::Load32(base, entity + 244);
    if (membership & 0xfffcu) {
      for (const auto& r : mp16::remotes) {
        if (!r.tracking || !(membership & mp16::Bit(r.index + 1))) continue;
        mp16::Call(ctx, base, SelectedGuest().calls->forget_tracked_entity, r.tracker(), entity);
      }
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16StreamContains(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  mp16::StreamContains(ctx, base, original, 0);
}

void crackdown::hooks::Mp16StreamContainsOther(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  mp16::StreamContains(ctx, base, original, ctx.r5.u32);
}

void crackdown::hooks::Mp16StreamFade(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto list = ctx.r3.u32, point = ctx.r4.u32;
  original(ctx, base);
  // Unlike the boolean queries, TU6 walks the two contiguous records
  // directly. Extend only this distance cap. The caller still applies
  // its own character fade and updates the correct render buffer.
  if (ctx.f1.f64 >= 1 || !mp16::fixed_step ||
      list != guest::Load32(base, Layout().streaming) + 288) return;
  const auto session = mp16::epoch.load();
  if (!session) return;
  const auto x = guest::LoadFloat(base, point), z = guest::LoadFloat(base, point + 8);
  float nearest = std::numeric_limits<float>::max();
  for (const auto& r : mp16::remotes) {
    if (!r.tracking || r.session != session) continue;
    const auto dx = x - guest::LoadFloat(base, r.tracker() + 96);
    const auto dz = z - guest::LoadFloat(base, r.tracker() + 104);
    nearest = std::min(nearest, std::fma(dz, dz, dx * dx));
  }
  if (nearest != std::numeric_limits<float>::max()) {
    const auto fade = mp16::TrackerFade(nearest, guest::LoadFloat(base, Layout().fade_radius),
                                       guest::LoadFloat(base, Layout().fade_scale));
    if (fade > ctx.f1.f64) ctx.f1.f64 = fade;
  }
}

void crackdown::hooks::Mp16StreamPriority(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto point = ctx.r3.u32 & ~15u;  // lvx128
  const auto bias = ctx.r4.s32;
  const auto shared = ctx.r6.u32;
  original(ctx, base);  // retain the camera-local priority at r5
  if (!mp16::fixed_step) return;
  const auto roster = mp16::combat.load();
  if (!roster.HasExternalTracker()) return;
  float nearest = 150.f * 150.f;
  for (auto body : roster.characters) {
    if (!body) continue;
    float distance = 0;
    for (unsigned axis = 0; axis < 12; axis += 4) {
      const float d = guest::LoadFloat(base, point + axis) -
                      guest::LoadFloat(base, body + 320 + axis);
      distance += d * d;
    }
    nearest = std::min(nearest, distance);
  }
  // TU6 averages proximity within 150 m and the object's priority class.
  // Its stock shared result considers only the camera owner and one peer.
  const float proximity = std::max(0.f, std::fma(-nearest, 1.f / 22500.f, 1.f));
  guest::StoreFloat(base, shared, .5f * (proximity + std::fma(-float(bias), 1.f / 3.f, 1.f)));
}

void crackdown::hooks::Mp16SpawnTransform(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::spawning && ctx.r3.u32 == mp16::spawning && ctx.r4.u32 == ctx.r3.u32 + Layout().controller_spawn) {
    const auto transform = ctx.r4.u32;
    guest::Store8(base, ctx.r3.u32 + Layout().controller_preset, mp16::spawn_preset);
    std::memcpy(base + transform, base + mp16::source_transform, 64);
    guest::StoreFloat(base, transform + 48, mp16::spawn_pose.x);
    guest::StoreFloat(base, transform + 52, mp16::spawn_pose.y + 0.05f);
    guest::StoreFloat(base, transform + 56, mp16::spawn_pose.z);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "applying reported peer position");
  } else if (Mp16Enabled() && ctx.r3.u32 == guest::Load32(base, Layout().player_controller) &&
             ctx.r4.u32 == ctx.r3.u32 + Layout().controller_spawn && !guest::Load32(base, Layout().coop_session)) {
    std::optional<mp16::Spawn> plan;
    {
      std::lock_guard lock(mp16::mutex);
      plan = mp16::planned;
      if (plan) {
        // This is the campaign character, always assigned to seat 1.
        plan->preset = mp16::presets[0];
        mp16::prepared_controller = ctx.r3.u32;
        mp16::hud_frames = 0;
        mp16::campaign_controller = ctx.r3.u32;
      }
    }
    if (plan) {
      guest::Store8(base, ctx.r3.u32 + Layout().controller_preset, plan->preset);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "local spawn slot={} preset={}", plan->slot, plan->preset);
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16UnlockSupply(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  unsigned count = 0;
  const auto table = mp16::SupplyTable(base, count);
  const auto index = ctx.r5.u32, bank = ctx.r4.u32;
  if (!table || index >= count || bank > 1) {
    ctx.r3.u64 = 0;
    return;
  }
  const auto slot = uint32_t(ctx.lr) == Layout().supply_unlock_return ? mp16::combat.load().Slot(ctx.r28.u32) : 0;
  original(ctx, base);
  if (!mp16::supply_flags) return;
  auto points = mp16::AvailableSupplies();
  if (points.count != count) return;
  points.mask |= uint64_t{1} << index;
  mp16::PublishSupplies(base, table, points);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "supply unlock slot={} bank={} point={} mask={}",
                         slot, bank, index+1, points.mask);
}

void crackdown::hooks::Mp16KeysActivate(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (Mp16KeysTest()) {
    const auto slot = mp16::combat.load().Slot(ctx.r4.u32);
    const auto menu = ctx.r3.u32;
    if (slot && guest::CheckedMemory::ForGuestThread().Readable(menu, 1452)) {
      CRACKDOWN_ONLINE_EVENT("[MP16]", "Keys activate slot={} index={}", slot, guest::Load32(base, menu + 1448));
    }
  }
  original(ctx, base);
}

// Use TU6's own Free-For-All session selection and DLC save loader.
// The lobby validates DLC availability before accepting the locked mode.
void crackdown::hooks::Mp16KeysLaunch(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto options = ctx.r4.u32;
  if (!mp16::keys_active || !mp16::launching ||
      !guest::Plausible(options) || !guest::CheckedMemory::ForGuestThread().Writable(options, 232))
    return original(ctx, base);
  const auto prior = guest::Load32(base, options + 228);
  guest::Store32(base, options + 228, 3);
  original(ctx, base);
  guest::Store32(base, options + 228, prior);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "Keys launch prior={} mode=3", prior);
}

void crackdown::hooks::Mp16LoadWorld(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  mp16::retired_campaign = false;
  if (!mp16::launching) return original(ctx, base);
  std::optional<mp16::CampaignWorld> world;
  {
    std::lock_guard lock(mp16::mutex);
    world = mp16::session_campaign;
  }
  if (!world) return original(ctx, base);
  auto fail = [&] {
    mp16::campaign_error = true;
    CRACKDOWN_ONLINE_EVENT("[MP16]", "campaign member unavailable or unsupported");
    original(ctx, base);
  };
  const auto mem = guest::CheckedMemory::ForGuestThread();
  const auto network = guest::Load32(base, Layout().network);
  if (!guest::Plausible(network)) return fail();
  const auto member = mem.Load32(network + 1048).value_or(0);
  if (!guest::Plausible(member) || !mem.Writable(member + Layout().member_ready, 11)) return fail();
  const auto ready = guest::Load8(base, member + Layout().member_ready);
  const auto data = guest::Load32(base, member + Layout().member_data);
  const auto size = guest::Load32(base, member + Layout().member_data + 4);
  std::span<const uint8_t> local;
  if (ready) {
    if (!size || size > mp16::kCampaignLimit || !guest::Plausible(data) || !mem.Readable(data, size))
      return fail();
    local = {base + data, size};
  }
  if (mp16::keys_active) {
    if (local.size() != 10453 || guest::Load32(base, data + 4) != 4) return fail();
    // Cheat Mode.sav is a stock version 4 file even in TU6. Leave
    // conversion to the guest and never merge it into a campaign.
    CRACKDOWN_ONLINE_EVENT("[MP16]", "Keys load ready={} bytes={} version={}", ready, size,
                           local.size() >= 8 ? guest::Load32(base, data + 4) : 0);
    return original(ctx, base);
  }
  // Loading multiple destinations can enter TU6's solo deployment
  // screen before the HUD barrier. Stage the normal Agency start for
  // the retail city and publish the actual session mask at tick zero.
  // This copy is local to the two load passes. Keep personal visits.
  if (world->supplies.count == 16) world->supplies.mask = 1u << 15;
  auto campaign = world->ForGuest(local, {Layout().campaign_version});
  if (!campaign) return fail();
  const auto combined = campaign->size();
  std::optional<mp16::AgentSkills> saved;
  mp16::OrbProfile orbs;
  if (!mp16::TransferOrbs(*campaign, orbs, true)) return fail();
  if (!mp16::StageSkills(*campaign, saved, {Layout().campaign_version})) return fail();
  {
    std::lock_guard lock(mp16::mutex);
    if (mp16::launching) {
      mp16::saved_skills = saved;
      mp16::loaded_orbs = orbs;
      // TU6 can initialize a missing file with just the type 1 terminator.
      mp16::new_agent = local.size() <= mp16::kRecordHeader;
    }
  }
  CRACKDOWN_ONLINE_EVENT("[MP16]", "campaign load local={} world={} combined={} staged={}",
                         local.size(), world->records.size(), combined, saved.has_value());
  if ((!ready && world->records.empty()) || std::ranges::equal(local, *campaign))
    return original(ctx, base);

  // Both load passes read the same member. Borrow the buffer only
  // for those two synchronous passes, leaving the saved copy untouched.
  auto* runtime = REX_RUNTIME();
  if (!runtime) return fail();
  auto& heap = runtime->GetGuestHeap();
  const auto scratch = heap.SystemHeapAlloc(uint32_t(campaign->size()));
  if (!scratch) return fail();
  std::memcpy(base + scratch, campaign->data(), campaign->size());
  guest::Store32(base, member + Layout().member_data, scratch);
  guest::Store32(base, member + Layout().member_data + 4, uint32_t(campaign->size()));
  guest::Store8(base, member + Layout().member_ready, 1);
  original(ctx, base);
  guest::Store8(base, member + Layout().member_ready, ready);
  guest::Store32(base, member + Layout().member_data, data);
  guest::Store32(base, member + Layout().member_data + 4, size);
  heap.SystemHeapFree(scratch);
}

void crackdown::hooks::Mp16ReadCampaign(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // During a guest save, the game opens the existing local container and
  // copies only the first group of world records into the new writer.
  if (uint32_t(ctx.lr) == Layout().campaign_read_return && mp16::fixed_step && mp16::local_slot > 1) {
    mp16::guest_save = {};
    const auto address = ctx.r4.u32, size = ctx.r5.u32;
    if (size && size <= mp16::kCampaignLimit &&
        guest::CheckedMemory::ForGuestThread().Readable(address, size)) {
      mp16::guest_save.writer = ctx.r31.u32;
      mp16::guest_save.prior.assign(base + address, base + address + size);
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16FinishCampaign(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // The campaign writer opens type 1 after serializing all personal records. The
  // reader and writer belong to the same synchronous invocation.
  const bool finishing = uint32_t(ctx.lr) == Layout().campaign_finish_return && ctx.r4.u32 == 1 && mp16::fixed_step;
  if (finishing && mp16::local_slot == 1 && guest::Load8(base, ctx.r3.u32 + Layout().writer_valid)) {
    const auto data = guest::Load32(base, ctx.r3.u32 + Layout().writer_data);
    const auto size = guest::Load32(base, ctx.r3.u32 + Layout().writer_size);
    if (size && size <= mp16::kCampaignLimit && guest::CheckedMemory::ForGuestThread().Writable(data, size))
      mp16::WriteOrbs({base + data, size}, 1);
  }
  if (finishing && mp16::local_slot > 1) {
    auto save = std::exchange(mp16::guest_save, {});
    const auto writer = ctx.r3.u32;
    const auto data = guest::Load32(base, writer + Layout().writer_data);
    const auto size = guest::Load32(base, writer + Layout().writer_size);
    auto* runtime = REX_RUNTIME();
    if (runtime && (!save.writer || save.writer == writer) && guest::Load8(base, writer + Layout().writer_valid) &&
        size && size <= mp16::kCampaignLimit && guest::CheckedMemory::ForGuestThread().Readable(data, size)) {
      const auto prior_size = save.prior.size();
      mp16::Bytes pending;
      if (prior_size <= mp16::kRecordHeader) {
        pending.assign(base + data, base + data + size);
        std::lock_guard lock(mp16::mutex);
        if (mp16::RestoreStartingSupplies(pending, mp16::starting_supplies, {Layout().campaign_version}))
          CRACKDOWN_ONLINE_EVENT("[MP16]", "restored first guest supply record bytes={}", mp16::starting_supplies.size());
      } else if (mp16::UpdateGuestSkills(save.prior, {base + data, size}, {Layout().campaign_version})) {
        save.prior.resize(prior_size - mp16::kRecordHeader);
        pending = std::move(save.prior);
      }
      if (auto armory = mp16::ReadArmory(base); armory && mp16::UpdateGuestWeapons(pending, *armory)) {
        const auto w = armory->Unlocks();
        CRACKDOWN_ONLINE_EVENT("[MP16]", "guest weapon save mask={}", w[0] | w[1]<<8 | w[2]<<16);
      }
      // The game appends the end marker and commits through normal save I/O.
      if (!pending.empty()) {
        mp16::WriteOrbs(pending, mp16::local_slot);
        const uint32_t bytes = uint32_t(pending.size());
        const auto scratch = runtime->GetGuestHeap().SystemHeapAlloc(bytes);
        if (scratch) {
          std::memcpy(base + scratch, pending.data(), bytes);
          guest::Store32(base, writer + Layout().writer_size, 0);
          mp16::Call(ctx, base, SelectedGuest().calls->write_campaign_bytes, writer, scratch, bytes);
          runtime->GetGuestHeap().SystemHeapFree(scratch);
          if (prior_size > mp16::kRecordHeader)
            CRACKDOWN_ONLINE_EVENT("[MP16]", "preserved campaign bytes={} pending={}", prior_size, size);
        }
      }
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16RequestSave(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::keys_active && !mp16::retired_campaign && !Mp16ReplayTest() && !mp16::catching_up) return original(ctx, base);
  // The party has gone away but TU6 can keep the campaign loaded.
  // Its second controller no longer represents the departing agent.
  // Keep the title's no-write continuation for menu actions like Quit.
  const auto manager = ctx.r3.u32, action = ctx.r4.u32;
  if (guest::Load8(base, manager + 4)) return;
  const auto& calls = *SelectedGuest().calls;
  const auto reason = mp16::Call(ctx, base, calls.save_reason);
  if (!guest::Plausible(reason)) return;
  guest::Store32(base, reason + 4, action);
  if (mp16::keys_active) {
    CRACKDOWN_ONLINE_EVENT("[MP16]", "skipping Keys save action={}", action);
  } else {
    CRACKDOWN_ONLINE_EVENT("[MP16]", "skipping retired campaign save action={}", action);
  }
  calls.skip_save(ctx, base);
}

void crackdown::hooks::Mp16SaveCompleted(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // Both games also invoke this callback when skipping persistence.
  const bool closed = uint32_t(ctx.lr) == Layout().save_closed_return;
  original(ctx, base);
  auto expected = mp16::LeaveSave::Serialized;
  if (closed && mp16::leave_save.compare_exchange_strong(expected, mp16::LeaveSave::Complete))
    CRACKDOWN_ONLINE_EVENT("[MP16]", "leave save closed slot={} frame={}", mp16::local_slot.load(),
                           mp16::AppliedTicks());
}

void crackdown::hooks::Mp16SaveSkills(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  const auto roster = mp16::combat.load();
  const int slot = mp16::local_slot.load();
  if (!mp16::Bit(slot) || !roster.session || roster.session != mp16::epoch)
    return original(ctx, base);
  const auto local = roster.controllers[slot - 1];
  const auto source = roster.Slot(ctx.r3.u32 - Layout().controller_skills);
  // Extra agents share the second native save interface. Select the
  // owning agent while leaving serialization and file I/O with the game.
  if (source && local && local == guest::Load32(base, Layout().player_controller) &&
      mp16::SkillsOf(local)) {
    ctx.r3.u64 = local + Layout().controller_skills;
  }
  if (Mp16StreamingTest())
    CRACKDOWN_ONLINE_EVENT("[MP16]", "save skills local={} source={} selected={} caller={:08X}",
        slot, source, roster.Slot(ctx.r3.u32 - Layout().controller_skills), uint32_t(ctx.lr));
  const bool owned = local && ctx.r3.u32 == local + Layout().controller_skills;
  original(ctx, base);
  auto expected = mp16::LeaveSave::Writing;
  if (owned) mp16::leave_save.compare_exchange_strong(expected, mp16::LeaveSave::Serialized);
}

void crackdown::hooks::Mp16ControllerUpdate(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  auto previous = mp16::routed_provider;
  mp16::routed_provider = mp16::ControllerProvider(ctx.r3.u32);
  original(ctx, base);
  mp16::routed_provider = previous;
}

void crackdown::hooks::Mp16ReadProvider(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::routed_provider) {
    ctx.r3.u64 = mp16::routed_provider;
    static thread_local std::array<uint32_t, mp16::kSeats> observed{};
    const bool remote = mp16::routed_provider != mp16::local_provider;
    // Every remote can call this in one update. Log each provider only once.
    if (std::find(observed.begin(), observed.end(), mp16::routed_provider) == observed.end()) {
      static thread_local unsigned cursor = 0;
      observed[cursor++ % observed.size()] = mp16::routed_provider;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "input lookup remote={} provider={:08X} caller={:08X}",
                             remote, mp16::routed_provider, uint32_t(ctx.lr));
    }
  }
  else original(ctx, base);
}

void crackdown::hooks::Mp16ControllerProvider(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto provider = mp16::ControllerProvider(ctx.r3.u32);
  if (provider) ctx.r3.u64 = provider;
  else original(ctx, base);
}

void crackdown::hooks::Mp16ReleaseController(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  mp16::ForgetController(ctx, base, ctx.r4.u32);
  original(ctx, base);
}

void crackdown::hooks::Mp16Input(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto manager = ctx.r3.u32;
  original(ctx, base);
  if (Mp16Enabled()) mp16::AfterInput(ctx, base, manager);
}

void crackdown::hooks::Mp16BossPresentation(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  const unsigned type = ctx.r4.u32, phase = ctx.r5.u32, id = ctx.r6.u8;
  if (!fixed_step || (type != 2 && type != 4) || phase > 1)
    return original(ctx, base);
  const auto roster = combat.load();
  const auto boss = BossInfo(id);
  if (!roster.HasExternalTracker() || !boss) return original(ctx, base);
  // Preserve the discovery/save call. Never put the shared camera into
  // the dossier or ceremony state. Gang and finale events stay native.
  if (type == 2 && !phase) {
    const auto mask = CreditBoss(base, roster, id, false);
    Call(ctx, base, SelectedGuest().calls->reveal_boss, boss);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "boss discovered id={} credit={} revealed={}",
        unsigned(id), mask, guest::Load8(base, boss + 144));
  }
  CRACKDOWN_ONLINE_EVENT("[MP16]", "boss camera skipped id={} type={} phase={}", unsigned(id), type, phase);
}

// Retail can call either camera directly from the death handler. Skip
// only the presentation so the caller still posts the campaign event.
void crackdown::hooks::Mp16BossDossier(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  const auto id = ctx.r4.u32;
  // The dossier is also reachable from an unrelated presentation queue.
  if (!fixed_step || uint32_t(ctx.lr) != Layout().boss_dossier_return ||
      !combat.load().HasExternalTracker() || !BossInfo(id))
    return original(ctx, base);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "boss camera skipped id={} type=2 phase=1 dossier", id);
  ctx.r3.u64 = 0;
}

void crackdown::hooks::Mp16BossDeathCamera(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  if (!fixed_step || !ctx.r5.u32 || !combat.load().HasExternalTracker()) return original(ctx, base);
  const auto boss = ctx.r4.u32;
  if (!guest::Plausible(boss)) return original(ctx, base);
  const auto id = guest::CheckedMemory::ForGuestThread().Load32(boss + 32).value_or(21);
  if (BossInfo(id) != boss) return original(ctx, base);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "boss camera skipped id={} type=2 phase=1 cinematic", id);
  ctx.r3.u64 = 0;
}

void crackdown::hooks::Mp16BossKilled(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  if (!fixed_step) return original(ctx, base);
  const auto roster = combat.load();
  const auto boss = ctx.r3.u32;
  if (!roster.HasExternalTracker() || !boss) return original(ctx, base);
  const auto id = guest::Load32(base, boss + 32);
  if (BossInfo(id) != boss || guest::Load8(base, boss + 148)) return original(ctx, base);
  // Leave the native gang progression, announcements and cleanup intact.
  original(ctx, base);
  if (guest::Load8(base, boss + 148)) {
    CreditBoss(base, roster, id, false);
    const auto mask = CreditBoss(base, roster, id, true);
    if (!catching_up) boss_notices.Defeat(id, AppliedTicks());
    CRACKDOWN_ONLINE_EVENT("[MP16]", "boss defeated id={} credit={} frame={}", id, mask, AppliedTicks());
  }
}

// The native pickup update computes a two-bank index by comparing the
// character's controller against the network members. Retain its owner
// for the collision filters and route extra agents through bank one.
static auto& OrbControllerRegister(PPCContext& ctx) {
  return crackdown::RunningBuild() == crackdown::content::GuestBuild::kBase ? ctx.r10 : ctx.r8;
}
void crackdown_mp16_orb_owner(PPCContext& ctx) {
  using namespace crackdown::mp16;
  collecting_controller = OrbControllerRegister(ctx).u32;
  collecting_slot = fixed_step ? combat.load().Slot(collecting_controller) : 0;
}
void crackdown_mp16_orb_remote(PPCContext& ctx) {
  // A campaign room can have a physical seat 2 without a second
  // network member. Every non-host seat needs the remote bank in that
  // case. The owner hook already retained the real controller for XP.
  if (crackdown::mp16::collecting_slot > 1) OrbControllerRegister(ctx).u64 = ctx.r11.u32;
}
void crackdown_mp16_orb_controller(PPCContext& ctx) {
  using namespace crackdown::mp16;
  if (fixed_step && collecting_slot) ctx.r3.u64 = collecting_controller;
}
void crackdown_mp16_orb_walk(PPCContext& ctx) {
  using namespace crackdown::mp16;
  const auto object = crackdown::RunningBuild() == crackdown::content::GuestBuild::kBase ? ctx.r9.u32 : ctx.r30.u32;
  if (collecting_slot && OrbCollected(object, collecting_slot)) ctx.r11.u64 = 0;
}
void crackdown_mp16_orb_drive(PPCContext& ctx) {
  using namespace crackdown::mp16;
  if (collecting_slot && OrbCollected(ctx.r30.u32, collecting_slot)) ctx.r11.u64 = 0;
}
void crackdown_mp16_orb_visible(PPCContext& ctx) {
  if (crackdown::mp16::OrbCollected(ctx.r8.u32)) ctx.r11.u64 = 0;
}
void crackdown_mp16_orb_nearby(PPCContext& ctx) {
  if (crackdown::mp16::OrbCollected(ctx.r11.u32)) ctx.r10.u64 = 0;
}
void crackdown::hooks::Mp16OrbCollected(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  const auto object = ctx.r3.u32;
  const auto bank = RunningBuild() == content::GuestBuild::kBase ? ctx.r28.u32 : ctx.r26.u32;
  if (fixed_step && uint32_t(ctx.lr) == Layout().orb_return && collecting_slot && bank <= 1) {
    std::lock_guard guard(pickup_mutex);
    auto it = pickups.index.find(object);
    if (pickups.session == epoch && it != pickups.index.end()) {
      // Undo the native two-player clear before effects, XP and autosave.
      guest::Store8(base, object + 288 + bank, 1);
      const bool first = pickups.profiles[collecting_slot-1].Collect(it->second);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "orb collected slot={} index={} type={} first={} frame={}",
          collecting_slot, it->second, guest::Load32(base, object + 264), first, AppliedTicks());
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16RaceGate(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto race = ctx.r3.u32;
  original(ctx, base);
  if (!Mp16Enabled()) return;
  const auto mem = guest::CheckedMemory::ForGuestThread();
  if (!mem.Readable(race, 576)) return;
  const auto begin = guest::Load32(base, race + 560);
  const auto end = guest::Load32(base, race + 564);
  if (end <= begin || !mem.Readable(end - 4, 4)) return;
  const auto p = guest::Load32(base, end - 4);
  if (!guest::Plausible(p) || !mem.Readable(p, 128) || ((end - begin) & 3)) return;
  // TU6 gate virtual +12 copies the vector at +112 into the race wrapper.
  const auto index = guest::Load32(base, race + 240);
  const auto count = (end - begin) / 4;
  if (index >= mp16::races.courses.size() - 1 || count > 255) return;
  const mp16::Point point{guest::LoadFloat(base, p + 112), guest::LoadFloat(base, p + 116),
                          guest::LoadFloat(base, p + 120)};
  std::lock_guard guard(mp16::races.mutex);
  auto& route = mp16::races.courses[index + 1];
  // TU6 8222F9B8 selects string 2165 (Road Race) when bit 0 is set,
  // and 2166 (Rooftop Race) when it is clear.
  if (count == 1) route = {!(guest::Load32(base, race + 504) & 1), {}};
  if (route.gates.size() + 1 != count || !mp16::Bounded(point)) {
    route.gates.clear();
    return;
  }
  route.gates.push_back(point);
  if ((Mp16RoadTest() || Mp16RoadTie()) && index + 1 == 9) {
    static LogBudget gates(2048, 10);
    WriteOnlineLog(gates, "[MP16]", std::format("road course={} gate={} xyz={},{},{}",
        index + 1, count, point[0], point[1], point[2]), OnlineLogKind::kDetail);
  }
  if (count == 1 && Mp16RaceTest()) {
    static LogBudget budget(40, 1);
    WriteOnlineLog(budget, "[MP16]", std::format("race start course={} rooftop={} xyz={},{},{}",
        index + 1, route.rooftop, point[0], point[1], point[2]), OnlineLogKind::kEvent);
  }
}

namespace {
// Navigation and deferred crowd work share the spatial index's result
// array. The native filter reads the IDs after the query returns, so
// own a private descriptor and result array for the entire filter.
struct CrowdQuery {
  static inline thread_local CrowdQuery* active = nullptr;
  CrowdQuery* previous = std::exchange(active, this);
  uint32_t storage = 0;

  ~CrowdQuery() {
    active = previous;
    if (storage) REX_RUNTIME()->GetGuestHeap().SystemHeapFree(storage);
  }
};
}

void crackdown::hooks::Mp16CrowdNodes(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (!mp16::fixed_step) return original(ctx, base);
  CrowdQuery query;
  original(ctx, base);
}

void crackdown::hooks::Mp16SpatialQuery(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  auto* query = CrowdQuery::active;
  if (!query || query->storage) return original(ctx, base);
  query->storage = mp16::PrivateCrowdIndex(base, ctx.r3.u32, [](uint32_t bytes) {
    return REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(bytes);
  });
  if (query->storage) ctx.r3.u64 = query->storage;
  original(ctx, base);
}

// Both builds copy the second word of the stack descriptor to grid+1568 and
// allocate that many 8-byte region links. More than one neighbourhood
// can stay resident while the party moves between checkpoints.
void crackdown::hooks::Mp16CrowdGrid(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto config = ctx.r5.u32;
  if (!Mp16Enabled() || !guest::CheckedMemory::ForGuestThread().Writable(config, 8))
    return original(ctx, base);
  const auto capacity = guest::Load32(base, config + 4);
  if (capacity != 1000 && capacity != 1500) return original(ctx, base);
  guest::Store32(base, config + 4, 8192);
  original(ctx, base);
  guest::Store32(base, config + 4, capacity);
  CRACKDOWN_ONLINE_EVENT("[MP16]", "crowd grid links={} expanded=8192", capacity);
}

void crackdown::hooks::Mp16GridInsert(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // Match a failed cell lookup. Leave the object's membership bit clear
  // so the next update can retry once a link has been returned.
  if (Mp16Enabled() && !guest::Load32(base, ctx.r3.u32 + 1396)) {
    CRACKDOWN_ONLINE_EVENT("[MP16]", "crowd grid full");
    ctx.r3.u64 = 0;
    return;
  }
  original(ctx, base);
}

// The legacy XL statistics request can complete successfully with no
// leaderboard view on loopback. The caller advances the request state
// itself after this void row-copy routine returns.
void crackdown::hooks::Mp16LeaderboardRows(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (Mp16Enabled()) {
    const auto mem = guest::CheckedMemory::ForGuestThread();
    const auto result = mem.Load32(ctx.r3.u32 + 64).value_or(0);
    if (!result || !mem.Load32(result + 4).value_or(0)) {
      CRACKDOWN_ONLINE_EVENT("[MP16]", "empty XL leaderboard view");
      return;
    }
  }
  original(ctx, base);
}
