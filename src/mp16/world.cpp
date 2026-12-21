#include "mp16/world_guest.h"

#include "guest_checked_memory.h"
#include "guest_image.h"
#include "guest_layout.h"
#include "guest_memory.h"
#include "mp16/input.h"
#include "mp16/playback.h"
#include "mp16/menu_pad.h"
#include "mp16/race.h"
#include "mp16/combat.h"
#include "online_log.h"
#include "online_runtime.h"
#include "sync_checksum_dump.h"

namespace crackdown::mp16 {
namespace {
using namespace guest;
struct Vehicle {
  uint32_t object = 0, body = 0, motion = 0, seen = 0, host = 0, last = 0;
  uint32_t driver = 0;
  Car state;
  bool restored = false;
};
struct Simulation {
  uint32_t session = 0, frame = 0, next = 0, target = 0;
  uint16_t last_roster = 0;
  uint32_t road_stalled = 0, reverse_until = 0;
  Point road_origin{};
  std::array<Point, kSeats> prior_centers{};
  uint16_t prior_leaders = 0;
  uint32_t stream_until = 0;
  BlastCursor dispatched;
  uint32_t batch = 0, next_blast = 0;
  int slot = 0;
  bool replay = false, restored = false, reversing = false;
  uint32_t blast_object = 0, instigator = 0;
  std::array<unsigned, kSeats> active{};
  std::map<uint32_t, Vehicle> vehicles;
  std::deque<Blast> blasts;
};
thread_local Simulation sim;

Point ReadPoint(uint8_t* base, uint32_t addr) {
  return {LoadFloat(base, addr), LoadFloat(base, addr+4), LoadFloat(base, addr+8)};
}

void WritePoint(uint8_t* base, uint32_t addr, const Point& p) {
  for (int i = 0; i < 3; ++i) StoreFloat(base, addr+4*i, p[i]);
  StoreFloat(base, addr+12, 0);
}

// TU6 vehicle virtual +608 returns the chassis at +676. The Havok
// motion object stores a four-column transform and two velocity vectors.
bool ReadVehicle(uint8_t* base, Vehicle& v) {
  const auto mem = CheckedMemory::ForGuestThread();
  if (!Plausible(v.object) || !mem.Writable(v.object, Layout().vehicle_wreck + 1)) return false;
  const auto body = Load32(base, v.object + 676);
  if (!Plausible(body) || !mem.Writable(body, 148)) return false;
  const auto motion = Load32(base, body + 80);
  if (!Plausible(motion) || !mem.Writable(motion, 240)) return false;
  const auto table = Load32(base, motion);
  if (!Plausible(table) || mem.Load32(table+80) != Layout().motion_transform ||
      mem.Load32(table+84) != Layout().motion_linear || mem.Load32(table+88) != Layout().motion_angular) return false;
  const uint32_t type = Load32(base, v.object) - 0x82000000u;
  if (type >= 0x140000 || !type) return false;
  auto& c = v.state;
  if (c.id && (body != v.body || type != c.type)) return false;
  v.body = body;
  v.motion = motion;
  c.type = type;
  for (int i = 0; i < 3; ++i) c.basis[i] = ReadPoint(base, motion+16+16*i);
  c.position = ReadPoint(base, motion+64);
  c.velocity = ReadPoint(base, motion+208);
  c.spin = ReadPoint(base, motion+224);
  c.health = LoadFloat(base, v.object+400);
  c.wreck = Load8(base, v.object + Layout().vehicle_wreck) != 0;
  if (!c.id) {
    c.id = ++sim.next;
    c.origin = c.position;
  }
  return c.Valid();
}

// The game initializes +2536 in the AI constructor, but a reused
// driver can arrive with a previous pedal sample. Reset only when the
// driver first controls this tracked vehicle. The guest keeps smoothing
// the new samples on subsequent ticks.
void BeginTrafficControl(uint8_t* base, uint32_t driver) {
  const auto mem = CheckedMemory::ForGuestThread();
  if (!Plausible(driver) || !mem.Readable(driver, 2540)) return;
  auto it = sim.vehicles.find(Load32(base, driver + 276));
  if (it == sim.vehicles.end() || it->second.driver == driver) return;

  const auto previous = Load32(base, driver + 2536);
  if (previous && !mem.Store32(driver + 2536, 0)) return;
  it->second.driver = driver;
  if (previous && Mp16StreamingTest()) {
    static LogBudget resets(80, 5);
    WriteOnlineLog(resets, "[WORLD]", std::format(
        "traffic filter frame={} car={} previous={:08X}", sim.frame, it->second.state.id, previous),
        OnlineLogKind::kDetail);
  }
}

void Observe(uint8_t* base, uint32_t vehicle) {
  if (!sim.session) return;
  auto& v = sim.vehicles[vehicle];
  const bool fresh = !v.object;
  v.object = vehicle;
  if (!ReadVehicle(base, v)) {
    static thread_local int failures = 0;
    if (failures++ < 3) {
      const auto mem = CheckedMemory::ForGuestThread();
      auto b = mem.Load32(vehicle+676).value_or(0);
      auto m = mem.Load32(b+80).value_or(0);
      CRACKDOWN_ONLINE_EVENT("[WORLD]", "unsupported car={:08X} body={:08X} motion={:08X} table={:08X}",
          vehicle,b,m,mem.Load32(m).value_or(0));
    }
    sim.vehicles.erase(vehicle);
    return;
  }
  v.seen = sim.frame;
  if (fresh) {
    auto& c = v.state;
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "local={} car={} type={:X} spawn={:.2f},{:.2f},{:.2f} hp={:.2f}",
        sim.slot,c.id,c.type,c.position[0],c.position[1],c.position[2],c.health);
  }
}

// TU6 keeps filtered wheel vectors even on a sleeping chassis.
bool HasParkedHistory(uint8_t* base, const Vehicle& v, const Car& goal) {
  return Layout().campaign_version == 6 && goal.type == ParkedCar::type &&
         v.state.type == goal.type && BothParked(goal, v.state) &&
         CheckedMemory::ForGuestThread().Writable(v.object, 6272) &&
         Load32(base, v.object) == 0x82000000u + goal.type && Load8(base, v.object + 6128) == 1 &&
         Load32(base, v.object + 676) == v.body && Load32(base, v.body + 80) == v.motion;
}

bool SleepingCorrection(uint8_t* base, const Vehicle& v, const Car& goal) {
  if (!SelectedGuest().calls->set_parked_transform || !HasParkedHistory(base, v, goal) ||
      !CanCorrectSleepingPose(goal, v.state)) return false;
  // TU6 82A140E0 reads the activation flag from the simulation island.
  const auto island = Load32(base, v.body + 84);
  return Plausible(island) && CheckedMemory::ForGuestThread().Readable(island, 41) &&
         Load8(base, island + 40) == 0;
}

void Move(PPCContext& ctx, uint8_t* base, uint32_t scratch, Vehicle& v, const Car& car,
          bool restoring = false) {
  for (int i = 0; i < 3; ++i) WritePoint(base, scratch+16*i, car.basis[i]);
  WritePoint(base, scratch+48, car.position);
  PPCContext call = ctx;
  call.r3.u64 = v.body;
  call.r4.u64 = scratch;
  // A full move wakes the island and advances parked suspension on
  // the next tick. Only correct rounding drift directly on the motion.
  if (restoring && SleepingCorrection(base, v, car)) {
    call.r3.u64 = v.motion;
    SelectedGuest().calls->set_parked_transform(call, base);
  } else {
    SelectedGuest().calls->move_body(call, base);
  }
  // Equivalent to the two verified motion virtual setters at +84/+88.
  if (Load32(base, v.body+80) == v.motion) {
    WritePoint(base, v.motion+208, car.velocity);
    WritePoint(base, v.motion+224, car.spin);
  }
}

void Destroy(PPCContext& ctx, uint8_t* base, Vehicle& v) {
  if (Load8(base, v.object + Layout().vehicle_wreck)) return;
  StoreFloat(base, v.object+400, 0);
  PPCContext call = ctx;
  call.r3.u64 = v.object;
  call.r4.u64 = call.r5.u64 = call.r6.u64 = 0;
  SelectedGuest().calls->wreck_vehicle(call, base);
}

Vehicle* Match(const Car& car) {
  Vehicle* match = nullptr;
  float best = 1.5f;
  for (auto& [key,v] : sim.vehicles) {
    if (v.host == car.id) return v.state.type == car.type ? &v : nullptr;
    if (v.host || v.state.type != car.type) continue;
    const float d = Distance(car.origin, v.state.origin);
    if (d < best || (match && d == best && PreferTrafficMatch(car, v.state, match->state))) {
      best = d;
      match = &v;
    }
  }
  if (match) {
    match->host = car.id;
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "local={} matched={} host={} delta={:.3f}", sim.slot, match->state.id, car.id, best);
  }
  return match;
}

