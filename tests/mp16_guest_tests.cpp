#include <bit>
#include <cstdio>
#include <cstdlib>
#include <set>

#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "mp16/players.h"
#include "guest/mp16_events.h"
#include "guest/mp16_camera.h"
#include "guest/mp16_world.h"
#include "guest/mp16_actions.h"
#include "guest/mp16_grid.h"
#include "guest/mp16_crowd.h"
#include "guest/mp16_save.h"
#include "mp16/ai.h"
#include "mp16/gangs.h"

using namespace crackdown;
using namespace crackdown::mp16;
using namespace guest_test;

static unsigned activations = 0, impulses = 0;
static constexpr uint32_t kApplyLinear = 0x82200020;
static constexpr uint32_t kIsland = world + 1536;
REX_EXTERN(activate_island) {
  CHECK(ctx.r3.u32 == world && ctx.r4.u32 == kIsland);
  ++activations;
}

static void CheckWake(uint8_t* base) {
  StoreBE32(base + chassis, 84, kIsland);
  auto wake = [&] {
    auto ctx = Registers(chassis);
    wake_body(ctx, base);
  };
  StoreBE32(base + chassis, 8, 0);
  wake();
  StoreBE32(base + chassis, 8, world);
  base[kIsland + 40] = 1;
  wake();
  base[kIsland + 40] = 0;
  base[chassis + 145] = 1;
  wake();
  CHECK(activations == 0);
  base[chassis + 145] = 0;
  wake();
  CHECK(activations == 1 && moved == 1);

  // A real impulse wakes the body and invokes the motion's linear
  // impulse virtual. The standalone wake above must not invoke it.
  CHECK(!impulses);
  StoreBE32(base + world, 92, kApplyLinear);
  auto ctx = Registers(chassis, transform + 48);
  apply_impulse(ctx, base);
  CHECK(activations == 2 && impulses == 1);
}

static std::set<uint32_t> nodes;
static uint32_t next_node = kHeap + 0x200000;
static uint32_t queued = 0;
constexpr uint32_t kSector = kHeap + 0x300000;
constexpr uint32_t kRecords = kHeap + 0x400000;
static unsigned render_buffers = 0;
REX_EXTERN(render_pool_tag) { ctx.r3.u64 = 57; }
REX_EXTERN(register_action_debug) { CHECK(false); }
REX_EXTERN(allocate_node) {
  if (testing_action) return AllocateAction(ctx);
  if (pending_camera_node) return AllocateCameraNode(ctx);
  if (ctx.r3.u32 == 64) {
    ctx.r3.u64 = kRecords;
    return;
  }
  if (ctx.r3.u32 == 4096) {
    CHECK(ctx.r4.u32 == 4096);
    ctx.r3.u64 = kRecords + 4096 * ++render_buffers;
    return;
  }
  CHECK(ctx.r3.u32 == 24);
  nodes.insert(next_node);
  ctx.r3.u64 = next_node;
  next_node += 32;
}
REX_EXTERN(begin_free) { CHECK(nodes.erase(ctx.r4.u32) == 1); }
REX_EXTERN(end_free) {}
REX_EXTERN(queue_sector) {
  CHECK(ctx.r4.u32 == kSector);
  ++queued;
}
REX_EXTERN(shared_listener) { ctx.r3.u64 = kHeap + 0x310000; }
REX_EXTERN(water_floor) { ctx.f1.f64 = std::floor(ctx.f1.f64); }
REX_EXTERN(fixed_delta) { ctx.f1.f64 = 1.0 / 30.0; }
constexpr uint32_t kPhysicsMove = 0x82200004;
static uint32_t moved_body = 0;
constexpr uint32_t kTestCars = kHeap + 0x360000;
static unsigned type_checks = 0;
static CombatRoster gang_roster;
static unsigned gang_lookups;
REX_EXTERN(gang_controller) {
  CHECK(ctx.r3.u32 == 1);
  CHECK(ctx.lr == (gang_lookups ? kTu6EnforcerAllyReturn : kTu6EnforcerActorReturn));
  ++gang_lookups;
  const auto actor = GangEvent::Controller(gang_roster, ctx.lr, ctx.r3.u32);
  ctx.r3.u64 = actor ? actor : gang_roster.controllers[1];
}

