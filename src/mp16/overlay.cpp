#include "mp16/overlay.h"

#include <algorithm>
#include <rex/gpu/replay.h>
#include <bit>
#include <string>
#include <cstdio>
#include <fstream>
#include "mp16/slot_color.h"

#include "guest_layout.h"
#include "main_menu_quit.h"
#include "mp16/lobby.h"
#include "mp16/combat.h"
#include "mp16/race.h"
#include "mp16/input.h"
#include "mp16/menu_pad.h"
#include "mp16/presence.h"
#include "mp16/world.h"
#include "mp16/join.h"
#include "mp16/checkpoint_transfer.h"
#include "online_bridge.h"
#include "online_log.h"
#include "online_runtime.h"
#include "orb_map.h"

namespace crackdown::mp16 {
// Only the lobby pump changes playback mode. Keep presenting the overlay
// because it supplies both the next replay window and the admission tick.
void SetReplayReady(uint32_t tick) {
  const auto previous = replay_ready.exchange(tick);
  if (bool(previous) == bool(tick)) return;
  auto& drawing = rex::gpu::GetReplayDrawing();
  if (tick) {
    drawing.skipped = 0;
    muted_frames = 0;
    drawing.suppress = true;
  } else {
    drawing.suppress = false;
    CRACKDOWN_ONLINE_EVENT("[MP16]", "replay output restored tick={} skipped_draws={} muted_frames={}",
                           previous, drawing.skipped.load(), muted_frames.load());
  }
}

namespace {
// Pair the applied physics packets with the original host bundles, even
// when the network is several ticks ahead of the game thread.
struct Recorder {
  std::ofstream out, tail;
  jip::SetupInputs prefix;
  unsigned target = 0;
  bool fresh = false;
  std::optional<ReplayCursor> cursor;
  std::deque<Frame> waiting;
  unsigned limit = 0;
  void FinishTail(bool ok) {
    const bool started = tail.is_open();
    if (started) tail.close();
    CRACKDOWN_ONLINE_EVENT("[MP16]", "live checkpoint tick={} limit={} valid={}",
                           target, limit, ok && started && !tail.fail());
    target = 0;
  }
  bool AppendTail(const Frame& input, const Bytes& packet, const WorldFrame& sample,
                  const jip::Checkpoint* capture) {
    if (sample.frame < jip::setup_ticks) return prefix.Append(input, cursor->mask);
    if (sample.frame < target) return true;
    if (sample.frame == target) {
      if (!capture || !capture->Matches(input) || (capture->parked && !capture->parked->Matches(sample)))
        return false;
      tail.open(Mp16ReplayPath().parent_path() / "mp16.tail", std::ios::binary);
      if (!jip::WriteTailStart(tail, *capture, prefix, limit, fresh)) return false;
      CRACKDOWN_ONLINE_EVENT("[MP16]", "live checkpoint captured tick={} agents={} cars={} hash={:016X}",
          target, capture->animations.size(), capture->parked ? capture->parked->cars.size() : 0, capture->hash);
    }
    return WriteRecord(tail, input.Bundle(cursor->epoch)) && WriteRecord(tail, packet);
  }
  void Stop(bool ok) {
    out.close();
    if (target) FinishTail(ok);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "record finished valid={} ticks={} hash={:016X}",
                           ok && !out.fail(), cursor->tick, cursor->hash);
    cursor.reset();
    waiting.clear();
  }
  void Begin(const Lobby& lobby) {
    limit = Mp16RecordTicks();
    if (!limit) return;
    cursor.emplace(lobby.settings);
    out.open(Mp16ReplayPath(), std::ios::binary);
    Bytes length(4);
    StoreBE32(length.data(), 0, limit);
    ReplayStart start{lobby.settings, lobby.campaign(), lobby.Orbs(), {Layout().campaign_version}};
    target = Mp16ExportCheckpoint();
    prefix = {};
    fresh = start.campaign.records.empty();
    if (!WriteRecord(out, start.Encode()) || !WriteRecord(out, length)) Stop(false);
  }
  void Input(const Frame& f) {
    if (!cursor) return;
    if (waiting.size() >= 16) return Stop(false);
    waiting.push_back(f);
  }
  void World(const Bytes& packet, const jip::Checkpoint* capture) {
    if (!cursor) return;
    const auto sample = WorldFrame::Decode(1, cursor->epoch, packet);
    if (!sample || waiting.empty() || !cursor->Accept(waiting.front(), *sample) ||
        !WriteRecord(out, waiting.front().Bundle(cursor->epoch)) || !WriteRecord(out, packet))
      return Stop(false);
    // A missing checkpoint or a failed tail write must not truncate
    // the full recording, which is also the reference for recovery.
    if (target && !AppendTail(waiting.front(), packet, *sample, capture)) FinishTail(false);
    waiting.pop_front();
    if (sample->frame == limit) Stop(true);
  }
};

// Owned by the ImGui thread. This diagnostic is opt-in on the local Worker
// and measures input delivery independently of the guest simulation.
struct Session {
  std::string match;
  int slot = 0, room_slots = 0;
  Lobby lobby{0};
  Recorder recorder;
  RocketTag rocket_tag;
  bool tag_available = false, tag_requested = false;
  std::optional<jip::History> history;
  jip::LaunchRoster launch_roster;
  jip::Receiver receiver;
  jip::CheckpointSender checkpoint_sender;
  jip::CheckpointChoice checkpoints;
  jip::CheckpointLaunch checkpoint_launch;

  bool PrepareCheckpoint() {
    return history && history->rolling && history->checkpoint &&
           checkpoint_launch.CanRestore(*history->checkpoint) && checkpoint_sender.Prepare(*history);
  }
  int checkpoint_recipient = 0;
  bool RollingRoom() const {
    const auto& start = lobby.settings;
    return checkpoints.enabled && start.late_join &&
           jip::CheckpointRoom({Layout().campaign_version}, room_slots, start.mask, start.keys);
  }
  uint32_t AdmissionLimit() const {
    return checkpoint_sender.AdmissionLimit(*history, launch_roster.initial, checkpoint_recipient != 0);
  }
  jip::CheckpointReceiver checkpoint_receiver;
  jip::CheckpointInputs replay_inputs;
  uint32_t docks_walk = 0;
  jip::Admission profile;
  std::optional<jip::Admission> admission;
  double pull_at = 0, grant_at = 0, page_deadline = 0;
  uint32_t requested_until = 0, checked = 0;
  bool failed = false, closed = false;
  double progress_at = 0;
  uint32_t last_applied = 0;
  std::optional<LockstepEngine16> engine;
  double announce = 0, next = 0;
  uint64_t input_hash = 0;
  std::array<uint8_t, kSeats> buttons{};
  uint16_t acknowledged = 0;
  bool game_input = false, overflow = false;
  double launch_time = 0;
  double confirm_at = 0;
  double deploy_at = 0;
  int launch_attempts = 0;
  bool unreadable_campaign = false;
  double leave_started = 0;
  bool leaving = false;
  RoomSave shutdown;
  void SaveAndLeave() {
    if (lobby.settings.keys) return Leave();
    leave_started = OnlineNowSeconds();
    if (slot == 1 && !shutdown.active) shutdown.requested = true;
    else leave_save = LeaveSave::Requested;
  }
  void Leave() {
    if (leaving) return;
    leaving = true;
    Online().CancelPlayerMatch();
    Online().LeaveParty();
  }
  uint16_t requested = 0;
  uint8_t respawn_choice = 0;
  PoseFeed feed;
  uint16_t ready_before = 0;
  uint32_t bosses_shown = 0, boss_until = 0;
  int boss_number = 0;
  std::array<uint8_t, kSeats> presets_before{};

  void LoadCampaign(const Start& settings, const CampaignWorld& campaign, double now) {
    if (!launch_time) {
      launch_time = now;
      ConfigureSpawn(settings, catching_up ? 1 : slot, nullptr, room_slots);
      keys_active = settings.keys;
      PrepareCampaign(campaign, slot);
      launching = true;
    }
    // XUI may still be opening the Campaign tile when the roster
    // freezes. Retry once only if the main menu is still active.
    if (!campaign_controller && main_menu_quit::InMainMenu() && launch_attempts < 2 &&
        now - launch_time >= .35 + 4 * launch_attempts) {
      menu_pad.Press(0x5800, 4096);
      confirm_at = now + .55;
      ++launch_attempts;
    }
    // In the isolated docks test, accept The Keep and the default loadout.
    if (Mp16RetaliationTest() && settings.keys && campaign_controller && !hud_frames &&
        !(lobby.loaded & Bit(slot)) && now >= deploy_at) {
      menu_pad.Press(0x5800, 4096);
      deploy_at = now + 1;
    }
    if (confirm_at && now >= confirm_at) {
      if (!campaign_controller && now - confirm_at < 1) menu_pad.Press(0x5800, 4096);
      confirm_at = 0;
    }
  }