void Report(const Car& c, uint32_t id, uint32_t tick, float before, float after) {
  // Up to 12 vehicles per 30 Hz step in the MP16 diagnostic.
  static LogBudget samples(480, 2);
  WriteOnlineLog(samples, "[WORLD]", std::format("local={} tick={} host={} xyz={:.3f},{:.3f},{:.3f} speed={:.3f} hp={:.2f} wreck={} before={:.3f} after={:.3f}",
      sim.slot,tick,id,c.position[0],c.position[1],c.position[2],Distance(c.velocity,{}),c.health,c.wreck,before,after), OnlineLogKind::kDetail);
}

void Apply(PPCContext& ctx, uint8_t* base, uint32_t scratch, const WorldFrame& packet, bool restoring) {
  for (const auto& c : packet.cars) {
    auto* v = Match(c);
    if (!v || packet.frame <= v->last || !ReadVehicle(base,*v)) continue;
    v->last = packet.frame;
    auto& local = v->state;
    const auto error = Distance(c.position,local.position);
    if (error > 80) continue;
    const bool destroyed = c.wreck && !local.wreck;
    // A late packet from a car at speed must not rewind it on every
    // frame. Extrapolate at most three simulation steps.
    auto goal = c;
    auto lag = sim.frame - packet.frame;
    if (lag > 3 && Distance(c.velocity,{}) > .1f && !destroyed) continue;
    for (int i = 0; i < 3; ++i) goal.position[i] += c.velocity[i] * (std::min(3u,lag)/30.f);
    const bool move = NeedsMotionUpdate(goal, local, restoring);
    if (move) {
      Move(ctx,base,scratch,*v,goal,restoring);
      // A sleeping body can skip the vehicle pass that copies its pose
      // into the game object. Preserve the fourth lane of each column.
      if (restoring && BothParked(goal, local) &&
          Load32(base, v->object + 676) == v->body && Load32(base, v->body + 80) == v->motion) {
        for (int column = 0; column < 4; ++column) {
          const auto& point = column == 3 ? goal.position : goal.basis[column];
          for (int axis = 0; axis < 3; ++axis)
            StoreFloat(base, v->object + 272 + 16*column + 4*axis, point[axis]);
        }
      }
    }
    if (destroyed) Destroy(ctx,base,*v);
    if (!local.wreck && !c.wreck && c.health > 0 && local.health > 0)
      StoreFloat(base,v->object+400,c.health);
    if ((packet.frame % 30 == 0 || destroyed || move || Distance(local.velocity,{}) > .2f) && ReadVehicle(base,*v))
      Report(local,c.id,packet.frame,error,Distance(goal.position,local.position));
  }
}