static void TestGangEvent(uint8_t* base) {
  constexpr uint32_t gangs = kHeap + 0x700000, gang = gangs + 4096, ally = gang + 4096;
  const auto old_network = LoadBE32(base + kNetwork, 0);
  StoreBE32(base + kNetwork, 0, gangs + 0x4000);
  StoreBE32(base + kGangs, 0, gangs);
  StoreBE32(base + gangs, 144, gang);
  StoreBE32(base + gangs, 148, ally);
  StoreBE32(base + 0x82070F68, 0, std::bit_cast<uint32_t>(1.f));
  StoreBE32(base + 0x820F7EB0, 0, 0x4e6e6b28);
  gang_roster.session = 1;
  gang_roster.controllers[1] = gangs + 0x8000;
  for (int seat = 3; seat <= kSeats; ++seat) {
    const auto actor = gangs + 0x10000 + seat * 8192;
    gang_roster.controllers[seat - 1] = actor;
    for (bool blocked : {true, false}) {
      base[gang_roster.controllers[1] + 7504] = !blocked;
      base[actor + 7504] = blocked;
      for (auto p : {gang, ally}) {
        StoreBE32(base + p, 56, 5);
        StoreBE32(base + p, 84, std::bit_cast<uint32_t>(3.f));
        StoreBE32(base + p, 88, 0);
        StoreBE32(base + p, 92, 0x0000abcd);
      }
      gang_lookups = 0;
      auto ctx = Registers(gangs, 0, 0, 1, 0);
      {
        GangEvent event(kLayoutTitleUpdate6.enforcer_event_return, 0, 1, actor);
        CHECK(!GangEvent::Controller(gang_roster, kLayoutTitleUpdate6.district_owner_return, 1));
        {
          GangEvent nested(0, 1, 1, actor);
          CHECK(!GangEvent::Controller(gang_roster, kTu6EnforcerActorReturn, 1));
        }
        gang_event(ctx, base);
      }
      CHECK(!GangEvent::Controller(gang_roster, kTu6EnforcerActorReturn, 1));
      CHECK(gang_lookups == (blocked ? 1 : 2));
      for (auto p : {gang, ally}) {
        CHECK(LoadBE32(base + p, 84) == std::bit_cast<uint32_t>(3.f));
        CHECK(LoadBE32(base + p, 88) == std::bit_cast<uint32_t>(blocked ? 0.f : 1.f));
        CHECK(LoadBE32(base + p, 92) == 0x0000abcd);
      }
    }
  }
  StoreBE32(base + kNetwork, 0, old_network);
  StoreBE32(base + kGangs, 0, 0);
}

REX_EXTERN(gang_transition) {
  // Keep the guest's local flag write, excluding event allocation and HUD.
  CHECK(ctx.r4.u32 == 0);
  base[ctx.r3.u32 + 92] = ctx.r5.u8;
}