  void Adopt(Start settings, OrbProfiles orbs) {
    admission->Apply(settings);
    if (Mp16StreamingTest()) {
      for (int seat = 1; seat <= kSeats; ++seat) {
        if (!(settings.mask & Bit(seat))) continue;
        const auto& w = settings.weapons[seat-1];
        CRACKDOWN_ONLINE_EVENT("[MP16]", "join armory seat={} tick={} mask={}",
                               seat, admission->tick, w[0] | w[1]<<8 | w[2]<<16);
      }
    }
    orbs[admission->slot-1] = admission->orbs;
    lobby.Adopt(settings, orbs);
    requested |= Bit(admission->slot);
    acknowledged |= Bit(admission->slot);
    feed.Admit(slot, admission->slot);
    StageAdmission(*admission, slot == admission->slot);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "join scheduled local={} seat={} tick={}",
                           slot, admission->slot, admission->tick);
  }
  void Schedule(jip::Admission a) {
    if (admission || !engine || !engine->ScheduleJoin(a.slot, a.tick)) return;
    admission = a;
    Adopt(lobby.settings, lobby.Orbs());
  }
  void FailJoin(const char* reason) {
    failed = true;
    SetReplayReady(0);
    CRACKDOWN_ONLINE_EVENT("[MP16]", "join failed reason={} tick={}", reason, AppliedTicks());
  }
  void CatchUp(double now, const LockstepEngine16::Send& send) {
    if (failed) return;
    auto& start = *receiver.start;
    auto& cursor = *receiver.cursor;
    if (!profile.slot) {
      catching_up = true;
      LoadCampaign(start.settings, start.campaign, now);
      if (campaign_error || now-launch_time > 90) return FailJoin("load");
      if (hud_frames < 15) return;
      auto skills = LoadedSkills(profile.weapons, profile.orbs);
      if (!skills) return;
      profile.slot = slot;
      profile.skills = *skills;
      profile.preset = lobby.settings.presets[slot-1];
      ConfigureSpawn(start.settings, 1, &start.orbs, room_slots);
      SetInputSession(cursor.epoch, 1);
      if (checkpoint_receiver.capture) {
        auto& cp = *checkpoint_receiver.capture;
        if (cp.parked) {
          std::lock_guard guard(world.mutex);
          world.parked = std::exchange(cp.parked, {});
        }
        if (!jip::StageRestore(cp, receiver.samples.at(cp.tick).cars)) return FailJoin("checkpoint");
        CRACKDOWN_ONLINE_EVENT("[MP16]", "join checkpoint seat={} tick={} bytes={} hash={:016X}",
            slot, cp.tick, checkpoint_receiver.data.size(), cp.hash);
      }
      CRACKDOWN_ONLINE_EVENT("[MP16]", "join replay seat={} mask={}", slot, start.settings.mask);
    }
    const auto applied = AppliedTicks();
    if (!progress_at || applied != last_applied) {
      last_applied = applied;
      progress_at = now;
    }
    if (now-progress_at > 15 || applied >= checkpoint_receiver.Limit() || now-launch_time > 300)
      return FailJoin("timeout");
    if (world.mismatch) return FailJoin("physics");
    if (campaign_error) return FailJoin("campaign");
    const auto* cp = checkpoint_receiver.capture ? &*checkpoint_receiver.capture : nullptr;
    const auto duration = cp ? jip::SetupDuration(*cp) : 0;
    if (cp && applied < duration) {
      auto& setup = checkpoint_receiver.setup;
      while (setup < duration && setup < applied + 8) {
        const auto& settings = start.settings;
        Frame f{setup, settings.mask, settings.pvp, settings.bubbles, 0};
        if (setup < checkpoint_receiver.prefix.frames.size()) f = checkpoint_receiver.prefix.frames[setup];
        if (!QueueInputFrame(f)) return FailJoin("setup");
        ++setup;
      }
      SetReplayReady(setup);
      return;
    }
    std::deque<WorldCheck> checks;
    {
      std::lock_guard guard(world.mutex);
      checks.swap(world.checks);
    }
    for (auto check : checks) {
      const auto expected = !checked && cp ? cp->tick : checked + 30;
      if (check.frame != expected || !receiver.hashes.contains(check.frame)) return FailJoin("gap");
      checked = check.frame;
      if (!admission) send(1, jip::Proof(cursor.epoch, profile, check, receiver.hashes.at(checked)));
      receiver.hashes.erase(checked);
    }
    if (admission && applied == admission->tick) {
      if (checked != ((applied-1)/30)*30 || world.verified != checked || world.mismatch)
        return FailJoin("incomplete");
      if (cursor.mask != (start.settings.mask & ~Bit(slot))) return FailJoin("roster");
      SetReplayReady(0);
      Adopt(start.settings, start.orbs);
      input_hash = cursor.hash;
      engine.emplace(lobby.settings, slot, uint64_t(now*1000), applied);
      CRACKDOWN_ONLINE_EVENT("[MP16]", "join live seat={} tick={} verified={} hash={:016X}",
          slot, applied, checked, input_hash);
      return;
    }
    const auto ready = cp && applied == duration ? cp->tick : applied;
    while (cursor.tick < ready+8 && (!admission || cursor.tick < admission->tick)) {
      const auto t = cursor.tick;
      if (!receiver.inputs.contains(t) || !receiver.samples.contains(t)) break;
      // A prior grant travels separately so even a full input bundle
      // stays below the datagram limit. Re-pull this tick on packet loss.
      const auto event = receiver.joins.find(t);
      if ((receiver.inputs.at(t).mask & ~cursor.mask) && event == receiver.joins.end()) break;
      const auto* prior = event == receiver.joins.end() ? nullptr : &event->second;
      auto f = receiver.inputs.extract(t);
      auto w = receiver.samples.extract(t);
      if ((prior && (prior->slot >= slot || cursor.mask != start.settings.mask)) ||
          !jip::AcceptHistory(cursor, f.mapped(), w.mapped(), prior)) return FailJoin("history");
      if (prior) {
        prior->Apply(start.settings);
        start.orbs[prior->slot-1] = prior->orbs;
        StageAdmission(*prior, false);
        CRACKDOWN_ONLINE_EVENT("[MP16]", "replay admission local={} seat={} tick={} mask={} hash={:016X}",
            slot, prior->slot, t, f.mapped().mask, f.mapped().checksum);
        receiver.joins.erase(event);
      }
      if (t && t%30 == 0) receiver.hashes[t] = f.mapped().checksum;
      {
        std::lock_guard guard(world.mutex);
        world.incoming.emplace(t, std::move(w.mapped()));
      }
      if (!(cp ? replay_inputs.Push(f.mapped(), QueueInputFrame) : QueueInputFrame(f.mapped())))
        return FailJoin("overflow");
      SetReplayReady(cursor.tick - unsigned(replay_inputs.held.has_value()));
    }
    if (admission && cursor.tick == admission->tick && replay_inputs.held) {
      if (!replay_inputs.Flush(QueueInputFrame)) return FailJoin("overflow");
      SetReplayReady(cursor.tick);
    }
    if (cursor.tick >= requested_until || now >= pull_at) {
      send(1, jip::Header(jip::pull, cursor.epoch, cursor.tick));
      requested_until = cursor.tick + jip::window - 4;
      pull_at = now + .04;
    }
  }

