#include "lockstep16/engine.h"
#include "mp16/lobby.h"
#include "mp16/campaign.h"
#include "mp16/boss_notices.h"
#include "mp16/combat.h"
#include "mp16/race.h"
#include "mp16/menu_pad.h"
#include "mp16/ai.h"
#include "mp16/audio.h"
#include "mp16/players.h"
#include "mp16/presence.h"
#include "mp16/world.h"
#include "mp16/join.h"
#include "mp16/checkpoint_transfer.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <sstream>

using namespace crackdown::mp16;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%d: %s\n", __LINE__, #x); std::abort(); } } while (0)

namespace {
Pad Sample(int slot, uint32_t tick) {
  Pad pad;
  for (size_t i = 0; i < pad.size(); ++i) pad[i] = uint8_t(slot * 37 + tick + i);
  return pad;
}

struct Packet { int source, dest; Bytes data; };

void TestAiTrackerOwner() {
  for (const auto* layout : {&crackdown::kLayoutBase, &crackdown::kLayoutTitleUpdate6}) {
    CombatRoster roster{1};
    std::map<uint32_t, uint32_t> words;
    constexpr uint32_t query = 0x1000, vehicle = 0x2000, seats = 0x3000;
    auto owner = [&]() {
      return ExtraTrackerOwner(roster, *layout, query, [&](uint32_t object, uint32_t offset) {
        return words[object + offset];
      });
    };
    CHECK(!owner());
    words[query + layout->ai_vehicle] = vehicle;
    words[vehicle + layout->vehicle_seats] = seats;
    for (int i = 0; i < kSeats; ++i) {
      const auto controller = roster.controllers[i] = 0x10000 + i * 0x10000;
      const auto body = roster.characters[i] = controller + 0x4000;
      const auto expected = i < 2 ? 0u : controller;
      words[controller + 292] = body + 32;
      words[body + layout->character_owner] = controller + layout->owner_bias;
      words[controller + layout->controller_tracker] = controller + 0x8000;
      words[query + layout->ai_subject] = body;
      CHECK(owner() == expected);
      words[query + layout->ai_subject] = 0;
      words[seats + layout->driver_link] = body + 32;
      CHECK(owner() == expected);
      words[seats + layout->driver_link] = controller + 32;
      words[body + layout->character_vehicle] = vehicle + 4;
      CHECK(!owner());
      words[body + layout->character_vehicle] = vehicle;
      CHECK(owner() == expected);
      words[query + layout->ai_subject] = roster.characters[0];
      CHECK(!owner());
      words[query + layout->ai_subject] = 0;
      words[controller + layout->controller_tracker] = 0;
      CHECK(!owner());
      words[controller + layout->controller_tracker] = controller + 0x8000;
      words[controller + 292] = 0;
      CHECK(!owner());
      words[controller + 292] = body + 32;
      words[body + layout->character_owner] = 0;
      CHECK(!owner());
      words[seats + layout->driver_link] = 0;
    }
  }
}

void TestRocketTag() {
  RocketTag tag;
  CombatState combatants;
  CombatRoster r{14, true};
  r.host = true;
  r.tick = 5;
  constexpr uint16_t seats = Bit(1) | Bit(3) | Bit(16);
  r.tag = tag.Advance(true, seats, 0, 0);
  CHECK(r.tag == 1 && tag.tagged_slot == 0);
  for (int i = 0; i < kSeats; ++i) {
    r.controllers[i] = 100 + i;
    r.characters[i] = 200 + i;
  }
  for (int seat = 1; seat <= kSeats; ++seat) {
    CHECK(r.EntityId(r.characters[seat-1]) == seat);
    CHECK(r.EntityId(r.controllers[seat-1]) == seat + kSeats);
    CHECK(r.Entity(r.EntityId(r.controllers[seat-1])) == r.controllers[seat-1]);
  }
  CHECK(!r.EntityId(99) && !r.Entity(0) && !r.Entity(33));
  combatants.store(r);
  combatants.Hit(r, 100, 200, 7, 10);
  combatants.Hit(r, 102, 215, 9, 10);
  combatants.Hit(r, 102, 200, 8, 10);
  combatants.Hit(r, 102, 200, 9, 0);
  combatants.Hit(r, 115, 200, 7, 10);
  CHECK(!combatants.TakeHits(14, 1, 0, seats));
  ++r.tick;
  combatants.store(r);
  CHECK(!combatants.TakeHits(15, 1, 0, seats));
  CHECK(tag.Advance(true, seats, 7, combatants.TakeHits(14, 1, 0, seats)) == 16);
  CHECK(tag.tagged_slot == 15);
  CHECK(tag.Advance(true, seats, 36, Bit(3)) == 16);
  CHECK(tag.Advance(true, seats, 37, Bit(3) | Bit(1)) == 1);
  CHECK(tag.Advance(true, seats, 67, Bit(16)) == 16);
  CHECK(tag.Advance(true, seats & ~Bit(16), 68, 0) == 1);
  CHECK(!tag.Advance(false, seats, 70, 0));
  CHECK(!tag.Advance(true, Bit(1), 71, 0));
  Frame frame{1, seats, true, 4};
  for (int i : {1, 3, 16}) {
    frame.tag = uint8_t(i);
    CHECK(Frame::Decode(5, frame.Bundle(5)) == frame);
  }
  const auto hash = frame.NextHash();
  frame.launchers = true;
  CHECK(frame.NextHash() != hash);
  CHECK(Frame::Decode(5, frame.Bundle(5)) == frame);
  frame.tag = 0;
  CHECK(frame.Bundle(5).empty());
  frame.launchers = false;
  frame.tag = 129;
  CHECK(frame.Bundle(5).empty());
  frame.tag = 0;
  CHECK(frame.NextHash() != hash);
  auto packet = frame.Bundle(5);
  for (auto invalid : {2, 5, 35, 64, 65, 131, 255}) {
    packet[11] = uint8_t(invalid);
    CHECK(!Frame::Decode(5, packet));
  }
}

void TestKeys() {
  Pad pad{};
  pad[kRoomSave] = 2;
  MenuPad::ApplyKeys(pad, 32 | 32768 | 2 | 4);
  MenuPad::ApplyKeys(pad, 0);
  CHECK(pad[59] && pad[74] && pad[75] && pad[77]);
  CHECK(!pad[73] && !pad[76] && pad[kRoomSave] == 2);
  MenuPad::ApplyKeys(pad, 1 | 8);
  CHECK(pad[73] && pad[76]);
  for (unsigned tick = 0; tick < 420; ++tick) {
    const auto button = MenuPad::KeysXpButtons(tick, 4);
    CHECK(!MenuPad::KeysXpButtons(tick, 3));
    if (tick < 240 || tick >= 300 || tick % 15 >= 4) CHECK(!button);
    else CHECK(button == (tick < 255 || tick >= 285 ? 32 : tick < 270 ? 2 : 32768));
  }
  unsigned row = 0;
  std::vector<unsigned> selections;
  for (unsigned tick = 0; tick < 2400; ++tick) {
    const auto action = MenuPad::PatrolButtons(tick, 3);
    CHECK(!MenuPad::PatrolButtons(tick, 1) && !MenuPad::PatrolButtons(tick, 4));
    if (tick < 2070 || tick >= 2310 || tick % 15 >= 4) CHECK(!action);
    else if (tick % 15 == 0) {
      if (action == 2) ++row;
      else if (action == 32768) selections.push_back(row);
      else CHECK(action == 32 && (tick == 2070 || tick == 2295));
    }
  }
  CHECK(selections == std::vector<unsigned>({6, 6, 6, 6, 9}));
  for (unsigned tick = 1200; tick <= 1260; ++tick) {
    CHECK(!MenuPad::KeysSmokeButtons(tick, 3, 4));
    CHECK(MenuPad::KeysSmokeButtons(tick, 3, 4, true) == MenuPad::KeysSmokeButtons(tick-1080, 3, 4));
    CHECK(!MenuPad::KeysSmokeButtons(tick, 4, 4, true));
  }
  for (int seats : {4, 6}) {
    int index = 0;
    std::vector<int> used;
    for (unsigned tick = 120; tick <= 480; tick += 15) {
      auto buttons = MenuPad::KeysSmokeButtons(tick, seats, seats);
      CHECK(!MenuPad::KeysSmokeButtons(tick + 4, seats, seats));
      if (buttons == 2) ++index;
      if (buttons == 32768) used.push_back(index);
    }
    CHECK((used == std::vector<int>{1, 13, 20}));
  }
}

void TestRace() {
  CHECK(MenuPad::Stick(MenuPad::Left) == 0x8001);
  CHECK(MenuPad::Stick(MenuPad::Right) == 0x7fff);
  CHECK(MenuPad::Stick(MenuPad::Accelerate | MenuPad::Left | (8192u << 16)) == 0xe000);
  CHECK(MenuPad::Stick(MenuPad::Brake | MenuPad::Right | (8192u << 16)) == 0x2000);
  Car car;
  car.position = {5, 0, 5};
  CHECK(!GateBearing(car, {5, 0, 10}));
  car.basis[2] = {0, 0, 1};
  CHECK(GateBearing(car, {5, 1, 10}) == 0.f);
  CHECK(*GateBearing(car, {10, 1, 5}) > 1.57f);
  CHECK(*GateBearing(car, {0, 0, 5}) < -1.57f);
  car.basis[2] = {1, 0, 0};
  CHECK(*GateBearing(car, {10, 0, 10}) < 0.f);
  CHECK(!GateBearing(car, {5, 3, 5}));
  car.wreck = true;
  CHECK(!GateBearing(car, {10, 0, 10}));
  Course route{true, {{10,20,30}, {60,20,30}}};
  RaceState16 race;
  std::array<Pose, kSeats> players{};
  players.fill({10,20,30,100});
  players[2].health = 0;
  players[3].driving = true;
  players[4].x = 60;
  race.Advance(1, route, 100, 65535, players);
  CHECK(race.board.progress[15] == 1 && !race.board.progress[2] &&
        !race.board.progress[3] && !race.board.progress[4]);
  players[15].x = 60;
  race.Advance(1, route, 101, 65535, players);
  players[0].x = 60;
  race.Advance(1, route, 102, 65535, players);
  CHECK(race.board.order[0] == 16 && race.board.order[1] == 1);
  Frame f{102,65535,false,4};
  auto hash = f.NextHash();
  f.race = race.board;
  const auto bytes = f.Bundle(4);
  CHECK(bytes.size() <= 1400 && f.NextHash() != hash && Frame::Decode(4, bytes) == f);
  auto bad = bytes;
  bad[22+kSeats] = bad[23+kSeats];
  CHECK(!Frame::Decode(4,bad));
  bad = bytes;
  bad.pop_back();
  CHECK(!Frame::Decode(4,bad));
  race.Advance(1, route, 103, 32767, players);
  CHECK(race.board.Valid(32767) && race.board.order[0] == 1 && !race.board.progress[15]);
  route.rooftop = false;
  race.Advance(35, route, 104, 65535, players);
  CHECK(race.board.order[0] == 4 && race.board.progress[3] == 1 && !race.board.progress[1]);
  players[3].x = 60;
  race.Advance(35, route, 105, 65535, players);
  CHECK(race.finish[3] == 105 && race.board.progress[3] == 2);
  race.Advance(0, route, 106, 65535, players);
  CHECK(race.board == RaceBoard{});
  for (bool roof : {true, false}) {
    route.rooftop = roof;
    const uint8_t id = roof ? 16 : 14;
    players.fill({10,20,30,100});
    for (auto& p : players) p.driving = !roof;
    race.Advance(id, route, 110, 65535, players);
    for (auto& p : players) p.x = 60;
    race.Advance(id, route, 111, 65535, players);
    for (int i = 0; i < kSeats; ++i) {
      CHECK(race.finish[i] == 111 && race.board.progress[i] == 2);
      CHECK(race.board.order[i] == i + 1);
    }
    f.race = race.board;
    CHECK(Frame::Decode(4, f.Bundle(4)) == f);
    race.Advance(id, route, 112, 65535 ^ Bit(2), players);
    CHECK(!race.finish[1] && !race.board.progress[1] && race.board.order[1] == 3);
    CHECK(race.board.order[14] == 16 && !race.board.order[15]);
  }
}

void TestWaveDistance() {
  const Point listener{-500, 50, 10};
  CHECK(WaveDistance({500, 50, 10}, listener) == 0.f);
  CHECK(WaveDistance({650, 250, 10}, listener) == 250.f);
  CHECK(WaveDistance({650, 250, 11}, listener) > 250.f);
  CHECK(WaveDistance({-500, 50, 10}, listener) == 1000.f);
  CHECK(!WaveDistance({}, listener));
  CHECK(!WaveDistance(listener, {}));
  CHECK(!WaveDistance({NAN, 0, 0}, listener));
  CHECK(!WaveDistance(listener, {0, INFINITY, 0}));
  CHECK(DisposableWave(1, 0, 0));
  CHECK(DisposableWave(3, 0, 0));
  CHECK(!DisposableWave(2, 0, 0));
  CHECK(!DisposableWave(1, 255, 0));
  CHECK(!DisposableWave(1, 0, 2));
}

void TestInitialRoute() {
  // Early and late sightings in the same scan reach a common boundary.
  for (uint32_t start : {609u, 610u, 611u, 612u, 618u, 619u, 620u}) {
    auto tick = start;
    while (tick <= start + 3 && DeferInitialRoute(tick, 4, 0, 0)) ++tick;
    CHECK(tick == (start <= 612 ? 612u : 620u));
  }
  CHECK(!DeferInitialRoute(611, 4, 1, 0));
  CHECK(!DeferInitialRoute(611, 4, 0, 1));
  CHECK(!DeferInitialRoute(611, 3, 0, 0));
  CHECK(!DeferInitialRoute(611, 0, 0, 0));
}

void TestPlayerPerception() {
  CombatRoster roster;
  std::map<uint32_t, uint32_t> words;
  const auto mask = [&] { return PlayerPerceptionMask(roster, [&](uint32_t a) { return words[a]; }); };
  constexpr uint32_t profile = 0x1000, pool = 0x1100, start = 0x1200;
  words[profile + 8] = pool;
  words[pool + 4] = start;
  words[pool + 24] = words[profile + 32] = kSeats;
  for (int i = 0; i < kSeats; ++i) {
    const uint32_t controller = 0x2000 + i * 0x1000;
    const uint32_t actor = controller + 0xb00;
    const uint32_t node = start + (kSeats - 1 - i) * 20;
    roster.controllers[i] = controller;
    words[controller + 2516] = actor;
    words[actor + 32] = controller;
    words[actor + 96] = profile;
    words[actor + 104] = node;
    words[node + 4] = actor;
  }
  CHECK(mask() == 0xffff);
  words[profile + 32] = 2;
  CHECK(!mask());
  words[profile + 32] = kSeats;
  const auto actor = words[roster.controllers[2] + 2516];
  words[actor + 96] = 0;
  CHECK(mask() == 0xfffb);
  words[actor + 96] = profile;
  words[actor + 104] = start + 20 * kSeats;
  CHECK(mask() == 0xfffb);
  words[actor + 104] = start;
  CHECK(mask() == 0xfffb);
  words[start + 4] = 0;
  CHECK(mask() == 0x7ffb);
}

void TestAgentDistances() {
  CHECK(DistrictSeat(1, 310) == 0);
  CHECK(CrowdViewSeat(10, 10, 20, 9, 170) == 1);
  CHECK(CrowdViewSeat(20, 10, 20, 9, 170) == 4);
  CHECK(CrowdViewSeat(20, 10, 20, 1, 171) == 1);
  CHECK(CrowdViewSeat(30, 10, 20, 1, 171) == 0);
  CHECK(CrowdViewSeat(20, 10, 20, Bit(1) | Bit(16), 310) == 16);
  CHECK(DistrictSeat(15, 30) == 2);
  CHECK(DistrictSeat(15, 31) == 3);
  CHECK(DistrictSeat(15, 62) == 4);
  CHECK(DistrictSeat(15, 93) == 2);
  CHECK(DistrictSeat(Bit(1) | Bit(16), 310) == 16);
  CombatRoster roster;
  for (int i = 0; i < kSeats; ++i) roster.controllers[i] = 100 + i;
  roster.leaders = Bit(1) | Bit(3) | Bit(16);
  for (uint32_t i = 0; i < kSeats; ++i)
    CHECK(IndexedController(roster, i, false, 31) == 100 + i);
  CHECK(IndexedController(roster, kSeats, false, 0) == 0);
  CHECK(IndexedController(roster, UINT32_MAX, false, 0) == 0);
  CHECK(IndexedController(roster, 0, true, 31) == 100);
  CHECK(IndexedController(roster, 1, true, 0) == 102);
  CHECK(IndexedController(roster, 1, true, 31) == 115);
  roster.controllers[1] = 0;
  CHECK(IndexedController(roster, 1, false, 31) == 0);
  CHECK(IndexedController(roster, 1, true, 31) == 115);
  AgentDistances scene;
  CHECK(scene.Nearest({}).slot == 0);
  scene.agents[0] = {-300, 0, 0, 100};
  scene.agents[2] = {300, 0, 0, 100};
  scene.agents[5] = {1, 0, 0, 0};
  scene.agents[15] = {298, 0, 0, 100};
  scene.leaders = Bit(1) | Bit(3);
  CHECK(scene.Nearest({299,0,0}).slot == 3);
  CHECK(scene.Nearest({299,0,0}, 0xffff, 1).slot == 0);
  CHECK(scene.Nearest({298,0,0}).slot == 16);
  CHECK(scene.CrowdDistance({298,0,0}) == 4);
  CHECK(scene.CrowdDistance({-299,0,0}) == 1);
  CHECK(scene.CrowdDistance({0,0,0}) == 90000);
  CrowdPool pool;
  pool.Add(42, {3, 10000}, true);
  for (int i = 1; i <= 16; ++i) pool.Add(i, {1, float(i)}, i != 16);
  CHECK(pool.Recycle(scene.leaders, 0) == 42);
  pool.Add(88, {1, 500}, false);
  CHECK(pool.Recycle(scene.leaders, 0) == 15);
  CHECK(pool.Recycle(Bit(1), 0) == 42);
  CrowdPool balanced;
  for (int i = 0; i < 18; ++i) balanced.Add(i+1, {i%6+1, float(i/6)}, true);
  CHECK(balanced.Recycle(63, 0) == 13);
  CHECK(CrowdPool{}.Recycle(63, 999) == 999);
  float candidate[] = {1, 0, 0, 298};
  float a[] = {77, 1, 2, 3}, b[] = {88, 4, 5, 6};
  CHECK(scene.SupplyRegion(candidate, a, b) == 3);
  CHECK(a[0] == 77 && b[0] == 88 && a[3] == 300 && b[3] == 300);
  candidate[3] = 0;
  CHECK(scene.SupplyRegion(candidate, a, b) == 1);
  CHECK(a[3] == -300 && b[3] == -300);
  scene.agents[2] = {300, 17, -39, 100};
  candidate[3] = 300;
  CHECK(scene.SupplyRegion(candidate, a, b) == 3);
  CHECK(a[2] == 17 && b[2] == 17 && a[1] == -39 && b[1] == -39);
  CHECK(AgentDistances{}.SupplyRegion(candidate, a, b) == 0);
  CHECK(a[3] == 300 && b[3] == 300);
  scene.agents[2] = {};
  CHECK(scene.SupplyRegion(candidate, a, b) == 1);
  CHECK(scene.Nearest({299,0,0}).slot == 16);
  scene.agents[0] = {};
  CHECK(scene.CrowdDistance({298,3,4}) == 25);
  scene.agents[5].health = 1;
  CHECK(scene.Nearest({}).slot == 6);
  scene.agents[5].x = std::numeric_limits<float>::quiet_NaN();
  CHECK(scene.Nearest({}).slot == 16);
}

void TestCombat() {
  for (const uint32_t now : {0u, 4000u, 4001u, 101337u, UINT32_MAX}) {
    CHECK(RespawnTimer::ActivationStart(now, 120) + 4000u >= now);
    CHECK((RespawnTimer::ActivationStart(now, 121) + 4000u < now) == (now > 4000u));
  }
  std::array<RespawnTimer, kSeats> timers{};
  for (int i = 1; i <= 180; ++i) {
    CHECK(timers.front().Advance(true) == (i == 90));
    CHECK(timers.back().Advance(i > 20) == (i == 110));
  }
  CHECK(!timers.front().Advance(false));
  for (int i = 1; i <= 90; ++i) CHECK(timers.front().Advance(true) == (i == 90));

  CombatRoster roster;
  roster.characters[0] = 100;
  roster.characters[1] = 200;
  CHECK(!roster.HasExternalTracker());
  roster.characters[2] = 300;
  roster.characters[3] = 400;
  CHECK(roster.HasExternalTracker());
  roster.characters[1] = roster.characters[3] = 0;
  CHECK(roster.HasExternalTracker());
  roster.characters[2] = 0;
  CHECK(!roster.HasExternalTracker());
  roster.characters[15] = 900;
  CHECK(roster.HasExternalTracker());
  CHECK(!roster.Friendly(100,900));
  roster.session = 7;
  roster.controllers[0] = 1100;
  CHECK(roster.Friendly(1100,900));
  CHECK(!roster.Friendly(1100,100));
  CHECK(roster.Friendly(100,900) && roster.Friendly(900,100));
  CHECK(roster.PreventLock(900,132) && !roster.PreventLock(900,0));
  CHECK(!roster.Friendly(0,900) && !roster.Friendly(300,100));
  CHECK(!roster.Friendly(100,100) && !roster.Friendly(900,300));
  roster.pvp = true;
  CHECK(!roster.Friendly(900,100) && !roster.PreventLock(900,132));
  roster.pvp = false;
  roster.characters[15] = 0;
  CHECK(!roster.Friendly(100,900));
}

void TestTraffic() {
  const TrafficRequest request{4,3,2};
  CHECK(LimitTraffic(request,1,1,32) == request);
  CHECK(LimitTraffic(request,5,2,32) == request);
  CHECK(LimitTraffic(request,5,3,16) == TrafficRequest{});
  const uint16_t sparse = Bit(1) | Bit(3) | Bit(16);
  CHECK((LimitTraffic(request,sparse,1,5) == TrafficRequest{2,2,2}));
  CHECK((LimitTraffic(request,sparse,16,5) == TrafficRequest{1,2,2}));
  CHECK((LimitTraffic({0,255,0},sparse,3,8) == TrafficRequest{0,3,0}));
  for (int n = 2; n <= kSeats; ++n) {
    unsigned total = 0;
    const uint16_t mask = uint16_t((1u << n)-1);
    for (int s = 1; s <= n; ++s) {
      const auto allowed = LimitTraffic({10,10,10},mask,s,1);
      total += 1 + allowed[0]+allowed[1]+allowed[2];
    }
    CHECK(total == 32);
  }
  {
    Car local;
    local.position[1] = 12.002f;
    Car goal = local;
    goal.id = 27;
    goal.health = 170;
    CHECK(!NeedsMotionUpdate(goal, local, true));
    for (auto field : {&Car::position, &Car::velocity, &Car::spin}) {
      auto changed = goal;
      (changed.*field)[1] += .053f;
      CHECK(!NeedsMotionUpdate(changed, local, false));
      CHECK(NeedsMotionUpdate(changed, local, true));
      (changed.*field)[1] += 1.f;
      CHECK(NeedsMotionUpdate(changed, local, false));
    }
    CHECK(BothParked(goal, local));
    local.type = goal.type = 1;
    auto parked = goal;
    parked.position[1] += .0002f;
    CHECK(CanCorrectSleepingPose(parked, local));
    parked.position[1] += .053f;
    CHECK(!CanCorrectSleepingPose(parked, local));
    CHECK(CanPreloadParked(parked, local));
    ++parked.type;
    CHECK(!CanPreloadParked(parked, local));
    parked.type = local.type;
    parked.origin[0] += .51f;
    CHECK(!CanPreloadParked(parked, local));
    parked.origin = local.origin;
    parked.position[1] += .5f;
    CHECK(!CanPreloadParked(parked, local));
    for (auto field : {&Car::velocity, &Car::spin}) {
      auto moving = goal;
      (moving.*field)[2] = .001f;
      CHECK(!BothParked(moving, local));
      CHECK(!CanCorrectSleepingPose(moving, local));
      CHECK(!BothParked(local, moving));
    }
    auto wreck = goal;
    wreck.wreck = true;
    CHECK(!BothParked(wreck, local));
    CHECK(!BothParked(local, wreck));
    goal.basis[2][1] += .001f;
    CHECK(!CanCorrectSleepingPose(goal, local));
    CHECK(NeedsMotionUpdate(goal, local, true));
    CHECK(!NeedsMotionUpdate(goal, local, false));
  }
  {
    ParkedFrame parked{1500, 0xfeed012345abcdefull, {}};
    WorldFrame boundary;
    boundary.frame = parked.tick;
    boundary.checksum = parked.checksum;
    CHECK(parked.Encode().empty());
    for (uint32_t id = 1; id <= WorldFrame::kCars; ++id) {
      auto& car = boundary.cars.emplace_back();
      car.id = id;
      car.type = ParkedCar::type;
      auto& state = parked.cars[id];
      state.forward = state.previous = {.6f, 0.f, -.8f};
      state.stream_priority = .5f;
      state.wheel_history[31] = float(id) / 128.f;
    }
    const auto data = parked.Encode();
    CHECK(parked.Matches(boundary));
    CHECK(!data.empty() && data.size() <= 4096 && ParkedFrame::Decode(data) == parked);
    if (data.size() >= 336) {
      auto duplicate = data;
      crackdown::StoreBE32(duplicate.data(), 176, 1);
      CHECK(!ParkedFrame::Decode(duplicate));
      auto invalid = data;
      crackdown::StoreBE32(invalid.data(), invalid.size() - 4, 0x7f800000);
      CHECK(!ParkedFrame::Decode(invalid));
      invalid.pop_back();
      CHECK(!ParkedFrame::Decode(invalid));
    }
    parked.cars[1].suspension.emplace();
    CHECK(parked.Encode().empty());
    for (auto& [id, state] : parked.cars) state.suspension.emplace().fill(.01f);
    auto extended = parked.Encode();
    CHECK(extended.size() == 16 + WorldFrame::kCars * 176 && ParkedFrame::Decode(extended) == parked);
    if (!extended.empty()) {
      crackdown::StoreBE32(extended.data(), extended.size() - 4, 0x7fc00000);
      CHECK(!ParkedFrame::Decode(extended));
    }
    for (auto rank : {0u, 4u, ParkedFrame::max_classes}) {
      parked.stream_cursor = rank;
      auto bytes = parked.Encode();
      CHECK(bytes.size() == 20 + WorldFrame::kCars * 176 && ParkedFrame::Decode(bytes) == parked);
      if (bytes.size() >= 20) {
        crackdown::StoreBE32(bytes.data(), 16, ParkedFrame::max_classes + 1);
        CHECK(!ParkedFrame::Decode(bytes));
        bytes.resize(20);
        CHECK(!ParkedFrame::Decode(bytes));
      }
    }
    parked.stream_cursor = ParkedFrame::max_classes + 1;
    CHECK(parked.Encode().empty());
    parked.stream_cursor.reset();
    CHECK(parked.cars[1].CanRestoreSuspension({.0102f, .01f, .01f, .01f}));
    CHECK(!parked.cars[1].CanRestoreSuspension({.021f, .01f, .01f, .01f}));
    parked.cars[1].suspension->front() = -1.f;
    CHECK(parked.Encode().empty());
    boundary.cars[0].velocity[1] = .01f;
    CHECK(!parked.Matches(boundary));
    boundary.cars[0].velocity = {};
    ++boundary.cars[0].type;
    CHECK(!parked.Matches(boundary));
    --boundary.cars[0].type;
    ++boundary.checksum;
    CHECK(!parked.Matches(boundary));
    --boundary.checksum;
    ++boundary.frame;
    CHECK(!parked.Matches(boundary));
    parked.cars[99] = {};
    CHECK(parked.Encode().empty());
  }
  // Repeated spawns on the same lane. Car 88 is already 21.6 m
  // ahead when it first appears in a packet next to car 89.
  {
    Car host;
    host.id = 88;
    host.position = {21.6f, 0, 0};
    Car ahead = host, behind = host;
    behind.id = 89;
    behind.position = {};
    CHECK(PreferTrafficMatch(host, ahead, behind));
    CHECK(!PreferTrafficMatch(host, behind, ahead));
    ahead.id = 97;
    behind.id = host.id;
    CHECK(PreferTrafficMatch(host, ahead, behind));
    behind.position = host.position;
    CHECK(PreferTrafficMatch(host, behind, ahead));
    behind.id = 98;
    CHECK(PreferTrafficMatch(host, ahead, behind));
  }
  TrafficSelection input;
  input.leaders = Bit(1) | Bit(6) | Bit(16);
  input.centers[5] = {500,0,0};
  input.centers[15] = {1000,0,0};
  for (unsigned i = 1; i <= 25; ++i) {
    Car car;
    car.id = i;
    car.position = {float(i + (i <= 12 ? 0 : i <= 24 ? 500 : 1000)),0,0};
    input.Add(car, i == 12, 0);
  }
  WorldFrame packet;
  input.Fill(packet);
  CHECK(packet.cars.size() == 12 && packet.cars[0].id == 12);
  CHECK(input.selected[15] == 1 && input.selected[0] == 6 && input.selected[5] == 5);
  for (bool drivers : {false,true}) {
    std::set<unsigned> seen;
    for (uint32_t frame = 23000; frame < 23016; ++frame) {
      TrafficSelection all;
      all.leaders = 65535;
      WorldFrame batch;
      batch.frame = frame;
      for (unsigned i = 0; i < 16; ++i) all.centers[i] = {float(i*500),0,0};
      for (unsigned i = 0; i < 16; ++i) {
        Car car;
        car.id = 100 + 37*i;
        car.position = all.centers[i];
        all.Add(car,drivers,0);
      }
      all.Fill(batch);
      CHECK(batch.cars.size() == 12);
      for (const auto& car : batch.cars) seen.insert(car.id);
    }
    CHECK(seen.size() == 16);
  }
}

void TestWorld() {
  WorldFrame frame;
  frame.frame = 90;
  frame.checksum = 0xf123456789abcdefULL;
  frame.counted = 257;
  Car car;
  car.type = 42;
  for (int i = 0; i < 3; ++i) car.basis[i][i] = 1;
  for (unsigned i = 1; i <= WorldFrame::kCars; ++i) {
    car.id = i;
    car.position = {1.f*i, 0, -2};
    frame.cars.push_back(car);
  }
  for (unsigned i = 1; i <= WorldFrame::kBlasts; ++i)
    frame.blasts.push_back({i,80+i,2,65535,{1,2,3}});
  frame.blasts.back().object = 16;
  frame.blasts.back().instigator = 32;
  auto packet = frame.Encode(17);
  auto malformed = packet;
  malformed[packet.size() - 16] = 33;
  CHECK(!WorldFrame::Decode(1,17,malformed));
  malformed = packet;
  malformed[packet.size() - 15] = 33;
  CHECK(!WorldFrame::Decode(1,17,malformed));
  CHECK(packet.size() <= 1400 && WorldFrame::Decode(1,17,packet) == frame);
  BlastCursor host, guest;
  const auto received = WorldFrame::Decode(1,17,packet);
  for (int retry = 0; retry < 4; ++retry) {
    for (const auto& event : frame.blasts) CHECK(host.Accept(event.id) == !retry);
    for (const auto& event : received->blasts) CHECK(guest.Accept(event.id) == !retry);
    CHECK(host.last == guest.last);
  }
  CHECK(!WorldFrame::Decode(2,17,packet));
  CHECK(!WorldFrame::Decode(1,18,packet));
  WorldChannel channel;
  channel.Reset(17);
  channel.Receive(1,17,packet,80);
  channel.Receive(1,17,packet,81);
  CHECK(channel.CanAdvance(90, 1, 0) && !channel.CanAdvance(91, 1, 0));
  CHECK(channel.CanAdvance(91, 4, 0));
  CHECK(!channel.Take(89));
  CHECK(channel.Take(90) == frame && !channel.Take(91));
  CHECK(!channel.CanAdvance(90, 4, 1));
  CHECK(!channel.CanAdvance(90, 4, 1.05));
  CHECK(channel.CanAdvance(90, 4, 1.11));
  channel.Reset(17);
  CHECK(!channel.CanAdvance(90, 4, 2));
  channel.Receive(1,17,packet,90);
  CHECK(channel.CanAdvance(90, 4, 2.01));
  CHECK(channel.Take(90) == frame);
  channel.Receive(1,17,packet,90);
  CHECK(!channel.Take(103));
  {
    WorldFrame parked;
    parked.frame = 4852;
    parked.cars.assign(2, frame.cars.front());
    for (auto& car : parked.cars) {
      car.type = ParkedCar::type;
      car.wreck = false;
      car.spin = car.velocity = {};
    }
    parked.cars[0].id = 1;
    parked.cars[1].id = 2;
    auto next = parked;
    ++next.frame;
    std::reverse(next.cars.begin(), next.cars.end());
    CHECK(!ParkedWakeMask(parked, next));
    next.cars[0].velocity[1] = .118f;
    CHECK(ParkedWakeMask(parked, next) == 2);
    next.cars[1].spin[0] = .01f;
    CHECK(ParkedWakeMask(parked, next) == 3);
    channel.Reset(17);
    channel.Receive(1, 17, next.Encode(17), parked.frame);
    channel.Receive(1, 17, parked.Encode(17), parked.frame);
    uint16_t wake = 0;
    CHECK(channel.Take(parked.frame, &wake) == parked && wake == 3);
    CHECK(channel.Take(next.frame, &wake) == next && !wake);
    next.cars[0].wreck = true;
    next.cars[1].origin[1] += 1;
    CHECK(!ParkedWakeMask(parked, next));
    next.cars[1].origin = parked.cars[0].origin;
    ++next.frame;
    CHECK(!ParkedWakeMask(parked, next));
  }
  while (!packet.empty()) {
    packet.pop_back();
    CHECK(!WorldFrame::Decode(1,17,packet));
  }
  frame.cars.back().id = 1;
  CHECK(!WorldFrame::Decode(1,17,frame.Encode(17)));
  frame.cars.pop_back();
  frame.cars.front().basis[0][0] = -1;
  CHECK(!WorldFrame::Decode(1,17,frame.Encode(17)));
  frame.cars.clear();
  frame.blasts[1].type = 16;
  CHECK(!WorldFrame::Decode(1,17,frame.Encode(17)));
}

// Drive the same region queries on every peer, but allocate and insert
// controllers in a different order. Only simulation data enters the hash.
uint64_t ReplayRegions(const Frame& frame, int peer, uint64_t sum) {
  PlayerRegistry16 registry;
  AgentDistances scene;
  for (int n = 0; n < kSeats; ++n) {
    const int index = (peer + n) % kSeats;
    if (!(frame.mask & Bit(index + 1))) continue;
    const auto& pad = frame.pads[index];
    const int x = (index % 4) * 400 + pad[0] / 4;
    const int z = (index / 4) * 400 + pad[1] / 4;
    CHECK(registry.Attach(index + 1, {uint32_t(1 + n), 0, 0, x, z}));
    scene.agents[index] = {float(x), float(pad[2] % 8), float(z), uint8_t(pad[3] < 20 ? 0 : 100)};
  }
  scene.leaders = registry.Cluster(frame.bubbles).leaders;
  CHECK((scene.leaders & ~frame.mask) == 0);
  CHECK(std::popcount(scene.leaders) <= frame.bubbles);
  sum = sum * 31 + scene.leaders;
  for (int n = 0; n < 4; ++n) {
    float point[] = {1, float(frame.tick % 1200), 0, float(n * 400)};
    float first[4]{}, second[4]{};
    const int slot = scene.SupplyRegion(point, first, second);
    CHECK(!slot || (frame.mask & Bit(slot)));
    sum = sum * 31 + slot;
    for (int lane = 1; lane < 4; ++lane) {
      CHECK(first[lane] == second[lane]);
      sum = sum * 31 + std::bit_cast<uint32_t>(first[lane]);
    }
  }
  return sum;
}

void Run(int count, bool loss, bool timeout, int departures = 1) {
  Start start{123, 321, uint16_t((1u << count) - 1), 5};
  for (int i = 0; i < count; ++i) start.presets[i] = uint8_t(i % 8);
  CHECK(Start::Decode(start.Encode()) == start);
  std::vector<LockstepEngine16> peers;
  for (int i = 1; i <= count; ++i) peers.emplace_back(start, i, 0);
  std::multimap<uint64_t, Packet> queue;
  std::map<uint32_t, Frame> history;
  std::mt19937 rng(42);
  std::vector<uint64_t> sums(count, 123);
  int alive = count;
  uint64_t now = 0;
  auto sender = [&](int source) {
    return [&, source](int dest, const Bytes& bytes) {
      CHECK(source == 1 || dest == 1);
      CHECK(bytes.size() <= 1400);
      if (loss && rng() % 20 == 0) return;
      // Lose three consecutive redundant inputs to force an explicit repair.
      if (loss && source == 2 && bytes[0] == 0x10 && peers[1].tick() >= 120 && peers[1].tick() <= 122) return;
      queue.emplace(now + (loss ? 25 + rng() % 51 : 1), Packet{source, dest, bytes});
    };
  };
  constexpr uint32_t target = 1800;
  for (; now < 160000; now += 5) {
    if (count > 2 && peers.front().tick() == 450 && alive == count) {
      alive -= departures;
      if (!timeout) {
        for (int slot = alive + 1; slot <= count; ++slot) peers[0].Disconnect(slot);
      }
    }
    while (!queue.empty() && queue.begin()->first <= now) {
      auto p = queue.extract(queue.begin()).mapped();
      if (p.dest <= alive) peers[p.dest - 1].Receive(p.source, p.data, now, sender(p.dest));
    }
    if (now / 33 == (now + 5) / 33) continue;
    bool done = true;
    for (int i = 0; i < alive; ++i) {
      auto& peer = peers[i];
      if (peer.tick() == target) continue;
      done = false;
      if (!i && peer.tick() == 210) peer.Settings(true, 2, uint8_t(count));
      const auto f = peer.Poll(now, Sample(i + 1, peer.tick()), sums[i], sender(i + 1));
      if (peer.drift() || peer.host_lost()) std::fprintf(stderr, "peer %d tick %u time %llu loss %d drift %d\n",
          i + 1, peer.tick(), (unsigned long long)now, loss, int(peer.drift().has_value()));
      CHECK(!peer.drift() && !peer.host_lost());
      if (!f) continue;
      if (!i) history.emplace(f->tick, *f);
      CHECK(history.at(f->tick) == *f);
      sums[i] = ReplayRegions(*f, i, sums[i]);
      CHECK(f->pvp == (f->tick >= 210));
      CHECK(peer.PvpEnabled() == f->pvp);
      CHECK(f->tag == (!f->pvp ? 0 : (f->mask & Bit(count)) ? count : 1));
      CHECK(f->bubbles == (f->pvp ? 2 : 4));
      if (count > 2 && !timeout) {
        for (int s = count - departures + 1; s <= count; ++s)
          CHECK(bool(f->mask & Bit(s)) == (f->tick < 457));
      }
      for (int s = 1; s <= alive; ++s) {
        CHECK(f->mask & Bit(s));
        CHECK(f->pads[s - 1] == (f->tick < start.delay ? Pad{} : Sample(s, f->tick - start.delay)));
      }
      for (const Pad& pad : f->pads) {
        for (auto v : pad) sums[i] = sums[i] * 31 + v;
      }
    }
    if (done) break;
  }
  for (int i = 0; i < alive; ++i) {
    CHECK(peers[i].tick() == target);
    CHECK(peers[i].mask() == (1 << alive) - 1);
    CHECK(sums[i] == sums[0]);
  }
  std::printf("%d peers, %u ticks, loss=%d, timeout=%d passed\n", count, target, loss, timeout);
}

AgentSkills TestSkills(int slot) {
  AgentSkills skills;
  skills.data[0] = slot % 2;
  for (int i = 0; i < 5; ++i) {
    auto p = skills.data.data() + 1 + 10 * i;
    p[0] = 1 + i;
    p[1] = 1 + (slot + i) % 5;
    crackdown::StoreBE32(p, 2, std::bit_cast<uint32_t>(float(slot) + i * .5f));
    crackdown::StoreBE32(p, 6, std::bit_cast<uint32_t>(slot * .25f));
  }
  return skills;
}

void TestGuestSave() {
  auto record = [](Bytes& b, uint32_t type, const Bytes& data) {
    const auto pos = b.size();
    b.resize(pos + kRecordHeader);
    auto p = b.data() + pos;
    crackdown::StoreBE32(p, 0, 0x4352414B);
    crackdown::StoreBE32(p, 4, 6);
    crackdown::StoreBE32(p, 8, type);
    uint32_t checksum = 0;
    for (auto byte : data) checksum ^= byte;
    crackdown::StoreBE32(p, 12, checksum);
    crackdown::StoreBE32(p, 16, uint32_t(data.size()));
    b.insert(b.end(), data.begin(), data.end());
  };
  auto make = [&](int slot, bool full) {
    Bytes b;
    if (full) record(b, 4, {2, 3});
    const auto skill = TestSkills(slot);
    record(b, 3, Bytes(skill.data.begin(), skill.data.end()));
    record(b, 7, {uint8_t(full)});
    if (full) {
      record(b, 14, {4, 5, 6});
      record(b, 1, {});
    }
    return b;
  };
  auto old = make(1, true), pending = make(4, false);
  auto armed = pending;
  Armory armory;
  armory.data[23] = 1;
  armory.data[35] = 18;
  CHECK(armory.Unlocks()[2] == 128);
  CHECK(UpdateGuestWeapons(armed, armory));
  CHECK(armed.size() == pending.size() + kRecordHeader + 36 && armed.back() == 18);
  armory.data[4] = 1;
  CHECK(UpdateGuestWeapons(armed, armory));
  CHECK(armed.size() == pending.size() + kRecordHeader + 36 && armed[armed.size()-32] == 1);
  auto complete = armed;
  record(complete, 1, {});
  CHECK(CampaignWorld::Read(complete));
  complete[complete.size()-21] ^= 1;
  CHECK(!CampaignWorld::Read(complete));
  armory.data[4] = 2;
  CHECK(!UpdateGuestWeapons(armed, armory));
  CHECK(UpdateGuestSkills(old, pending) && old == make(4, true));
  const auto keep = old;
  for (size_t n = 0; n < keep.size(); ++n)
    CHECK(!SkillRecord(std::span(keep).first(n), true));
  auto duplicate = pending;
  duplicate.insert(duplicate.end(), pending.begin(), pending.end());
  CHECK(!UpdateGuestSkills(old, duplicate));
  pending[15] ^= 1;
  CHECK(!UpdateGuestSkills(old, pending) && old == keep);
  pending[15] ^= 1;
  auto first = pending, expected = pending;
  const Bytes starting{0, 0, 1, 1, 0, 0, 0, 1};
  record(first, 10, {1, 1, 1, 1, 0, 0, 0, 2});
  record(expected, 10, starting);
  CHECK(!RestoreStartingSupplies(first, Bytes(6)));
  CHECK(RestoreStartingSupplies(first, starting) && first == expected);
  record(first, 10, starting);
  CHECK(!RestoreStartingSupplies(first, starting));
  first.pop_back();
  CHECK(!RestoreStartingSupplies(first, starting));
  pending[kRecordHeader + 1] = 0;
  CHECK(!UpdateGuestSkills(old, pending));
  crackdown::StoreBE32(pending.data(), 16, UINT32_MAX);
  CHECK(!UpdateGuestSkills(old, pending) && old == keep);
}

void TestSkillsManifest() {
  Start start{33, 42, 0xffff};
  for (int i = 0; i < kSeats; ++i) start.skills[i] = TestSkills(i + 1);
  start.weapons[15] = {1, 2, 128};
  auto packet = start.Encode();
  CHECK(packet.size() == 894 && Start::Decode(packet) == start);
  packet.pop_back();
  CHECK(!Start::Decode(packet));
  start.skills[5] = {};
  CHECK(!start.Valid());
  start.mask &= ~Bit(6);
  CHECK(Start::Decode(start.Encode()) == start);
  start.skills[5] = TestSkills(6);
  CHECK(!start.Valid());
  auto profile = TestSkills(4);
  std::array<uint8_t, 342> component{};
  component[22] = 3;
  auto setter = [&](int i, uint8_t value) {
    component[17 + i] = value;
    crackdown::StoreBE32(component.data(), 28 + i * 4, 0);
    crackdown::StoreBE32(component.data(), 48 + i * 4, 0);
  };
  CHECK(profile.Apply(component.data(), setter));
  CHECK(component[22] == 3 && component[340] == 1);
  CHECK(AgentSkills::Read(component.data()) == profile);
  for (uint32_t invalid : {0x7fc00000u, 0x7f800000u, 0xbf800000u, 0x4f000000u}) {
    auto bad = profile;
    crackdown::StoreBE32(bad.data.data(), 3, invalid);
    CHECK(!bad.Apply(component.data(), setter));
    CHECK(AgentSkills::Read(component.data()) == profile);
  }
}

CampaignWorld TestWorldRecords(CampaignFormat format = {}) {
  CampaignWorld world;
  const size_t lengths[]{2, 150, 8, format.version == 4 ? 378u : 399u, 2, 1};
  for (size_t i = 0; i < world.types.size(); ++i) {
    auto pos = world.records.size();
    world.records.resize(pos + kRecordHeader + lengths[i]);
    auto header = world.records.data() + pos;
    crackdown::StoreBE32(header, 0, 0x4352414B);
    crackdown::StoreBE32(header, 4, format.version);
    crackdown::StoreBE32(header, 8, world.types[i]);
    crackdown::StoreBE32(header, 16, uint32_t(lengths[i]));
    // First Blood. TU6 saves both flags for boss zero and a separate
    // count byte in type 19, including in the lobby's world prefix.
    if (world.types[i] == 15) header[20] = header[21] = 1;
    if (world.types[i] == 19) header[15] = header[20] = 1;
  }
  world.records[15] = world.records[20] = 1;
  CHECK(world.Valid(format) && world.records.size() == format.WorldBytes());
  return world;
}

void TestReplay() {
  ReplayStart start{Start{733, 912, 0xffff}, TestWorldRecords()};
  start.campaign.supplies = {0x8001, 16};
  for (int s = 1; s <= kSeats; ++s) {
    start.settings.skills[s-1] = TestSkills(s);
    start.orbs[s-1].Collect(s*50-1);
  }
  jip::Checkpoint full{900, 0x123456789ABCDEF0ull, start, {}};
  for (int i = 0; i < kSeats; ++i) full.agents[i] = Pose{float(i), 4, -3, 99, false, 900, 1.25f};
  {
    jip::SetupInputs prefix;
    const auto mask = start.settings.mask;
    CHECK(!prefix.Complete(full));
    CHECK(!prefix.Append(Frame{1, mask}, mask));
    CHECK(!prefix.Append(Frame{0, 1}, mask));
    CHECK(!prefix.Append(Frame{0, mask, false, 0, 1}, mask));
    for (unsigned tick = 0; tick < jip::setup_ticks; ++tick) {
      Frame input{tick, mask, false, start.settings.bubbles, prefix.hash};
      input.pads[tick % kSeats][0] = uint8_t(tick);
      const auto copy = Frame::Decode(start.settings.epoch, input.Bundle(start.settings.epoch));
      CHECK(copy && prefix.Append(*copy, mask));
      CHECK(prefix.hash == input.NextHash());
    }
    CHECK(prefix.Complete(full));
    std::stringstream output;
    CHECK(!jip::WriteTailStart(output, full, prefix, full.tick, false));
    CHECK(jip::WriteTailStart(output, full, prefix, full.tick + 30, true));
    CHECK(ReadRecord(output) == full.Encode());
    const auto metadata = ReadRecord(output);
    CHECK(metadata.size() == 13 && metadata[4] == 1 &&
          crackdown::LoadBE32(metadata.data(), 0) == full.tick + 30 &&
          crackdown::LoadBE64(metadata.data(), 5) == prefix.hash);
    for (const auto& f : prefix.frames)
      CHECK(ReadRecord(output) == f.Bundle(start.settings.epoch));
    CHECK(output.peek() == std::char_traits<char>::eof());
    auto changed = prefix;
    changed.frames.front().mask ^= 2;
    std::stringstream rejected;
    CHECK(!jip::WriteTailStart(rejected, full, changed, full.tick + 30, false));
    CHECK(rejected.str().empty());
    auto incomplete = full;
    incomplete.animations.emplace(1, jip::AgentAnimation{});
    CHECK(!jip::WriteTailStart(output, incomplete, prefix, full.tick + 30, false));
    CHECK(!prefix.Append(Frame{jip::setup_ticks, mask, false, 0, prefix.hash}, mask));
    auto first = full;
    first.tick = jip::setup_ticks;
    CHECK(!prefix.Complete(first));
    first.hash = prefix.hash;
    CHECK(prefix.Complete(first));
  }
  const auto encoded = full.Encode();
  const auto restored = jip::Checkpoint::Decode(encoded);
  auto retail = full;
  retail.resume.format = {4};
  CHECK(!retail.Valid());
  retail.resume.campaign = TestWorldRecords({4});
  retail.resume.campaign.supplies = start.campaign.supplies;
  const auto original = retail.Encode();
  const auto decoded = jip::Checkpoint::Decode(original, {4});
  CHECK(decoded && decoded->resume == retail.resume && decoded->Encode() == original);
  CHECK(!jip::Checkpoint::Decode(encoded, {4}) && !jip::Checkpoint::Decode(original));
  retail.resume.campaign.records.clear();
  CHECK(!ReplayStart::Decode(retail.resume.Encode()));
  CHECK(ReplayStart::Decode(retail.resume.Encode(), {4}) == retail.resume);
  CHECK(restored && restored->resume == start && restored->Encode() == encoded);
  CHECK(restored && restored->agents[15] && restored->agents[15]->x == 15);
  Frame boundary{full.tick, start.settings.mask, start.settings.pvp, start.settings.bubbles, full.hash};
  CHECK(restored && restored->Matches(boundary));
  {
    WorldFrame sample;
    sample.frame = full.tick;
    sample.counted = kSeats;
    for (int i = 0; i < 6; ++i) {
      std::stringstream tail;
      auto input = boundary;
      auto packet = sample;
      if (i == 1) ++input.checksum;
      if (i == 2) input.mask ^= 2;
      if (i == 3) ++packet.frame;
      if (i == 4) packet.counted = 0;
      CHECK(WriteRecord(tail, input.Bundle(start.settings.epoch)));
      if (i != 5) CHECK(WriteRecord(tail, packet.Encode(start.settings.epoch)));
      const auto preview = jip::PreviewBoundary(tail, full);
      CHECK(bool(preview) == (i == 0));
      if (preview) {
        CHECK(*preview == sample);
        CHECK(ReadRecord(tail) == boundary.Bundle(start.settings.epoch));
        CHECK(ReadRecord(tail) == sample.Encode(start.settings.epoch));
      }
    }
  }

  for (int field = 0; field < 7; ++field) {
    auto wrong = boundary;
    switch (field) {
      case 0: ++wrong.tick; break;
      case 1: ++wrong.checksum; break;
      case 2: wrong.mask ^= 2; break;
      case 3: wrong.pvp = !wrong.pvp; break;
      case 4: ++wrong.bubbles; break;
      case 5: wrong.tag = 1; break;
      case 6: wrong.race.course = 1; break;
    }
    CHECK(!full.Matches(wrong));
  }
  {
    auto extended = full;
    auto& state = extended.combat.emplace();
    state.milliseconds = 31000;
    for (int i = 0; i < kSeats; ++i)
      state.seats[i] = {99.625f, 100.f, uint32_t(i * 12), {float(i), 1.5f, -.125f}};
    CHECK(state.CanAdvance(6250, 750));
    CHECK(state.CanAdvance(31000, 0));
    CHECK(!state.CanAdvance(6251, 750));
    CHECK(!state.CanAdvance(0, 750));
    CHECK(!state.CanAdvance(31001, 0));
    auto data = extended.Encode();
    CHECK(!data.empty() && data.size() <= 4096);
    const auto decoded_combat = jip::Checkpoint::Decode(data);
    CHECK(decoded_combat && decoded_combat->combat == extended.combat && decoded_combat->Encode() == data);
    CHECK(restored && !restored->combat);
    for (uint32_t seed : {0u, 0x1f9a6600u, 0xffffffffu}) {
      auto seeded = extended;
      seeded.action_random = seed;
      auto bytes = seeded.Encode();
      CHECK(bytes.size() == data.size() + 4);
      const auto replay = jip::Checkpoint::Decode(bytes);
      CHECK(replay && replay->action_random == seed && replay->Encode() == bytes);
      if (!bytes.empty()) {
        bytes.pop_back();
        CHECK(!jip::Checkpoint::Decode(bytes));
      }
      seeded.combat.reset();
      CHECK(!seeded.Valid());
    }
    if (!data.empty()) {
      auto legacy = data;
      legacy[3] = '6';
      CHECK(!jip::Checkpoint::Decode(legacy));
      auto bad = data;
      crackdown::StoreBE32(bad.data(), bad.size() - 4, 0x7fc00000);
      CHECK(!jip::Checkpoint::Decode(bad));
      data.pop_back();
      CHECK(!jip::Checkpoint::Decode(data));
    }
    state.seats[15].last_damage = 31001;
    CHECK(!extended.Valid());
    state.seats[15].last_damage = 0;
    state.seats[15].health = 98.99f;
    CHECK(!extended.Valid());
    state.seats[15].health = std::numeric_limits<float>::infinity();
    CHECK(!extended.Valid());
  }
  {
    jip::ExpiredDamage history;
    CHECK(history.Encode(3, 1500, full.hash).empty());
    history.seats[1] = {0x00010000, 0x0002fff0};
    CHECK(history.Encode(1, 1500, full.hash).empty());
    auto data = history.Encode(3, 1500, full.hash);
    CHECK(data.size() == 28);
    CHECK(jip::ExpiredDamage::Decode(data, 3, 1500, full.hash) == history);
    CHECK(!jip::ExpiredDamage::Decode(data, 5, 1500, full.hash));
    CHECK(!jip::ExpiredDamage::Decode(data, 3, 150, full.hash));
    CHECK(!jip::ExpiredDamage::Decode(data, 3, 1500, full.hash+1));
    if (data.size() == 28) {
      data[19] = 11;
      CHECK(!jip::ExpiredDamage::Decode(data, 3, 1500, full.hash));
      data[19] = 1;
      CHECK(!jip::ExpiredDamage::Decode(data, 3, 1500, full.hash));
      data[19] = 2;
      data.pop_back();
      CHECK(!jip::ExpiredDamage::Decode(data, 3, 1500, full.hash));
    }
    history.seats[1].resize(11);
    CHECK(history.Encode(3, 1500, full.hash).empty());
  }
  {
    jip::Equipment local;
    local.next = -3145;
    local.seats[0][0] = {-2815, {1,2,3,4}};
    local.seats[0][1] = {-2816, {5,6,7,8}};
    local.seats[0][2] = {-2814, {9,10,11,12}};
    local.seats[1][2] = {-3127, {9,10,11,12}};
    local.seats[1][0] = {-3128, {1,2,3,4}};
    local.seats[1][1] = {-3129, {5,6,7,8}};
    auto saved = local;
    saved.next = -3762;
    saved.seats[1][0].serial = -3581;
    saved.seats[1][1].serial = -3582;
    saved.seats[1][2].serial = -3580;
    CHECK(local.CanRestore(local, 3));
    CHECK(saved.CanRestore(local, 3));
    CHECK(!local.CanRestore(saved, 3));
    auto bytes = saved.Encode(3, 1500, full.hash);
    CHECK(bytes.size() == 142);
    CHECK(jip::Equipment::Decode(bytes, 3, 1500, full.hash) == saved);
    CHECK(!jip::Equipment::Decode(bytes, 5, 1500, full.hash));
    CHECK(!jip::Equipment::Decode(bytes, 3, 150, full.hash));
    CHECK(!jip::Equipment::Decode(bytes, 3, 1500, full.hash + 1));
    if (!bytes.empty()) {
      bytes.pop_back();
      CHECK(!jip::Equipment::Decode(bytes, 3, 1500, full.hash));
    }
    auto bad = saved;
    bad.seats[1][1].profile[3]++;
    CHECK(!bad.CanRestore(local, 3));
    bad = saved;
    bad.seats[1][1].serial = -3144;
    CHECK(!bad.CanRestore(local, 3));
    bad.seats[1][1].serial = -3581;
    CHECK(!bad.Valid(3));
    bad.seats[1][1].serial = saved.next;
    CHECK(!bad.Valid(3));
    bad.seats[1][1].serial = 1;
    CHECK(!bad.Valid(3));
    CHECK(!saved.Valid(1) && !saved.Valid(7));
  }
  {
    jip::AgentAnimation saved;
    auto& pose = saved.root;
    pose.columns = {Point{1,0,0}, Point{0,1,0}, Point{0,0,1}, Point{1891,11,-1821}};
    saved.upper = pose;
    for (auto& layer : saved.layers) layer.pose = pose;
    saved.layers[5].pose.columns[3] = {2550,70,-3259};
    auto& active = saved.layers[0];
    active.clip = 2001;
    active.previous = 7.99997f;
    active.current = .0333f;
    active.events = 0x805001021000000full;
    CHECK(active.CanResume(2001) && !active.CanResume(6002));
    auto idle = full;
    CHECK(jip::SetupDuration(idle) == jip::setup_ticks);
    for (int slot = 1; slot <= kSeats; ++slot) idle.animations.emplace(slot, saved);
    CHECK(jip::SetupDuration(idle) == jip::settled_ticks);
    idle.tick = jip::settled_ticks - 30;
    CHECK(jip::SetupDuration(idle) == jip::setup_ticks);
    idle.tick = jip::settled_ticks;
    CHECK(jip::SetupDuration(idle) == idle.tick);
    idle.tick = jip::setup_ticks;
    CHECK(jip::SetupDuration(idle) == jip::setup_ticks);
    idle.tick = 1500;
    idle.animations.at(16).layers[0].clip = 6002;
    CHECK(jip::SetupDuration(idle) == jip::setup_ticks);
    CHECK(!saved.layers[5].CanResume(UINT32_MAX));
    for (int seat = 1; seat <= kSeats; ++seat) {
      auto bytes = saved.Encode(seat, 1500, full.hash);
      CHECK(bytes.size() == jip::AgentAnimation::bytes && bytes.size() < 4096);
      CHECK(jip::AgentAnimation::Decode(bytes, seat, 1500, full.hash) == saved);
      CHECK(!jip::AgentAnimation::Decode(bytes, seat % kSeats + 1, 1500, full.hash));
      CHECK(!jip::AgentAnimation::Decode(bytes, seat, 900, full.hash));
      CHECK(!jip::AgentAnimation::Decode(bytes, seat, 1500, full.hash + 1));
      if (!bytes.empty()) {
        bytes.pop_back();
        CHECK(!jip::AgentAnimation::Decode(bytes, seat, 1500, full.hash));
      }
    }
    auto& action = saved.action.emplace();
    action.transform = pose;
    action.samples[2] = {2550, 71, -3259};
    action.height = 70.47888f;
    auto extended = saved.Encode(3, 1500, full.hash);
    CHECK(extended.size() == jip::AgentAnimation::extended_bytes);
    CHECK(jip::AgentAnimation::Decode(extended, 3, 1500, full.hash) == saved);
    if (extended.size() == jip::AgentAnimation::extended_bytes) {
      auto bad = extended;
      bad[3] = '1';
      CHECK(!jip::AgentAnimation::Decode(bad, 3, 1500, full.hash));
      crackdown::StoreBE32(extended.data(), extended.size() - 4, 0x7fc00000);
      CHECK(!jip::AgentAnimation::Decode(extended, 3, 1500, full.hash));
      extended.resize(jip::AgentAnimation::bytes);
      CHECK(!jip::AgentAnimation::Decode(extended, 3, 1500, full.hash));
    }
    auto& motion = saved.motion.emplace();
    motion.inactive = motion.skeleton = motion.from = motion.to = pose;
    motion.clocks = {7.96664f, 7.99997f};
    motion.prior = {2, 4};
    motion.transition = 2;
    motion.offset = {.3f, -.8f, .15f};
    motion.ground = {1894, 10, -1818};
    motion.target = {1942, 15, -1756};
    motion.contact = {1891, 11, -1822};
    motion.drift = {.01f, .02f, .03f};
    motion.blend = {.1f, .1f, .033f};
    motion.elapsed = 45.36632f;
    motion.previous = .0001f;
    motion.contact_flag = 4;
    motion.variant = 134;
    auto shared = full;
    shared.animations = {{1, saved}, {2, saved}};
    CHECK(shared.Valid());
    shared.animations.at(2).motion->inactive.columns[3][0] += 1.f;
    CHECK(!shared.Valid());
    auto moving = saved.Encode(3, 1500, full.hash);
    CHECK(moving.size() == jip::AgentAnimation::motion_bytes);
    CHECK(jip::AgentAnimation::Decode(moving, 3, 1500, full.hash) == saved);
    if (moving.size() == jip::AgentAnimation::motion_bytes) {
      moving.back() = 5;
      CHECK(!jip::AgentAnimation::Decode(moving, 3, 1500, full.hash));
      moving.resize(jip::AgentAnimation::extended_bytes);
      CHECK(!jip::AgentAnimation::Decode(moving, 3, 1500, full.hash));
    }
    saved.camera = jip::CameraHistory{.34509f, 0.f, 1.f, .88f};
    auto camera = saved.Encode(3, 1500, full.hash);
    CHECK(camera.size() == jip::AgentAnimation::camera_bytes);
    CHECK(jip::AgentAnimation::Decode(camera, 3, 1500, full.hash) == saved);
    if (camera.size() == jip::AgentAnimation::camera_bytes) {
      crackdown::StoreBE32(camera.data(), camera.size() - 4, 0x7fc00000);
      CHECK(!jip::AgentAnimation::Decode(camera, 3, 1500, full.hash));
      camera.resize(jip::AgentAnimation::motion_bytes);
      CHECK(!jip::AgentAnimation::Decode(camera, 3, 1500, full.hash));
    }
    for (uint32_t remaining : {0u, 1999u}) {
      saved.idle_remaining = remaining;
      const auto idle = saved.Encode(3, 1500, full.hash);
      CHECK(idle.size() == jip::AgentAnimation::idle_bytes);
      CHECK(jip::AgentAnimation::Decode(idle, 3, 1500, full.hash) == saved);
      for (auto pair : {jip::AgentAnimation::Selectors{0, 4}, jip::AgentAnimation::Selectors{9, 3}}) {
        auto regenerated = saved;
        regenerated.selectors = pair;
        auto data = regenerated.Encode(3, 1500, full.hash);
        CHECK(data.size() == jip::AgentAnimation::selector_bytes);
        CHECK(jip::AgentAnimation::Decode(data, 3, 1500, full.hash) == regenerated);
        data.back() ^= 1;
        CHECK(!jip::AgentAnimation::Decode(data, 3, 1500, full.hash));
        data.resize(idle.size());
        CHECK(!jip::AgentAnimation::Decode(data, 3, 1500, full.hash));
        for (bool bit : {false, true}) {
          auto flagged = regenerated;
          flagged.transition_bit5 = bit;
          auto record = flagged.Encode(3, 1500, full.hash);
          CHECK(record.size() == jip::AgentAnimation::flags_bytes);
          CHECK(jip::AgentAnimation::Decode(record, 3, 1500, full.hash) == flagged);
          record.back() = 2;
          CHECK(!jip::AgentAnimation::Decode(record, 3, 1500, full.hash));
          record.pop_back();
          CHECK(!jip::AgentAnimation::Decode(record, 3, 1500, full.hash));
          flagged.selectors.reset();
          CHECK(!flagged.Valid());
        }
        regenerated.idle_remaining.reset();
        CHECK(!regenerated.Valid());
      }
    }
    saved.idle_remaining = 2000;
    CHECK(!saved.Valid());
    saved.idle_remaining.reset();
    saved.camera->fraction = 1.01f;
    CHECK(!saved.Valid());
    saved.camera.reset();
    motion.prior[1] = 32;
    CHECK(!saved.Valid());
    motion.prior[1] = 4;
    motion.clocks[1] = std::numeric_limits<float>::infinity();
    CHECK(!saved.Valid());
    motion.clocks[1] = 0;
    motion.elapsed = std::numeric_limits<float>::quiet_NaN();
    CHECK(!saved.Valid());
    motion.elapsed = 0.f;
    motion.drift[0] = 500.f;
    CHECK(!saved.Valid());
    saved.motion.reset();
    action.samples[0][1] = -32768.f;
    CHECK(saved.Encode(3, 1500, full.hash).empty());
    saved.action.reset();
    active.current = std::numeric_limits<float>::quiet_NaN();
    CHECK(saved.Encode(1, 1500, full.hash).empty());
    active.current = .0333f;
    pose.columns[2][2] = -1;
    CHECK(!saved.Valid());
    pose.columns[2][2] = 1;
    saved.layers[5].pose.columns[3][0] = 32768;
    CHECK(!saved.Valid());
  }
  auto short_checkpoint = encoded;
  if (!short_checkpoint.empty()) short_checkpoint.pop_back();
  CHECK(!jip::Checkpoint::Decode(short_checkpoint));
  auto header = start.Encode();
  std::stringstream file;
  CHECK(WriteRecord(file, header));
  CHECK(ReplayStart::Decode(ReadRecord(file)) == start);
  header.pop_back();
  CHECK(!ReplayStart::Decode(header));
  header.resize(15);
  CHECK(!ReplayStart::Decode(header));
  CHECK(!WriteRecord(file, Bytes(4097)));
  std::stringstream truncated("\x01\x10short");
  CHECK(ReadRecord(truncated).empty());

  ReplayCursor cursor(start.settings);
  uint64_t hash = 0;
  for (uint32_t t = 0; t <= 18000; ++t) {
    Frame f{t, uint16_t(t < 3 ? 0xffff : 63), t > 120, 4, hash};
    for (int i = 0; i < kSeats; ++i) {
      if (f.mask & Bit(i+1)) f.pads[i] = Sample(i+1, t);
      for (auto v : f.pads[i]) hash = hash * 131 + v;
    }
    hash = hash * 131 + f.mask;
    auto bytes = f.Bundle(cursor.epoch);
    CHECK(Frame::Decode(cursor.epoch, bytes) == f);
    CHECK(!Frame::Decode(cursor.epoch+1, bytes));
    bytes.pop_back();
    CHECK(!Frame::Decode(cursor.epoch, bytes));
    WorldFrame sample;
    sample.frame = t;
    if (t && t % 30 == 0) {
      CHECK(!cursor.Accept(f, sample));
      sample.counted = 18;
    }
    auto bad = f;
    bad.checksum ^= 1;
    CHECK(!cursor.Accept(bad, sample));
    bad = f;
    if (t > 3) {
      bad.mask |= 128;
      CHECK(!cursor.Accept(bad, sample));
    }
    CHECK(cursor.Accept(f, sample) && cursor.hash == hash);
    CHECK(!cursor.Accept(f, sample));
  }
}

void TestReconnect() {
  jip::LaunchRoster roster;
  roster.initial = 15;
  roster.players[2] = "original";
  CHECK(roster.Allows(4, 11, 3, "original"));
  CHECK(!roster.Allows(4, 11, 3, "replacement"));
  CHECK(!roster.Allows(4, 15, 3, "original"));
  CHECK(!roster.Allows(4, 9, 3, "original"));
  CHECK(!roster.Allows(4, 11, 1, "original"));
  CHECK(!roster.Allows(4, 11, 17, "original"));
  CHECK(!roster.Allows(4, 13, 2, ""));
  CHECK(jip::LaunchRoster::Full(16) == 65535);
  for (int seat = 2; seat <= kSeats; ++seat) {
    Start launch{733, 912, 65535};
    launch.late_join = true;
    launch.skills[seat-1] = TestSkills(seat);
    OrbProfiles original{};
    original[seat-1].Collect(799);
    jip::DepartedAgent saved{733, seat, TestSkills(seat+1), original[seat-1]};
    saved.orbs.Collect(42);
    jip::Admission disk{1000, seat, 4, TestSkills(seat), {1,2,3}, original[seat-1]};
    auto grant = disk;
    CHECK(saved.Resume(launch, original, grant));
    CHECK(grant.skills == saved.skills && grant.orbs == saved.orbs);
    CHECK(grant.weapons == disk.weapons && grant.preset == disk.preset && grant.tick == disk.tick);
    CHECK(jip::Admission::Decode(733, grant.Encode(733)) == grant);
    auto changed = disk;
    changed.skills = TestSkills(seat+2);
    CHECK(!saved.Resume(launch, original, changed) && changed.orbs == disk.orbs);
    changed = disk;
    changed.orbs.Collect(43);
    CHECK(!saved.Resume(launch, original, changed) && changed.skills == disk.skills);
    changed = disk;
    changed.slot = seat == 2 ? 3 : 2;
    CHECK(!saved.Resume(launch, original, changed));
    launch.keys = true;
    CHECK(!saved.Resume(launch, original, disk));
    launch.keys = false;
    saved.epoch++;
    CHECK(!saved.Resume(launch, original, disk));
    saved.epoch--;
    saved.orbs = {};
    CHECK(!saved.Resume(launch, original, disk));
  }
  roster.initial = 7;
  CHECK(roster.Allows(4, 7, 4, "newcomer"));
  CHECK(!roster.Allows(4, 3, 3, "original"));

  {
    ReplayStart launch{Start{733, 912, 15}, TestWorldRecords()};
    for (int s = 1; s <= 4; ++s) launch.settings.skills[s-1] = TestSkills(s);
    launch.settings.late_join = true;
    jip::History rolling(launch, true);
    jip::CheckpointSender offer;
    CHECK(rolling.valid && offer.AdmissionLimit(rolling, 15, false) == jip::rolling_limit);
    offer.tick = 11700;
    CHECK(offer.AdmissionLimit(rolling, 15, true) == 20700);
    rolling.cursor.mask = 11;
    CHECK(offer.AdmissionLimit(rolling, 15, false) == 20700);
    offer.tick = 0;
    CHECK(offer.AdmissionLimit(rolling, 15, false) == jip::max_ticks);
    jip::History ordinary(launch);
    CHECK(offer.AdmissionLimit(ordinary, 15, false) == jip::max_ticks);
  }

  Start settings{127, 11, 3};
  settings.late_join = true;
  LockstepEngine16 host(settings, 1, 0), old(settings, 2, 0);
  Bytes stale;
  auto ignore = [](int, const Bytes&) {};
  CHECK(!old.Poll(1,Sample(2,0),0,[&](int, const Bytes& b) { stale = b; }));
  CHECK(host.Receive(2,stale,1,ignore));
  host.Disconnect(2);
  uint64_t hash = 0;
  for (unsigned tick = 0; tick < 10; ++tick) {
    auto f = host.Poll(2, Sample(1,tick),hash,ignore);
    CHECK(f && f->mask == (tick < settings.delay + 2u ? 3 : 1));
    hash = f->NextHash();
  }
  CHECK(host.ScheduleJoin(2, 10));
  LockstepEngine16 returning(settings, 2, 2, 10);
  for (unsigned tick = 10; tick < 24; ++tick) {
    auto f = host.Poll(tick,Sample(1,tick),hash,[&](int to, const Bytes& b) {
      CHECK(to == 2 && returning.Receive(1,b,tick,ignore));
    });
    CHECK(f && f->mask == 3);
    CHECK(!host.Receive(2,stale,tick,ignore));
    CHECK(returning.Poll(tick,Sample(2,tick),hash,[&](int, const Bytes& b) {
      CHECK(host.Receive(2,b,tick,ignore));
    }) == f);
    CHECK(f->pads[1] == (tick < 10u+settings.delay ? Pad{} : Sample(2,tick-settings.delay)));
    hash = f->NextHash();
  }
  CHECK(!host.drift() && !returning.drift());
}

void TestSequentialJoins() {
  jip::LaunchRoster roster;
  roster.initial = 3;
  CHECK(roster.Allows(4, 3, 3, "third") && roster.Allows(4, 7, 4, "fourth"));
  CHECK(!roster.Allows(4, 3, 4, "fourth") && !roster.Allows(4, 1, 2, "other"));
  CHECK(!jip::LaunchRoster::CanLaunch(4, 5));
  CHECK(!jip::LaunchRoster::CanLaunch(4, 1));
  CHECK(jip::LaunchRoster::CanLaunch(16, 0x7fff));
  ReplayStart start{Start{733, 912, 3}, TestWorldRecords()};
  start.settings.late_join = true;
  start.settings.skills[0] = TestSkills(1);
  start.settings.skills[1] = TestSkills(2);
  jip::History h(start);
  jip::Receiver r;
  h.Respond(jip::opening, [&](auto b) { CHECK(r.Receive(733, b)); });
  CHECK(r.start == start);
  jip::Admission third{12, 3, 2, TestSkills(3), {1,2,3}, {}};
  third.orbs.bits[1] = 42;
  h.RecordJoin(third);
  for (unsigned t = 0; t < 16; ++t) {
    Frame f{t, uint16_t(t < 12 ? 3 : 7), false, 4, h.cursor.hash};
    f.pads[0] = Sample(1,t);
    WorldFrame w;
    w.frame = t;
    h.Input(f);
    h.World(w.Encode(733));
  }
  CHECK(h.valid && h.cursor.mask == 7);
  h.Respond(0, [&](auto b) { CHECK(b.front() != jip::prior_join); CHECK(r.Receive(733,b)); }, 12);
  CHECK(r.inputs.size() == 12);
  for (unsigned t = 0; t < 12; ++t)
    CHECK(r.cursor->Accept(r.inputs.at(t), r.samples.at(t)));
  Bytes event;
  h.Respond(12, [&](auto b) {
    if (b.front() == jip::prior_join) event = b;
    else CHECK(r.Receive(733,b));
  });
  auto accept = [&](const jip::Admission* a) {
    return jip::AcceptHistory(*r.cursor, r.inputs.at(12), r.samples.at(12), a);
  };
  CHECK(!event.empty() && !accept(nullptr));
  auto bad = third;
  bad.slot = 4;
  CHECK(!accept(&bad));
  bad = third;
  ++bad.tick;
  CHECK(!accept(&bad) && r.cursor->tick == 12 && r.cursor->mask == 3);
  CHECK(!r.Receive(734,event) && r.Receive(733,event) && r.Receive(733,event));
  CHECK(r.joins.at(12) == third);
  auto conflict = event;
  conflict[10] = 1;
  CHECK(!r.Receive(733,conflict) && r.joins.at(12) == third);
  CHECK(accept(&r.joins.at(12)) && !r.Receive(733,event));
  for (unsigned t = 13; t < 16; ++t)
    CHECK(r.cursor->Accept(r.inputs.at(t), r.samples.at(t)));
  CHECK(r.cursor->hash == h.cursor.hash && r.cursor->mask == 7);
}

void TestJoin() {
  {
    CHECK(jip::CheckpointRoom({6}, 4, 7, false));
    CHECK(jip::CheckpointRoom({6}, 4, 15, false));
    CHECK(jip::CheckpointRoom({6}, 16, 32767, false));
    CHECK(jip::CheckpointRoom({6}, 16, 65535, false));
    CHECK(!jip::CheckpointRoom({6}, 4, 3, false));
    CHECK(!jip::CheckpointRoom({6}, 4, 13, false));
    CHECK(!jip::CheckpointRoom({4}, 4, 7, false));
    CHECK(!jip::CheckpointRoom({6}, 4, 7, true));
    jip::CheckpointLaunch stationary;
    stationary.Observe(29, Pose{8, 0, 0, 100});
    stationary.Observe(30, {});
    stationary.Observe(33, Pose{0, 0, 0, 100});
    stationary.Observe(90, Pose{0, 2, 0, 100});
    stationary.Observe(100, Pose{2, 0, 0, 100, true});
    stationary.Observe(120, Pose{0, 0, .5f, 100});
    CHECK(!stationary.moved);
    auto moving = stationary;
    stationary.Observe(jip::setup_ticks, Pose{2, 0, 0, 100});
    moving.Observe(jip::setup_ticks - 1, Pose{0, 0, -2, 100});
    CHECK(!stationary.moved && moving.moved);
    jip::Checkpoint capture;
    CHECK(!stationary.CanRestore(capture));
    capture.animations[2].transition_bit5 = true;
    CHECK(!stationary.CanRestore(capture));
    capture.animations[1] = {};
    CHECK(!stationary.CanRestore(capture) && moving.CanRestore(capture));
    for (bool flag : {false, true}) {
      capture.animations[1].transition_bit5 = flag;
      CHECK(stationary.CanRestore(capture));
    }
    jip::CheckpointInputs inputs;
    std::vector<uint32_t> ticks;
    auto submit = [&](const Frame& f) { ticks.push_back(f.tick); return true; };
    Frame f{};
    f.tick = 4500;
    CHECK(inputs.Push(f, submit) && ticks.empty());
    f.tick += 2;
    CHECK(!inputs.Push(f, submit) && ticks.empty());
    --f.tick;
    CHECK(!inputs.Push(f, [](const Frame&) { return false; }));
    CHECK(inputs.Push(f, submit) && ticks.size() == 1 && ticks.front() == 4500);
    CHECK(inputs.Flush(submit) && inputs.Flush(submit));
    CHECK(ticks.size() == 2 && ticks.back() == 4501 && !inputs.held);
    jip::CheckpointChoice choice;
    CHECK(!choice.Request(1, false) && !choice.Accept({6}, 4, false));
    choice.enabled = true;
    CHECK(!choice.Accept({6}, 4, false));
    CHECK(choice.Request(2, false) && choice.Accept({6}, 4, false));
    CHECK(!choice.Accept({4}, 4, false) && !choice.Accept({6}, 4, true));
    CHECK(!choice.Accept({6}, 2, false) && !choice.Accept({6}, 17, false));
    CHECK(!choice.Request(3, false));  // Probe launch replay on an older host.
    CHECK(choice.Request(5, true));     // Never mix a partial export with launch.
    choice.expired = true;
    CHECK(choice.Request(6, false));
    choice.Cancel();
    CHECK(!choice.expired && !choice.Accept({6}, 4, false));
  }
  {
    jip::CheckpointSender sender;
    sender.tick = 900;
    sender.data.assign(9 * jip::page_bytes + 53, 'a');
    std::vector<Bytes> packets;
    auto send = [&](const Bytes& b) { packets.push_back(b); };
    sender.Respond(733, 1, send);
    CHECK(packets.empty());
    sender.Respond(733, 0, send);
    CHECK(packets.size() == 8);
    jip::CheckpointReceiver transfer;
    CHECK(!transfer.Receive(734, packets[0]));
    auto bad = packets[0];
    crackdown::StoreBE32(bad.data(), 13, jip::max_checkpoint_bytes + 1);
    CHECK(!transfer.Receive(733, bad));
    for (size_t i = packets.size(); i > 1; --i) CHECK(transfer.Receive(733, packets[i-1]));
    CHECK(!transfer.Complete() && transfer.next == 0);
    bad = packets[1];
    bad.back() ^= 1;
    CHECK(!transfer.Receive(733, bad));
    bad = packets[0];
    crackdown::StoreBE32(bad.data(), 9, 930);
    CHECK(!transfer.Receive(733, bad));
    bad = packets[0];
    bad.pop_back();
    CHECK(!transfer.Receive(733, bad));
    packets.clear();
    sender.Respond(733, transfer.next, send);
    for (const auto& b : packets) CHECK(transfer.Receive(733, b));
    CHECK(transfer.next == 8 * jip::page_bytes);
    packets.clear();
    sender.Respond(733, transfer.next, send);
    CHECK(packets.size() == 2);
    for (const auto& b : packets) CHECK(transfer.Receive(733, b));
    CHECK(transfer.Complete());
    jip::Receiver receiver;
    CHECK(!transfer.Open(733, receiver) && !receiver.start);
  }
  ReplayStart start{Start{733, 912, 7}, TestWorldRecords()};
  for (int s = 1; s <= 3; ++s) start.settings.skills[s-1] = TestSkills(s);
  start.settings.late_join = true;
  CHECK(Start::Decode(start.settings.Encode()) == start.settings);
  auto invalid = start.settings.Encode();
  invalid[13] |= 4;
  CHECK(!Start::Decode(invalid));
  jip::History h(start);
  jip::Receiver r;
  std::vector<Bytes> pages;
  h.Respond(jip::opening, [&](auto b) { pages.push_back(b); });
  CHECK(!pages.empty());
  for (auto it = pages.rbegin(); it != pages.rend(); ++it) {
    CHECK(!r.Receive(734, *it));
    CHECK(r.Receive(733, *it));
  }
  CHECK(r.start == start);
  jip::History retail(ReplayStart{start.settings, TestWorldRecords({4}), {}, {4}});
  uint64_t hash = 0;
  for (unsigned t = 0; t <= 30; ++t) {
    Frame f{t, 7, false, 4, hash};
    f.pads[0] = Sample(1,t);
    WorldFrame w;
    w.frame = t;
    if (t == 30) {
      w.counted = 5;
      w.checksum = 57;
    } else hash = f.NextHash();
    h.Input(f);
    h.World(w.Encode(733));
    retail.Input(f);
    retail.World(w.Encode(733));
  }
  CHECK(h.valid && retail.valid);
  jip::Checkpoint cp{30, hash, start, {}};
  cp.resume.campaign.supplies = {1, 8};
  for (int i = 0; i < 3; ++i) cp.agents[i] = Pose{float(i), 1, 2, 100, false, 30};
  CHECK(cp.Valid());
  auto packet = cp.Encode();
  const auto copy = jip::Checkpoint::Decode(packet);
  CHECK(copy && copy->Encode() == packet);
  if (!packet.empty()) {
    packet.back() = 101;
    CHECK(!jip::Checkpoint::Decode(packet));
    packet.back() = 100;
    crackdown::StoreBE32(packet.data(), packet.size()-17, 0x7fc00000);
    CHECK(!jip::Checkpoint::Decode(packet));
  }
  auto bad_cp = cp;
  bad_cp.hash ^= 1;
  CHECK(!h.Retain(bad_cp));
  bad_cp = cp;
  bad_cp.resume.settings.epoch++;
  CHECK(!h.Retain(bad_cp));
  bad_cp = cp;
  bad_cp.agents[1]->driving = true;
  CHECK(!h.Retain(bad_cp));
  bad_cp = cp;
  bad_cp.agents[0]->applied--;
  CHECK(!h.Retain(bad_cp));
  bad_cp = cp;
  bad_cp.resume.campaign.records.pop_back();
  CHECK(!h.Retain(bad_cp));
  bad_cp = cp;
  bad_cp.parked = ParkedFrame{cp.tick, 57, {{42, ParkedCar{}}}};
  CHECK(!h.Retain(bad_cp));
  CHECK(!h.checkpoint && h.Retain(cp));
  CHECK(!h.Retain(cp) && h.checkpoint && h.checkpoint->hash == hash);
  {
    jip::History source(start, true);
    jip::History from_launch(start);
    auto saved = cp;
    saved.tick = 2 * jip::max_ticks + 900;
    saved.hash = 0;
    for (uint32_t t = 0; t <= saved.tick; ++t) {
      Frame input{t, 7, false, 4, saved.hash};
      WorldFrame sample;
      sample.frame = t;
      if (t && t % 30 == 0) {
        sample.counted = 3;
        sample.checksum = 57;
      }
      source.Input(input);
      source.World(sample.Encode(733));
      if (t <= jip::max_ticks) {
        from_launch.Input(input);
        from_launch.World(sample.Encode(733));
        CHECK(from_launch.valid == (t < jip::max_ticks));
      }
      if (t == 30) {
        auto early = cp;
        early.hash = saved.hash;
        CHECK(source.Retain(early));
      }
      if (t == jip::max_ticks + 29) CHECK(source.checkpoint && source.Find(30));
      if (t == jip::max_ticks + 30) CHECK(!source.checkpoint && !source.Find(30));
      if (t < saved.tick) saved.hash = input.NextHash();
    }
    saved.action_random = 71;
    saved.combat.emplace().milliseconds = 33 * saved.tick;
    saved.equipment.emplace().next = -3000;
    for (int i = 0; i < 3; ++i) {
      saved.agents[i]->applied = saved.tick;
      saved.combat->seats[i] = {100.f, 100.f, 0, {}};
      for (int j = 0; j < 3; ++j)
        saved.equipment->seats[i][j] = {-2000 - 3*i - j, {1,2,3,4}};
      auto& animation = saved.animations[i+1];
      animation.root.columns = {Point{1,0,0}, Point{0,1,0}, Point{0,0,1}, Point{1891,11,-1821}};
      animation.upper = animation.root;
      for (auto& layer : animation.layers) layer.pose = animation.root;
      animation.layers[0].clip = 2001;
    }
    CHECK(source.valid && source.frames.size() == jip::max_ticks);
    CHECK(source.End() == saved.tick + 1 && source.first_tick == saved.tick + 1 - jip::max_ticks);
    CHECK(!source.Find(source.first_tick - 1) && !source.Find(source.End()));
    CHECK(source.prefix.Complete(saved));
    std::vector<Bytes> response;
    auto send = [&](const Bytes& packet) { response.push_back(packet); };
    source.Respond(jip::opening, send);
    source.Respond(source.first_tick - 1, send);
    CHECK(response.empty());
    source.Respond(source.first_tick, send);
    CHECK(response.size() == 2 * jip::window);
    if (!response.empty()) CHECK(crackdown::LoadBE32(response.front().data(), 5) == source.first_tick);
    CHECK(source.Matches({saved.tick, 3, 57}, saved.hash));
    CHECK(!source.Matches({saved.tick - jip::max_ticks, 3, 57}, saved.hash));
    CHECK(source.Retain(saved));
    jip::CheckpointSender sender;
    CHECK(sender.Prepare(source) && sender.CanOffer(source));
    {
      auto traffic = source;
      WorldFrame moving;
      moving.frame = saved.tick + 1;
      Car car;
      car.id = 1;
      car.type = 42;
      for (int i = 0; i < 3; ++i) car.basis[i][i] = 1;
      car.velocity[0] = 26.f;
      moving.cars.push_back(car);
      traffic.Input(Frame{moving.frame, 7, false, 4, traffic.cursor.hash});
      traffic.World(moving.Encode(733));
      CHECK(traffic.valid && traffic.last_vehicle_motion == moving.frame);
      CHECK(!sender.CanOffer(traffic) && !sender.Prepare(traffic));
      moving.cars.front().velocity = {};
      for (float spin : {0.f, 1.f, 0.f}) {
        ++moving.frame;
        moving.cars.front().spin[1] = spin;
        traffic.Input(Frame{moving.frame, 7, false, 4, traffic.cursor.hash});
        traffic.World(moving.Encode(733));
        CHECK(traffic.valid && !sender.CanOffer(traffic));
      }
      CHECK(traffic.last_vehicle_motion == saved.tick + 3);
      CHECK(sender.CanOffer(source));
    }
    {
      auto garage = source;
      garage.checkpoint.reset();
      auto parked = saved;
      parked.parked = ParkedFrame{saved.tick, 57, {}};
      parked.parked->stream_cursor = 0;
      WorldFrame boundary;
      boundary.frame = saved.tick;
      boundary.checksum = 57;
      boundary.counted = 5;
      for (uint32_t id : {1u, 2u}) {
        Car car;
        car.id = id;
        car.type = ParkedCar::type;
        car.health = 170.f;
        for (int i = 0; i < 3; ++i) car.basis[i][i] = 1;
        boundary.cars.push_back(car);
        parked.parked->cars[id].suspension.emplace().fill(.01f);
      }
      auto& bytes = garage.frames.back().world;
      bytes = boundary.Encode(733);
      bytes.front() = jip::snapshot;
      CHECK(garage.Retain(parked));
      jip::CheckpointSender transfer;
      CHECK(transfer.Prepare(garage));
      auto next = boundary;
      next.checksum = next.counted = 0;
      std::swap(next.cars[0], next.cars[1]);
      next.cars[0].position[1] = .06f;
      next.cars[0].velocity[1] = .2f;
      next.cars[0].spin[0] = .09f;
      auto append = [&](jip::History& h, WorldFrame sample, std::array<uint32_t, kSeats> occupied = {}) {
        sample.frame = h.End();
        h.Input(Frame{sample.frame, 7, false, 4, h.cursor.hash});
        h.World(sample.Encode(733), occupied);
        CHECK(h.valid);
      };
      {
        jip::History launch(start, true);
        auto idle = parked;
        idle.tick = idle.parked->tick = jip::traffic_setup_ticks;
        for (auto& agent : idle.agents)
          if (agent) agent->applied = idle.tick;
        auto still = boundary;
        still.counted = 0;
        still.checksum = 0;
        while (launch.End() < idle.tick) {
          if (launch.End() == jip::setup_ticks) {
            auto reject_gap = [&](auto edit) {
              auto active = launch;
              Frame input{active.End(), 7, false, 4, active.cursor.hash};
              edit(input);
              active.Input(input);
              still.frame = input.tick;
              still.counted = 5;
              still.checksum = 57;
              active.World(still.Encode(733));
              CHECK(active.valid && !active.idle_gap);
            };
            reject_gap([](Frame& f) { f.pads[1][0] = 1; });
            reject_gap([](Frame& f) { f.pvp = true; });
            reject_gap([](Frame& f) { --f.bubbles; });
          }
          still.counted = launch.End() && launch.End() % 30 == 0 ? 5 : 0;
          still.checksum = still.counted ? 57 : 0;
          append(launch, still);
        }
        idle.hash = launch.cursor.hash;
        append(launch, boundary);
        CHECK(launch.idle_gap && launch.Retain(idle));
        jip::CheckpointSender initial;
        CHECK(initial.Prepare(launch) && !initial.traffic_data.empty());
        initial.Pin(launch);
        CHECK(!initial.use_traffic);
        auto moving = next;
        moving.cars[0].velocity[1] = 12.f;
        append(launch, moving);
        CHECK(!launch.CanReplayVehicles(idle.tick) && initial.CanOffer(launch));
        CHECK(!initial.use_traffic); // Existing pages stay pinned until a new request.
        initial.Pin(launch);
        CHECK(initial.use_traffic);
        jip::CheckpointReceiver late;
        for (uint32_t offset = 0; offset < initial.data.size(); offset += jip::checkpoint_window * jip::page_bytes)
          initial.Respond(733, offset, [&](const Bytes& b) { CHECK(late.Receive(733, b)); });
        jip::Receiver peer;
        CHECK(late.Open(733, peer));
        CHECK(late.capture && jip::SetupDuration(*late.capture) == idle.tick);
        CHECK(launch.prefix.MatchesIdleGap(idle));
        idle.resume.settings.pvp = true;
        CHECK(!launch.prefix.MatchesIdleGap(idle));
        idle.resume.settings.pvp = false;
        ++idle.hash;
        CHECK(!launch.prefix.MatchesIdleGap(idle));
      }
      {
        auto skipped = garage;
        auto later = parked;
        later.tick += 30;
        later.parked->tick = later.tick;
        for (auto& agent : later.agents)
          if (agent) agent->applied = later.tick;
        later.animations.at(1).layers[0].clip = 6002;
        while (skipped.End() < later.tick) append(skipped, next);
        later.hash = skipped.cursor.hash;
        append(skipped, boundary);
        CHECK(skipped.Retain(later) && !transfer.Prepare(skipped));
        append(skipped, next);
        CHECK(transfer.tick == saved.tick && transfer.CanOffer(skipped));
      }
      append(garage, next);
      CHECK(garage.last_vehicle_motion == saved.tick + 1);
      CHECK(transfer.CanOffer(garage) && transfer.Prepare(garage));
      auto reject = [&](auto edit) {
        auto altered = next;
        edit(altered);
        auto history = garage;
        append(history, altered);
        append(history, next);
        CHECK(!transfer.CanOffer(history) && !transfer.Prepare(history));
      };
      reject([](auto& w) { w.cars.pop_back(); });
      reject([](auto& w) { w.cars[0].id = 3; });
      reject([](auto& w) { w.cars[0].type++; });
      reject([](auto& w) { w.cars[0].origin[0] += 1; });
      reject([](auto& w) { w.cars[0].position[1] += .06f; });
      reject([](auto& w) { w.cars[0].velocity[0] = 1; });
      reject([](auto& w) { w.cars[0].spin[2] = 1; });
      {
        auto settling = garage;
        auto bounce = next;
        bounce.cars[0].velocity[1] = .75f;
        bounce.cars[0].spin[0] = .15f;
        auto settled = next;
        settled.cars[0].position[1] = .195f;
        std::swap(settled.cars[0], settled.cars[1]);
        for (int attempt = 0; attempt < 2; ++attempt) {
          append(settling, bounce);
          CHECK(!transfer.CanOffer(settling));
          for (int t = 1; t < 30; ++t) {
            auto quiet = settled;
            if (settling.End() % 30 == 0) {
              quiet.counted = boundary.counted;
              quiet.checksum = boundary.checksum;
            }
            append(settling, quiet);
          }
          CHECK(!transfer.CanOffer(settling));
        }
        append(settling, settled);
        CHECK(transfer.CanOffer(settling));
        for (int i : {0, 1}) {
          auto invalid = settling;
          auto drift = settled;
          drift.cars[i].position[1] = i ? .201f : .11f;
          append(invalid, drift);
          CHECK(!invalid.garage && !transfer.CanOffer(invalid));
        }
      }
      reject([](auto& w) { w.cars[0].health -= 1; });
      reject([](auto& w) { w.cars[0].wreck = true; });
      {
        auto driving = garage;
        auto moved = next;
        moved.cars[0].position[2] += 20;
        moved.cars[0].velocity[2] = 8;
        std::array<uint32_t, kSeats> occupied{};
        occupied[2] = moved.cars[0].id;
        append(driving, moved, occupied);
        CHECK(transfer.CanOffer(driving) && transfer.Prepare(driving));
        std::swap(moved.cars[0], moved.cars[1]);
        append(driving, moved, occupied);
        CHECK(transfer.CanOffer(driving));
        auto disqualify = [&](auto alter) {
          auto h = driving;
          auto seats = occupied;
          auto cars = moved;
          alter(seats, cars);
          append(h, cars, seats);
          append(h, moved, occupied);
          CHECK(!transfer.CanOffer(h) && !transfer.Prepare(h));
        };
        disqualify([](auto& s, auto&) { s[2] = 0; });
        disqualify([](auto& s, auto&) { std::swap(s[2], s[1]); });
        disqualify([](auto& s, auto&) { s[0] = 1; });
        disqualify([](auto& s, auto&) { s[2] = 1; });
        disqualify([](auto&, auto& w) { w.cars[1].health -= 1; });
        disqualify([](auto&, auto& w) { w.cars[1].position[2] = 33; });
        disqualify([](auto&, auto& w) { w.cars[0].velocity[2] = 2; });
        auto both = occupied;
        both[1] = moved.cars[0].id;
        auto pair = moved;
        pair.cars[0].position[0] += 12;
        pair.cars[0].velocity[0] = 4;
        for (auto two : {garage, driving}) {
          append(two, pair, both);
          CHECK(two.CanReplayVehicles(saved.tick) && transfer.CanOffer(two));
          auto swapped = two;
          auto reversed = both;
          std::swap(reversed[1], reversed[2]);
          append(swapped, pair, reversed);
          CHECK(!transfer.CanOffer(swapped));
          auto exited = two;
          append(exited, moved, occupied);
          CHECK(!transfer.CanOffer(exited));
          auto far = pair;
          far.cars[0].position[0] = 33;
          append(two, far, both);
          CHECK(!transfer.CanOffer(two));
        }
        auto unknown = garage;
        append(unknown, moved, {0, 0, UINT32_MAX});
        CHECK(!transfer.CanOffer(unknown));
        auto inactive = garage;
        append(inactive, moved, {0, 0, 0, 2});
        CHECK(!transfer.CanOffer(inactive));
      }
      auto legacy = source;
      legacy.checkpoint.reset();
      legacy.frames.back().world = bytes;
      parked.parked->stream_cursor.reset();
      CHECK(legacy.Retain(parked));
      append(legacy, next);
      CHECK(!transfer.CanOffer(legacy));
    }
    // A newer capture may still be in motion. The last complete export
    // must remain readable until the corresponding world pairs expire.
    if (source.checkpoint) {
      auto original = sender.data;
      source.checkpoint->animations.at(1).layers[0].clip = 6002;
      CHECK(!sender.Prepare(source) && sender.data == original && sender.tick == saved.tick);
    }
    jip::CheckpointReceiver transfer;
    for (uint32_t offset = 0; offset < sender.data.size(); offset += jip::checkpoint_window * jip::page_bytes)
      sender.Respond(733, offset, [&](const Bytes& b) { CHECK(transfer.Receive(733, b)); });
    jip::Receiver peer;
    CHECK(transfer.Open(733, peer));
    CHECK(peer.cursor && peer.cursor->tick == saved.tick && peer.cursor->hash == saved.hash);
    CHECK(peer.inputs.contains(saved.tick) && peer.samples.contains(saved.tick));
    CHECK(transfer.capture && transfer.capture->equipment == saved.equipment);
    CHECK(transfer.Limit() == saved.tick + jip::max_ticks);
    jip::Admission late{saved.tick + 45, 4, 3, TestSkills(4), {}, {}};
    const auto proof = jip::Proof(733, late, {saved.tick, 3, 57}, saved.hash);
    CHECK(source.Verify(4, proof));
    source.RecordJoin(late);
    CHECK(source.valid);
    // Append the live tail, including the grant. Its absolute wire ticks
    // must survive eviction of older history on every append.
    for (uint32_t t = saved.tick + 1; t <= late.tick; ++t) {
      Frame input{t, uint16_t(t == late.tick ? 15 : 7), false, 4, source.cursor.hash};
      WorldFrame sample;
      sample.frame = t;
      if (t % 30 == 0) {
        sample.counted = 3;
        sample.checksum = 58;
      }
      source.Input(input);
      source.World(sample.Encode(733));
    }
    CHECK(source.valid && source.cursor.mask == 15 && source.End() == late.tick + 1);
    response.clear();
    source.Respond(late.tick - 1, send, late.tick);
    CHECK(response.size() == 2);
    response.clear();
    source.Respond(late.tick, send);
    CHECK(response.size() == 3 && response.front().front() == jip::prior_join);
    CHECK(!source.Verify(4, proof));
  }
  h.Respond(0, [&](auto b) { if (b.front() == jip::snapshot) CHECK(r.Receive(733,b)); });
  CHECK(r.inputs.empty() && r.samples.size() == jip::window);
  h.Respond(0, [&](auto b) { CHECK(r.Receive(733,b)); });
  CHECK(r.inputs.size() == jip::window && r.samples.size() == jip::window);
  CHECK(r.cursor->Accept(r.inputs.at(0),r.samples.at(0)));
  CHECK(!r.Receive(733,h.frames[0].input));
  jip::Admission a{30,4,3,TestSkills(4),{}, {}};
  a.orbs.Collect(799);
  auto armed = a;
  armed.weapons.back() = 4;
  CHECK(jip::Admission::Decode(733, armed.Encode(733), {4}) == armed);
  CHECK(retail.Verify(4, jip::Proof(733, armed, {30,5,57}, hash)) == armed);
  for (unsigned bit = 3; bit < 8; ++bit) {
    armed.weapons.back() = uint8_t(1u << bit);
    CHECK(!jip::Admission::Decode(733, armed.Encode(733), {4}));
    CHECK(jip::Admission::Decode(733, armed.Encode(733), {6}) == armed);
    auto request = jip::Proof(733, armed, {30,5,57}, hash);
    CHECK(!retail.Verify(4, request) && h.Verify(4, request) == armed);
  }
  auto proof = jip::Proof(733,a,{30,5,57},hash);
  CHECK(h.Verify(4,proof) == a && !h.Verify(3,proof));
  proof.back() ^= 1;
  CHECK(!h.Verify(4,proof));
  CHECK(!h.Verify(4,jip::Proof(733,a,{30,5,58},hash)));
  CHECK(!jip::Admission::Decode(734,a.Encode(733)));
  auto stale = h;
  stale.frames.resize(91);
  CHECK(!stale.Verify(4,jip::Proof(733,a,{30,5,57},hash)));
  auto malformed = a.Encode(733);
  malformed[9] = 17;
  CHECK(!jip::Admission::Decode(733,malformed));
  LockstepEngine16 host(start.settings,1,0,29);
  LockstepEngine16 peer(start.settings,2,0,29);
  CHECK(!host.ScheduleJoin(1,30) && !host.ScheduleJoin(4,28));
  CHECK(host.ScheduleJoin(4,30));
  CHECK(peer.ScheduleJoin(4,30));
  a.Apply(start.settings);
  LockstepEngine16 joining(start.settings,4,0,30);
  auto fast = start.settings;
  fast.delay = 1;
  LockstepEngine16 short_delay(fast,4,0,30);
  CHECK(!short_delay.Poll(1,{},hash,[](int,const Bytes&) {}));
  auto ignore = [](int,const Bytes&) {};
  auto deliver = [&](int to, const Bytes& b) {
    if (to == 2) CHECK(peer.Receive(1,b,1,ignore));
    if (to == 4) CHECK(joining.Receive(1,b,1,ignore));
  };
  for (auto t : {29,30,31}) {
    auto f = host.Poll(1,{},hash,deliver);
    CHECK(f && f->mask == (t == 29 ? 7 : 15));
    CHECK(peer.Poll(1,{},hash,ignore) == f);
    if (t >= 30) CHECK(joining.Poll(1,{},hash,ignore) == f);
    hash = f->NextHash();
  }
}

void TestBossNotices() {
  BossNotices notices;
  notices.Defeat(21, 1);
  CHECK(!notices.Next(100, 0));
  notices.Defeat(7, 300);
  CHECK(!notices.Next(300, 0));
  notices.Defeat(0, 300);
  notices.Defeat(20, 299);
  notices.Defeat(20, 302);
  CHECK(notices.Next(301, 0) == 20);
  CHECK(notices.Next(301, 1u << 20) == 0);
  CHECK(notices.Next(301, (1u << 20) | 1u) == 7);
  CHECK(!notices.Next(700, (1u << 20) | 129u));
  notices.Reset();
  CHECK(!notices.Next(701, 0));
  notices.Defeat(0, 0);
  CHECK(notices.Next(1, 0) == 0);
}

void TestCampaignWorld() {
  auto world = TestWorldRecords();
  const auto empty = CampaignWorld{}.ForGuest({});
  CHECK(empty && empty->size() == kRecordHeader);
  const auto fresh = world.ForGuest({});
  CHECK(fresh && CampaignWorld::Read(*fresh) == world);
  CHECK(CampaignWorld{}.ForGuest(*fresh) == empty);
  Bytes local(kRecordHeader + AgentSkills::bytes);
  crackdown::StoreBE32(local.data(), 0, 0x4352414B);
  crackdown::StoreBE32(local.data(), 4, 6);
  crackdown::StoreBE32(local.data(), 8, 3);
  crackdown::StoreBE32(local.data(), 16, AgentSkills::bytes);
  auto skills = TestSkills(3);
  std::copy(skills.data.begin(), skills.data.end(), local.begin() + kRecordHeader);
  for (auto b : skills.data) local[15] ^= b;
  local.insert(local.end(), empty->begin(), empty->end());
  CHECK(CampaignWorld::Read(local) == CampaignWorld{});
  const auto mixed = world.ForGuest(local);
  CHECK(mixed && CampaignWorld::Read(*mixed) == world);
  auto staged = *mixed;
  std::optional<AgentSkills> saved;
  CHECK(StageSkills(staged, saved) && saved == skills && staged == *fresh);
  CHECK(StageSkills(staged, saved) && !saved && staged == *fresh);
  auto damaged = local;
  damaged[15] ^= 1;
  CHECK(!StageSkills(damaged, saved) && !saved && damaged[20] == skills.data[0]);
  damaged.pop_back();
  CHECK(!StageSkills(damaged, saved) && !saved);
  CHECK(CampaignWorld{}.ForGuest(*mixed) == local);
  auto different = world;
  different.records[15] = different.records[20] = 0;
  CHECK(different.ForGuest(*mixed) == different.ForGuest(local));
  for (size_t n = 0; n < mixed->size(); ++n)
    CHECK(!CampaignWorld::Read(std::span(*mixed).first(n)));
  for (size_t i = 0; i < world.records.size(); ++i) {
    auto corrupt = world;
    corrupt.records[i] ^= 1;
    CHECK(!corrupt.Valid());
  }
  CHECK(CampaignWorld::ValidRecord(19, Bytes{1, 0}));
  CHECK(CampaignWorld::ValidRecord(19, Bytes{21, 1}));
  CHECK(!CampaignWorld::ValidRecord(19, Bytes{22, 0}));
  CHECK(!CampaignWorld::ValidRecord(19, Bytes{0, 17}));
  CHECK(!CampaignWorld::ValidRecord(19, Bytes{0, 1, 0, 4}));
  CHECK(!CampaignWorld::ValidRecord(3, skills.data));
  Bytes bosses(399);
  bosses[378] = 2;
  CHECK(!CampaignWorld::ValidRecord(15, bosses));

  constexpr CampaignFormat retail{4};
  const auto original = TestWorldRecords(retail);
  CHECK(original.records.size() == 661 && !original.Valid() && !world.Valid(retail));
  CHECK(!original.Valid({5}) && !CampaignWorld{}.ForGuest({}, {5}));
  CHECK(!original.ForGuest(local, retail) && !original.ForGuest({}));
  auto personal = local;
  crackdown::StoreBE32(personal.data(), 4, 4);
  CHECK(!original.ForGuest(personal, retail));
  crackdown::StoreBE32(personal.data() + personal.size() - kRecordHeader, 4, 4);
  auto combined = original.ForGuest(personal, retail);
  CHECK(combined && CampaignWorld::Read(*combined, retail) == original);
  CHECK(!CampaignWorld::Read(*combined) && !world.ForGuest(*combined));
  CHECK(!StageSkills(*combined, saved));
  CHECK(StageSkills(*combined, saved, retail) && saved == skills);
  CHECK(combined == original.ForGuest({}, retail));
  CHECK(!CampaignWorld::ValidRecord(15, Bytes(399), retail));
  CHECK(!CampaignWorld::ValidRecord(15, Bytes(378)));
  Armory catalog{retail};
  catalog.data[18] = 1;
  catalog.data[19] = 0xff;  // First equipment byte, outside the unlocks.
  CHECK(catalog.Unlocks()[2] == 4);
  CHECK(Armory::Valid(catalog.Payload(), retail) && !Armory::Valid(catalog.Payload()));
  CHECK(!Armory::Valid(catalog.data, retail));
  CHECK(!UpdateGuestWeapons(local, catalog));
}

void TestSupplies() {
  SupplyPoints points;
  CHECK(points.Valid() && !points.Cycle(0, 1));
  Bytes data(84);
  data[2] = data[78] = 1;
  data[3] = data[83] = 1;
  CHECK(points.Read(data) && points.count == 40 && points.Open(1) && points.Open(39));
  CHECK(!points.Open(0) && !points.Open(40) && !points.Open(255));
  CHECK(points.Cycle(0, 1) == 2 && points.Cycle(2, 1) == 40 && points.Cycle(40, 1) == 0);
  CHECK(points.Cycle(0, -1) == 40 && points.Cycle(40, -1) == 2 && points.Cycle(2, -1) == 0);
  CHECK(!points.Read(Bytes(86)) && !points.Read(Bytes(9)) && !points.Read(Bytes(4)));
  data[0] = 2;
  CHECK(!points.Read(data));
  data[0] = 0;
  Bytes file(kRecordHeader, 0);
  crackdown::StoreBE32(file.data(), 0, 0x4352414B);
  crackdown::StoreBE32(file.data(), 4, 6);
  crackdown::StoreBE32(file.data(), 8, 10);
  crackdown::StoreBE32(file.data(), 16, uint32_t(data.size()));
  file.insert(file.end(), data.begin(), data.end());
  const auto end = CampaignWorld{}.ForGuest({});
  file.insert(file.end(), end->begin(), end->end());
  const auto world = CampaignWorld::Read(file);
  CHECK(world && world->supplies == points && world->records.empty());
  CHECK(CampaignWorld{}.ForGuest(file) == end);
  auto host = *world;
  host.supplies.mask = 1;
  const auto staged = host.ForGuest(file);
  CHECK(staged && CampaignWorld::Read(*staged) == host);
  CHECK((*staged)[kRecordHeader + 3] == 1 && (*staged)[kRecordHeader + 83] == 1);
  CHECK(world->ForGuest(*staged) == file);
  file[15] ^= 1;
  CHECK(!CampaignWorld::Read(file));
  RespawnTimer timer;
  for (unsigned i = 1; i <= 260; ++i) CHECK(timer.Advance(true, 240) == (i == 240));
}

void TestOrbPages(bool keys) {
  Lobby host(1, {6}, keys);
  host.SelectKeys(keys);
  host.Roster(0xffff);
  host.Select(0, true);
  std::vector<Lobby> guests;
  for (int slot = 2; slot <= 16; ++slot) {
    auto& peer = guests.emplace_back(slot, CampaignFormat{}, keys);
    peer.Roster(0xffff);
    CHECK(peer.Receive(1, host.Announcement()) && peer.settings.keys == keys);
    peer.Select(0, true);
    CHECK(host.Receive(slot, peer.Announcement()));
  }
  CHECK(host.Launch(1, 2, keys ? CampaignWorld{} : TestWorldRecords()));
  host.MarkLoaded(TestSkills(1));
  for (int slot = 2; slot <= 16; ++slot) {
    auto& peer = guests[slot-2];
    CHECK(peer.Receive(1, host.Announcement()));
    OrbProfile orbs;
    CHECK(orbs.Collect(slot*50-1));
    peer.MarkLoaded(TestSkills(2), {}, orbs);
    CHECK(host.Receive(slot, peer.Announcement()));
  }
  auto high = host.OrbPage(1);
  auto low = host.OrbPage(0);
  CHECK(high.size() == 808 && low.size() == 808);
  auto& last = guests.back();
  CHECK(last.Receive(1, host.Announcement()));
  CHECK(last.Receive(1, high) && last.Receive(1, high));
  CHECK(!host.Receive(16, last.Announcement()));
  high[8] ^= 1;
  CHECK(!last.Receive(1, high));
  CHECK(last.Receive(1, low));
  CHECK(host.Receive(16, last.Announcement()));
  CHECK(last.Orbs() == host.Orbs() && last.Orbs()[15].Has(799));
  for (int slot = 2; slot < 16; ++slot) {
    auto& peer = guests[slot-2];
    CHECK(peer.Receive(1, low) && peer.Receive(1, host.OrbPage(1)));
    CHECK(peer.Receive(1, host.Announcement()));
    CHECK(host.Receive(slot, peer.Announcement()));
  }
  CHECK(host.CanRun());
  for (auto& peer : guests) {
    CHECK(peer.Receive(1, host.Announcement()) && peer.CanRun());
    CHECK(peer.settings == host.settings && peer.settings.keys == keys);
  }
}

void TestKeysLobby() {
  Lobby host(1, {6}, true), guest(2, {6}, true), missing(2), retail(2, {4}, true);
  CHECK(!retail.KeysAvailable() && !missing.KeysAvailable());
  for (auto* l : {&host, &guest, &missing, &retail}) {
    l->Roster(3);
    l->Select(0, true);
  }
  const auto old_vote = guest.Announcement();
  CHECK(host.Receive(2, old_vote) && host.ready == 3);
  host.settings.late_join = true;
  host.SelectKeys(true);
  CHECK(!host.ready && host.settings.keys && !host.settings.late_join);
  host.Select(0, true);
  CHECK(!host.Receive(2, old_vote) && !host.Launch(3, 4));
  for (auto* l : {&guest, &missing, &retail}) {
    CHECK(l->Receive(1, host.Announcement()) && l->settings.keys && l->ready == 1);
    l->Select(0, true);
  }
  CHECK(missing.ready == 1 && retail.ready == 1);
  CHECK(host.Receive(2, guest.Announcement()) && host.ready == 3);
  CHECK(!host.Launch(3, 4, TestWorldRecords()));
  CHECK(host.Launch(3, 4));
  auto bad = host.Announcement();
  bad[13] |= 2;
  CHECK(!guest.Receive(1, bad));
  bad[13] = 0;
  CHECK(!guest.Receive(1, bad));
  auto records = TestWorldRecords();
  bad = host.Announcement();
  bad.insert(bad.begin() + 14 + kSeats, records.records.begin(), records.records.end());
  CHECK(!guest.Receive(1, bad));
  CHECK(!missing.Receive(1, host.Announcement()));
  CHECK(guest.Receive(1, host.Announcement()) && guest.settings.keys);
  host.MarkLoaded(TestSkills(1));
  guest.MarkLoaded(TestSkills(2));
  CHECK(host.Receive(2, guest.Announcement()));
  CHECK(guest.Receive(1, host.OrbPage(0)));
  CHECK(guest.Receive(1, host.Announcement()));
  CHECK(host.Receive(2, guest.Announcement()));
  CHECK(guest.Receive(1, host.Announcement()) && guest.CanRun() && host.CanRun());
  CHECK(guest.settings == host.settings && host.settings.keys);
  ReplayStart replay{host.settings, {}};
  CHECK(replay.Encode().empty());
  host.SelectKeys(false);
  CHECK(host.settings.keys);
}

void TestLobby() {
  for (bool fresh : {false, true}) {
    Lobby retail(1, {4}), guest(2, {4}), other(2);
    for (auto* p : {&retail, &guest, &other}) {
      p->Roster(3);
      p->Select(0, true);
    }
    CHECK(retail.Receive(2, guest.Announcement()));
    CHECK(!retail.Launch(1, 2, TestWorldRecords()));
    CHECK(retail.Launch(1, 2, fresh ? CampaignWorld{} : TestWorldRecords({4})));
    CHECK(!other.Receive(1, retail.Announcement()) && !other.locked());
    CHECK(guest.Receive(1, retail.Announcement()) && guest.campaign() == retail.campaign());
    retail.MarkLoaded(TestSkills(1), {0, 0, 8});
    CHECK(!retail.loaded);
    retail.MarkLoaded(TestSkills(1), {0, 0, 4});
    guest.MarkLoaded(TestSkills(2), {0, 0, 7});
    auto bad = guest.Announcement();
    bad[bad.size() - sizeof(OrbProfile) - 1] |= 8;
    CHECK(!retail.Receive(2, bad) && retail.loaded == 1);
    CHECK(retail.Receive(2, guest.Announcement()));
    // Keep the guest's own row intact. Reject invalid host unlocks too.
    auto invalid = retail.settings;
    invalid.weapons[0].back() |= 8;
    bad = invalid.Encode();
    bad.push_back(0);
    CHECK(!guest.Receive(1, bad));
    CHECK(guest.Receive(1, retail.Announcement()));
    ReplayStart replay{retail.settings, retail.campaign(), retail.Orbs(), {4}};
    auto data = replay.Encode();
    CHECK(ReplayStart::Decode(data, {4}) == replay);
    data[16 + retail.settings.Encode().size() - 1] |= 8;
    CHECK(!ReplayStart::Decode(data, {4}));
    replay.settings = invalid;
    CHECK(replay.Encode().empty());
  }
  Lobby host(1), two(2), four(4);
  for (Lobby* p : {&host, &two, &four}) p->Roster(11);
  CHECK(!host.Receive(2, {3, 8, 1}));
  host.Select(0, true);
  two.Select(3, true);
  four.Select(6, true);
  CHECK(!host.Launch(1, 2));
  CHECK(!two.Receive(4, four.Announcement()));
  CHECK(!host.Receive(3, four.Announcement()));
  CHECK(host.Receive(2, two.Announcement()));
  CHECK(host.Receive(4, four.Announcement()));
  CHECK(two.Receive(1, host.Announcement()) && two.settings.presets[3] == 6);
  CHECK(!four.Launch(1, 2));
  auto world = TestWorldRecords();
  world.supplies = {(uint64_t{1} << 39) | 3, 40};
  CHECK(host.Launch(1, 2, world));
  OrbProfile personal;
  CHECK(personal.Collect(799) && !personal.Collect(799) && !personal.Collect(800));
  host.MarkLoaded(TestSkills(1), {}, personal);
  CHECK(!host.CanRun());
  for (Lobby* p : {&two, &four}) {
    auto legacy = host.Announcement();
    legacy[0] = 9;
    CHECK(!p->Receive(1, legacy) && !p->locked());
    auto invalid = host.Announcement();
    invalid[30 + 20] ^= 1;
    CHECK(!p->Receive(1, invalid) && !p->locked());
    auto out_of_range = host.Announcement();
    out_of_range[out_of_range.size() - 2] = 39;
    CHECK(!p->Receive(1, out_of_range) && !p->locked());
    CHECK(p->Receive(1, host.Announcement()));
    CHECK(p->campaign() == world);
    invalid[30 + 15] ^= 1;
    CHECK(!p->Receive(1, invalid) && p->campaign() == world);
    p->MarkLoaded(TestSkills(p == &two ? 2 : 4), {uint8_t(p == &two ? 2 : 4), 1, 128});
    CHECK(!p->CanRun());
  }
  auto stale = two.Announcement();
  auto wrong_world = stale;
  wrong_world[30 + 20] ^= 1;
  wrong_world[30 + 15] ^= 1;
  CHECK(!host.Receive(2, wrong_world));
  stale[4] ^= 1;
  CHECK(!host.Receive(2, stale));
  CHECK(host.Receive(2, two.Announcement()));
  auto forged = two.Announcement();
  forged.back() ^= 1;
  CHECK(!host.Receive(2, forged));
  const auto initial = host.Announcement();
  CHECK(host.Receive(4, four.Announcement()));
  CHECK(!host.CanRun());
  CHECK(host.settings.skills[0] == TestSkills(1));
  CHECK(host.settings.skills[1] == TestSkills(2));
  CHECK(host.settings.skills[2] == AgentSkills{});
  CHECK(host.settings.skills[3] == TestSkills(4));
  CHECK(host.settings.weapons[1][0] == 2 && host.settings.weapons[3][0] == 4);
  auto wrong = host.Announcement();
  wrong[wrong.size() - 5] ^= 1;
  CHECK(!two.Receive(1, wrong));
  wrong = host.Announcement();
  wrong[30 + AgentSkills::bytes] ^= 1;
  CHECK(!two.Receive(1, wrong));
  CHECK(two.Receive(1, host.Announcement()));
  CHECK(!host.Receive(2, two.Announcement()));
  auto page = host.OrbPage(0);
  CHECK(page.size() == 308 && host.OrbPage(1).empty());
  CHECK(!two.Receive(4, page));
  page[7] ^= 1;
  CHECK(!two.Receive(1, page));
  page[7] ^= 1;
  page[108] ^= 1;
  CHECK(!two.Receive(1, page));
  CHECK(two.Receive(1, host.OrbPage(0)));
  CHECK(two.Orbs()[0] == personal && !two.Orbs()[1].Has(799));
  CHECK(four.Receive(1, host.OrbPage(0)));
  CHECK(!two.Receive(1, initial));
  CHECK(!two.CanRun());
  CHECK(host.Receive(2, two.Announcement()));
  CHECK(!host.CanRun());
  CHECK(four.Receive(1, host.Announcement()));
  CHECK(host.Receive(4, four.Announcement()));
  CHECK(host.CanRun());
  for (Lobby* p : {&two, &four}) {
    CHECK(p->Receive(1, host.Announcement()));
    CHECK(p->CanRun() && p->settings == host.settings);
  }
}

void TestPoseFeed() {
  Camera camera{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
  const Pose self{0, 0, -2};
  auto point = camera.Project(self, Pose{3, 0, -6});
  CHECK(point && point->x == .5f && point->metres == 5);
  CHECK(!camera.Project(self, Pose{0, 0, 5}));
  CHECK(!camera.Project(self, Pose{0, 0, -160}));
  Pose origin{0, 0, 0, 100};
  CHECK(SameLaunchArea(origin, origin));
  CHECK(SameLaunchArea(origin, Pose{7, 0, 0, 100}));
  CHECK(!SameLaunchArea(origin, Pose{9, 0, 0, 100}));
  CHECK(!SameLaunchArea(origin, Pose{1, 2, 0, 100}));
  CHECK(!SameLaunchArea(origin, Pose{0, 0, 0, 0}));
  CHECK(!SameLaunchArea(origin, Pose{0, 0, 0, 100, true}));
  CHECK(!CanPlacePeer(origin, origin));
  CHECK(!CanPlacePeer(origin, Pose{1, 0, 0, 100}));
  CHECK(CanPlacePeer(origin, Pose{1.365f, 0, 0, 100}));
  CHECK(CanPlacePeer(origin, Pose{2, 0, 0, 100}));
  CHECK(!CanPlacePeer(origin, Pose{51, 0, 0, 100}));
  CHECK(!CanPlacePeer(origin, Pose{4, 7, 0, 100}));
  CHECK(!CanPlacePeer(origin, Pose{4, 0, 0, 100, true}));
  std::array<Pose, kSeats> admission_agents{};
  CHECK(!CanPlaceAdmission(admission_agents, origin));
  admission_agents[2] = Pose{30, 0, 0, 100, true};
  CHECK(!CanPlacePeer(admission_agents[2], origin));
  CHECK(CanPlaceAdmission(admission_agents, origin));
  CHECK(admission_agents[2].driving);
  admission_agents[2].x = 51;
  CHECK(!CanPlaceAdmission(admission_agents, origin));
  admission_agents[0] = Pose{3.5f, 0, 0, 100};
  CHECK(CanPlaceAdmission(admission_agents, origin));
  admission_agents[1] = Pose{1, 0, 0, 100};
  CHECK(!CanPlaceAdmission(admission_agents, origin));
  admission_agents[1] = {};
  CHECK(!CanPlaceAdmission(admission_agents, Pose{0, 0, 0, 100, true}));
  CHECK(!CanPlaceAdmission(admission_agents, Pose{0, 0, 0, 0}));
  {
    const Spawn guest{4, 3, 0, 0};
    auto agents = admission_agents;
    auto point = AdmissionSpawn(agents, origin, guest);
    CHECK(point && point->x_mm == 0 && point->z_mm == 0);
    agents[0].x = 51;
    CHECK(!AdmissionSpawn(agents, origin, guest));
    agents[1] = origin;
    point = AdmissionSpawn(agents, origin, guest);
    CHECK(point && point->slot == 4 && point->preset == 3 && point->x_mm == 3500 && point->z_mm == 0);
    agents[0].x = 3.5f;
    point = AdmissionSpawn(agents, origin, guest);
    CHECK(point && point->x_mm == 3234 && point->z_mm == 1339);
    std::reverse(agents.begin(), agents.end());
    point = AdmissionSpawn(agents, origin, guest);
    CHECK(point && point->x_mm == 3234 && point->z_mm == 1339);
    CHECK(!AdmissionSpawn(agents, Pose{0, 0, 0, 100, true}, guest));
    // Eight agents between consecutive pairs of ring positions cover
    // the entire perimeter. Never force a spawn through another player.
    for (int i = 0; i < 8; ++i) {
      float angle = (i + .25f) * .785398163f;
      agents[i] = Pose{3.5f * std::cos(angle), 0, 3.5f * std::sin(angle), 100};
    }
    CHECK(!AdmissionSpawn(agents, origin, guest));
  }
  {
    std::array<Pose, kSeats> agents{};
    const std::array<Pose, 3> sites{{{100, 10, 0, 100}, {106, 10, 0, 100}, {108, 10, 0, 100}}};
    const SupplyPoints open{7, 3};
    CHECK(!AdmissionSupply(agents, open, sites));
    agents[2] = {104, 10, 0, 100};
    CHECK(!AdmissionSpawn(agents, origin, Spawn{4, 3, 0, 0}));
    CHECK(AdmissionSupply(agents, open, sites) == 1);
    CHECK(AdmissionSupply(agents, SupplyPoints{5, 3}, sites) == 0);
    CHECK(!AdmissionSupply(agents, SupplyPoints{0, 3}, sites));
    CHECK(!AdmissionSupply(agents, SupplyPoints{3, 2}, sites));
    CHECK(!AdmissionSupply(agents, SupplyPoints{15, 3}, sites));
    agents[0] = sites[1];
    CHECK(AdmissionSupply(agents, open, sites) == 2);
    agents[0].driving = true;
    CHECK(AdmissionSupply(agents, open, sites) == 0);
    agents[0] = {};
    agents[2].y += 7;
    CHECK(!AdmissionSupply(agents, open, sites));
    agents[2].y = 10;
    agents[2].x = 159;
    CHECK(!AdmissionSupply(agents, open, sites));
    agents[2].x = 104;
    agents[2].health = 0;
    CHECK(!AdmissionSupply(agents, open, sites));
  }
  EarlyReports early;
  CHECK(!early.Match(10, Pose{1, 0, 0, 100, false, 12}));
  CHECK(!early.Match(11, Pose{2, 0, 0, 100, false, 13}));
  const auto due = early.Match(12, Pose{3, 0, 0, 100, false, 14});
  CHECK(due && due->x == 1 && due->applied == 12);
  CHECK(!early.Match(13, std::nullopt));
  CHECK(!early.Match(14, Pose{4, 0, 0, 100, false, 15}));
  CHECK(early.Match(16, Pose{4, 0, 0, 100, false, 15}));
  FootCorrection recovery;
  auto nearby = origin;
  nearby.x = 0.6f;
  CHECK(!recovery.Ready(origin, origin, nearby));
  origin.applied = nearby.applied = 10;
  CHECK(recovery.Ready(origin, origin, nearby));
  origin.applied = nearby.applied = 20;
  CHECK(!recovery.Ready(origin, origin, nearby));
  for (int tick : {100, 110}) {
    origin.applied = nearby.applied = tick;
    nearby.driving = true;
    CHECK(!recovery.Ready(origin, origin, nearby));
    nearby.driving = false;
    auto old = origin;
    old.applied -= 15;
    CHECK(!recovery.Ready(origin, old, nearby));
    auto far = nearby;
    far.x = 5;
    CHECK(!recovery.Ready(origin, origin, far));
  }
  FootCorrection exit;
  Pose car{0, 0, 0, 100, true, 100};
  auto driver = car;
  driver.x = 2.65f;
  CHECK(!exit.Ready(car, car, driver));
  car.driving = driver.driving = false;
  car.applied = driver.applied = 110;
  CHECK(!exit.Ready(car, car, driver));
  car.applied = driver.applied = 121;
  CHECK(exit.Ready(car, car, driver));
  for (int tick : {190, 201}) {
    car.applied = driver.applied = tick;
    CHECK(!exit.Ready(car, car, driver));
  }
  PoseFeed sender, host, viewer;
  sender.players[5] = Pose{105, 20, -243, 63, true, 12345, -1.25f};
  auto packet = sender.Encode(77, Bit(6));
  CHECK(!host.Receive(1, 2, 77, 63, packet, 0));
  CHECK(!host.Receive(1, 6, 78, 63, packet, 0));
  CHECK(!viewer.Receive(2, 6, 77, 63, packet, 0));
  auto bad = packet;
  bad[10] = bad[11] = 255;
  CHECK(!host.Receive(1, 6, 77, 63, bad, 0));
  bad = packet;
  bad[27] = bad[28] = 255;
  CHECK(!host.Receive(1, 6, 77, 63, bad, 0));
  CHECK(host.Receive(1, 6, 77, 63, packet, 0));
  CHECK(!host.Receive(1, 6, 77, 63, packet, 0));
  host.players[0] = Pose{106, 30, -247, 92, false};
  CHECK(viewer.Receive(2, 1, 77, 63, host.Encode(77, 63), .1));
  CHECK(viewer.players[0] && viewer.players[0]->health == 92);
  CHECK(viewer.players[5] && viewer.players[5]->z == -243 && viewer.players[5]->driving);
  CHECK(viewer.players[5]->applied == 12345);
  CHECK(viewer.players[5]->yaw == -1.25f);
  PoseFeed returning;
  auto delayed = sender.Encode(77, Bit(6));
  host.Admit(1, 6);
  returning.Admit(6, 6);
  CHECK(!host.players[5]);
  CHECK(!host.Receive(1, 6, 77, 63, delayed, .2));
  returning.players[5] = Pose{101, 22, -250, 100, false, 15000};
  auto first = returning.Encode(77, Bit(6));
  CHECK(host.Receive(1, 6, 77, 63, first, .2));
  CHECK(!host.Receive(1, 6, 77, 63, first, .2));
  CHECK(!host.Receive(1, 6, 77, 63, delayed, .2));
  CHECK(viewer.Receive(2, 1, 77, 63, host.Encode(77, 63), .2));
  CHECK(viewer.players[5] && viewer.players[5]->applied == 15000);
  viewer.Expire(31, .3);
  CHECK(!viewer.players[5] && viewer.players[0]);
  viewer.Expire(31, 2);
  CHECK(!viewer.players[0]);
}

void HighestSlot() {
  // A host and one remaining guest after a sparse lobby. Verify that
  // slot 16 keeps the high mask bit and isn't renumbered as slot 2.
  Start start{99, 42, uint16_t(Bit(1) | Bit(16)), 1};
  start.presets[15] = 7;
  CHECK(!Bit(-1) && !Bit(0) && !Bit(17));
  CHECK(Start::Decode(start.Encode()) == start);
  LockstepEngine16 host(start, 1, 0), guest(start, 16, 0);
  Bytes bundle, input;
  auto to_guest = [&](int to, const Bytes& b) { CHECK(to == 16); bundle = b; };
  auto to_host = [&](int to, const Bytes& b) { CHECK(to == 1); input = b; };
  for (uint32_t tick = 0; tick < 16; ++tick) {
    const auto now = tick * 33;
    const auto frame = host.Poll(now, Sample(1, tick), tick, to_guest);
    CHECK(frame && frame->mask == 0x8001);
    CHECK(frame->pads[15] == (tick ? Sample(16, tick - 1) : Pad{}));
    CHECK(!guest.Receive(2, bundle, now, to_host));
    CHECK(guest.Receive(1, bundle, now, to_host));
    CHECK(guest.Poll(now, Sample(16, tick), tick, to_host) == frame);
    CHECK(!host.Receive(17, input, now, to_guest));
    CHECK(host.Receive(16, input, now, to_guest));
  }
  host.Disconnect(16);
  for (uint32_t tick = 16; tick <= 19; ++tick) {
    const auto frame = host.Poll(tick * 33, {}, tick, to_guest);
    CHECK(frame && frame->mask == (tick == 19 ? 1 : 0x8001));
    CHECK(frame->pads[15] == Pad{});
    CHECK(!host.Receive(16, input, tick * 33, to_guest));
  }
  CHECK(!guest.Poll(13000, {}, 16, to_host) && guest.host_lost());
}

void WorldChecks() {
  Start start{1, 2, uint16_t(Bit(1) | Bit(16))};
  LockstepEngine16 host(start, 1, 0), guest(start, 16, 0);
  auto ignore = [](int, const Bytes&) {};
  for (uint32_t tick = 0; tick < 90; ++tick) {
    auto to_guest = [&](int slot, const Bytes& b) {
      CHECK(slot == 16 && guest.Receive(1, b, tick, ignore));
    };
    auto to_host = [&](int slot, const Bytes& b) {
      CHECK(slot == 1 && host.Receive(16, b, tick, ignore));
    };
    CHECK(host.Poll(tick, {}, tick, to_guest));
    CHECK(guest.Poll(tick, {}, tick, to_host));
  }
  Bytes packet;
  auto capture = [&](int slot, const Bytes& b) { CHECK(slot == 1); packet = b; };
  host.RecordWorld({30, 11, 0xFFAABBCC12345678ULL}, ignore);
  host.RecordWorld({60, 9, 42}, ignore);
  guest.RecordWorld({30, 11, 0xFFAABBCC12345678ULL}, capture);
  CHECK(!packet.empty());
  CHECK(!guest.Receive(1, packet, 90, ignore));
  CHECK(!host.Receive(2, packet, 90, ignore));
  for (size_t n = 0; n < packet.size(); ++n)
    CHECK(!host.Receive(16, std::span(packet).first(n), 90, ignore));
  CHECK(host.Receive(16, packet, 90, ignore));
  CHECK(!host.world_drift());
  guest.RecordWorld({60, 9, 43}, capture);
  CHECK(host.Receive(16, packet, 90, ignore));
  CHECK(host.world_drift() && host.world_drift()->slot == 16 && host.world_drift()->tick == 60);
  CHECK(host.world_drift()->expected == 42 && host.world_drift()->actual == 43);
  CHECK(!host.drift());
  host.Disconnect(16);
  CHECK(!host.Receive(16, packet, 91, ignore));
}

void TestOrbs() {
  OrbProfile original, loaded;
  CHECK(original.Collect(0) && original.Collect(499) && original.Collect(799));
  Bytes file(kRecordHeader + 3200);
  crackdown::StoreBE32(file.data(), 8, 12);
  crackdown::StoreBE32(file.data(), 16, 3200);
  CHECK(TransferOrbs(file, original, false));
  const auto saved = file;
  CHECK(TransferOrbs(file, loaded, true) && loaded == original);
  CHECK(file[15] == 0 && file[23] == 1 && file.back() == 1);
  CHECK(TransferOrbs(file, loaded, false) && file == saved);
  file.back() = 2;
  CHECK(!TransferOrbs(file, loaded, true));
  file.pop_back();
  CHECK(!TransferOrbs(file, loaded, true));
}

void TestRoomSave() {
  RoomSave host, guest;
  Frame frame{};
  frame.mask = Bit(1) | Bit(2) | Bit(16);
  CHECK(!host.CanLeave(1, true) && guest.CanLeave(2, true));
  frame.pads[1][kRoomSave] = RoomSave::request;
  CHECK(!host.Observe(frame) && !guest.Observe(frame));
  host.requested = true;
  frame.pads[0][kRoomSave] = host.Signal(1, false);
  frame.pads[15][kRoomSave] = RoomSave::closed;
  CHECK(host.Observe(frame) && guest.Observe(frame));
  CHECK(host.waiting == (Bit(2) | Bit(16)) && !guest.CanLeave(2, true));
  CHECK(!guest.Signal(2, false) && !host.CanLeave(1, true));
  frame.pads[1][kRoomSave] = guest.Signal(2, true);
  frame.pads[15][kRoomSave] = 0;
  CHECK(!host.Observe(frame) && host.waiting == Bit(16));
  CHECK(!host.Observe(frame) && !host.CanLeave(1, true));
  auto disconnected = host;
  frame.pads[15][kRoomSave] = guest.Signal(16, true);
  CHECK(!host.Observe(frame) && host.CanLeave(1, true) && !host.CanLeave(1, false));
  frame.mask &= ~Bit(16);
  frame.pads[15][kRoomSave] = 0;
  CHECK(!disconnected.Observe(frame) && disconnected.CanLeave(1, true));
}

void Corruption() {
  Start start{1, 2, 3};
  LockstepEngine16 host(start, 1, 0), guest(start, 2, 0);
  Bytes packet;
  auto send = [&](int, const Bytes& b) { packet = b; };
  CHECK(host.Poll(0, {}, 0x100000000ULL, send));
  for (size_t n = 0; n < packet.size(); ++n) CHECK(!guest.Receive(1, std::span(packet).first(n), 1, send));
  CHECK(!guest.Receive(3, packet, 1, send));
  CHECK(guest.Receive(1, packet, 1, send));
  CHECK(!guest.Poll(1, {}, 0x100000001ULL, send));
  CHECK(guest.drift() && !guest.tick() && guest.drift()->slot == 2);
}
}  // namespace

int main() {
  TestCombat();
  TestAiTrackerOwner();
  TestRocketTag();
  TestKeys();
  TestRace();
  TestWaveDistance();
  TestInitialRoute();
  TestPlayerPerception();
  TestAgentDistances();
  TestTraffic();
  TestWorld();
  TestKeysLobby();
  TestLobby();
  TestOrbPages(false);
  TestOrbPages(true);
  TestRoomSave();
  TestOrbs();
  TestSkillsManifest();
  TestGuestSave();
  TestBossNotices();
  TestCampaignWorld();
  TestReplay();
  TestSequentialJoins();
  TestJoin();
  TestReconnect();
  TestSupplies();
  TestPoseFeed();
  HighestSlot();
  WorldChecks();
  Corruption();
  for (int size : {2, 4, 6, 16}) {
    Run(size, false, false);
    Run(size, true, true);
    if (size >= 6) Run(size, true, false, 2);
  }
}