static void TestGangDecay(uint8_t* base) {
  constexpr uint32_t manager = kHeap + 0x780000, timer = manager + 512;
  constexpr uint32_t address = manager + 4096;
  auto* gang = base + address;
  StoreBE32(base + kGangs, 0, manager);
  StoreBE32(base + manager, 128, manager + 148);
  StoreBE32(base + manager, 144, address);
  StoreBE32(base + 0x82072330, 0, std::bit_cast<uint32_t>(30.f));
  StoreBE32(gang, 56, 2);
  StoreBE32(gang, 64, 1);
  StoreBE32(gang, 68, 1);
  StoreBE32(gang, 72, 2);
  for (float initial : {1.f, 2.f}) {
    GangThreat agent{initial};
    StoreBE32(gang, 84, std::bit_cast<uint32_t>(initial));
    StoreBE32(gang, 60, 0);
    StoreBE32(base + timer, 12, 0);
    for (uint32_t pass = 0; pass < 360; ++pass) {
      const auto now = (pass / 2 + 1) * 1000 / 30;
      const auto delta = now - LoadBE32(base + timer, 12);
      StoreBE32(base + kLayoutTitleUpdate6.gang_clock, 0, now);
      gang[80] = pass >= 10 && pass < 20;
      auto ctx = Registers(timer);
      gang_decay(ctx, base);
      agent.Advance(gang, delta, kLayoutTitleUpdate6.gang_pause);
      CHECK(LoadBE32(gang, 60) == agent.elapsed);
      CHECK(LoadBE32(gang, 84) == std::bit_cast<uint32_t>(agent.rating));
      CHECK(bool(gang[92]) == agent.active);
    }
    CHECK(!agent.active && agent.rating == 0);
  }

  // Three agents provoke the same gang. Reaching the threshold and
  // restarting the delay on one agent must not affect either neighbor.
  CombatRoster roster;
  roster.session = 42;
  for (int i = 0; i < kSeats; ++i) roster.controllers[i] = 100 + i;
  GangTable table;
  const std::array<uint32_t, GangTable::capacity> list{address};
  StoreBE32(gang, 60, 0);
  table.Sync(roster, base, list, 1, kLayoutTitleUpdate6);
  auto& g = table.gangs[0];
  auto provoke = [&](int seat) {
    const uint8_t old = gang[93];
    g.Begin(gang, seat - 1);
    auto ctx = Registers(address, 0, 1);
    ctx.f1.f64 = std::bit_cast<float>(LoadBE32(gang, 88)) + 1.f;
    set_rating(ctx, base);
    StoreBE32(gang, 60, 0);
    g.End(gang, seat - 1, old);
  };
  unsigned transitions = 0;
  auto advance = [&](uint32_t delta) {
    table.Advance(base, delta, [&](uint32_t p, int bank, bool active, int owner) {
      CHECK(p == address && bank == 1);
      CHECK(active == (transitions == 0));
      CHECK(owner == (active ? 16 : 0));
      ++transitions;
    });
  };
  provoke(2);
  advance(1000);
  provoke(16);
  provoke(16);
  advance(1);
  CHECK(g.agents[1].rating < 1 && g.agents[15].rating == 2);
  CHECK(g.Remote() == 15 && transitions == 1);
  for (int i = 1; i < kSeats; ++i)
    CHECK(table.Alert(roster, roster.controllers[i], address) == (i == 15));
  CHECK(!table.Alert(roster, roster.controllers[15], address + 4).has_value());
  auto replacement = roster;
  replacement.controllers[15] = 999;
  CHECK(!table.Alert(replacement, 999, address).has_value());
  CHECK(!table.Alert(replacement, roster.controllers[15], address).has_value());
  replacement = roster;
  ++replacement.session;
  CHECK(!table.Alert(replacement, roster.controllers[15], address).has_value());
  provoke(3);
  provoke(3);
  advance(0);
  CHECK(g.Remote() == 2 && transitions == 1);
  // Only a known inactive candidate near a living, actively sought
  // Agent is deferred. The table must still own both controllers.
  AgentDistances scene;
  scene.agents[15] = {5, 0, 0, 100};
  scene.agents[3] = {0, 0, 0, 100};
  const auto bystander = roster.controllers[3];
  CHECK(table.DeferCandidate(roster, scene, bystander, address));
  CHECK(!table.DeferCandidate(roster, scene, roster.controllers[15], address));
  CHECK(!table.DeferCandidate(roster, scene, bystander, address + 4));
  CHECK(!table.DeferCandidate(replacement, scene, bystander, address));
  auto changed = roster;
  changed.controllers[15] = 999;
  CHECK(!table.DeferCandidate(changed, scene, bystander, address));
  scene.agents[15].health = 0;
  CHECK(!table.DeferCandidate(roster, scene, bystander, address));
  scene.agents[15] = {20, 0, 0, 100};
  CHECK(!table.DeferCandidate(roster, scene, bystander, address));
  scene.agents[15] = {5, 0, 0, 100};
  scene.agents[2] = {6, 0, 0, 100};
  CHECK(!table.DeferCandidate(roster, scene, roster.controllers[2], address));

  std::array<int, kSeats> regions{};
  regions[2] = 3;
  regions[15] = 4;
  gang[12209] = 0xa0;
  g.Route(gang, regions, 2);
  CHECK(gang[12209] == 0xa0);
  g.Route(gang, regions, 4);
  CHECK(gang[12209] == 0xa2 && g.owners[1] == 16);
  regions[2] = 1;
  g.Route(gang, regions, 4);
  CHECK(gang[12209] == 0xa3 && g.owners[0] == 3 && g.owners[1] == 16);
  regions[15] = 1;
  g.Route(gang, regions, 0);
  CHECK(gang[12209] == 0xa1 && g.owners[0] == 3 && !g.owners[1]);
  roster.controllers[2] = 0;
  table.Sync(roster, base, list, 1, kLayoutTitleUpdate6);
  advance(0);
  CHECK(g.Remote() == 15 && transitions == 1);
  for (int step = 0; step < 180; ++step) advance(34);
  CHECK(g.Remote() == 0 && transitions == 2 && gang[93] == 0);
  CHECK(LoadBE32(gang, 88) == 0 && LoadBE32(gang, 84) == 0);
  provoke(2);
  provoke(16);
  provoke(16);
  CHECK(LoadBE32(gang, 88) == std::bit_cast<uint32_t>(2.f));
  for (int s = 2; s < kSeats; ++s) roster.controllers[s] = 0;
  table.Sync(roster, base, list, 1, kLayoutTitleUpdate6);
  advance(0);
  CHECK(g.Remote() == 1 && LoadBE32(gang, 88) == std::bit_cast<uint32_t>(1.f));
  CHECK(!gang[93] && transitions == 2);
  StoreBE32(base + kGangs, 0, 0);
}

namespace {
constexpr uint32_t agent = kHeap + 0x790000, animation_table = agent + 8192;
constexpr uint32_t animation_system = agent + 12288, render_object = agent + 16384;
constexpr uint32_t animation_lookup = 0x82200100, animation_kind = 0x82200104;
constexpr uint32_t animation_attach = 0x82200108, animation_finish = 0x8220010C;
unsigned animation_step;
}  // namespace

REX_EXTERN(reset_animation_state) {
  CHECK(ctx.r3.u32 == agent + 4368 && ++animation_step == 1);
}

REX_EXTERN(select_animation_map) {
  CHECK(ctx.r3.u32 == agent + 4560 && ctx.r4.u32 == agent + 18000 && ++animation_step == 3);
  StoreBE32(base + ctx.r3.u32, 1680, ctx.r4.u32);
}

static void CheckAgentAnimation(uint8_t* base) {
  StoreBE32(base + kTu6AnimationManager, 0, animation_system);
  StoreBE32(base + animation_system, 408 + 4 * 2, agent + 19000);
  StoreBE32(base + agent, 0, animation_table);
  StoreBE32(base + agent, 368, render_object);
  StoreBE32(base + agent, 4560, animation_table + 2048);
  StoreBE32(base + animation_table, 1320, animation_lookup);
  StoreBE32(base + animation_table, 1084, animation_kind);
  StoreBE32(base + animation_table, 2048 + 12, animation_attach);
  StoreBE32(base + animation_table, 444, animation_finish);
  auto ctx = Registers(agent);
  bind_agent_animation(ctx, base);
  CHECK(ctx.r3.u32 == 1 && animation_step == 6);
  CHECK(LoadBE32(base + agent, 6240) == agent + 18000);
  CHECK(LoadBE32(base + agent, 6244) == agent + 19000);
  StoreBE32(base + kTu6AnimationManager, 0, 0);
}