  void Pump(const online::Party& party, double now) {
    room_slots = party.slots;
    uint16_t mask = 0;
    for (const auto& m : party.members) mask |= Bit(m.slot);
    const bool changed = lobby.settings.mask != mask;
    lobby.Roster(mask);
    if (!receiver.start && !lobby.locked() && (changed || lobby.ready != ready_before || lobby.settings.presets != presets_before)) {
      ConfigureSpawn(lobby.settings, slot, nullptr, room_slots);
      ready_before = lobby.ready;
      presets_before = lobby.settings.presets;
    }
    if (!(mask & Bit(slot))) return;
    const uint64_t ms = uint64_t(now * 1000);
    WithMp16Transport(SessionTag(match), [&](netplay::LobbyMux& mux) {
      auto send = [&](int to, const Bytes& bytes) {
        mux.SendLobby(to, {kPort, kPort, bytes});
      };
      const auto tag = SessionTag(match);
      const auto full = jip::LaunchRoster::Full(party.slots);
      const auto can_pull = [&](int seat) {
        if (!history || !engine || (admission && admission->slot != seat)) return false;
        const auto* member = party.member(seat);
        // Continue serving the grant recipient's last replay window
        // while the host is already recording the expanded room.
        if (!admission && (closed || (launch_roster.initial != full &&
            lobby.settings.mask != history->cursor.mask))) return false;
        const auto active = admission ? uint16_t(lobby.settings.mask & ~Bit(seat)) : history->cursor.mask;
        return member && launch_roster.Allows(party.slots, active, seat, member->player);
      };
      // If a guest leaves before admission, future guests can use a newer
      // snapshot. Never change the export during an active transfer.
      if (checkpoint_recipient && !admission && !party.member(checkpoint_recipient)) {
        checkpoint_recipient = 0;
        PrepareCheckpoint();
      }
      int from;
      netplay::LobbyDatagram d;
      for (int n = 0; n < 128 && mux.TakePort(kPort, from, d); ++n) {
        if (d.from_port != kPort || d.data.empty()) continue;
        const auto kind = d.data.front();
        if (kind >= jip::pull && kind <= jip::launch_expired) {
          if (can_pull(from)) {
            const bool opening = d.data.size() == 9 && LoadBE32(d.data.data(), 1) == tag &&
                ((kind == jip::pull && LoadBE32(d.data.data(), 5) == jip::opening) ||
                 (kind == jip::checkpoint_pull && !LoadBE32(d.data.data(), 5)));
            const bool offer = checkpoint_recipient == from || checkpoint_sender.CanOffer(*history);
            if (opening && history->first_tick && (kind == jip::pull || !offer)) {
              send(from, jip::Header(jip::launch_expired, tag, history->first_tick));
            } else if (kind == jip::checkpoint_pull && history->rolling && d.data.size() == 9 &&
                LoadBE32(d.data.data(),1) == tag && !admission) {
              const auto offset = LoadBE32(d.data.data(),5);
              if (!checkpoint_recipient && !offset && offer) {
                checkpoint_recipient = from;
                checkpoint_sender.Pin(*history);
                if (checkpoint_sender.use_traffic)
                  CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint idle gap tick={} motion={}",
                                         checkpoint_sender.tick, history->last_vehicle_motion);
                CRACKDOWN_ONLINE_EVENT("[MP16]", "join checkpoint offer seat={} tick={} bytes={} motion={}",
                                       from, checkpoint_sender.tick, checkpoint_sender.use_traffic ?
                                           checkpoint_sender.traffic_data.size() : checkpoint_sender.data.size(),
                                       history->last_vehicle_motion);
              }
              if (checkpoint_recipient == from)
                checkpoint_sender.Respond(tag, offset, [&](const Bytes& b) { send(from,b); });
              else if (!offset && !history->first_tick) {
                if (history->checkpoint) {
                  const auto& cp = *history->checkpoint;
                  CRACKDOWN_ONLINE_EVENT("[MP16]", "join checkpoint fallback tick={} setup={} animations={} cars={} equipment={} random={}",
                      cp.tick, jip::SetupDuration(cp), cp.animations.size(), cp.parked ? cp.parked->cars.size() : 0,
                      cp.equipment.has_value(), cp.action_random.has_value());
                }
                history->Respond(jip::opening, [&](const Bytes& b) { send(from,b); });
              }
            } else if (kind == jip::checkpoint_pull && opening && !admission) {
              history->Respond(jip::opening, [&](const Bytes& b) { send(from,b); });
            } else if (kind == jip::pull && d.data.size() == 9 && LoadBE32(d.data.data(),1) == tag) {
              history->Respond(LoadBE32(d.data.data(),5), [&](const Bytes& b) { send(from,b); },
                               admission ? admission->tick : history->Limit());
            } else if (kind == jip::proof && !admission && history->cursor.mask == engine->mask() &&
                       engine->tick()+45 < AdmissionLimit() && !shutdown.active) {
              if (auto a = history->Verify(from, std::move(d.data))) {
                if (launch_roster.initial == full && ResumeAgent(lobby.settings, lobby.Orbs(), *a))
                  CRACKDOWN_ONLINE_EVENT("[MP16]", "reconnect restored profile seat={} frame={}", from, engine->tick());
                a->tick = engine->tick()+45;
                Schedule(*a);
                if (admission && launch_roster.initial != full) history->RecordJoin(*a);
              }
            }
          } else if (from == 1 && kind == jip::grant && !admission) {
            if (auto a = jip::Admission::Decode(tag, d.data, {Layout().campaign_version});
                a && (mask & Bit(a->slot))) {
              if (engine && lobby.settings.late_join &&
                  jip::LaunchRoster::Eligible(party.slots, lobby.settings.mask, a->slot) &&
                  engine->mask() == (lobby.settings.mask & ~Bit(a->slot)) &&
                  (lobby.settings.mask == full || engine->mask() == Bit(a->slot)-1)) Schedule(*a);
              else if (!engine && receiver.cursor && slot == a->slot && a->tick >= receiver.cursor->tick &&
                       a->tick < checkpoint_receiver.Limit() && a->tick - receiver.cursor->tick <= 256)
                admission = *a;
            }
          } else if (from == 1 && slot > 1 && !engine && !lobby.locked() && (lobby.ready & Bit(slot))) {
            if (kind == jip::launch_expired) {
              if (!receiver.start && d.data.size() == 9 && LoadBE32(d.data.data(), 1) == tag)
                checkpoints.expired = true;
              continue;
            }
            if (kind == jip::checkpoint_page) {
              if (!checkpoints.Accept({Layout().campaign_version}, room_slots, lobby.settings.keys) ||
                  failed || receiver.start || !receiver.manifest.empty()) continue;
              const auto before = checkpoint_receiver.next;
              if (!checkpoint_receiver.Receive(tag, d.data)) continue;
              if (!page_deadline || checkpoint_receiver.next != before) page_deadline = now + 15;
              if (checkpoint_receiver.Complete()) {
                if (!checkpoint_receiver.Open(tag, receiver)) return FailJoin("checkpoint-data");
                const auto& start = receiver.start->settings;
                if (!jip::CheckpointRoom(receiver.start->format, room_slots, start.mask, start.keys))
                  return FailJoin("checkpoint-roster");
              }
            } else if (kind != jip::page || !checkpoint_receiver.tick) {
              receiver.Receive(tag, std::move(d.data), {Layout().campaign_version});
            }
            if (receiver.start && (!receiver.start->settings.late_join ||
                !jip::LaunchRoster::Eligible(party.slots, receiver.start->settings.mask, slot)))
              return FailJoin("roster");
          }
          continue;
        }
        if (kind == WorldFrame::kType && admission && !engine && from == 1) {
          world.Receive(from, tag, d.data, AppliedTicks());
        } else if (d.data.front() == WorldFrame::kType && engine && slot != 1 && (engine->mask() & Bit(1))) {
          world.Receive(from, lobby.settings.epoch, d.data, AppliedTicks());
        } else if (d.data.front() == PoseFeed::kType && engine) {
          feed.Receive(slot, from, lobby.settings.epoch, mask & engine->mask(), d.data, now);
        } else if (d.data.front() < 16) {
          lobby.Receive(from, std::move(d.data));
        } else if (engine && engine->Receive(from, d.data, ms, send)) {
          acknowledged |= Bit(from);
        }
      }
      if (receiver.start && !engine) {
        CatchUp(now, send);
        return;
      }
      if (slot > 1 && !lobby.locked() && (lobby.ready & Bit(slot)) && now >= pull_at) {
        if (!failed && checkpoint_receiver.tick && now > page_deadline)
          return FailJoin("checkpoint-timeout");
        if (!failed && receiver.manifest.empty() && checkpoints.Request(now, checkpoint_receiver.tick != 0)) {
          send(1, jip::Header(jip::checkpoint_pull, tag, checkpoint_receiver.next));
          pull_at = now + (checkpoints.expired && !checkpoint_receiver.tick ? .5 : .04);
        } else if (!failed) {
          send(1, jip::Header(jip::pull, tag, jip::opening));
          pull_at = now + .2;
        }
      }
      if (history && admission && now >= grant_at && engine->tick() < admission->tick+180) {
        const auto b = admission->Encode(tag);
        for (int s = 2; s <= kSeats; ++s) if (mask & Bit(s)) send(s,b);
        grant_at = now + .05;
      }
      if (lobby.locked()) {
        LoadCampaign(lobby.settings, lobby.campaign(), now);
        if (!campaign_error && hud_frames >= 15 && !(lobby.loaded & Bit(slot))) {
          WeaponUnlocks weapons{};
          OrbProfile orbs;
          if (auto skills = LoadedSkills(weapons, orbs)) lobby.MarkLoaded(*skills, weapons, orbs);
        }
      }
      if (now >= announce) {
        const auto bytes = lobby.Announcement();
        const auto low = lobby.OrbPage(0), high = lobby.OrbPage(1);
        for (int s = 1; s <= kSeats; ++s) {
          if (!(mask & Bit(s)) || s == slot || (slot != 1 && s != 1)) continue;
          if (engine && !(engine->mask() & Bit(s))) continue;
          if (!engine || (slot == 1 && !(acknowledged & Bit(s)))) {
            if (!low.empty()) send(s, low);
            if (!high.empty()) send(s, high);
            send(s, bytes);
          }
        }
        announce = now + 0.2;
      }
      if (!lobby.CanRun()) return;
      if (!engine) {
        ConfigureSpawn(lobby.settings, slot, &lobby.Orbs(), room_slots, slot == 1 && RollingRoom());
        SetInputSession(lobby.settings.epoch, slot);
        engine.emplace(lobby.settings, slot, ms);
        if (slot == 1) {
          if (!lobby.settings.keys) recorder.Begin(lobby);
          if (lobby.settings.late_join) {
            history.emplace(ReplayStart{lobby.settings, lobby.campaign(), lobby.Orbs(), {Layout().campaign_version}},
                            RollingRoom());
            launch_roster.initial = lobby.settings.mask;
            for (const auto& m : party.members)
              if (Bit(m.slot)) launch_roster.players[m.slot-1] = m.player;
          }
        }
      }
      std::deque<WorldCheck> checks;
      std::deque<WorldChannel::Update> updates;
      {
        std::lock_guard guard(world.mutex);
        checks.swap(world.checks);
        if (slot == 1) updates.swap(world.outgoing);
      }
      for (auto check : checks) engine->RecordWorld(check, send);
      if (slot == 1) {
        for (int s = 2; s <= kSeats; ++s) if (!(mask & Bit(s))) engine->Disconnect(s);
        const auto tick = engine->tick();
        if (history && history->rolling && !checkpoint_launch.moved) {
          checkpoint_launch.Observe(tick, feed.players[0]);
          if (tick == jip::setup_ticks && !checkpoint_launch.moved)
            CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint stationary host tick={}", tick);
        }
        if (Mp16TagTest() && tick <= 2100)
          tag_requested = (tick >= 90 && tick < 300) || (tick >= 1500 && tick < 1710) ||
                          (tick >= 1800 && tick < 2100);
        const auto seats = engine->mask() & mask;
        const auto hits = combat.TakeHits(lobby.settings.epoch, rocket_tag.Owner(), rocket_tag.eligible, seats);
        const auto owner = rocket_tag.Advance(tag_available && tag_requested, seats, tick, hits);
        RaceBoard standings;
        {
          std::lock_guard guard(races.mutex);
          if (races.session == lobby.settings.epoch) standings = races.host.board;
        }
        engine->Settings(lobby.settings.pvp || owner, lobby.settings.bubbles, owner,
                         !Mp16TagTest() || tick >= 1800, standings);
        for (const auto& [packet, occupied] : updates) {
          const bool recording = recorder.cursor && recorder.target && recorder.cursor->tick == recorder.target;
          if (history && (!admission || !closed || history->End() < admission->tick)) {
            const auto before = checkpoint_sender.tick && history->CanReplayVehicles(checkpoint_sender.tick);
            history->World(packet, occupied);
            if (!before && history->garage && history->settle_until && Mp16TwoDriverJoinTest() &&
                history->CanReplayVehicles(checkpoint_sender.tick))
              CRACKDOWN_ONLINE_EVENT("[MP16]", "garage settled tick={} capture={} wake={}",
                                     history->End()-1, checkpoint_sender.tick, history->wake_mask);
          }
          if (checkpoint_sender.tick && history && !history->Find(checkpoint_sender.tick)) {
            checkpoint_sender = {};
            checkpoint_recipient = 0;
          }
          std::optional<jip::Checkpoint> capture;
          if (recording || (history && !admission && !history->frames.empty()))
            capture = jip::TakeCheckpoint(lobby.settings.epoch, recording ? recorder.target :
                                          history->End()-1);
          recorder.World(packet, capture ? &*capture : nullptr);
          if (capture && history && !admission) {
            const auto captured_tick = capture->tick;
            const auto retained = history->Retain(std::move(*capture));
            CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint tick={} retained={}", captured_tick, retained);
            // A moving vehicle or active animation can disqualify this
            // capture. Keep the last usable export until its tail expires.
            if (retained && !checkpoint_recipient && PrepareCheckpoint())
              CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint ready tick={} first={} frames={}",
                                     captured_tick, history->first_tick, history->frames.size());
          }
          for (int s = 2; s <= kSeats; ++s)
            if (mask & engine->mask() & Bit(s)) send(s, packet);
        }
      }
      // Until the guest consumes the first live frame its local pose
      // still describes the host character used during catch-up.
      const bool switching = admission && admission->slot == slot && AppliedTicks() <= admission->tick;
      if (!switching && now >= feed.next) {
        const uint16_t active = mask & engine->mask();
        {
          std::lock_guard guard(presence.mutex);
          feed.players[slot - 1] = presence.local;
          feed.seen[slot - 1] = now;
        }
        const auto bytes = feed.Encode(lobby.settings.epoch, slot == 1 ? active : Bit(slot));
        for (int s = 1; s <= kSeats; ++s)
          if (s != slot && (active & Bit(s)) && (slot == 1 || s == 1)) send(s, bytes);
        feed.next = now + 0.1;
      }
      // Spawn only after every live seat has advertised a playable
      // position. Keep the starting formation still while peers load.
      const uint16_t others = mask & engine->mask() & ~Bit(slot);
      const auto missing = uint16_t(others & ~physical_mask.load());
      const auto& self = feed.players[slot - 1];
      if (self && missing && !(requested & missing) && AppliedTicks() >= 30) {
        bool placed = true;
        for (int s = 1; s <= kSeats; ++s) {
          if (!(missing & Bit(s))) continue;
          const auto& peer = feed.players[s - 1];
          if (!peer || !SameLaunchArea(*self, *peer)) placed = false;
        }
        if (placed) {
          requested |= missing;
          preview_slot.fetch_or(missing);
        }
      }
      // A cold character load can take seconds while the lobby keeps
      // polling. Stop producing inputs before the guest queue fills.
      // Continue receiving and servicing repairs above. Leave room for
      // the four-frame world packet wait in the guest input pump.
      constexpr uint32_t max_lead = 8;
      if (now < next || engine->tick() >= AppliedTicks() + max_lead) return;
      Pad pad{};
      game_input = ReadLocalPad(pad);
      if (!game_input) pad[0] = uint8_t(ImGui::IsKeyDown(ImGuiKey_W) | (ImGui::IsKeyDown(ImGuiKey_A) << 1) |
                       (ImGui::IsKeyDown(ImGuiKey_S) << 2) | (ImGui::IsKeyDown(ImGuiKey_D) << 3) |
                       (ImGui::IsKeyDown(ImGuiKey_Space) << 4));
      if (lobby.settings.keys) {
        MenuPad::ApplyKeys(pad, menu_pad.Buttons());
        if (Mp16KeysXp())
          MenuPad::ApplyKeys(pad, MenuPad::KeysXpButtons(engine->tick(), slot));
        if (Mp16RapidPatrolTest() && Mp16PatrolTest())
          MenuPad::ApplyKeys(pad, MenuPad::PatrolButtons(engine->tick(), slot));
        if (Mp16KeysSmoke())
          MenuPad::ApplyKeys(pad, MenuPad::KeysSmokeButtons(engine->tick(), slot, Mp16AutoSeats(), Mp16KeysDamage() && !Mp16RetaliationTest()));
      }
      // A wall-clock hold varies by one sample with render pacing.
      // Reproduce the docks recording's three forward action bytes on
      // exactly 45 simulation ticks, including the configured pad delay.
      if (Mp16DocksJoinTest()) {
        const auto tick = engine->tick() + lobby.settings.delay;
        // Keep the start tick after the admission record expires.
        if (slot == 1) docks_walk = 94;
        else if (admission && slot == admission->slot) docks_walk = admission->tick + 164;
        if (docks_walk && tick >= docks_walk && tick < docks_walk + 45)
          pad[3] = pad[44] = pad[60] = 127;
      }
      if (Mp16ReconnectTest() && admission && slot == admission->slot &&
          engine->tick() >= admission->tick + 150 && engine->tick() <= admission->tick + 180 &&
          (engine->tick() - admission->tick) % 5 == 0) {
        CRACKDOWN_ONLINE_EVENT("[MP16]", "reconnect capture seat={} frame={} missing={} forward={},{},{}",
            slot, engine->tick(), missing, pad[3], pad[44], pad[60]);
      }
      if (missing) pad = {};
      if (awaiting_respawn && !missing) {
        pad[kRespawnChoice] = respawn_choice;
        if (Mp16SupplyTest() && (slot == 3 || slot == 4)) pad[kRespawnChoice] = uint8_t(slot - 2);
      }
      pad[kRoomSave] = shutdown.Signal(slot, leave_save == LeaveSave::Complete);
      if (auto f = engine->Poll(ms, pad, input_hash, send)) {
        if (admission && admission->tick == f->tick)
          CRACKDOWN_ONLINE_EVENT("[MP16]", "join boundary local={} tick={} mask={} hash={:016X}",
              slot, f->tick, f->mask, f->checksum);
        if (Mp16DriverTest() && Mp16AutoRoom() && (slot == 3 || Mp16RoadTie() || (slot == 2 && Mp16TwoDriverJoinTest()))) {
          if (f->tick == Mp16DriverApproachTick() + 60) menu_pad.Press(0x5803, 32768);
          if (Mp16RoadTie() && f->tick == (Mp16RoadCombat() ? 2880 : 1950))
            menu_pad.Move(MenuPad::Accelerate, Mp16RoadCombat() ? 2000 : 1500);
          if (!Mp16JoinTest() && !Mp16RoadTest() && !Mp16RoadTie() && f->tick == 690)
            menu_pad.Move(MenuPad::Accelerate, 2400);
        }
        if (Mp16KeysSmoke() && slot == 2 && f->tick == 180) menu_pad.Move(MenuPad::Forward, 1200);
        const bool retail_alert = Mp16AlertTest() && Mp16EncounterTest();
        if (retail_alert && slot == 3 && f->tick == 540)
          menu_pad.Move(MenuPad::Brake, 2300);
        // In the staged alert test, leave the arriving crew unprovoked.
        const bool patrol_fire = Mp16RapidPatrolTest()
            ? !patrol_alert && f->tick < kRapidPatrolEnd &&
              (f->tick < 780 || (f->tick >= 1080 && (f->tick - 1080) % 420 < 120))
            : f->tick < 6000 && (f->tick % 780 >= 600 || f->tick % 780 < 120);
        if (Mp16RetaliationTest() && slot == 3 && f->tick >= 600 && f->tick % 60 == 0 &&
            (Mp16PatrolTest() ? patrol_fire : f->tick < 2100 && (!Mp16AlertTest() || f->tick == 600))) {
          menu_pad.Move(MenuPad::Brake | MenuPad::Accelerate, retail_alert ? 2750 : 1300);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "retaliation fire slot={} frame={}", slot, f->tick);
        }
        if (Mp16ProvokeTest() && slot == Mp16DocksSlot() && f->tick == 720) {
          menu_pad.Move(MenuPad::Accelerate, 150);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "guard fire input slot={} frame={}", slot, f->tick);
        }
        if (Mp16TagTest() && slot == 4) {
          if (f->tick == 1900) menu_pad.Move(MenuPad::Brake, 1400);
          if (f->tick == 1930) menu_pad.Move(MenuPad::Brake | MenuPad::Accelerate, 220);
          if (f->tick == 1515) menu_pad.Move(MenuPad::Brake, 1200);
          if (f->tick == 1545) menu_pad.Move(MenuPad::Brake | MenuPad::Accelerate, 1200);
          if (f->tick == 1548) menu_pad.Move(MenuPad::Brake | MenuPad::Accelerate | MenuPad::TiltDown, 400);
          if (f->tick == 1552) menu_pad.Move(MenuPad::Brake | MenuPad::Accelerate, 650);
        }
        recorder.Input(*f);
        if (history && (!admission || !closed || f->tick < admission->tick)) history->Input(*f);
        if (Mp16JoinTest() && !Mp16DocksJoinTest() && ((slot == 1 && f->tick == 90 && !Mp16IdleJoinTest()) ||
            (admission && f->tick == admission->tick + 160 &&
             (Mp16OccupiedJoinTest() ? admission->slot == 4 && (slot == 3 || slot == 4)
                                     : slot == admission->slot))))
          menu_pad.Move(MenuPad::Forward, Mp16SupplyJoinTest() && slot == 4 ? 400 : 1500);
        // Exercise the ordinary device capture path. The standalone
        // replay receives only the resulting action bytes.
        if (recorder.cursor && !Mp16JoinTest() && f->tick == 90) menu_pad.Move(MenuPad::Forward, 1500);
        const auto previous = shutdown.waiting;
        if (!lobby.settings.keys && shutdown.Observe(*f)) {
          leave_started = now;
          auto idle = LeaveSave::Idle;
          leave_save.compare_exchange_strong(idle, LeaveSave::Requested);
          CRACKDOWN_ONLINE_EVENT("[MP16]", "room save start slot={} tick={} mask={}", slot, f->tick, f->mask);
        } else if (slot == 1 && previous != shutdown.waiting) {
          CRACKDOWN_ONLINE_EVENT("[MP16]", "room save progress tick={} mask={} waiting={}",
                                 f->tick, f->mask, shutdown.waiting);
        }
        for (int i = 0; i < kSeats; ++i) {
          buttons[i] = uint8_t(std::count_if(f->pads[i].begin(), f->pads[i].end(), [](uint8_t v) { return v != 0; }));
        }
        if (!overflow) overflow = !QueueInputFrame(*f);
        input_hash = f->NextHash();
        next = std::max(next + 1.0 / 30, now);
      }
    });
    // Directory updates also take the transport lock.
    const auto full = jip::LaunchRoster::Full(party.slots);
    const bool reconnect = launch_roster.initial == full;
    if (history && !closed && (!history->valid || engine->tick()+45 >= AdmissionLimit() ||
        (admission && lobby.settings.mask == full) ||
        (reconnect ? std::popcount(engine->mask()) + 1 < party.slots :
                     !admission && engine->mask() != lobby.settings.mask))) {
      online::SessionOptions locked;
      locked.privacy = online::kPrivacyPrivate;
      Online().HostPlayerMatch({}, party.slots, locked);
      closed = true;
    }
    if (admission && engine && engine->tick() > admission->tick+180) admission.reset();
    if (closed && !admission) history.reset();
    if (engine) {
      feed.Expire(mask & engine->mask(), now);
      std::lock_guard guard(presence.mutex);
      presence.remote = feed.players;
      presence.remote[slot - 1].reset();
    }
  }
};