// The guest computes local wheel positions from suspension lengths
// every frame, even for a sleeping chassis. Only the four length
// scalars belong in the checkpoint, never the contact references.
uint32_t SuspensionArray(uint8_t* base, uint32_t object) {
  const auto mem = CheckedMemory::ForGuestThread();
  const auto vehicle = Load32(base, object + 5212);
  if (!Plausible(vehicle) || !mem.Readable(vehicle, 236) ||
      Load32(base, vehicle) != kTu6VehiclePhysicsVtable ||
      Load32(base, vehicle + 232) != object + 32 || Load32(base, vehicle + 80) != 4) return 0;
  const auto wheels = Load32(base, vehicle + 76);
  return Plausible(wheels) && !(wheels & 15) && mem.Writable(wheels, 4*192) ? wheels : 0;
}

// TU6 82141C30 refreshes one class per tick, including each vehicle's
// shared priority at +228. Reconstruct the order used by 824A99B8 from
// the local tree. Limit visits even for a cycle or a damaged sentinel.
struct StreamClasses {
  uint32_t cursor = 0;
  std::array<uint32_t, ParkedFrame::max_classes + 1> nodes{};
  uint32_t count = 0;

  bool Read(uint8_t* base) {
    if (Layout().campaign_version != 6) return false;
    const auto mem = CheckedMemory::ForGuestThread();
    const auto manager = mem.Load32(Layout().streaming).value_or(0);
    if (!Plausible(manager) || !mem.Writable(manager, 776)) return false;
    cursor = manager + 772;
    const auto end = nodes[0] = Load32(base, manager + 276);
    if (!Plausible(end) || !mem.Readable(end, 22) || !Load8(base, end + 21)) return false;
    unsigned visits = 0;
    auto visit = [&](auto&& self, uint32_t p) -> bool {
      if (p == end) return true;
      if (++visits > ParkedFrame::max_classes || !Plausible(p) ||
          !mem.Readable(p, 22) || Load8(base, p + 21)) return false;
      if (!self(self, Load32(base, p))) return false;
      nodes[++count] = p;
      return self(self, Load32(base, p + 8));
    };
    return visit(visit, Load32(base, end + 4)) && count && nodes[1] == Load32(base, end);
  }
};

void CaptureParked(uint8_t* base, const WorldFrame& packet, bool publish) {
  ParkedFrame saved{packet.frame, packet.checksum, {}};
  for (const auto& goal : packet.cars) {
    // Checksum has already resolved replica identities. Looking up the
    // host's own IDs must not create or change any replica mappings.
    const auto it = std::find_if(sim.vehicles.begin(), sim.vehicles.end(), [&](const auto& entry) {
      return (publish ? entry.second.state.id : entry.second.host) == goal.id;
    });
    if (it == sim.vehicles.end()) continue;
    const auto* v = &it->second;
    if (!HasParkedHistory(base, *v, goal)) continue;
    const auto object = v->object;
    ParkedCar state;
    state.stream_priority = LoadFloat(base, object + 228);
    state.forward = ReadPoint(base, object + 2032);
    state.previous = ReadPoint(base, object + 2176);
    for (uint32_t i = 0; i < state.wheel_history.size(); ++i)
      state.wheel_history[i] = LoadFloat(base, object + 6144 + 4*i);
    if (const auto wheels = SuspensionArray(base, object)) {
      auto& suspension = state.suspension.emplace();
      for (int i = 0; i < 4; ++i) suspension[i] = LoadFloat(base, wheels + 192*i + 80);
      if (!state.Valid()) state.suspension.reset();
    }
    if (state.Valid()) saved.cars.emplace(goal.id, state);
  }
  if (saved.cars.empty()) return;
  if (std::any_of(saved.cars.begin(), saved.cars.end(), [](const auto& item) { return !item.second.suspension; }))
    for (auto& [id, state] : saved.cars) state.suspension.reset();
  StreamClasses classes;
  if (saved.cars.begin()->second.suspension && classes.Read(base)) {
    for (uint32_t i = 0; i <= classes.count; ++i)
      if (classes.nodes[i] == Load32(base, classes.cursor)) saved.stream_cursor = i;
  }
  std::lock_guard guard(world.mutex);
  if (world.epoch == sim.session) world.parked = std::move(saved);
}

void RestoreParked(uint8_t* base, const WorldFrame& packet) {
  std::optional<ParkedFrame> saved;
  {
    std::lock_guard guard(world.mutex);
    if (world.epoch == sim.session) saved = std::exchange(world.parked, {});
  }
  if (!saved || !saved->Matches(packet)) return;
  unsigned restored = 0;
  for (const auto& goal : packet.cars) {
    const auto it = saved->cars.find(goal.id);
    if (it == saved->cars.end()) continue;
    auto* v = Match(goal);
    if (!v || v->last != packet.frame || !HasParkedHistory(base, *v, goal) ||
        Distance(v->state.position, goal.position) > .01f) continue;
    const auto object = v->object;
    v->restored = true;
    const auto& state = it->second;
    if (state.suspension && SleepingCorrection(base, *v, goal)) {
      if (const auto wheels = SuspensionArray(base, object)) {
        std::array<float, 4> current;
        for (int i = 0; i < 4; ++i) current[i] = LoadFloat(base, wheels + 192*i + 80);
        if (state.CanRestoreSuspension(current)) {
          for (int i = 0; i < 4; ++i) StoreFloat(base, wheels + 192*i + 80, (*state.suspension)[i]);
        }
      }
    }
    StoreFloat(base, object + 228, state.stream_priority);
    for (int i = 0; i < 3; ++i) {
      StoreFloat(base, object + 2032 + 4*i, state.forward[i]);
      StoreFloat(base, object + 2176 + 4*i, state.previous[i]);
    }
    for (uint32_t i = 0; i < state.wheel_history.size(); ++i)
      StoreFloat(base, object + 6144 + 4*i, state.wheel_history[i]);
    ++restored;
  }
  StreamClasses classes;
  if (restored && saved->stream_cursor && classes.Read(base) && *saved->stream_cursor <= classes.count) {
    Store32(base, classes.cursor, classes.nodes[*saved->stream_cursor]);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint stream class={}/{}", *saved->stream_cursor, classes.count);
  }
  CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint parked tick={} restored={}/{}",
      packet.frame, restored, saved->cars.size());
}