void GuestIndirectCall(PPCContext& ctx, u8* base, u32 target) {
  if (target == animation_lookup) {
    CHECK(ctx.r3.u32 == agent && ++animation_step == 2);
    ctx.r3.u64 = agent + 18000;
    return;
  }
  if (target == animation_kind) {
    CHECK(ctx.r3.u32 == agent && ++animation_step == 4);
    ctx.r3.u64 = 2;
    return;
  }
  if (target == animation_attach) {
    CHECK(ctx.r3.u32 == agent + 4560 && ctx.r4.u32 == render_object && ++animation_step == 5);
    CHECK(LoadBE32(base + agent, 6244) == agent + 19000);
    return;
  }
  if (target == animation_finish) {
    CHECK(ctx.r3.u32 == agent && ++animation_step == 6);
    return;
  }
  if (SkillVirtual(ctx, base, target, kLayoutTitleUpdate6)) return;
  if (FacingVirtual(ctx, target)) return;
  if (guest_test::CrowdVirtual(ctx, target)) return;
  if (target == kApplyLinear) {
    CHECK(ctx.r3.u32 == motion && ctx.r4.u32 == transform + 48);
    CHECK(LoadBE32(base + ctx.r4.u32, 0) == std::bit_cast<uint32_t>(34.f));
    ++impulses;
    return;
  }
  if (WorldVirtual(ctx, base, target, kLayoutTitleUpdate6)) return;
  if (CameraVirtual(ctx, target)) return;
  if (target == kGridRadius || target == kGridHeight) {
    ctx.f1.f64 = 150.;
    return;
  }
  if (target == 0x8220000C) {
    CHECK(ctx.r4.u32 == 1234);
    const auto offset = ctx.r3.u32 - kTestCars - 52;
    CHECK(offset % 8192 == 0 && offset < 6 * 8192);
    ++type_checks;
    // Only the low byte is significant in the original routine.
    ctx.r3.u64 = offset == 8192 ? 256 : 257;
    return;
  }
  if (target == 0x82200008) {
    CHECK(ctx.r3.u32 == kSector + 24);
    ctx.r3.u64 = 42;
    return;
  }
  if (target == kPhysicsMove) {
    moved_body = ctx.r3.u32;
    return;
  }
  std::fprintf(stderr, "unexpected guest virtual call %08x\n", target);
  std::exit(1);
}
void GuestUnexpected(const char* name) {
  std::fprintf(stderr, "unexpected %s\n", name);
  std::exit(1);
}