// Single-process catch-up diagnostic. Drive a fresh TU6 campaign from
// the recorded launch without creating a room or sending any live pads.
struct ReplayTest {
  jip::CheckpointInputs replay_inputs;
  std::optional<jip::Checkpoint> checkpoint;
  std::optional<ParkedFrame> parked_preview;
  std::streampos tail_offset = -1;
  bool exported = false;
  jip::SetupInputs prefix;
  bool ExportTail(const jip::Checkpoint& capture) {
    if (tail_offset == -1 || capture.tick != Mp16ExportCheckpoint() || capture.tick >= limit) return false;
    std::ifstream source(Mp16ReplayPath(), std::ios::binary);
    source.seekg(tail_offset);
    if (!source || !prefix.Complete(capture)) return false;
    std::ofstream out(Mp16ReplayPath().parent_path() / "mp16.tail", std::ios::binary);
    if (!jip::WriteTailStart(out, capture, prefix, limit, start->campaign.records.empty())) return false;
    out << source.rdbuf();
    out.close();
    return !out.fail();
  }
  std::ifstream file;
  std::optional<ReplayStart> start;
  std::optional<ReplayCursor> cursor;
  uint32_t limit = 0, checked = 0, setup = 0;
  double began = 0;
  bool done = false;
  void Finish(const char* result) {
    done = true;
    SetReplayReady(0);
    file.close();
    CRACKDOWN_ONLINE_EVENT("[MP16]", "replay result={} applied={} verified={} hash={:016X} elapsed={:.2f}",
        result, AppliedTicks(), checked, cursor ? cursor->hash : 0, began ? OnlineNowSeconds()-began : 0.);
  }
  void Pump(Session& state) {
    if (done || !Online().SignedIn()) return;
    const auto now = OnlineNowSeconds();
    if (!start) {
      if (!main_menu_quit::InMainMenu()) {
        if (now >= state.next) {
          menu_pad.Press(0x5814, 16);
          state.next = now + 1;
        }
        return;
      }
      file.open(Mp16ReplayPath(), std::ios::binary);
      const auto header = ReadRecord(file);
      checkpoint = jip::Checkpoint::Decode(header, {Layout().campaign_version});
      if (checkpoint) start = checkpoint->resume;
      else start = ReplayStart::Decode(header, {Layout().campaign_version});
      const auto length = ReadRecord(file);
      if (!start || (checkpoint ? length.size() != 5 && length.size() != 13 && length.size() != 14 : length.size() != 4))
        return Finish("invalid-header");
      if (checkpoint) {
        if (length[4] > 1) return Finish("invalid-campaign");
        if (length[4]) start->campaign.records.clear();
      }
      limit = LoadBE32(length.data(), 0);
      if (!limit || limit > 18000 || limit % 30) return Finish("invalid-length");
      if (checkpoint && (checkpoint->tick < jip::setup_ticks || checkpoint->tick >= limit || Mp16ExportCheckpoint()))
        return Finish("invalid-checkpoint");
      if (checkpoint) {
        if (auto error = jip::ReadTailData(file, length, *checkpoint, prefix)) return Finish(error);
        parked_preview = std::exchange(checkpoint->parked, {});
        if (!prefix.frames.empty())
          CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint inputs={} hash={:016X}", prefix.frames.size(), prefix.hash);
      }
      state.slot = 1;
    }
    if (!cursor) {
      state.LoadCampaign(start->settings, start->campaign, now);
      if (campaign_error || now-state.launch_time > 90) return Finish("campaign-error");
      WeaponUnlocks weapons{};
      OrbProfile orbs;
      if (hud_frames < 15 || !LoadedSkills(weapons, orbs)) return;
      ConfigureSpawn(start->settings, 1, &start->orbs);
      cursor.emplace(start->settings);
      began = now;
      SetInputSession(cursor->epoch, 1);
      if (checkpoint) {
        std::vector<Car> cars;
        if (parked_preview || checkpoint->tick > jip::setup_ticks) {
          auto sample = jip::PreviewBoundary(file, *checkpoint);
          if (!sample) return Finish("invalid-boundary");
          if (parked_preview) {
            if (!parked_preview->Matches(*sample)) return Finish("invalid-parked");
            std::lock_guard guard(world.mutex);
            world.parked = std::move(parked_preview);
          }
          if (checkpoint->tick > jip::setup_ticks) cars = std::move(sample->cars);
        }
        if (!jip::StageRestore(*checkpoint, std::move(cars))) return Finish("invalid-setup");
        cursor->tick = checkpoint->tick;
        cursor->hash = checkpoint->hash;
      }
    }
    // Sample the applied tick before draining checks. If the game thread
    // finishes the last step during this pump, verify it on the next one.
    const auto applied = AppliedTicks();
    if (world.mismatch) return Finish("mismatch");
    if (campaign_error) return Finish("restore-failed");
    // Capture finishes in StepWorld after the input snapshot is staged.
    if (!exported && Mp16ExportCheckpoint() && applied > Mp16ExportCheckpoint()) {
      if (auto capture = jip::TakeCheckpoint(cursor->epoch, applied)) {
        if (capture->tick == Mp16ExportCheckpoint()) {
          if (!ExportTail(*capture)) return Finish("export-failed");
          exported = true;
          CRACKDOWN_ONLINE_EVENT("[MP16]", "checkpoint exported tick={} limit={} hash={:016X}",
                                 capture->tick, limit, capture->hash);
        }
      }
    }
    {
      std::lock_guard guard(world.mutex);
      while (!world.checks.empty()) {
        const auto check = world.checks.front();
        world.checks.pop_front();
        const auto expected = !checked && checkpoint ? checkpoint->tick : checked + 30;
        if (check.frame != expected) return Finish("missing-check");
        checked = check.frame;
      }
    }
    if (applied > limit) {
      if (checked != limit || world.verified != limit || world.mismatch || file.peek() != EOF)
        return Finish("incomplete");
      if (Mp16ExportCheckpoint() && !exported) return Finish("missing-checkpoint");
      return Finish("matched");
    }
    // Keep the same eight-frame queue bound during setup and playback.
    const auto duration = checkpoint ? jip::SetupDuration(*checkpoint) : 0;
    if (checkpoint && applied < duration) {
      const auto& settings = checkpoint->resume.settings;
      while (setup < duration && setup < applied + 8) {
        Frame f{setup, settings.mask, settings.pvp, settings.bubbles, 0};
        if (setup < prefix.frames.size()) f = prefix.frames[setup];
        if (!QueueInputFrame(f)) return Finish("overflow");
        ++setup;
      }
      if (Mp16FastReplay()) SetReplayReady(setup);
      return;
    }
    const auto ready = checkpoint && applied == duration ? checkpoint->tick : applied;
    while (cursor->tick <= limit && cursor->tick < ready + 8) {
      if (Mp16ExportCheckpoint() && cursor->tick == Mp16ExportCheckpoint()) tail_offset = file.tellg();
      const auto frame = Frame::Decode(cursor->epoch, ReadRecord(file));
      auto packet = ReadRecord(file);
      auto sample = WorldFrame::Decode(1, cursor->epoch, packet);
      if (!frame || !sample || !cursor->Accept(*frame, *sample)) return Finish("invalid-tick");
      if (Mp16ExportCheckpoint() && frame->tick < jip::setup_ticks &&
          !prefix.Append(*frame, start->settings.mask)) return Finish("unsupported-prefix");
      {
        std::lock_guard guard(world.mutex);
        world.incoming.emplace(frame->tick, std::move(*sample));
      }
      if (!(checkpoint ? replay_inputs.Push(*frame, QueueInputFrame) : QueueInputFrame(*frame)))
        return Finish("overflow");
      if (frame->tick == limit && !replay_inputs.Flush(QueueInputFrame)) return Finish("overflow");
      if (Mp16FastReplay()) SetReplayReady(cursor->tick - unsigned(replay_inputs.held.has_value()));
    }
  }
};