void DispatchBlasts(PPCContext& ctx, uint8_t* base, uint32_t scratch, const WorldFrame& packet) {
  for (const auto& b : packet.blasts) {
    if (b.id <= sim.dispatched.last) continue;
    const auto manager = Load32(base, Layout().explosion_manager);
    const auto mem = CheckedMemory::ForGuestThread();
    if (!Plausible(manager) || !mem.Readable(manager,352)) continue;
    const auto entry = manager+288+4*b.type;
    if (entry >= Load32(base,manager+272) || !Plausible(Load32(base,entry))) continue;
    if (!sim.dispatched.Accept(b.id)) continue;
    WritePoint(base,scratch,b.position);
    PPCContext call = ctx;
    call.r3.u64 = manager;
    call.r4.u64 = scratch;
    call.r5.u64 = b.type;
    call.r6.u64 = b.source;
    const auto roster = combat.load();
    sim.blast_object = roster.Entity(b.object);
    sim.instigator = roster.Entity(b.instigator);
    sim.replay = true;
    SelectedGuest().calls->point_blast(call,base);
    sim.replay = false;
  }
}

// Opt-in host controls exercise the actual physics and destruction paths.
// Only the host applies the initial velocity. Observers receive normal traffic.
void Test(PPCContext& ctx, uint8_t* base, uint32_t scratch, int request, const Point& player, uint32_t driven) {
  Vehicle *a = nullptr, *b = nullptr;
  float nearest = 80;
  for (auto& [key,v] : sim.vehicles) {
    if (v.state.wreck || (request == 3 && key != driven)) continue;
    if (request == 2 && sim.target && v.state.id != sim.target) continue;
    const auto d = Distance(player,v.state.position);
    if (d < nearest) { nearest = d; a = &v; }
  }
  if (!a) return;
  if (request == 2) {
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "test destruction car={} frame={}",a->state.id,sim.frame);
    Destroy(ctx,base,*a);
    sim.target = 0;
    return;
  }
  nearest = 18;
  for (auto& [key,v] : sim.vehicles) {
    if (&v == a || v.state.wreck) continue;
    auto d = Distance(a->state.position,v.state.position);
    if (d > 2 && d < nearest) { nearest = d; b = &v; }
  }
  if (!b) return;
  if (request == 3) {
    // Agency garage bays face outwards. Stage a stationary crosswise
    // obstacle only. The driver supplies all throttle and steering.
    auto placed = b->state;
    const auto& car = a->state;
    Point radial{car.position[0]-1929.71f,0,car.position[2]+1800.f};
    const auto radius = Distance(radial,{});
    if (radius < 12 || radius > 22 || Distance(car.velocity,{}) > .5f) return;
    placed.basis = car.basis;
    std::swap(placed.basis[0],placed.basis[2]);
    for (int i = 0; i < 3; ++i) {
      placed.basis[0][i] *= -1;
      placed.position[i] = car.position[i] + radial[i]*10.f/radius;
    }
    placed.velocity = placed.spin = {};
    Move(ctx,base,scratch,*b,placed);
    sim.target = placed.id;
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "staged car={} other={} frame={}",car.id,placed.id,sim.frame);
    return;
  }
  auto hit = a->state;
  for (int i = 0; i < 3; ++i) hit.velocity[i] = 19*(b->state.position[i]-hit.position[i])/nearest;
  sim.target = b->state.id;
  CRACKDOWN_ONLINE_EVENT("[WORLD]", "test impact car={} other={} frame={}",hit.id,sim.target,sim.frame);
  Move(ctx,base,scratch,*a,hit);
}

