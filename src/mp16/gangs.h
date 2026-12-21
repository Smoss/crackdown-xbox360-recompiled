#pragma once

#include "be_bytes.h"
#include "guest_layout.h"
#include "mp16/ai.h"
#include <algorithm>
#include <bit>
#include <limits>
#include <optional>

namespace crackdown::mp16 {

struct GangThreat {
  float rating = 0;
  uint32_t elapsed = 0;
  bool active = false;

  // TU6 runs decay twice per game update. Its delay is in milliseconds,
  // but the decrement is per invocation, including the zero-delta pass.
  void Advance(const uint8_t* gang, uint32_t delta, uint32_t pause) {
    const float limit = float(LoadBE32(gang, 56));
    if (limit > 0 && rating >= limit) active = true;
    if (pause && gang[pause]) return;
    elapsed += std::min(delta, std::numeric_limits<uint32_t>::max() - elapsed);
    if (elapsed <= 1000ull * LoadBE32(gang, 68)) return;
    if (rating <= 0) {
      active = false;
      return;
    }
    const float seconds = float(LoadBE32(gang, active ? 72 : 64));
    rating = seconds > 0 ? std::clamp(rating - 1.f / (seconds * 30.f), 0.f, limit) : 0.f;
  }
};

// The guest still consumes one campaign and one remote rating. Each gang
// can have a different remote owner. Keep the smaller seat on exact ties.
struct GangRatings {
  uint32_t address = 0;
  uint32_t rating_offset = 0, active_offset = 0, dispatch_offset = 0, pause_offset = 0;
  std::array<GangThreat, kSeats> agents{};
  std::array<int, 2> owners{};

  // The two dispatch bits are read against the two current district
  // trackers. A player grouped under another leader keeps their own
  // rating and contributes only to that leader's district.
  void Route(uint8_t* gang, const std::array<int, kSeats>& regions, int remote) {
    owners = {};
    for (int s = 0; s < kSeats; ++s) {
      if (!agents[s].active || !regions[s]) continue;
      const int bank = regions[s] != 1;
      if (bank && regions[s] != remote) continue;
      int& owner = owners[bank];
      if (!owner || agents[s].rating > agents[owner - 1].rating) owner = s + 1;
    }
    gang[dispatch_offset] = uint8_t((gang[dispatch_offset] & ~3u) | unsigned(owners[0] != 0) |
                          (unsigned(owners[1] != 0) << 1));
  }

  int Remote() const {
    int best = 0;
    for (int i = 1; i < kSeats; ++i) {
      const auto& a = agents[i];
      if (!a.active && !(a.rating > 0)) continue;
      if (!best || (a.active != agents[best].active ? a.active : a.rating > agents[best].rating))
        best = i;
    }
    return best;
  }

  void Publish(uint8_t* gang) const {
    const int owner = Remote();
    StoreBE32(gang, 60, agents[0].elapsed);
    StoreBE32(gang, rating_offset, std::bit_cast<uint32_t>(agents[0].rating));
    StoreBE32(gang, rating_offset + 4, owner ? std::bit_cast<uint32_t>(agents[owner].rating) : 0);
  }

  // Only the synchronous guest event sees an individual rating. The guest
  // decides which gangs gain threat and which eligibility tests apply.
  void Begin(uint8_t* gang, int index) const {
    const int bank = index != 0;
    StoreBE32(gang, 60, agents[index].elapsed);
    StoreBE32(gang, rating_offset + 4 * bank, std::bit_cast<uint32_t>(agents[index].rating));
    gang[active_offset + bank] = agents[index].active;
  }
  void End(uint8_t* gang, int index, uint8_t saved_flag) {
    const int bank = index != 0;
    agents[index].elapsed = LoadBE32(gang, 60);
    agents[index].rating = std::bit_cast<float>(LoadBE32(gang, rating_offset + 4 * bank));
    gang[active_offset + bank] = saved_flag;
    Publish(gang);
  }
};

// TU6's pointer vector starts at +144. The next vector starts at +192.
struct GangTable {
  static constexpr size_t capacity = 12;
  uint32_t session = 0;
  std::array<uint32_t, kSeats> controllers{};
  std::array<GangRatings, capacity> gangs{};
  size_t count = 0;

  // A missing entry falls back to the guest. A known inactive agent
  // must stay inactive even if another guest has raised the shared flag.
  std::optional<bool> Alert(const CombatRoster& roster, uint32_t controller, uint32_t gang) const {
    if (!controller || !gang || !session || session != roster.session) return {};
    const int slot = roster.Slot(controller);
    if (!slot || controllers[slot - 1] != controller || roster.controllers[slot - 1] != controller)
      return {};
    for (size_t i = 0; i < count; ++i)
      if (gangs[i].address == gang) return gangs[i].agents[slot - 1].active;
    return {};
  }

  // Keep a dispatched crew focused on a nearby alerted Agent while
  // leaving other active threats eligible. Fail open on stale links.
  bool DeferCandidate(const CombatRoster& roster, const AgentDistances& scene,
                      uint32_t controller, uint32_t gang) const {
    if (Alert(roster, controller, gang) != false) return false;
    const auto& candidate = scene.agents[roster.Slot(controller) - 1];
    if (!candidate.health || !candidate.Valid()) return false;
    uint16_t alerted = 0;
    for (int i = 0; i < kSeats; ++i)
      if (scene.agents[i].health && Alert(roster, roster.controllers[i], gang) == true)
        alerted |= Bit(i + 1);
    return scene.Nearest(candidate, alerted, 20.f * 20.f).slot != 0;
  }

  void Sync(const CombatRoster& roster, uint8_t* base, const std::array<uint32_t, capacity>& list,
            size_t size, const GuestLayout& layout) {
    if (session != roster.session) {
      *this = {};
      session = roster.session;
    }
    for (size_t i = 0; i < size; ++i) {
      auto& g = gangs[i];
      const auto p = base + list[i];
      if (i >= count || g.address != list[i]) {
        g = {};
        g.address = list[i];
        g.rating_offset = layout.gang_rating;
        g.active_offset = layout.gang_active;
        g.dispatch_offset = layout.gang_dispatch;
        g.pause_offset = layout.gang_pause;
        for (int bank = 0; bank < 2; ++bank) {
          if (roster.controllers[bank])
            g.agents[bank] = {std::bit_cast<float>(LoadBE32(p, g.rating_offset + bank * 4)),
                              LoadBE32(p, 60), p[g.active_offset + bank] != 0};
        }
      } else {
        for (int s = 0; s < kSeats; ++s)
          if (controllers[s] != roster.controllers[s]) g.agents[s] = {};
      }
    }
    count = size;
    controllers = roster.controllers;
  }

  template<class Notify>
  void Advance(uint8_t* base, uint32_t delta, Notify notify) {
    for (size_t i = 0; i < count; ++i) {
      auto& g = gangs[i];
      auto p = base + g.address;
      for (int s = 0; s < kSeats; ++s)
        if (controllers[s]) g.agents[s].Advance(p, delta, g.pause_offset);
      g.Publish(p);
      const int remote = g.Remote();
      for (int bank = 0; bank < 2; ++bank) {
        const int owner = bank ? remote : 0;
        const bool active = (!bank || remote) && g.agents[owner].active;
        if (active != bool(p[g.active_offset + bank])) notify(g.address, bank, active, active ? owner + 1 : 0);
        // TU6 posts the event but writes this flag only for the local
        // controller. Both banks must agree before any subsequent AI pass.
        p[g.active_offset + bank] = active;
      }
    }
  }
};
}  // namespace crackdown::mp16