void DrawPeers(const online::Party& party, int slot) {
  std::optional<Camera> camera;
  std::optional<Pose> self;
  Poses poses;
  {
    std::lock_guard guard(presence.mutex);
    camera = presence.camera;
    self = presence.local;
    poses = presence.remote;
  }
  if (!camera || !self) return;
  auto* draw = ImGui::GetBackgroundDrawList();
  const auto screen = ImGui::GetIO().DisplaySize;
  // Approximate the gameplay lens. Vehicles and zoom can change the FOV.
  const float focal = screen.y * 1.25f;
  std::array<ImVec2, kSeats> used{};
  int count = 0;
  for (const auto& m : party.members) {
    if (!Bit(m.slot) || m.slot == slot || !poses[m.slot - 1]) continue;
    const auto& peer = *poses[m.slot - 1];
    const auto p = camera->Project(*self, peer);
    if (!p) continue;
    char label[128];
    std::snprintf(label, sizeof(label), "%02d  %s  %.0fm%s", m.slot, m.name.c_str(), p->metres,
                  peer.driving ? "  Drive" : "");
    const auto size = ImGui::CalcTextSize(label);
    float x = screen.x * .5f - p->x * focal;
    float y = screen.y * .5f - p->y * focal - screen.y * .1f;
    if (x < 0 || x > screen.x || y < 0 || y > screen.y) continue;
    x = std::clamp(x, size.x / 2 + 5, std::max(size.x / 2 + 5, screen.x - size.x / 2 - 5));
    for (int i = 0; i < count; ++i)
      if (std::abs(used[i].x - x) < size.x + 12 && std::abs(used[i].y - y) < size.y + 10)
        y = used[i].y - size.y - 10;
    if (y < size.y + 8) continue;
    used[count++] = {x, y};
    x -= size.x / 2;
    draw->AddRectFilled({x - 4, y - size.y - 6}, {x + size.x + 4, y + 1}, IM_COL32(0, 15, 28, 190), 3);
    draw->AddText({x, y - size.y - 4}, IM_COL32(220, 246, 255, 255), label);
    draw->AddRectFilled({x, y - 2}, {x + size.x * peer.health / 100, y}, SlotColor(m.slot));
  }
}