// The campaign keeps TU6's debug object list disabled. The list has
// no lifetime guarantees during loading. Walk the same sync interfaces
// only on live members, in slot and host vehicle ID order. Never switch
// on the global debug collector or retain a borrowed pointer across ticks.
void Checksum(PPCContext& ctx, uint8_t* base, WorldFrame& sample, bool publish,
              const AgentObjects& agents) {
  if (!sim.frame || sim.frame % 30 || sample.frame != sim.frame) return;
  const auto mem = CheckedMemory::ForGuestThread();
  const auto manager = Layout().sync_checksum_manager;
  SyncChecksumDump dump;
  dump.readable = true;
  double sum = 0;
  auto collect = [&](uint32_t object) {
    const auto sync = object + 64;
    if (!Plausible(object) || !mem.Writable(sync,88) || !Load8(base,sync+78)) return false;
    const auto table = Load32(base,sync);
    if (!Plausible(table) || !mem.Readable(table,16) || !Plausible(Load32(base,table+12))) return false;
    auto call = ctx;
    call.r3.u64 = sync;
    call.r4.u64 = call.r5.u64 = 1;
    call.r6.u64 = 0;
    SelectedGuest().calls->checksum_object(call,base);
    const uint64_t value = (uint64_t(Load32(base,sync+56)) << 32) | Load32(base,sync+60);
    const double contribution = std::bit_cast<double>(value);
    if (!std::isfinite(contribution)) return false;
    dump.objects.push_back({sync,table,true,value});
    ++dump.entries;
    auto& group = dump.classes[table];
    ++group.objects;
    group.sum += contribution;
    sum += contribution;
    return true;
  };
  const bool native = Load8(base,Layout().sync_enabled) && Load32(base,manager+20) != Load32(base,manager+16);
  if (native) {
    auto call = ctx;
    call.r3.u64 = manager;
    call.r4.u64 = call.r5.u64 = 1;
    SelectedGuest().calls->recompute_checksum(call,base);
    GuestBytes read = [&](uint32_t addr,uint32_t size,uint8_t* out) {
      const auto* p = mem.View(addr,size,false);
      if (!p) return false;
      std::memcpy(out,p,size);
      return true;
    };
    dump = ReadSyncChecksum(manager,read,256);
    if (!dump.readable || dump.unreadable) return;
  } else {
    for (auto agent : agents)
      if (agent && !collect(agent)) ++dump.unreadable;
    // A car can first appear on the checksum tick. Establish its identity
    // in packet order, just as Apply does, before sorting by host ID. Keep
    // the local transforms untouched until after the guest checksum.
    if (!publish)
      for (const auto& car : sample.cars) Match(car);
    auto cars = sample.cars;
    std::sort(cars.begin(),cars.end(),[](auto& a,auto& b){ return a.id < b.id; });
    for (const auto& car : cars) {
      auto vehicle = std::find_if(sim.vehicles.begin(),sim.vehicles.end(),[&](const auto& pair){
        return (publish ? pair.second.state.id : pair.second.host) == car.id;
      });
      if (vehicle == sim.vehicles.end() || !ReadVehicle(base,vehicle->second) ||
          !collect(vehicle->second.object)) ++dump.unreadable;
    }
    dump.sum_bits = std::bit_cast<uint64_t>(sum);
  }
  const uint32_t count = native ? Load32(base,manager+64) : dump.entries;
  const auto bits = dump.sum_bits;
  static LogBudget checks(30, 500), replay_checks(600, 0);
  WriteOnlineLog((Mp16ReplayTest() || catching_up) ? replay_checks : checks, "[MP16]", std::format(
      "checksum slot={} frame={} native={} entries={} counted={} missing={} bits={:016X}",
      sim.slot,sim.frame,native,dump.entries,count,dump.unreadable,bits), OnlineLogKind::kDetail);
  // Keep the object breakdown at checkpoint boundaries in manual rooms
  // as well, so a rejected restore can be compared with its source.
  const bool join_samples = Mp16CheckpointJoinTest() || Mp16SupplyJoinTest() || Mp16OccupiedJoinTest() ||
                            (Mp16DriverTest() && Mp16JoinTest());
  if ((sim.frame % 900 == 0 && (publish || catching_up)) ||
      (Mp16StreamingTest() && (sim.frame <= 1200 || join_samples || Mp16ReplayTest() || Mp16RoadTie() ||
                              (publish && Mp16ExportCheckpoint() && sim.frame <= Mp16RecordTicks())))) {
    // One bounded line per comparison. A multi-line dump exceeds the
    // diagnostic rate limit and loses the very object that drifted.
    std::string values;
    for (const auto& o : dump.objects)
      values += std::format(" {:08X}={:016X}", o.vtable, o.value_bits);
    static LogBudget samples(5, 500), replay_samples(600, 0);
    WriteOnlineLog((Mp16ReplayTest() || join_samples || Mp16ExportCheckpoint()) ? replay_samples : samples, "[MP16]", std::format("objects frame={}{}", sim.frame, values),
                   OnlineLogKind::kDetail);
  }
  // Capture both sides of the first comparison after an eviction. The
  // host cannot otherwise tell which object differed on a remote client.
  uint16_t roster = 0;
  for (size_t i = 0; i < agents.size(); ++i)
    if (agents[i]) roster |= Bit(int(i + 1));
  const bool changed = sim.last_roster != roster;
  sim.last_roster = roster;
  if (changed || (!publish && !world.mismatch && sample.counted &&
      (bits != sample.checksum || count != sample.counted))) {
    for (size_t i = 0; i < agents.size(); ++i) {
      const auto p = agents[i];
      const auto view = Layout().character_last_damage + 4;
      if (!p || !mem.Readable(p, view + 12)) continue;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "detail seat={} xyz={},{},{} view={},{},{}",
          i+1, LoadFloat(base,p+320), LoadFloat(base,p+324), LoadFloat(base,p+328),
          LoadFloat(base,p+view), LoadFloat(base,p+view+4), LoadFloat(base,p+view+8));
    }
    for (const auto& line : FormatSyncChecksum(dump,8))
      CRACKDOWN_ONLINE_EVENT("[MP16]", "{}",line);
  }
  if (dump.unreadable || !count || count > 65536) {
    if (!publish && (Mp16ReplayTest() || catching_up) && sample.counted && !world.mismatch) {
      world.mismatch = sim.frame;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "World desync frame={} incomplete objects={}/{} missing={}",
                             sim.frame, count, sample.counted, dump.unreadable);
    }
    return;
  }
  {
    std::lock_guard lock(world.mutex);
    if (world.epoch != sim.session) return;
    if (world.checks.size() == 16) world.checks.pop_front();
    world.checks.push_back({sim.frame, count, bits});
  }
  if (publish) {
    sample.checksum = bits;
    sample.counted = count;
  } else if (sample.counted) {
    if (bits == sample.checksum && count == sample.counted) world.verified = sim.frame;
    else if (!world.mismatch) {
      world.mismatch = sim.frame;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "World desync frame={} local={:016X} host={:016X} objects={}/{}",
          sim.frame,bits,sample.checksum,count,sample.counted);
    }
  }
}