int main() {
  uint8_t* base = ReserveGuestMemory();
  if (!base) return 1;
  CheckPersonalRecords(base, kLayoutTitleUpdate6);
  CheckWorld(base, kLayoutTitleUpdate6);
  CheckWake(base);
  CheckAgentAnimation(base);
  CheckActions(base, kLayoutTitleUpdate6);
  CheckLocalViews(base, kLayoutTitleUpdate6);
  TestGrid(base);
  CheckTrackerOwner(base, kLayoutTitleUpdate6);
  CheckCrowd(base, kLayoutTitleUpdate6);
  TestGangEvent(base);
  TestGangDecay(base);
  StoreBE32(base + kActionCount, 0, 80);
  // Compare the external tracker curve with the actual TU6 routine.
  // The synthetic guest heap doesn't include the image constants.
  StoreBE32(base + 0x82070F68, 0, std::bit_cast<uint32_t>(1.f));
  StoreBE32(base + 0x82072B9C, 0, std::bit_cast<uint32_t>(10.f));
  StoreBE64(base + 0x820F7E48, 0, std::bit_cast<uint64_t>(0.0));
  StoreBE64(base + 0x820F7E98, 0, std::bit_cast<uint64_t>(1.0));
  constexpr auto list = kSector + 4096, sample = list + 512;
  base[list + 328] = 1;
  StoreBE32(base + kFadeRadius, 0, std::bit_cast<uint32_t>(150.f));
  for (float scale : {.5f, 1.f, 1.5f}) {
    StoreBE32(base + kFadeScale, 0, std::bit_cast<uint32_t>(scale));
    for (float x : {0.f, 50.f, 135.f, 140.f, 145.f, 149.f, 150.f, 151.f}) {
      StoreBE32(base + sample, 0, std::bit_cast<uint32_t>(x));
      auto ctx = Registers(list, sample);
      tracker_fade(ctx, base);
      CHECK(std::abs(ctx.f1.f64 - TrackerFade(x*x, 150.f, scale)) < .00001);
    }
  }
  // Two render buffers can give different ocean heights at identical
  // positions. TU6's undisplaced branch uses manager +260 in both cases.
  constexpr auto ocean = kSector + 8192, options = ocean + 1024;
  StoreBE32(base + kOceanManager, 0, ocean);
  StoreBE32(base + kWaterSettings, 0, options);
  StoreBE32(base + ocean, 260, std::bit_cast<uint32_t>(-1.f));
  StoreBE32(base + ocean, 264, std::bit_cast<uint32_t>(1.f));
  StoreBE32(base + 0x820F7EE0, 0, std::bit_cast<uint32_t>(128.f));
  StoreBE32(base + 0x8206F434, 0, std::bit_cast<uint32_t>(1.f / 255.f));
  StoreBE32(base + 0x82070594, 0, std::bit_cast<uint32_t>(.5f));
  for (int layer = 0; layer < 2; ++layer) {
    StoreBE32(base + kWaveLayers, 24 + 28*layer, std::bit_cast<uint32_t>(1.f));
    StoreBE32(base + ocean, 344 + 4*layer, kSector + 16384);
    StoreBE32(base + ocean, 352 + 4*layer, kSector + 32768);
  }
  base[kSector + 32768] = 255;
  for (int phase = 0; phase < 2; ++phase) {
    StoreBE32(base + ocean, 360, phase);
    for (int disabled = 0; disabled < 2; ++disabled) {
      base[options + 1122] = disabled;
      auto ctx = Registers(ocean, ocean + 896, uint32_t(-1));
      water_height(ctx, base);
      const float wave = std::fma(phase ? 0.f : 255.f, 1.f / 255.f, -.5f);
      CHECK(ctx.f1.f64 == (disabled ? -1.f : (-1.f + wave) + wave));
    }
  }
  InputPool pool;
  CHECK(!pool.Bind(0) && !pool.Bind(0xFFFFFFF0));
  CHECK(pool.Bind(kHeap));
  auto call = [&](auto fn, auto... args) {
    auto ctx = Registers(args...);
    fn(ctx, base);
  };
  pool.Initialize([&](auto p) { call(make_provider, p); }, [&](auto p) { call(make_state, p); },
                  [&](auto... args) { call(bind_state, args...); });
  Start sparse{7, 8, uint16_t(Bit(1) | Bit(3) | Bit(6) | Bit(16))};
  sparse.presets[15] = 7;
  std::vector<Spawn> ring;
  ForEachSpawn(sparse, [&](Spawn point) { ring.push_back(point); });
  CHECK(ring.size() == 4);
  CHECK(ring[0].slot == 1 && ring[0].x_mm == 3500 && !ring[0].z_mm);
  CHECK(ring[1].slot == 3 && !ring[1].x_mm && ring[1].z_mm == 3500);
  CHECK(ring[2].slot == 6 && ring[2].x_mm == -3500 && !ring[2].z_mm);
  CHECK(ring[3].slot == 16 && ring[3].preset == 7 && ring[3].z_mm == -3500);
  std::array<Spawn, kSeats> roster{};
  for (const auto& p : ring) roster[p.slot - 1] = p;
  CHECK(CostumeCount(roster) == 2);
  for (int i = 0; i < kSeats; ++i) roster[i] = Spawn{i + 1, uint8_t(i % 8), 0, 0};
  CHECK(CostumeCount(roster) == 8);
  // TU6 builds a separate aligned buffer and empty resource ID per preset.
  constexpr uint32_t render = kRecords - 1024;
  StoreBE32(base + render, 8, 4096);
  StoreBE32(base + render, 12, 0x00520065);
  StoreBE32(base + render, 16, 0x006e005f);
  call(make_costume_pool, render, CostumeCount(roster));
  CHECK(render_buffers == 8 && LoadBE32(base + render, 4) == 8);
  CHECK(LoadBE32(base + render, 0) == kRecords);
  for (unsigned i = 0; i < 8; ++i) {
    CHECK(LoadBE32(base + kRecords, i * 8) == kRecords + 4096 * (i + 1));
    CHECK(LoadBE32(base + kRecords, i * 8 + 4) == 0xffffffff);
  }
  PlayerRegistry16 players;
  CHECK(!players.HasPlayers());
  Frame frame;
  frame.mask = 0x3f;
  constexpr auto manager = kHeap + InputPool::kBytes + 4096;
  // Real TU6 setter with the Havok boundary stubbed. The character
  // transform and both history buffers must agree after placement.
  constexpr uint32_t actor = manager + 128 * 1024, body = actor + 8192;
  constexpr uint32_t vt = body + 256, xyz = vt + 256;
  StoreBE32(base + actor, kLayoutTitleUpdate6.position_body, body);
  StoreBE32(base + body, 0, vt);
  StoreBE32(base + vt, 40, kPhysicsMove);
  StoreBE32(base + xyz, 0, 0x40600000);
  StoreBE32(base + xyz, 4, 0x40000000);
  StoreBE32(base + xyz, 8, 0xC0600000);
  call(position_agent, actor, xyz);
  CHECK(moved_body == body);
  for (auto offset : {272, 2256, 2320}) {
    for (int axis = 0; axis < 12; axis += 4)
      CHECK(LoadBE32(base + actor, offset + 48 + axis) == LoadBE32(base + xyz, axis));
  }
  CHECK(base[actor + 7005] && base[actor + 7006]);
  CHECK(!pool.Handler(0, 0, 0) && !pool.Handler(1, 2, 0) && !pool.Handler(1, 0, 80));
  CHECK(pool.Handler(16, 1, 79) + 112 == kHeap + InputPool::kBytes);
  for (unsigned i = 0; i < 80; ++i) {
    auto ctx = Registers(manager, i);
    device_action(ctx, base);
    CHECK(ctx.r3.u32 == manager + 492 + 20 * i);
    ctx = Registers(manager, i);
    network_action(ctx, base);
    CHECK(ctx.r3.u32 == manager + 12 + 24 * i);
  }
  // TU6 queries edge flags on the action handler, not the provider.
  // Give each slot a different handler for the same action.
  for (int s = 1; s <= 6; ++s) {
    auto h = pool.Handler(s, 0, 3);
    StoreBE32(base + pool.At(s).state[0], 3 * 24 + 12, h);
    base[h + 88] = s == 3;
    base[h + 89] = s == 4;
  }
  for (int s = 1; s <= 6; ++s) {
    auto ctx = Registers(pool.At(s).address, 3);
    action_pressed(ctx, base);
    CHECK(ctx.r3.u32 == (s == 3));
    ctx = Registers(pool.At(s).address, 3);
    action_released(ctx, base);
    CHECK(ctx.r3.u32 == (s == 4));
    StoreBE32(base + pool.At(s).state[0], 3 * 24 + 12, 0);
  }
  auto controller_at = [](int slot) { return uint32_t(manager + 4096 + slot * 8192); };
  ForEachSpawn(Start{7, 8, frame.mask}, [&](Spawn point) {
    const int s = point.slot;
    CHECK(players.Attach(s, {controller_at(s), 0, 0, point.x_mm / 1000, point.z_mm / 1000}));
    CHECK(!players.Attach(7, {controller_at(s)}));
    frame.pads[s - 1][s] = uint8_t(-s);
    frame.pads[s - 1][kRespawnChoice] = uint8_t(s);
    base[pool.At(s).pad + kActions] = 0xAB;
  });
  CHECK(players.Cluster(4).leaders == 1);
  auto apply = [&](auto... args) { call(apply_pad, args...); };
  CHECK(pool.Apply(base, frame, apply));
  for (int s = 1; s <= 6; ++s) {
    const auto p = pool.At(players.Slot(controller_at(s)));
    CHECK(base[p.pad + kActions] == 0xAB);
    CHECK(LoadBE32(base + p.address, 8) == p.state[0]);
    for (int j = 0; j < 80; ++j) {
      const auto action = base + p.address + 12 + 24 * j;
      CHECK(LoadBE32(action, 8) == (s == j ? uint32_t(-s) : 0));
      CHECK(action[4] == (s == j));
    }
  }
  frame.pads = {};
  CHECK(pool.Apply(base, frame, apply));
  for (int s = 1; s <= 6; ++s) CHECK(base[pool.At(s).address + 12 + 24 * s + 5] == 1);
  // Use TU6 registration and activation with real intrusive list heads and
  // one shared sector. The manager's two embedded trackers remain untouched.
  StoreBE32(base + kStreamingManager, 0, manager);
  StoreBE32(base + manager, 276, manager + 1024);
  StoreBE32(base + manager, 288, kPlayerTrackerVtable);
  auto activate = [&](auto... args) { call(set_streaming, args...); };
  CHECK(!players.UpdateStreaming(base, 4, activate));
  for (int s = 1; s <= 6; ++s) {
    const auto tracker = manager + 2048 + s * 160;
    const auto controller = controller_at(s);
    players.Find(s)->x = s * 200;
    players.Find(s)->z = 0;
    call(make_tracker, tracker);
    CHECK(LoadBE32(base + tracker, 8) == tracker + 4);
    const auto sentinel = LoadBE32(base + tracker, 116);
    CHECK(nodes.count(sentinel) == 1);
    CHECK(LoadBE32(base + sentinel, 0) == sentinel);
    StoreBE32(base + controller, 40, controller + 36);
    StoreBE32(base + controller, 44, controller + 36);
    CHECK(LoadBE32(base + tracker, 0) != kPlayerTrackerVtable);
    ConfigureTracker(base, manager, tracker, s - 1);
    CHECK(LoadBE32(base + tracker, 0) == kPlayerTrackerVtable);
    CHECK(LoadBE32(base + tracker, 8) == tracker + 4);
    call(register_tracker, tracker, controller, 0, 0);
    CHECK(LoadBE32(base + tracker, 36) == controller + 32);
    CHECK(base[tracker + 136] == 9);
    players.Find(s)->tracker = tracker;
    // The derived virtual compares XZ distance against a squared radius.
    const auto point = kSector + 1024;
    StoreBE32(base + kTrackerRadiusSquared, 0, std::bit_cast<uint32_t>(25.f));
    StoreBE32(base + tracker, 96, std::bit_cast<uint32_t>(float(s)));
    StoreBE32(base + tracker, 104, 0);
    StoreBE32(base + point, 0, std::bit_cast<uint32_t>(float(s + 3)));
    StoreBE32(base + point, 4, std::bit_cast<uint32_t>(500.f));
    for (float z : {4.f, 5.f}) {
      StoreBE32(base + point, 8, std::bit_cast<uint32_t>(z));
      auto query = Registers(tracker, point);
      tracker_contains(query, base);
      CHECK(query.r3.u32 == (z == 4.f));
    }
    // Single-node red-black tree in each tracker, all pointing at the
    // same sector. Only the manager's async work queue is stubbed.
    const auto node = next_node;
    call(allocate_node, 24);
    for (int offset : {0, 4, 8}) {
      StoreBE32(base + sentinel, offset, node);
      StoreBE32(base + node, offset, sentinel);
    }
    StoreBE32(base + tracker, 120, 1);
    StoreBE32(base + node, 12, 42);
    StoreBE32(base + node, 16, kSector);
    base[node + 20] = 1;
    call(sector_member, kSector, tracker, 1);
  }
  CHECK(players.UpdateStreaming(base, 4, activate));
  for (int s = 1; s <= 6; ++s)
    CHECK(base[players.Find(s)->tracker + 136] == (s <= 4 ? 15 : 9));
  CHECK(queued == 4 && LoadBE32(base + kSector, 240) == 15);
  CHECK(players.UpdateStreaming(base, 2, activate));
  CHECK(queued == 4 && LoadBE32(base + kSector, 240) == 3);
  CHECK(base[players.Find(3)->tracker + 136] == 9);
  CHECK(base[manager + 616] == 0);
  auto clusters = players.Cluster(4);
  CHECK(clusters.leaders == 15 && clusters.leader[5] == 4);
  players.Find(2)->x = 380;
  CHECK(players.Cluster(4).leader[1] == 1);
  // A peer crossing the radius must relinquish its own sector bit.
  // A duplicate tracker must fail before any membership changes.
  const auto tracker2 = players.Find(2)->tracker;
  players.Find(2)->tracker = players.Find(1)->tracker;
  CHECK(!players.UpdateStreaming(base, 2, activate));
  CHECK(LoadBE32(base + kSector, 240) == 3);
  players.Find(2)->tracker = tracker2;
  CHECK(players.UpdateStreaming(base, 2, activate));
  CHECK(LoadBE32(base + kSector, 240) == 5);
  players.Find(2)->x = 381;
  CHECK(players.UpdateStreaming(base, 2, activate));
  CHECK(LoadBE32(base + kSector, 240) == 3);
  CHECK(nodes.size() == 18);
  CHECK(LoadBE32(base + kSector, 244) == 63 && base[kSector + 248] == 6);
  const auto queued_before_unload = queued;
  CHECK(queued_before_unload == 6);  // trackers 3 and 2 were each reactivated once
  // The disabled trackers must forget the entity before TU6 clears
  // membership. Enabling them later must never queue it again.
  StoreBE32(base + kSector, 24, kSector + 512);
  StoreBE32(base + kSector, 516, 0x82200008);
  for (int s = 3; s <= 6; ++s) {
    const auto tracker = players.Find(s)->tracker;
    call(forget_tracked_entity, tracker, kSector);
    CHECK(LoadBE32(base + tracker, 120) == 0);
    call(set_streaming, tracker, 1);
    CHECK(queued == queued_before_unload);
  }
  // Simulate the native unregister reset for the four removed bits.
  StoreBE32(base + kSector, 244, 3);
  base[kSector + 248] = 2;
  CHECK(nodes.size() == 14);
  for (int s = 1; s <= 6; ++s) {
    const auto tracker = players.Find(s)->tracker;
    call(set_streaming, tracker, 0);
    call(release_tracker, tracker);
    CHECK(!(base[tracker + 136] & 8));
    call(destroy_tracker, tracker);
    CHECK(LoadBE32(base + controller_at(s), 40) == controller_at(s) + 36);
    CHECK(LoadBE32(base + controller_at(s), 44) == controller_at(s) + 36);
  }
  CHECK(LoadBE32(base + kSector, 240) == 0);
  CHECK(LoadBE32(base + kSector, 244) == 0 && base[kSector + 248] == 0);
  CHECK(nodes.empty());
  players.Detach(controller_at(1));
  CHECK(players.HasPlayers());
  CHECK(!players.Find(1) && players.Slot(controller_at(1)) == 0 && players.Cluster(4).leaders == 30);
  // Keep the engine index at 1. Exercise the title's actual member bind
  // and unbind calls against six independent maps at remote offset +36.
  // Swapping this global is safe in the single-threaded test fixture only.
  constexpr uint32_t network = kHeap + 0x320000;
  StoreBE32(base + kNetwork, 0, network);
  auto events = [](int s) { return uint32_t(kHeap + 0x330000 + 128 * s); };
  auto member = [](int s) { return uint32_t(kHeap + 0x340000 + 512 * s); };
  for (int s = 1; s <= 6; ++s) {
    const auto table = events(s);
    const auto head = next_node;
    call(allocate_node, 24);
    for (int off : {0, 4, 8}) StoreBE32(base + head, off, head);
    base[head + 20] = base[head + 21] = 1;
    StoreBE32(base + table, 40, head);
    StoreBE32(base + table, 48, 0xC0FFEE);
    StoreBE32(base + kEventManager, 0, table);
    base[member(s) + 312] = 1;
    call(bind_member, controller_at(s), member(s));
    CheckPrivateEvents(base, kLayoutTitleUpdate6, controller_at(s), member(s), table, kHeap + 0x310000);
    CHECK(LoadBE32(base + member(s), 484) == controller_at(s));
    CHECK(LoadBE32(base + controller_at(s), 8044) == 1);
    CHECK(!base[controller_at(s) + 8048]);
    CHECK(LoadBE32(base + table, 44) == 3);
  }
  CHECK(nodes.size() == 24);
  // Compare each pair with the guest broadcast, then run a single
  // six-controller update without swapping the network's member slots.
  CombatRoster city;
  for (int i = 0; i < 6; ++i) {
    const auto controller = city.controllers[i] = controller_at(i + 1);
    const auto character = city.characters[i] = kHeap + 0x350000 + i * 4096;
    StoreBE32(base + controller, 292, character + 32);
    StoreBE32(base + character, 3588, i % 3 == 1 ? 0 : kSector);
    base[controller + 7804] = 7;
  }
  for (uint8_t value : {1, 0}) {
    std::array<uint8_t, 6> expected{};
    for (int i = 0; i < 6; i += 2) {
      StoreBE32(base + network, 1048, member(i + 1));
      StoreBE32(base + network, 1052, member(i + 2));
      call(city_vehicle_flag, 0, value);
      for (int j : {i, i + 1}) {
        auto& flag = base[city.controllers[j] + 7804];
        expected[j] = flag;
        CHECK(flag == (j % 3 == 1 ? 7 : value));
        flag = 7;
      }
    }
    CityVehicleFlag(city, 3588, value,
        [&](uint32_t p) { return LoadBE32(base + p, 0); },
        [&](uint32_t p, uint8_t byte) { base[p] = byte; });
    for (int i = 0; i < 6; ++i) CHECK(base[city.controllers[i] + 7804] == expected[i]);
  }
  StoreBE32(base + kCityVehicleType, 0, 1234);
  auto car = [](int i) { return kTestCars + 8192 * i; };
  for (int i = 0; i < 6; ++i) {
    StoreBE32(base + city.characters[i], 3588, i == 2 ? 0 : car(i));
    StoreBE32(base + car(i), 52, car(i) + 256);
    StoreBE32(base + car(i), 260, 0x8220000C);
    StoreBE32(base + car(i), 5212, i == 3 ? 0 : car(i) + 5500);
    StoreBE32(base + car(i), 5544, i == 4 ? 0 : car(i) + 5600);
  }
  auto load = [&](uint32_t p) { return LoadBE32(base + p, 0); };
  auto store = [&](uint32_t p, uint8_t value) { base[p] = value; };
  for (uint8_t value : {1, 0}) {
    type_checks = 0;
    std::array<uint8_t, 6> expected{};
    for (int i = 0; i < 6; i += 2) {
      StoreBE32(base + network, 1048, member(i + 1));
      StoreBE32(base + network, 1052, member(i + 2));
      for (int j : {i, i + 1}) base[car(j) + 5709] = 7;
      call(city_vehicle_state, 0, value);
      for (int j : {i, i + 1}) {
        auto& flag = base[car(j) + 5709];
        expected[j] = flag;
        CHECK(flag == (j == 0 || j == 5 ? value : 7));
        flag = 7;
      }
    }
    CHECK(type_checks == 5);
    unsigned checks = 0;
    CityVehicleState(city, 3588, value, load,
        [&](uint32_t vehicle) { ++checks; return vehicle != car(1); }, store);
    CHECK(checks == type_checks);
    for (int i = 0; i < 6; ++i) CHECK(base[car(i) + 5709] == expected[i]);
  }
  // Detaching inside the virtual call must not write to the old vehicle.
  CityVehicleState(city, 3588, 1, load, [&](uint32_t vehicle) {
    if (vehicle == car(5)) StoreBE32(base + city.characters[5], 3588, 0);
    return true;
  }, store);
  CHECK(base[car(5) + 5709] == 0);
  StoreBE32(base + city.characters[5], 3588, car(5));
  StoreBE32(base + city.characters[2], 3588, car(2));
  StoreBE32(base + network, 1048, 0);
  StoreBE32(base + network, 1052, 0);
  // A released seat and a controller that changed characters since
  // the roster snapshot must not receive a stale broadcast.
  city.characters[2] = 0;
  StoreBE32(base + city.controllers[5], 292, city.characters[0] + 32);
  CityVehicleFlag(city, 3588, 1,
      [&](uint32_t p) { return LoadBE32(base + p, 0); },
      [&](uint32_t p, uint8_t byte) { base[p] = byte; });
  CHECK(base[city.controllers[0] + 7804] == 1);
  CHECK(base[city.controllers[2] + 7804] == 0);
  CHECK(base[city.controllers[5] + 7804] == 0);
  for (int s : {4, 1, 6, 3, 5, 2}) {
    const auto table = events(s);
    StoreBE32(base + kEventManager, 0, table);
    const auto first = LoadBE32(base + LoadBE32(base + table, 40), 0);
    CHECK(LoadBE32(base + first, 12) == 3);
    CHECK(LoadBE32(base + first, 16) == controller_at(s) + 2724);
    call(bind_member, controller_at(s), 0);
    CHECK(LoadBE32(base + member(s), 484) == 0);
    CHECK(LoadBE32(base + table, 44) == 0);
    CHECK(LoadBE32(base + table, 48) == 0xC0FFEE);
    call(destroy_tree, table + 36);
  }
  CHECK(nodes.empty());
  return check::Finish("mp16_guest_tu6_tests");
}