std::optional<CampaignWorld> HostCampaign() {
  const auto path = Mp16CampaignPath();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec) && !ec) return CampaignWorld{};
  const auto size = std::filesystem::file_size(path, ec);
  if (ec || !size || size > kCampaignLimit) return {};
  std::ifstream file(path, std::ios::binary);
  Bytes bytes(size);
  if (!file.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) || file.peek() != EOF) return {};
  return CampaignWorld::Read(bytes, {Layout().campaign_version});
}

void Launch(Session& state, int slots) {
  const auto tag = SessionTag(state.match);
  auto campaign = state.lobby.settings.keys ? std::optional{CampaignWorld{}} : HostCampaign();
  state.unreadable_campaign = !campaign;
  if (!campaign) return;
  // Full rooms may reserve their first vacancy for its original player.
  state.lobby.settings.late_join = !state.lobby.settings.keys && (state.lobby.settings.late_join || Mp16JoinTest()) &&
      jip::LaunchRoster::CanLaunch(slots, state.lobby.settings.mask);
  if (Mp16BubbleTest()) state.lobby.settings.bubbles = 6;
  if (state.lobby.Launch(tag, tag ^ 0x167ac45u, std::move(*campaign))) {
    if (state.lobby.settings.late_join) return;
    online::SessionOptions locked;
    locked.privacy = online::kPrivacyPrivate;
    Online().HostPlayerMatch({}, slots, locked);
  }
}

// One isolated route per local Worker. Use the same directory,
// ready exchange and campaign launch as the interactive panel.
void AutoRoom(Session& state, const std::optional<online::Party>& party, char label) {
  const int seats = Mp16AutoSeats();
  const int vacancies = Mp16MultiJoinTest() ? 2 : int(Mp16JoinTest() && !Mp16ReconnectTest());
  const auto full = (1u << (seats - vacancies)) - 1;
  static bool finished = false;
  static double next = 0;
  if (finished || !Online().SignedIn()) return;
  if (state.lobby.locked() || campaign_controller) {
    finished = true;
    return;
  }
  const double now = OnlineNowSeconds();
  if (now < next) return;
  next = now + 1;
  if (!main_menu_quit::InMainMenu()) {
    menu_pad.Press(0x5814, 16);
    return;
  }
  if (!party) {
    if (label == 'a') {
      online::SessionOptions options;
      options.privacy = online::kPrivacyPublic;
      Online().HostPlayerMatch({}, seats, options);
      next = now + 4;
    } else {
      for (const auto& ad : Online().PlayerMatchResults()) {
        if (ad.name != "Roam-a" || ad.slots != seats) continue;
        Online().JoinPlayerMatch(ad.session);
        next = now + 4;
        return;
      }
      Online().AskPlayerMatchSearch();
    }
    return;
  }
  if (party->slots != seats || state.slot < 1 || state.slot > seats) return;
  if (label == 'a' && Mp16KeysTest()) state.lobby.SelectKeys(true);
  state.lobby.Select(uint8_t(state.slot - 1), true);
  if (label == 'a' && state.slot == 1 && state.lobby.settings.mask == full &&
      state.lobby.ready == full) Launch(state, party->slots);
}