void Publish(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t driven,
             TrafficSelection& traffic, const AgentObjects& agents,
             const std::array<uint32_t,kSeats>& occupied, bool capture) {
  const auto controller = Load32(base,Layout().player_controller);
  if (!Plausible(controller)) return;
  const auto link = Load32(base,controller+292);
  if (!Plausible(link)) return;
  auto player = ReadPoint(base,link-32+320);
  if (!Bounded(player)) return;
  if (int request = world.test.exchange(0)) Test(ctx,base,scratch,request,player,driven);
  WorldFrame packet;
  packet.frame = sim.frame;
  if (!traffic.leaders) {
    traffic.leaders = 1;
    traffic.centers[0] = player;
  }
  if (Mp16RoadTest() && sim.frame % 6 == 0 && occupied[2]) {
    auto it = sim.vehicles.find(occupied[2]);
    if (it != sim.vehicles.end() && ReadVehicle(base, it->second)) {
      const auto& car = it->second.state;
      static LogBudget samples(300, 100);
      WriteOnlineLog(samples, "[MP16]", std::format(
          "road sample tick={} xyz={},{},{} velocity={},{},{} xaxis={},{} zaxis={},{}", sim.frame,
          car.position[0], car.position[1], car.position[2], car.velocity[0], car.velocity[1], car.velocity[2],
          car.basis[0][0], car.basis[0][2], car.basis[2][0], car.basis[2][2]), OnlineLogKind::kDetail);
    }
  }
  traffic.candidates.reserve(sim.vehicles.size());
  for (auto& [key,v] : sim.vehicles)
    if (ReadVehicle(base,v))
      traffic.Add(v.state, std::find(occupied.begin(),occupied.end(),key) != occupied.end(), sim.target);
  traffic.Fill(packet);
  if (Mp16StreamingTest() && sim.frame % 30 == 0) {
    std::string counts;
    for (int i = 0; i < kSeats; ++i)
      if (traffic.leaders & Bit(i+1))
        counts += std::format(" {}={}/{}", i+1, traffic.selected[i], traffic.available[i]);
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "traffic frame={} leaders={} selected={}{}",
        sim.frame, traffic.leaders, packet.cars.size(), counts);
  }
  Checksum(ctx,base,packet,true,agents);
  if (capture) CaptureParked(base, packet, true);
  for (auto& c : packet.cars)
    if (sim.frame % 30 == 0 || Distance(c.velocity,{}) > .2f)
      Report(c,c.id,sim.frame,0,0);
  while (!sim.blasts.empty() && sim.frame-sim.blasts.front().frame > 90) sim.blasts.pop_front();
  // Keep the oldest burst for at least three sends before switching
  // to the next batch, even if a chain reaction fills a single tick.
  if (sim.blasts.size() > WorldFrame::kBlasts && sim.frame - sim.batch >= 3 &&
      sim.frame - sim.blasts[WorldFrame::kBlasts-1].frame >= 3) {
    sim.blasts.erase(sim.blasts.begin(),sim.blasts.begin()+WorldFrame::kBlasts);
    sim.batch = sim.frame;
  }
  packet.blasts.assign(sim.blasts.begin(),sim.blasts.begin() +
      std::min<size_t>(WorldFrame::kBlasts,sim.blasts.size()));
  // The host also consumes the authoritative batch after its checksum.
  // An immediate local explosion used to advance host damage by one step.
  DispatchBlasts(ctx, base, scratch, packet);
  WorldChannel::Update update{packet.Encode(sim.session)};
  for (int i = 0; i < kSeats; ++i) {
    if (!occupied[i]) continue;
    const auto it = sim.vehicles.find(occupied[i]);
    // Unknown occupants must not be mistaken for empty seats.
    update.occupied[i] = it != sim.vehicles.end() && it->second.state.id ? it->second.state.id : UINT32_MAX;
  }
  std::lock_guard lock(world.mutex);
  if (world.epoch != sim.session) return;
  if (world.outgoing.size() >= 4) world.outgoing.pop_front();
  world.outgoing.push_back(std::move(update));
}
}  // namespace

void ResetWorld() { sim = {}; replay_streaming = false; }

// Loopback fixture. Move the occupied chassis, leaving the driver,
// checkpoint detection and leaderboard on their normal gameplay paths.
bool StageRaceCar(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t vehicle, Point gate) {
  const auto it = sim.vehicles.find(vehicle);
  if (it == sim.vehicles.end() || !ReadVehicle(base, it->second)) return false;
  auto target = it->second.state;
  if (Mp16RoadTie()) {
    target.basis = {Point{1,0,0}, Point{0,1,0}, Point{0,0,1}};
  } else if (Mp16RoadTest()) {
    std::lock_guard lock(races.mutex);
    const auto& gates = races.courses[9].gates;
    if (gates.size() < 2) return false;
    const float x = gates[1][0] - gate[0], z = gates[1][2] - gate[2];
    const float length = std::hypot(x,z);
    if (!(length > 1)) return false;
    target.basis = {Point{z/length,0,-x/length}, Point{0,1,0}, Point{x/length,0,z/length}};
  }
  target.position = gate;
  target.position[1] += 1.f;
  target.velocity = target.spin = {};
  Move(ctx, base, scratch, it->second, target);
  return true;
}

unsigned ActiveTraffic(uint32_t session, int slot) {
  return session == sim.session && Bit(slot) ? sim.active[slot-1] : 0;
}

// Only the isolated slot 3 driver submits these local controller inputs.
static void DriveRoadTest(const Car& car, uint32_t frame, unsigned next, float error, float distance) {
  const float steer = error - .33f*car.spin[1];
  const auto speed = car.velocity[0]*car.basis[2][0] + car.velocity[2]*car.basis[2][2];
  const float limit = distance < 24 || std::abs(error) > .35f ? 7.f : 13.f;
  unsigned motion = speed < limit ? MenuPad::Accelerate : speed > limit + 2 ? MenuPad::Brake : 0;
  if (!sim.road_stalled || Distance(sim.road_origin, car.position) > 3.f || frame < sim.reverse_until) {
    sim.road_origin = car.position;
    sim.road_stalled = frame;
  } else if (frame - sim.road_stalled >= 36) {
    sim.reverse_until = frame + 54;
  }
  const bool reverse = frame < sim.reverse_until && speed > -7.f;
  if (reverse) motion = MenuPad::Brake;
  if (std::abs(steer) > .055f || reverse) {
    const float travel = reverse ? .85f : std::min(1.f, .22f + .68f*std::abs(steer));
    motion |= (steer > 0) != reverse ? MenuPad::Left : MenuPad::Right;
    motion |= uint32_t(32767 * travel) << 16;
  }
  menu_pad.Move(motion, 80);
  if (frame % 15 == 0) {
    static LogBudget actions(200, 200);
    WriteOnlineLog(actions, "[MP16]", std::format("road input tick={} next={} dist={} error={} spin={} motion={}",
        frame, next+1, distance, error, car.spin[1], motion), OnlineLogKind::kDetail);
  }
}

