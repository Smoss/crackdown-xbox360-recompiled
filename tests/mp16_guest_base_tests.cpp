#include <bit>
#include <cstdio>
#include <cstdlib>
#include <set>

#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"
#include "mp16/players.h"
#include "mp16/ai.h"
#include "mp16/gangs.h"
#include "guest/mp16_events.h"
#include "guest/mp16_camera.h"
#include "guest/mp16_world.h"
#include "guest/mp16_actions.h"
#include "guest/mp16_animation.h"
#include "guest/mp16_grid.h"
#include "guest/mp16_crowd.h"
#include "guest/mp16_save.h"

using namespace crackdown;
using namespace crackdown::mp16;
using namespace guest_test;

REX_EXTERN(allocate_action) { AllocateAction(ctx); }

static constexpr auto manager = kHeap + 4096, sector = kHeap + 8192;
static uint32_t next_node = kHeap + 0x200000;
static std::set<uint32_t> nodes;
static unsigned queued = 0;

// TU0 allocates the two 24-byte sentinels through distinct helpers.
// The second helper initializes the red-black tree flags itself.
static uint32_t Allocate() {
  const auto node = next_node;
  next_node += 32;
  CHECK(nodes.insert(node).second);
  return node;
}
static uint32_t pending_controller, pending_member, moved_body;
REX_EXTERN(allocate_camera_node) { AllocateCameraNode(ctx); }
REX_EXTERN(move_havok) { moved_body = ctx.r3.u32; }
REX_EXTERN(register_debug) { CHECK(false); }
REX_EXTERN(allocate_controller) {
  CHECK(ctx.r7.u32 == 1 && pending_controller);
  ctx.r3.u64 = pending_controller;
  pending_controller = 0;
}
// Leave the guest string allocator outside the fixture. Check the
// destination boundaries of the adjacent name and dynamic string.
REX_EXTERN(temp_string) {}
REX_EXTERN(copy_string) { CHECK(ctx.r3.u32 == pending_member + kLayoutBase.member_name + 32); }
REX_EXTERN(init_string) {
  if (!ctx.r4.u32) CHECK(ctx.r3.u32 == pending_member + kLayoutBase.member_name + 32);
}
REX_EXTERN(copy_name) {
  CHECK(ctx.r3.u32 == pending_member + kLayoutBase.member_name && ctx.r5.u32 == 15);
}
REX_EXTERN(gang_transition) {
  CHECK(ctx.r4.u32 < 2);
  base[ctx.r3.u32 + kLayoutBase.gang_active + ctx.r4.u32] = ctx.r5.u8;
}
REX_EXTERN(water_floor) { ctx.f1.f64 = std::floor(ctx.f1.f64); }
REX_EXTERN(fixed_delta) { ctx.f1.f64 = 1.0 / 30.0; }
REX_EXTERN(new_sector_node) { ctx.r3.u64 = Allocate(); }
REX_EXTERN(new_reference_node) {
  ctx.r3.u64 = Allocate();
  base[ctx.r3.u32 + 20] = 1;
}
REX_EXTERN(begin_free) { CHECK(nodes.erase(ctx.r4.u32) == 1); }
REX_EXTERN(end_free) {}
REX_EXTERN(queue_sector) {
  CHECK(ctx.r3.u32 == manager && ctx.r4.u32 == sector);
  ++queued;
}

constexpr auto respawn_actor = kHeap + 0xA00000, respawn_owner = respawn_actor + 16384;
constexpr auto respawn_camera = respawn_owner + 8192, spawn_matrix = respawn_camera + 8192;
static int spawn_calls;
REX_EXTERN(forward_event) {}
REX_EXTERN(find_controller) {
  CHECK(ctx.r3.u32 == respawn_actor);
  ctx.r3.u64 = respawn_owner;
}
REX_EXTERN(reset_character) { CHECK(ctx.r3.u32 == respawn_actor); }
REX_EXTERN(respawn_physics) {
  CHECK(ctx.r3.u32 == respawn_actor + 5168);
  for (int offset = 0; offset < 64; offset += 4)
    CHECK(LoadBE32(base + ctx.r4.u32, offset) == LoadBE32(base + spawn_matrix, offset));
  ++spawn_calls;
}
REX_EXTERN(reset_view) { CHECK(ctx.r3.u32 == respawn_camera); }
REX_EXTERN(notify_spawn) { CHECK(ctx.r4.u32 == respawn_owner); }
REX_EXTERN(refresh_streaming) { CHECK(ctx.r3.u32 == manager); }