void Panel(Session& state, const std::optional<online::Party>& party) {
  static int capacity = 6;
  auto& online_service = Online();
  if (!online_service.SignedIn()) {
    ImGui::TextUnformatted("Waiting for local sign-in...");
    return;
  }
  if (!party) {
    if (retired_campaign && !main_menu_quit::InMainMenu()) {
      ImGui::TextWrapped("Session ended. Saving is disabled in this world. Return to the main menu to play again.");
      return;
    }
    ImGui::SliderInt("Seats", &capacity, 2, kSeats);
    if (capacity > 4) ImGui::TextColored({1, .75f, .25f, 1}, "Experimental above four players");
    if (ImGui::Button("Host")) {
      online::SessionOptions options;
      options.privacy = online::kPrivacyPublic;
      online_service.HostPlayerMatch({}, capacity, options);
    }
    ImGui::SameLine();
    if (ImGui::Button("Find rooms")) online_service.AskPlayerMatchSearch();
    for (const auto& ad : online_service.PlayerMatchResults()) {
      ImGui::PushID(ad.session.c_str());
      if (ImGui::Button("Join")) online_service.JoinPlayerMatch(ad.session);
      ImGui::SameLine();
      ImGui::Text("%s   %d seats", ad.name.c_str(), ad.slots);
      ImGui::PopID();
    }
    return;
  }
  auto& lobby = state.lobby;
  auto& settings = lobby.settings;
  ImGui::Text("%d / %d players", int(party->members.size()), party->slots);
  const auto snapshot = online_service.snapshot();
  for (const auto& m : party->members) {
    if (!Bit(m.slot)) continue;
    ImGui::PushID(m.slot);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(SlotColor(m.slot)), "%02d  %s%s  Agent %u  %s", m.slot, m.name.c_str(), m.slot == state.slot ? " (you)" : "",
                unsigned(settings.presets[m.slot - 1]) + 1, lobby.ready & Bit(m.slot) ? "Ready" : "Waiting");
    for (const auto& peer : snapshot.peers) {
      if (peer.slot != m.slot) continue;
      ImGui::SameLine();
      ImGui::TextUnformatted(online::MatchTransport::kRelay == peer.transport ? "Relay" :
                             online::MatchTransport::kDirect == peer.transport ? "UDP" : "...");
      if (peer.rtt_ms) {
        ImGui::SameLine();
        ImGui::Text("%d ms", *peer.rtt_ms);
      }
    }
    if (state.engine) {
      ImGui::SameLine();
      const auto& pose = state.feed.players[m.slot - 1];
      if (pose) ImGui::Text("HP %u%% %s %.0f,%.0f", unsigned(pose->health),
                            pose->driving ? "Drive" : "Foot", pose->x, pose->z);
      else ImGui::Text("Actions %u", unsigned(state.buttons[m.slot - 1]));
    }
    if (physical_mask & Bit(m.slot)) {
      ImGui::SameLine();
      std::lock_guard guard(presence.mutex);
      const auto error = presence.peer_error[m.slot - 1];
      if (error) ImGui::Text("%.2f m", *error);
      else ImGui::TextUnformatted("Spawned");
    }
    if (state.slot == 1 && m.slot != 1) {
      ImGui::SameLine(465);
      if (ImGui::SmallButton("Kick")) online_service.KickFromParty(m.player);
    }
    ImGui::PopID();
  }
  if (state.unreadable_campaign || campaign_error)
    ImGui::TextUnformatted(settings.keys ? "Keys load failed. Check the Free-for-All pack and restart the room."
                                        : "Unable to load campaign records. Leave the room and check your save.");
  if (!state.engine && (state.failed || state.receiver.start || state.checkpoint_receiver.tick)) {
    const auto& transfer = state.checkpoint_receiver;
    if (state.failed) ImGui::TextUnformatted("Replay failed. Leave the room to retry.");
    else if (transfer.tick && !transfer.capture)
      ImGui::Text("Receiving checkpoint at tick %u...", transfer.tick);
    else if (transfer.capture && !state.checked)
      ImGui::Text("Restoring checkpoint at tick %u...", transfer.tick);
    else if (transfer.capture)
      ImGui::Text("Catching up from tick %u. Verified through tick %u.", transfer.tick, state.checked);
    else ImGui::Text("Catching up from launch... %u frames verified", state.checked);
  } else if (!lobby.locked() && Bit(state.slot)) {
    if (state.slot == 1 && lobby.KeysAvailable()) {
      bool keys = settings.keys;
      if (ImGui::Checkbox("Keys to the City", &keys)) {
        lobby.SelectKeys(keys);
        state.unreadable_campaign = false;
      }
    }
    if (settings.keys) {
      ImGui::TextWrapped(lobby.KeysAvailable() ? "Keys to the City. No campaign saves or late joins."
                                              : "Keys to the City requires TU6, Free-for-All and Getting Busy.");
    }
    if (state.slot > 1 && !settings.keys && Layout().campaign_version == 6 && party->slots >= 3) {
      if (ImGui::Checkbox("Use host checkpoints (experimental)", &state.checkpoints.enabled)) {
        state.checkpoints.Cancel();
        state.pull_at = 0;
      }
      if (state.checkpoints.enabled)
        ImGui::TextWrapped("Use only with a trusted host. If no checkpoint is available, replay starts from launch when possible.");
      if (state.checkpoints.expired)
        ImGui::TextWrapped(state.checkpoints.enabled ? "Launch history expired. Waiting for a usable checkpoint."
                                                    : "Launch history expired. Enable checkpoints to join this host.");
    }
    int preset = settings.presets[state.slot - 1] + 1;
    bool ready = (lobby.ready & Bit(state.slot)) != 0;
    if (ImGui::SliderInt("Local preset", &preset, 1, 8)) ready = false;
    ImGui::BeginDisabled(settings.keys && !lobby.KeysAvailable());
    ImGui::Checkbox("Ready", &ready);
    ImGui::EndDisabled();
    lobby.Select(uint8_t(preset - 1), ready);
    if (!ready) state.checkpoints.Cancel();
    if (state.slot == 1) {
      const bool full = settings.mask == jip::LaunchRoster::Full(party->slots);
      if (!settings.keys && jip::LaunchRoster::CanLaunch(party->slots, settings.mask)) {
        ImGui::Checkbox(full ? "Allow one reconnect (experimental)" : "Allow late joins (experimental)",
                        &settings.late_join);
        if (settings.late_join) {
          if (jip::CheckpointRoom({Layout().campaign_version}, party->slots, settings.mask, settings.keys))
            ImGui::Checkbox("Offer rolling checkpoints (experimental)", &state.checkpoints.enabled);
          if (state.RollingRoom())
            ImGui::TextWrapped("Room stays public. Host must run briefly in the first five seconds. Stay near the Agency pad. Guests should enable checkpoints before Ready.");
          else
            ImGui::TextWrapped("Room stays public. Stay on foot near the Agency landing pad. Replay expires five minutes after launch.");
          if (full) ImGui::TextWrapped("Only the original player can resume a dropped seat. Rejoin with the same online identity.");
        }
      } else settings.late_join = false;
      ImGui::Checkbox("PvP", &settings.pvp);
      int cap = settings.bubbles;
      if (ImGui::SliderInt("Streaming points", &cap, 1, kSeats)) settings.bubbles = uint8_t(cap);
      ImGui::BeginDisabled(lobby.ready != settings.mask || std::popcount(settings.mask) < 2);
      if (ImGui::Button("Start match")) Launch(state, party->slots);
      ImGui::EndDisabled();
    }
  } else if (state.engine) {
    if (state.history && state.RollingRoom() && !state.closed) {
      if (state.checkpoint_recipient || state.checkpoint_sender.CanOffer(*state.history))
        ImGui::Text("Checkpoint at tick %u   Replay history: %zu / %u", state.checkpoint_sender.tick,
                    state.history->frames.size(), jip::max_ticks);
      else if (state.history->last_vehicle_motion)
        ImGui::TextWrapped(state.history->first_tick ? "Waiting for a parked checkpoint after vehicle movement."
                                                    : "Vehicle movement detected. Using launch replay until a new parked checkpoint.");
      else
        ImGui::TextWrapped("Waiting for a checkpoint. Stand still near the Agency pad with cars parked.");
    }
    if (settings.keys) ImGui::TextUnformatted("Keys    Z menu    I/K up/down    P select    Saves off");
    ImGui::Text("Tick %u   Delay %u   Input hash %08X", state.engine->tick(), unsigned(settings.delay),
                unsigned(state.input_hash));
    ImGui::Text("Game applied %u frames   Source: %s", AppliedTicks(), state.game_input ? "Game actions" : "Keyboard check");
    ImGui::SameLine();
    ImGui::Text("Bubbles %u", world.leaders.load());
    if (auto drift = state.engine->world_drift())
      ImGui::TextColored({1, .4f, .25f, 1}, "World desync at frame %u, slot %d", drift->tick, drift->slot);
    else if (world.mismatch) ImGui::TextColored({1, .4f, .25f, 1}, "World desync at frame %u", world.mismatch.load());
    else if (world.verified) ImGui::Text("Last world checksum match at frame %u", world.verified.load());
    if (preview_status < 0) ImGui::TextUnformatted("Peer spawn unavailable. Check the game log.");
    const auto missing = uint16_t(state.engine->mask() & ~Bit(state.slot) & ~physical_mask.load());
    if (missing) {
      bool ready = true;
      const auto& self = state.feed.players[state.slot - 1];
      for (int i = 0; i < kSeats; ++i) {
        const auto& other = state.feed.players[i];
        if ((missing & Bit(i+1)) && (!self || !other || !SameLaunchArea(*self, *other))) ready = false;
      }
      ImGui::BeginDisabled(!ready);
      if (ImGui::SmallButton("Retry spawn")) preview_slot = missing;
      ImGui::EndDisabled();
    } else ImGui::Text("Physical peers: %d", std::popcount(physical_mask.load()));
    ImGui::SameLine();
    if (state.slot == 1 && !state.tag_requested) ImGui::Checkbox("PvP", &settings.pvp);
    else ImGui::Text("PvP %s", state.engine->PvpEnabled() ? "on" : "off");
    if (state.slot == 1 && !settings.keys) {
      std::lock_guard guard(races.mutex);
      ImGui::BeginDisabled(state.tag_requested);
      auto label = [](unsigned id) {
        if (!id) return std::string("Off");
        return std::format("{} {}", races.courses[id].rooftop ? "Rooftop" : "Road", id);
      };
      if (ImGui::BeginCombo("Race", label(races.requested).c_str())) {
        for (uint8_t id = 0; id < races.courses.size(); ++id) {
          if (id && !races.courses[id].Ready()) continue;
          if (ImGui::Selectable(label(id).c_str(), races.requested == id)) races.requested = id;
        }
        ImGui::EndCombo();
      }
      ImGui::EndDisabled();
      if (state.tag_available) {
        ImGui::BeginDisabled(races.requested != 0);
        ImGui::Checkbox("Rocket Tag", &state.tag_requested);
        ImGui::EndDisabled();
      }
    }
    if (state.overflow) ImGui::TextUnformatted("Input queue full. Guest input stopped. Leave and restart the check.");
    if (auto drift = state.engine->drift()) ImGui::Text("Input mismatch on tick %u, slot %d", drift->tick, drift->slot);
    if (state.engine->host_lost()) ImGui::TextUnformatted("Host disconnected");
  } else {
    if (settings.HasSkills())
      ImGui::TextUnformatted("Confirming agent skills");
    else if (state.slot == 1)
      ImGui::Text(settings.keys ? "Keys loaded: %d / %d" : "Campaign loaded: %d / %d", std::popcount(lobby.loaded), std::popcount(settings.mask));
    else
      ImGui::TextUnformatted(lobby.loaded & Bit(state.slot) ? "Waiting for the other campaigns" : "Loading campaign");
    if (!campaign_controller && state.launch_time && OnlineNowSeconds() - state.launch_time > 8)
      ImGui::TextUnformatted("Select Solo Campaign on the main menu to finish loading.");
  }
  if (state.leaving) return;
  if (leave_save == LeaveSave::Failed) {
    ImGui::TextUnformatted("Save not confirmed. Your latest progress may be lost.");
    if (ImGui::Button("Retry save")) state.SaveAndLeave();
    ImGui::SameLine();
    if (ImGui::Button("Leave without saving")) state.Leave();
  } else if (state.shutdown.active || state.shutdown.requested) {
    if (leave_save == LeaveSave::Complete && state.slot != 1)
      ImGui::TextUnformatted("Agent saved. Waiting for the host to close the room.");
    else ImGui::Text("Saving before shutdown. Waiting for %d guests.", std::popcount(state.shutdown.waiting));
    if (OnlineNowSeconds() - state.leave_started > 20 && ImGui::Button("Leave without all confirmations"))
      state.Leave();
  } else if (leave_save != LeaveSave::Idle) {
    ImGui::TextUnformatted("Saving before leaving...");
  } else if (ImGui::Button("Leave room")) {
    if (state.engine && fixed_step && AppliedTicks()) state.SaveAndLeave();
    else state.Leave();
  }
}
}  // namespace