void PreloadParked(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t session,
                   const std::vector<Car>& cars) {
  if (sim.session != session || (!Mp16ReplayTest() && !(catching_up && Layout().campaign_version == 6))) return;
  std::set<uint32_t> moved;
  for (const auto& car : cars) {
    Vehicle* match = nullptr;
    for (auto& [key, v] : sim.vehicles) {
      if (moved.contains(key) || !ReadVehicle(base, v) || !CanPreloadParked(car, v.state)) continue;
      if (match) {
        match = nullptr;
        break;
      }
      match = &v;
    }
    if (!match || !NeedsMotionUpdate(car, match->state, true)) continue;
    moved.insert(match->object);
    Move(ctx, base, scratch, *match, car);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "preload car={} local={}", car.id, match->state.id);
  }
}

void StepWorld(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t session, int slot, uint32_t frame, uint32_t driven, uint16_t leaders, const AgentObjects& agents, bool restoring, bool capture) {
  if (sim.session != session) {
    ResetWorld();
    sim.session = session;
  }
  sim.slot = slot;
  if (restoring) {
    sim.restored = true;
    for (auto& [key, vehicle] : sim.vehicles)
      vehicle.seen += frame - sim.frame - 1;
  }
  sim.frame = frame;
  std::erase_if(sim.vehicles, [frame](const auto& item){ return frame - item.second.seen > 3; });
  if (frame % 150 == 0)
    CRACKDOWN_ONLINE_EVENT("[WORLD]", "local={} frame={} vehicles={}",slot,frame,sim.vehicles.size());
  TrafficSelection traffic;
  std::array<uint32_t, kSeats> occupied{};
  const auto mem = CheckedMemory::ForGuestThread();
  for (int i = 0; i < kSeats; ++i) {
    const auto body = agents[i];
    if (!Plausible(body)) continue;
    occupied[i] = mem.Load32(body + Layout().character_vehicle).value_or(0);
    if (!(leaders & Bit(i+1)) || !mem.Readable(body + kCharacterPositionOffset, 12)) continue;
    const auto center = ReadPoint(base, body + kCharacterPositionOffset);
    if (!Bounded(center)) continue;
    if (catching_up && (sim.prior_leaders & Bit(i+1)) && Distance(center, sim.prior_centers[i]) > 350.f) {
      sim.stream_until = frame + 180;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "replay district change frame={} seat={}", frame, i+1);
    }
    traffic.centers[i] = center;
    traffic.leaders |= Bit(i+1);
  }
  sim.prior_centers = traffic.centers;
  sim.prior_leaders = traffic.leaders;
  replay_streaming = catching_up && frame < sim.stream_until;
  if (Mp16DriverTest() && Mp16JoinTest() && frame >= 300) {
    for (int driver = Mp16TwoDriverJoinTest() ? 2 : 3; driver <= 3; ++driver) {
      if (slot != driver && frame % 30) continue;
      const auto it = sim.vehicles.find(occupied[driver-1]);
      if (it != sim.vehicles.end()) {
        auto vehicle = it->second;
        if (vehicle.state.id && ReadVehicle(base, vehicle)) {
          const auto& car = vehicle.state;
          // Drive back and forth in the open garage lane. Only the owner
          // supplies pedal inputs. Everyone else consumes the recorded pads.
          if (slot == driver && !catching_up && frame >= Mp16DriverApproachTick() + 390) {
            const float ahead = car.position[2] + .4f * car.velocity[2];
            if (ahead > -1766.f) sim.reversing = true;
            if (ahead < -1778.f) sim.reversing = false;
            const float speed = sim.reversing ? -car.velocity[2] : car.velocity[2];
            const auto pedal = sim.reversing ? MenuPad::Brake : MenuPad::Accelerate;
            menu_pad.Move(speed < 5.f ? pedal : 0u, 250);
          }
          if (frame % 30 == 0) {
            static LogBudget driver_samples(600, 0);
            WriteOnlineLog(driver_samples, "[MP16]", std::format(
                "join driver frame={} seat={} car={} xyz={},{},{} speed={} wreck={}",
                frame, driver, slot == 1 && !catching_up ? car.id : vehicle.host, car.position[0], car.position[1],
                car.position[2], Distance(car.velocity, {}), car.wreck), OnlineLogKind::kDetail);
          }
        }
      }
    }
  }
  // Snapshot once per simulation tick so all ambient requests in this
  // tick see the same completed vehicle pass, including on replay.
  sim.active = {};
  if (traffic.leaders) {
    for (const auto& [key, vehicle] : sim.vehicles)
      ++sim.active[traffic.Region(vehicle.state.position)];
  }
  if (Bit(slot) && occupied[slot-1]) {
    std::lock_guard lock(races.mutex);
    const auto& route = races.courses[races.shown.course];
    const auto next = races.shown.progress[slot-1];
    auto it = sim.vehicles.find(occupied[slot-1]);
    if (races.session == session && !route.rooftop && next < route.gates.size() &&
        it != sim.vehicles.end() && ReadVehicle(base, it->second)) {
      const auto& car = it->second.state;
      const auto& gate = route.gates[next];
      races.bearing = GateBearing(car, gate);
      if (Mp16RoadTest() && slot == 3 && frame >= 600 && next) {
        // Approach the underpass and narrow alleys from the open lane.
        // These affect steering only. The host scores the original gates.
        auto aim = gate;
        if (next == 3) aim[2] += 4.f;
        if (next == 4 && car.position[0] < 2156.f) aim = {2164.f, 16.f, -454.f};
        if (next == 5) aim[0] -= 2.f;
        if (next == 6 && car.position[2] > -543.f)
          aim = car.position[2] > -528.f ? Point{2214.f, 16.f, -532.f} : Point{2215.f, 16.f, -551.f};
        if (next == 14) aim = {2474.f, 16.f, -665.f};
        if (auto turn = GateBearing(car, aim))
          DriveRoadTest(car, frame, next, *turn,
                        std::hypot(aim[0]-car.position[0], aim[2]-car.position[2]));
      }
    }
  }
  uint16_t wake_mask = 0;
  const bool lookahead = sim.restored && SelectedGuest().calls->wake_body && (Mp16ReplayTest() || catching_up);
  if (slot == 1 && !Mp16ReplayTest() && !catching_up)
    Publish(ctx,base,scratch,driven,traffic,agents,occupied,capture);
  else if (auto packet = world.Take(frame, lookahead ? &wake_mask : nullptr)) {
    if (restoring) {
      Apply(ctx,base,scratch,*packet,true);
      RestoreParked(base, *packet);
    }
    Checksum(ctx,base,*packet,false,agents);
    if (capture) CaptureParked(base, *packet, false);
    if (!restoring) Apply(ctx,base,scratch,*packet,false);
    for (size_t i = 0; wake_mask && i < packet->cars.size(); ++i) {
      if (!(wake_mask & (1u << i))) continue;
      const auto& car = packet->cars[i];
      auto* v = Match(car);
      if (!v || !v->restored || !ReadVehicle(base, *v) || !SleepingCorrection(base, *v, car)) continue;
      // Moving the chassis to its own position changes rounding in the
      // orientation matrix. Activate the island without rewriting the pose.
      auto wake = ctx;
      wake.r3.u64 = v->body;
      SelectedGuest().calls->wake_body(wake, base);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint wake car={} frame={}", car.id, frame);
    }
    DispatchBlasts(ctx,base,scratch,*packet);
  }
}
}  // namespace crackdown::mp16