constexpr uint32_t kActorIdentity = 0x82200040;
constexpr uint32_t kDisplayQuery = 0x82200004, kDisplayNotify = 0x82200008;
static uint32_t notified_controller, notified_value;
void GuestIndirectCall(PPCContext& ctx, uint8_t* base, uint32_t target) {
  if (AnimationVirtual(ctx, base, target)) return;
  if (SkillVirtual(ctx, base, target, kLayoutBase)) return;
  if (FacingVirtual(ctx, target)) return;
  if (guest_test::CrowdVirtual(ctx, target)) return;
  if (WorldVirtual(ctx, base, target, kLayoutBase)) return;
  if (target == kGridRadius || target == kGridHeight) {
    ctx.f1.f64 = 150.;
    return;
  }
  if (CameraVirtual(ctx, target)) return;
  if (target == 0x82200020) {
    CHECK(ctx.r3.u32 == respawn_actor || ctx.r3.u32 == respawn_camera);
    ctx.r3.u64 = 1;
    return;
  }
  if (target == kActorIdentity) {
    // The vehicle branch compares the two +24 interfaces by identity.
    ctx.r3.u64 = ctx.r3.u32 - 24;
    return;
  }
  if (target == 0x82200018) {
    ctx.r3.u64 = ctx.r4.u32 - 32 + 320;
    return;
  }
  if (target == kDisplayQuery) {
    ctx.r3.u64 = 0;
    return;
  }
  if (target == kDisplayNotify) {
    notified_controller = ctx.r3.u32;
    notified_value = ctx.r4.u32;
    return;
  }
  std::fprintf(stderr, "unexpected guest virtual call %08x\n", target);
  std::exit(1);
}
void GuestUnexpected(const char* name) {
  std::fprintf(stderr, "unexpected %s\n", name);
  std::exit(1);
}

static void TestGangBanks(uint8_t* base) {
  constexpr auto owner = kHeap + 0x700000, timer = owner + 512, address = owner + 4096;
  auto* gang = base + address;
  StoreBE32(base + kLayoutBase.gang_manager, 0, owner);
  StoreBE32(base + owner, 128, owner + 148);
  StoreBE32(base + owner, 144, address);
  StoreBE32(base + owner, 148, address + 16384);
  StoreBE32(base + 0x820722CC, 0, std::bit_cast<uint32_t>(1.f));
  StoreBE32(base + 0x82072038, 0, std::bit_cast<uint32_t>(30.f));
  StoreBE32(base + 0x820ED518, 0, 0x4e6e6b28);
  StoreBE32(gang, 56, 2);
  StoreBE32(gang, 64, 1);
  StoreBE32(gang, 68, 1);
  StoreBE32(gang, 72, 2);
  for (float initial : {1.f, 2.f}) {
    GangThreat agent{initial};
    StoreBE32(gang, 80, std::bit_cast<uint32_t>(initial));
    StoreBE32(gang, 60, 0);
    StoreBE32(base + timer, 12, 0);
    for (uint32_t pass = 0; pass < 360; ++pass) {
      const auto now = (pass / 2 + 1) * 1000 / 30;
      const auto delta = now - LoadBE32(base + timer, 12);
      StoreBE32(base + kLayoutBase.gang_clock, 0, now);
      auto ctx = Registers(timer);
      gang_decay(ctx, base);
      agent.Advance(gang, delta, kLayoutBase.gang_pause);
      CHECK(LoadBE32(gang, 60) == agent.elapsed);
      CHECK(LoadBE32(gang, 80) == std::bit_cast<uint32_t>(agent.rating));
      CHECK(bool(gang[88]) == agent.active);
    }
    CHECK(!agent.active && agent.rating == 0);
  }
  // The base event has no TU6 controller eligibility calls. Rotate
  // the remote bank through every seat using the native type-zero case.
  CombatRoster roster;
  roster.session = 42;
  for (int s = 0; s < kSeats; ++s) roster.controllers[s] = 100 + s;
  StoreBE32(gang, 80, std::bit_cast<uint32_t>(1.f));
  StoreBE32(gang, 92, 0xdeadbeef);
  GangTable table;
  table.Sync(roster, base, {address}, 1, kLayoutBase);
  auto& g = table.gangs[0];
  for (int i = 1; i < kSeats; ++i) {
    const auto flag = gang[89];
    g.Begin(gang, i);
    auto ctx = Registers(owner, 0, 0, 1, 0);
    gang_event(ctx, base);
    g.End(gang, i, flag);
    CHECK(g.agents[i].rating == 1.f && g.agents[0].rating == 1.f);
    CHECK(LoadBE32(gang, 92) == 0xdeadbeef);
  }
  g.agents[15].rating = 2;
  table.Advance(base, 0, [](auto, int bank, bool active, int seat) {
    CHECK(bank == 1 && active && seat == 16);
  });
  std::array<int, kSeats> regions{};
  regions[15] = 4;
  gang[12193] = 0xa0;
  g.Route(gang, regions, 4);
  CHECK(g.owners[1] == 16 && gang[12193] == 0xa2 && gang[89] == 1);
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
  CHECK(LoadBE32(gang, 84) == std::bit_cast<uint32_t>(2.f));
  StoreBE32(base + kLayoutBase.gang_manager, 0, 0);
}