void DrawLobby() {
  static Session state;
  static bool visible = true;
  if (ImGui::IsKeyPressed(ImGuiKey_F8, false) ||
      (state.engine && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Tab, false)))
    visible = !visible;
  if (!OnlineRunning()) {
    SetInputSession(0);
    state = {};
    return;
  }
  if (Mp16ReplayTest()) {
    static ReplayTest replay;
    replay.Pump(state);
    return;
  }
  auto party = Online().party();
  if (!party) {
    if (state.engine) visible = true;
    SetInputSession(0);
    state = {};
  }
  else {
    const int slot = Online().my_slot();
    if (!Bit(slot)) return;
    if (party->match != state.match || slot != state.slot) {
      SetInputSession(0);
      state = {};
      state.match = party->match;
      state.slot = slot;
      state.checkpoints.enabled = Mp16CheckpointJoinTest();
      state.tag_available = Mp16TagAvailable();
      state.lobby = Lobby(slot, {Layout().campaign_version}, state.tag_available);
    }
    if (state.engine && awaiting_respawn && respawn_ticks) {
      const auto points = AvailableSupplies();
      auto& choice = state.respawn_choice;
      if (choice && !points.Open(choice - 1)) choice = 0;
      if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft))
        choice = points.Cycle(choice, -1);
      if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight))
        choice = points.Cycle(choice, 1);
      const auto size = ImGui::GetIO().DisplaySize;
      ImGui::SetNextWindowPos({size.x * .5f, size.y * .78f}, ImGuiCond_Always, {.5f, .5f});
      ImGui::SetNextWindowBgAlpha(.9f);
      if (ImGui::Begin("##MP16Respawn", nullptr, ImGuiWindowFlags_NoDecoration |
          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::Text("Agent %d   /   Regenerating in %.1f s", slot, respawn_ticks.load() / 30.f);
        if (choice) ImGui::Text("Supply point %u", unsigned(choice));
        else ImGui::TextUnformatted("Starting position");
        if (points.mask) ImGui::TextDisabled("Left / Right   Change destination");
      }
      ImGui::End();
    } else state.respawn_choice = 0;
    state.Pump(*party, OnlineNowSeconds());
    if (state.engine && fixed_step) {
      {
        std::lock_guard guard(races.mutex);
        const auto& board = races.shown;
        if (board.course && races.session == state.lobby.settings.epoch && Bit(slot)) {
          const auto& route = races.courses[board.course];
          ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x - 12.f, 12.f}, ImGuiCond_Always, {1, 0});
          if (ImGui::Begin("##MP16Race", nullptr, ImGuiWindowFlags_NoDecoration |
              ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::Text("%s %u   /   %u checkpoints", route.rooftop ? "Rooftop" : "Road",
                        unsigned(board.course), unsigned(route.Ready() ? route.gates.size() - 1 : 0));
            ImGui::Separator();
            for (int i = 0; i < kSeats && board.order[i]; ++i) {
              const int seat = board.order[i];
              const auto score = board.progress[seat-1];
              ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(SlotColor(seat)), "%2d   Agent %02d   %2d  %s%s",
                  i + 1, seat, score ? score - 1 : 0, score == route.gates.size() ? "Finished " : "", seat == slot ? "(you)" : "");
            }
            const auto step = board.progress[slot-1];
            if (step < route.gates.size()) {
              const auto& g = route.gates[step];
              const auto& p = races.local;
              ImGui::Separator();
              const auto metres = Distance({p.x,p.y,p.z}, g);
              if (step) ImGui::Text("Checkpoint %d   %.0f m", step, metres);
              else ImGui::Text("Start   %.0f m", metres);
              if (p.driving && races.bearing) {
                const float angle = *races.bearing;
                const float size = ImGui::GetTextLineHeight();
                auto center = ImGui::GetCursorScreenPos();
                center.x += size * .5f;
                center.y += size * .5f;
                auto point = [&](float ahead, float right) {
                  const float dx = -std::sin(angle), dy = -std::cos(angle);
                  return ImVec2(center.x + size*(ahead*dx - right*dy),
                                center.y + size*(ahead*dy + right*dx));
                };
                ImGui::GetWindowDrawList()->AddTriangleFilled(
                    point(.49f, 0), point(-.32f, .34f), point(-.32f, -.34f), IM_COL32(125, 230, 255, 255));
                ImGui::Dummy({size, size});
                ImGui::SameLine();
                if (std::abs(angle) < .09f) ImGui::TextUnformatted("Straight ahead");
                else ImGui::Text("%s %.0f deg", angle > 0 ? "Left" : "Right", std::abs(angle)*57.29578f);
              } else {
                ImGui::Text("X %+.0f   Y %+.0f   Z %+.0f", g[0]-p.x, g[1]-p.y, g[2]-p.z);
              }
              if (p.driving == route.rooftop)
                ImGui::TextUnformatted(route.rooftop ? "Leave vehicle" : "Enter vehicle");
            }
          }
          ImGui::End();
        }
      }
      if (auto owner = combat.load().tag) {
        const float anchor = visible ? 1.f : .5f;
        ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * anchor - (visible ? 12.f : 0.f), 12.f},
                                ImGuiCond_Always, {anchor, 0});
        if (ImGui::Begin("##MP16Tag", nullptr, ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings)) {
          ImGui::Text("Rocket Tag   /   Agent %u%s", unsigned(owner), owner == slot ? " (you)" : "");
        }
        ImGui::End();
      }
      const auto tick = AppliedTicks();
      if (tick >= state.boss_until) {
        if (auto id = boss_notices.Next(tick, state.bosses_shown)) {
          state.boss_number = int(*id) + 1;
          state.bosses_shown |= 1u << *id;
          state.boss_until = tick + 120;
          CRACKDOWN_ONLINE_EVENT("[MP16]", "boss notice id={} frame={} slot={}", *id, tick, slot);
        }
      }
      if (tick < state.boss_until) {
        const auto screen = ImGui::GetIO().DisplaySize;
        const float anchor = visible ? 1.f : .5f;
        ImGui::SetNextWindowPos({screen.x * anchor - (visible ? 12.f : 0.f), screen.y * .14f},
                                ImGuiCond_Always, {anchor, 0});
        ImGui::SetNextWindowBgAlpha(.9f);
        if (ImGui::Begin("##MP16Boss", nullptr, ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings))
          ImGui::Text("Agency   /   Gang boss %02d defeated", state.boss_number);
        ImGui::End();
      }
    }
    if (state.engine && !state.leaving) {
      if (((Mp16LeaveTest() && slot == 4) || (Mp16EndRoomTest() && slot == 1)) &&
          AppliedTicks() >= (Mp16BossPairTest() ? 600u : 420u) && !state.leave_started)
        state.SaveAndLeave();
      auto status = leave_save.load();
      if (state.shutdown.CanLeave(slot, status == LeaveSave::Complete)) state.Leave();
      else if ((status == LeaveSave::Requested || status == LeaveSave::Writing || status == LeaveSave::Serialized) &&
               OnlineNowSeconds() - state.leave_started > 20) {
        if (leave_save.compare_exchange_strong(status, LeaveSave::Failed)) visible = true;
      }
    }
    if (state.engine && !visible && !orb_map::PauseMapVisible()) DrawPeers(*party, slot);
  }
  if (const auto label = Mp16AutoRoom()) AutoRoom(state, party, label);
  if (!visible) {
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false)) menu_pad.Press(0x5814, 16);
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) menu_pad.Press(0x5800, 4096);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) menu_pad.Press(0x5801, 8192);
    if (ImGui::IsKeyPressed(ImGuiKey_G, false)) menu_pad.Press(0x5804, 512);
    if (keys_active) {
      if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) menu_pad.Press(0x5815, 32);
      if (ImGui::IsKeyPressed(ImGuiKey_I, false)) menu_pad.Press(0x5810, 1);
      if (ImGui::IsKeyPressed(ImGuiKey_K, false)) menu_pad.Press(0x5811, 2);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_P, false)) menu_pad.Press(0x5803, 32768);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, false)) menu_pad.Press(0x5810, 1);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, false)) menu_pad.Press(0x5811, 2);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) menu_pad.Press(0x5812, 4);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) menu_pad.Press(0x5813, 8);
    uint32_t motion = 0;
    if (ImGui::IsKeyDown(ImGuiKey_W)) motion |= MenuPad::Forward;
    if (ImGui::IsKeyDown(ImGuiKey_S)) motion |= MenuPad::Reverse;
    if (ImGui::IsKeyDown(ImGuiKey_A)) motion |= MenuPad::Left;
    if (ImGui::IsKeyDown(ImGuiKey_D)) motion |= MenuPad::Right;
    if (ImGui::IsKeyDown(ImGuiKey_E)) motion |= MenuPad::Accelerate;
    if (ImGui::IsKeyDown(ImGuiKey_Q)) motion |= MenuPad::Brake;
    if (ImGui::IsKeyDown(ImGuiKey_J)) motion |= MenuPad::PanLeft;
    if (ImGui::IsKeyDown(ImGuiKey_L)) motion |= MenuPad::PanRight;
    if (ImGui::IsKeyDown(ImGuiKey_I)) motion |= MenuPad::TiltUp;
    if (ImGui::IsKeyDown(ImGuiKey_K)) motion |= MenuPad::TiltDown;
    if (motion) menu_pad.Move(motion, 80);
    return;
  }
  ImGui::SetNextWindowPos({12, 12}, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({520, 350}, ImGuiCond_FirstUseEver);
  if (ImGui::Begin("MP16  /  Network test  [F8]", &visible)) {
    ImGui::TextWrapped("Experimental. World state can diverge.");
    ImGui::Separator();
    Panel(state, party);
    ImGui::Separator();
    ImGui::TextUnformatted("Local pad");
    auto button = [](const char* label, uint16_t key, uint16_t bits) {
      ImGui::SameLine();
      if (ImGui::SmallButton(label)) menu_pad.Press(key, bits);
    };
    button("Start", 0x5814, 16);
    button("A", 0x5800, 4096);
    button("B", 0x5801, 8192);
    button("Up", 0x5810, 1);
    button("Down", 0x5811, 2);
    button("Left", 0x5812, 4);
    button("Right", 0x5813, 8);
    button("Y", 0x5803, 32768);
    button(keys_active ? "Keys" : "Map", 0x5815, 32);
    if (ImGui::SmallButton("Run 2s")) menu_pad.Move(MenuPad::Forward, 2000);
    ImGui::SameLine();
    if (ImGui::SmallButton("Drive 2s")) menu_pad.Move(MenuPad::Accelerate, 2000);
    ImGui::SameLine();
    if (ImGui::SmallButton("Strafe L")) menu_pad.Move(MenuPad::Left, 750);
    ImGui::SameLine();
    if (ImGui::SmallButton("Strafe R")) menu_pad.Move(MenuPad::Right, 750);
    ImGui::SameLine();
    if (ImGui::SmallButton("Pan L")) menu_pad.Move(MenuPad::PanLeft, 450);
    ImGui::SameLine();
    if (ImGui::SmallButton("Pan R")) menu_pad.Move(MenuPad::PanRight, 450);
    ImGui::SameLine();
    if (ImGui::SmallButton("Stop")) menu_pad.Move(0, 0);
    ImGui::SameLine();
    if (ImGui::SmallButton("LT 5s")) menu_pad.Move(MenuPad::Brake, 5000);
    ImGui::SameLine();
    if (ImGui::SmallButton("Drive L")) menu_pad.Move(MenuPad::Accelerate | MenuPad::Left, 750);
    ImGui::SameLine();
    if (ImGui::SmallButton("Drive R")) menu_pad.Move(MenuPad::Accelerate | MenuPad::Right, 750);
    if (state.slot == 1 && state.engine && physical_mask.load()) {
      if (ImGui::SmallButton("Test car impact")) world.test = 1;
      ImGui::SameLine();
      if (ImGui::SmallButton("Test car explosion")) world.test = 2;
      ImGui::SameLine();
      if (ImGui::SmallButton("Stage traffic")) world.test = 3;
    }
  }
  ImGui::End();
}
}  // namespace crackdown::mp16