void crackdown::hooks::Mp16CharacterImpulse(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  // TU6's character contact path can call applyLinearImpulse with an
  // exactly zero vector. This still activates the whole island. A restored
  // world has its own contact timing, so defer sleeping cars to host motion.
  if (fixed_step && sim.restored && uint32_t(ctx.lr) == kTu6CharacterImpulseReturn &&
      guest::CheckedMemory::ForGuestThread().Readable(ctx.r4.u32, 12) &&
      ReadPoint(base, ctx.r4.u32) == Point{}) {
    for (auto& [key, v] : sim.vehicles) {
      if (v.body != ctx.r3.u32 || !v.restored || v.last != sim.frame) continue;
      if (ReadVehicle(base, v) && SleepingCorrection(base, v, v.state)) return;
      break;
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16WaterHeight(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  // Ocean queries normally interpolate two double-buffered render
  // textures. Peers may be rendering different wave phases on the same
  // simulation step. Use TU6's undisplaced height for open water, the
  // same result it returns when wave sampling is disabled. Local zones
  // and the no-water sentinels have their own native height rules.
  if (mp16::fixed_step && ctx.r5.s32 == -1) {
    const auto water = guest::Load32(base, Layout().water_manager);
    if (guest::Plausible(water) && water == ctx.r3.u32) {
      ctx.f1.f64 = guest::LoadFloat(base, water + 260);
      return;
    }
  }
  original(ctx, base);
}

void crackdown::hooks::Mp16TrafficDriver(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::fixed_step && mp16::sim.session) mp16::BeginTrafficControl(base, ctx.r3.u32);
  original(ctx, base);
}

void crackdown::hooks::Mp16VehicleTick(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (mp16::fixed_step) mp16::Observe(base,ctx.r3.u32);
  original(ctx,base);
}

void crackdown::hooks::Mp16Blast(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using namespace mp16;
  if (!fixed_step || !sim.session || ctx.r5.u32 >= 16 ||
      ctx.r3.u32 != guest::Load32(base,Layout().explosion_manager)) return original(ctx,base);
  // The host decides the location and type. A replay uses TU6's point
  // wrapper, which dispatches through this same entry with local pointers.
  const auto position = ReadPoint(base,ctx.r4.u32+48);
  // Replay can consume an entire burst before the normal event log refills.
  // Record both sides of the host decision independently for the supply test.
  if (Mp16SupplyJoinTest()) {
    static LogBudget requests(8192, 0);
    WriteOnlineLog(requests, "[WORLD]", std::format(
        "supply blast tick={} kind={} id={} type={} xyz={},{},{} source={}",
        sim.frame, sim.replay ? "dispatch" : "request", sim.replay ? sim.dispatched.last : 0,
        ctx.r5.u32, position[0], position[1], position[2], guest::Load32(base,ctx.r1.u32+84) & 65535),
        OnlineLogKind::kDetail);
  }
  if (!sim.replay) {
    if (sim.slot == 1 && !catching_up && !Mp16ReplayTest() && Bounded(position)) {
      const auto source = guest::Load32(base,ctx.r1.u32+84) & 65535;
      const auto roster = combat.load();
      const auto object = roster.EntityId(ctx.r7.u32);
      const auto instigator = roster.EntityId(ctx.r8.u32);
      if (Mp16TagTest())
        CRACKDOWN_ONLINE_EVENT("[MP16]", "tag blast object={} instigator={} source={} frame={}",
            object, instigator, source, sim.frame);
      sim.blasts.push_back({++sim.next_blast,sim.frame,ctx.r5.u32,source,position,object,instigator});
      if (sim.blasts.size()>96) sim.blasts.pop_front();
    }
    return;
  }
  // The stock point wrapper supplies null entity arguments. Reconstruct
  // its references using this machine's copy of each agent.
  ctx.r7.u64 = sim.blast_object;
  ctx.r8.u64 = sim.instigator;
  // Nested explosions are separate events for the following batch.
  sim.replay = false;
  CRACKDOWN_ONLINE_EVENT("[WORLD]", "local={} explosion={} type={} xyz={:.3f},{:.3f},{:.3f} frame={}",
      sim.slot,sim.dispatched.last,ctx.r5.u32,position[0],position[1],position[2],sim.frame);
  original(ctx,base);
}