int main() {
  auto* base = ReserveGuestMemory();
  if (!base) return 1;
  CheckPersonalRecords(base, kLayoutBase);
  CheckWorld(base, kLayoutBase);
  CheckAgentAnimation(base, kLayoutBase);
  CheckActions(base, kLayoutBase);
  TestGrid(base);
  CheckTrackerOwner(base, kLayoutBase);
  CheckCrowd(base, kLayoutBase);
  CheckLocalViews(base, kLayoutBase);
  TestGangBanks(base);
  auto call = [&](auto fn, auto... args) {
    auto ctx = Registers(args...);
    fn(ctx, base);
    return ctx.r3.u32;
  };
  auto word = [&](uint32_t address, uint32_t value) { StoreBE32(base + address, 0, value); };
  auto number = [&](uint32_t address, float value) { word(address, std::bit_cast<uint32_t>(value)); };
  InputPool pool;
  CHECK(pool.Bind(kHeap + 0x100000));
  word(kLayoutBase.action_count, kActions);
  pool.Initialize([&](auto p) { call(make_provider, p); }, [&](auto p) { call(make_state, p); },
                  [&](auto... args) { call(bind_state, args...); });
  Frame frame{};
  frame.mask = 0xffff;
  for (int s = 1; s <= kSeats; ++s) frame.pads[s - 1][kActions - s] = uint8_t(-s);
  auto apply = [&](auto... args) { call(apply_pad, args...); };
  CHECK(pool.Apply(base, frame, apply));
  frame.mask = 0x5555;
  frame.pads = {};
  CHECK(pool.Apply(base, frame, apply));
  for (int s = 1; s <= kSeats; ++s) {
    const auto p = pool.At(s);
    CHECK(LoadBE32(base + p.address, 8) == p.state[0]);
    for (size_t j = 0; j < kActions; ++j) {
      const auto action = base + p.address + 12 + 24 * j;
      const bool active = j == kActions - s;
      const bool released = active && (frame.mask & Bit(s));
      CHECK(LoadBE32(action, 8) == (active && !released ? uint32_t(-s) : 0));
      CHECK(action[4] == (active && !released));
      CHECK(action[5] == released);
    }
  }
  // Unlike TU6 the base game has no render option that disables wave
  // sampling. Hold the same mean and alternate its two texture buffers.
  constexpr auto ocean = kHeap + 0xB00000, probe = ocean + 1024;
  word(kLayoutBase.water_manager, ocean);
  number(ocean + 260, -1.f);
  number(ocean + 264, 1.f);
  number(0x820ED560, 128.f);
  number(0x8206F3D4, 1.f / 255.f);
  number(0x8207047C, .5f);
  for (int layer = 0; layer < 2; ++layer) {
    number(kWaveLayers + 24 + 28*layer, 1.f);
    word(ocean + 344 + 4*layer, ocean + 16384);
    word(ocean + 352 + 4*layer, ocean + 32768);
  }
  base[ocean + 32768] = 255;
  for (int phase = 0; phase < 2; ++phase) {
    word(ocean + 360, phase);
    auto ctx = Registers(ocean, probe, uint32_t(-1));
    water_height(ctx, base);
    const float wave = std::fma(phase ? 0.f : 255.f, 1.f / 255.f, -.5f);
    CHECK(ctx.f1.f64 == (-1.f + wave) + wave);
    CHECK(LoadBE32(base + ocean, 260) == std::bit_cast<uint32_t>(-1.f));
  }
  word(kLayoutBase.water_manager, 0);
  word(kLayoutBase.streaming, manager);
  // Run the base character's event dispatch and controller state change.
  // Supply an attached camera and stop at the physics and UI boundaries.
  constexpr auto spawn_vt = spawn_matrix + 256, event = spawn_vt + 2048;
  for (int offset : {104, 124, 196, 468, 1028, 1288}) word(spawn_vt + offset, 0x82200020);
  word(respawn_camera, spawn_vt);
  word(respawn_actor, spawn_vt);
  word(respawn_owner + 292, respawn_actor + 32);
  word(respawn_owner + kLayoutBase.controller_camera, respawn_camera);
  word(kLayoutBase.respawn_event, 0x4321);
  word(event, 0x4321);
  word(event + 4, spawn_matrix);
  for (int offset : {0, 20, 40, 60}) number(spawn_matrix + offset, 1.f);
  number(spawn_matrix + 48, 30.5f);
  number(spawn_matrix + 52, 12.f);
  number(spawn_matrix + 56, -93.f);
  call(respawn_agent, respawn_actor + 24, event);
  CHECK(spawn_calls == 1);
  CHECK(LoadBE32(base + respawn_owner, kLayoutBase.controller_spawn_state) == 1);
  for (int i = 0; i < 16; i += 4)
    CHECK(LoadBE32(base + respawn_actor, 4192 + i) == LoadBE32(base + spawn_matrix, 48 + i));
  word(manager + 276, manager + 1024);
  word(manager + 288, kPlayerTrackerVtable);
  constexpr auto point = sector + 1024;
  number(kTrackerRadiusSquared, 25.f);
  number(point + 4, 500.f);
  constexpr auto first = kHeap + 16384;
  for (int i = 0; i < kSeats; ++i) {
    const auto tracker = first + 160*i, controller = first + 4096 + 128*i;
    word(controller + 40, controller + 36);
    word(controller + 44, controller + 36);
    call(make_tracker, tracker);
    CHECK(LoadBE32(base + tracker, 8) == tracker + 4);
    ConfigureTracker(base, manager, tracker, i);
    call(register_tracker, tracker, controller, 0, 0);
    CHECK(LoadBE32(base + tracker, 36) == controller + 32);
    CHECK(base[tracker + 136] == 9);
    number(tracker + 96, float(i));
    number(point, float(i + 3));
    for (float z : {4.f, 5.f}) {
      number(point + 8, z);
      CHECK(call(tracker_contains, tracker, point) == (z == 4.f));
    }
    const auto sentinel = LoadBE32(base + tracker, 116);
    CHECK(nodes.count(sentinel) == 1 && LoadBE32(base + sentinel, 0) == sentinel);
    const auto node = Allocate();
    for (int offset : {0, 4, 8}) {
      word(sentinel + offset, node);
      word(node + offset, sentinel);
    }
    word(tracker + 120, 1);
    word(node + 12, 42);
    word(node + 16, sector);
    base[node + 20] = 1;
    call(sector_member, sector, tracker, 1);
    call(set_streaming, tracker, 1);
    CHECK(LoadBE32(base + sector, 240) == (2u << i) - 1);
  }
  CHECK(queued == kSeats && nodes.size() == 3*kSeats);
  CHECK(LoadBE32(base + sector, 244) == 0xffff && base[sector + 248] == kSeats);
  for (int i = kSeats - 1; i >= 0; --i) {
    const auto tracker = first + 160*i, controller = first + 4096 + 128*i;
    call(set_streaming, tracker, 0);
    call(release_tracker, tracker);
    call(destroy_tracker, tracker);
    CHECK(LoadBE32(base + sector, 240) == (1u << i) - 1);
    CHECK(LoadBE32(base + sector, 244) == (1u << i) - 1);
    CHECK(LoadBE32(base + controller, 40) == controller + 36);
    CHECK(LoadBE32(base + controller, 44) == controller + 36);
  }
  CHECK(nodes.empty() && base[sector + 248] == 0 && base[manager + 616] == 0);

  // Constants read by the actual base-game fade function.
  number(0x820722CC, 1.f);
  number(0x8207288C, 10.f);
  StoreBE64(base + 0x820ED510, 0, std::bit_cast<uint64_t>(1.));
  base[manager + 616] = 1;
  number(point + 8, 0.f);
  number(kLayoutBase.fade_radius, 100.f);
  for (float scale : {.5f, 1.f, 1.5f}) {
    number(kLayoutBase.fade_scale, scale);
    for (float x : {0.f, 75.f, 90.f, 95.f, 99.f, 100.f, 101.f}) {
      number(point, x);
      auto ctx = Registers(manager + 288, point);
      tracker_fade(ctx, base);
      CHECK(std::abs(ctx.f1.f64 - TrackerFade(x*x, 100.f, scale)) < .00001);
    }
  }
  constexpr auto actor = kHeap + 0x300000, xyz = actor + 16384, body = xyz + 256;
  word(actor + kLayoutBase.position_body, body);
  number(xyz, 3.5f);
  number(xyz + 4, 2.f);
  number(xyz + 8, -3.5f);
  call(position_agent, actor, xyz);
  CHECK(moved_body == body);
  for (int offset : {272 + 48, 4032 + 48, 4096 + 48, 1344 + 336})
    for (int axis = 0; axis < 12; axis += 4)
      CHECK(LoadBE32(base + actor, offset + axis) == LoadBE32(base + xyz, axis));
  CHECK(base[actor + 4229] && base[actor + 4230]);

  // The base game resolves an intrusive link to the controller before
  // notifying it. An agent with no controller must still become visible.
  constexpr auto actor_vt = body + 256, owner = actor_vt + 1024, owner_vt = owner + 8192;
  word(actor, actor_vt);
  word(actor_vt + 1008, kDisplayQuery);
  word(owner, owner_vt);
  word(owner_vt + 120, kDisplayNotify);
  CHECK(call(display_agent, actor, 1) == 1);
  CHECK((base[actor + 187] & 2) && !notified_controller);
  word(actor + kLayoutBase.character_owner, owner + kLayoutBase.owner_bias);
  CHECK(call(display_agent, actor, 1) == 1);
  CHECK(notified_controller == owner && notified_value == 1);

  // Use the base game's remote branch, never the local campaign member.
  word(kNetwork, kHeap + 0x40000);
  constexpr auto table = [](int i) { return kHeap + 0x50000 + i*128; };
  constexpr auto member = [](int i) { return kHeap + 0x60000 + i*512; };
  constexpr auto agent = [](int i) { return kHeap + 0x70000 + i*8192; };
  for (int i = 0; i < kSeats; ++i) {
    const auto sentinel = Allocate();
    for (int offset : {0, 4, 8}) word(sentinel + offset, sentinel);
    base[sentinel + 20] = base[sentinel + 21] = 1;
    word(table(i) + 40, sentinel);
    word(table(i) + 48, 0xC0FFEE);
    word(kEventManager, table(i));
    pending_member = member(i);
    pending_controller = agent(i);
    CHECK(call(make_member, member(i)) == member(i));
    word(member(i) + kLayoutBase.member_controller, 0xDEADBEEF);
    word(member(i) + kLayoutBase.member_data, 0xDEADBEEF);
    base[member(i) + kLayoutBase.member_ready] = 1;
    word(member(i) + kLayoutBase.member_name + 28, 0xffffffff);
    call(reset_member, member(i));
    CHECK(!LoadBE32(base + member(i), kLayoutBase.member_controller));
    CHECK(!LoadBE32(base + member(i), kLayoutBase.member_data));
    CHECK(!base[member(i) + kLayoutBase.member_ready]);
    CHECK(LoadBE32(base + member(i), kLayoutBase.member_name + 28) == 0xffff0000);
    base[member(i) + 312] = 1;
    CHECK(call(create_controller, 0, 1, member(i), member(i) + kLayoutBase.member_name) == agent(i));
    CHECK(!pending_controller && base[member(i) + 320] == 1);
    CHECK(LoadBE32(base + kLayoutBase.remote, 0) == agent(i));
    CheckPrivateEvents(base, kLayoutBase, agent(i), member(i), table(i), 0);
    CHECK(LoadBE32(base + member(i), 476) == agent(i));
    CHECK(LoadBE32(base + agent(i), 4896) == member(i));
    CHECK(LoadBE32(base + agent(i), 5904) == 1 && !base[agent(i) + 5908]);
    CHECK(LoadBE32(base + table(i), 44) == 2);
  }
  // Compare native two-member lookups with the same roster used for
  // expanded queries. The virtual position callback returns the fixture's
  // aligned position at controller +320.
  constexpr auto network = kHeap + 0x40000, query = network + 4096;
  constexpr auto targets = query + 128, position_vt = targets + 256;
  word(position_vt + 12, 0x82200018);
  CombatRoster roster;
  AgentDistances scene;
  for (int i = 0; i < kSeats; ++i) {
    roster.controllers[i] = agent(i);
    word(agent(i) + 32, position_vt);
    word(agent(i) + 292, agent(i) + 32);
    number(agent(i) + 320, 10.f * i);
    scene.agents[i] = {10.f * i, 0, 0};
    scene.agents[i].health = 1;
  }
  word(network + 1048, member(0));
  word(network + 1052, member(1));
  for (int i = 0; i < 2; ++i)
    CHECK(call(indexed_agent, i) == IndexedController(roster, i, false, 0));
  CHECK(!call(indexed_agent, 2) && !call(indexed_agent, UINT32_MAX));
  for (float x : {0.f, 4.f, 5.f, 6.f, 10.f}) {
    number(query, x);
    const auto match = scene.Nearest({x, 0, 0}, 3);
    CHECK(match.slot && call(nearest_agent, query) == roster.controllers[match.slot - 1]);
  }
  // Use the game's driver lookup for the two original seats. Its network
  // scan cannot return the remaining drivers, so resolve only those misses.
  {
    constexpr auto event = network + 0x2000, car = event + 0x1000, seats = car + 0x1000;
    word(position_vt + 4, kActorIdentity);
    word(event + kLayoutBase.ai_subject, 0);
    word(event + kLayoutBase.ai_vehicle, car);
    word(car + kLayoutBase.vehicle_seats, seats);
    auto drivers = roster;
    drivers.session = 1;
    for (int i = 0; i < kSeats; ++i) {
      const auto actor_body = drivers.characters[i] = kHeap + 0xC0000 + 8192*i;
      word(agent(i) + 24, position_vt);
      word(agent(i) + 292, actor_body + 32);
      word(actor_body + kLayoutBase.character_owner, agent(i) + kLayoutBase.owner_bias);
      word(actor_body + kLayoutBase.character_vehicle, car);
      word(agent(i) + kLayoutBase.controller_tracker, network + 0x5000 + i * 64);
      word(seats + kLayoutBase.driver_link, agent(i) + 32);
      const auto native = call(ai_tracker_owner, event);
      CHECK(native == (i < 2 ? agent(i) : 0u));
      const auto extra = ExtraTrackerOwner(drivers, kLayoutBase, event,
          [&](uint32_t object, uint32_t offset) { return LoadBE32(base + object, offset); });
      CHECK((native ? native : extra) == agent(i));
      word(agent(i) + 292, agent(i) + 32);
    }
    word(seats + kLayoutBase.driver_link, 0);
    CHECK(!call(ai_tracker_owner, event));
  }
  word(targets + 16, targets + 40);
  word(targets + 32, agent(1));
  word(targets + 36, agent(2));
  for (int mask = 0; mask < 4; ++mask) {
    CrowdPool crowd;
    for (int i = 1; i <= 2; ++i) {
      const bool eligible = mask & (1 << (i - 1));
      base[agent(i) + kLayoutBase.crowd_eligible] = eligible;
      crowd.Add(agent(i), scene.Nearest(scene.agents[i], 1), eligible);
    }
    CHECK(call(crowd_candidate, targets) == crowd.Recycle(1, agent(1)));
  }
  word(network + 1048, 0);
  word(network + 1052, 0);
  CHECK(nodes.size() == 3*kSeats);
  for (int n = 0; n < kSeats; ++n) {
    const int i = (5*n) % kSeats;
    word(kEventManager, table(i));
    const auto head = LoadBE32(base + table(i), 40);
    const auto first_node = LoadBE32(base + head, 0);
    const auto last_node = LoadBE32(base + head, 8);
    CHECK(LoadBE32(base + first_node, 12) == 3 && LoadBE32(base + first_node, 16) == agent(i) + 2740);
    CHECK(LoadBE32(base + last_node, 12) == 16 && LoadBE32(base + last_node, 16) == agent(i) + 2852);
    call(bind_member, agent(i), 0);
    CHECK(LoadBE32(base + member(i), 476) == 0 && LoadBE32(base + agent(i), 4896) == 0);
    CHECK(LoadBE32(base + table(i), 44) == 0 && LoadBE32(base + table(i), 48) == 0xC0FFEE);
    call(destroy_tree, table(i) + 36);
  }
  CHECK(nodes.empty());
  return check::Finish("mp16_guest_base_tests");
}
