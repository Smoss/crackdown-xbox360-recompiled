"""Require continuous, exact world comparisons over a shared live MP16 run."""
import argparse
import math
import subprocess
import sys
import struct
from datetime import datetime
from pathlib import Path
import re


def read(path, end, seats, returning=None, first_frame=30):
    replaced = False
    samples = {}
    slot = start = None
    spawns = {}
    with path.open(encoding="utf8", errors="replace") as stream:
        for line in stream:
            if "GUEST_FAULT" in line or "crackdown crash report" in line or ("TU6 desync" in line or "World desync" in line) or re.search(r"\btype=8\b.*desync", line, re.I):
                raise ValueError(f"{path}: {line.strip()}")
            if "[MP16]" not in line:
                continue
            if entry := re.search(r"preview registered slot=(\d+) tracker=\w+ frame=(\d+)", line):
                seat, tick = map(int, entry.groups())
                if seat in spawns and seat == returning and not replaced and spawns[seat] == 13 + seat:
                    replaced = True
                elif seat in spawns or seat < 2 or seat > 16:
                    raise ValueError(f"{path}: unexpected character creation for seat {seat}")
                spawns[seat] = tick
            if handoff := re.search(r"join live seat=(\d+) tick=", line):
                if slot != 1 or not start:
                    raise ValueError(f"{path}: unexpected replay owner")
                slot = int(handoff[1])
            if "clock slot=" in line:
                fields = dict(re.findall(r"(\w+)=(\d+)", line))
                frame = int(fields["frame"])
                if not frame:
                    if start:
                        raise ValueError(f"{path}: multiple sessions")
                    slot = int(fields["slot"])
                    start = datetime.fromisoformat(line[:23])
                if int(fields["elapsed"]) != frame or int(fields["input"]) != frame:
                    raise ValueError(f"{path}: guest clock disagreement at {frame}")
            if "checksum slot=" not in line:
                continue
            fields = dict(re.findall(r"(\w+)=(\S+)", line))
            frame = int(fields["frame"])
            if int(fields["slot"]) != slot or frame in samples or frame <= 0 or frame % 30:
                raise ValueError(f"{path}: invalid slot or duplicate/invalid frame {frame}")
            count = int(fields["counted"])
            if count < seats or int(fields["missing"]):
                raise ValueError(f"{path}: incomplete object set at frame {frame}")
            samples[frame] = fields["native"], count, int(fields["bits"], 16)
    if returning and not replaced:
        raise ValueError(f"{path}: missing original spawn or replacement for seat {returning}")
    if not start:
        raise ValueError(f"{path}: no startup clock")
    if samples and min(samples) < first_frame:
        raise ValueError(f"{path}: unexpected sample before checkpoint")
    for frame in range(first_frame, end + 1, 30):
        if frame not in samples:
            raise ValueError(f"{path}: missing comparison at frame {frame}")
    return slot, start, samples, spawns


def stage_a(path, end):
    """Collect action evidence within the checked interval on this machine."""
    events = []
    drove = set()
    exited = set()
    first = {}
    moved = set()
    for line in path.read_text(encoding="utf8", errors="replace").splitlines():
        if "[MP16]" in line:
            if ("TU6 desync" in line or "World desync" in line) or "type=8 " in line:
                raise ValueError(f"{path}: {line}")
            if entry := re.search(r"combat tick=(\d+) pvp=(true|false)", line):
                events.append(("pvp", *entry.groups()))
            if entry := re.search(r"damage from=(\d+) to=(\d+) amount=(\S+) blocked=(true|false)", line):
                events.append(("damage", *entry.groups()))
            if entry := re.search(r"ring respawn slot=(\d+) frame=(\d+) state=1", line):
                events.append(("respawn", *entry.groups()))
            if entry := re.search(r"slot=(\d+) applied=\d+ error=\S+ driving=(true/true|false/false)", line):
                seat, state = entry.groups()
                if state == "true/true":
                    drove.add(seat)
                elif seat in drove:
                    exited.add(seat)
            if "checksum slot=" in line and f" frame={end} " in line:
                break
        if "[WORLD]" in line:
            if entry := re.search(r"explosion=(\d+) type=(\d+) xyz=(\S+) frame=(\d+)", line):
                events.append(("blast", *entry.groups()))
            if entry := re.search(r"host=(\d+) xyz=(\S+) speed=(\S+)", line):
                car, xyz, speed = entry.groups()
                position = tuple(map(float, xyz.split(",")))
                if math.dist(first.setdefault(car, position), position) > 1 and float(speed) > 1:
                    moved.add(car)
    if not any(e[0] == "blast" for e in events):
        raise ValueError(f"{path}: no explosion")
    if not any(e[0] == "damage" and e[-1] == "false" for e in events):
        raise ValueError(f"{path}: no player damage")
    if not any(e[0] == "respawn" for e in events):
        raise ValueError(f"{path}: no synchronized regeneration")
    if not moved:
        raise ValueError(f"{path}: no moving vehicle")
    return events, exited, moved


def check_departure(paths, runs, drop, earliest, stop=None, duration=10):
    """Require all survivors to release the same seat and agree for another 10s."""
    departures = set()
    survivors = {}
    for path, (slot, _, samples, _) in zip(paths, runs):
        if slot == drop:
            continue
        log = path.read_text(encoding="utf8", errors="replace")
        records = re.findall(rf"departure slot={drop} frame=(\d+) detached=true tracking=false bound=false", log)
        releases = re.findall(rf"controller released slot={drop} frame=(\d+)", log)
        if len(records) != 1 or records != releases:
            raise ValueError(f"{path}: incomplete removal of slot {drop}")
        tick = int(records[0])
        if tick < earliest:
            raise ValueError(f"{path}: slot {drop} left before the requested interval")
        departures.add(tick)
        survivors[slot] = samples
        observed = {int(peer) for peer, frame in re.findall(r"slot=(\d+) applied=(\d+) error=", log)
                    if int(frame) >= tick + 150 and (stop is None or int(frame) < stop)}
        if observed != {run[0] for run in runs} - {slot, drop}:
            raise ValueError(f"{path}: survivor roster mismatch after frame {tick}")
    if len(departures) != 1 or len(survivors) != len(runs) - 1:
        raise ValueError("no common departure frame")
    tick = departures.pop()
    for frame in range(30, ((tick + 29) // 30 + duration) * 30 + 1, 30):
        if frame not in survivors[1] or any(s.get(frame) != survivors[1][frame] for s in survivors.values()):
            raise ValueError(f"incomplete or divergent survivor checksums at {frame}")
    print(f"Slot {drop} released on frame {tick}, {len(survivors)} survivors matched through {frame}.")
    return frame


def check_traffic(paths, runs, end, spawn_budget):
    """Use on the on-foot split route. Occupied cars can override equal packet shares."""
    capped = None
    pressure = 0
    for path, run in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        if spawn_budget:
            rows = []
            for entry in re.findall(r"traffic cap tick=(\d+) slot=(\d+) leaders=(\d+) active=(\d+) budget=(\d+) requested=(\d+) allowed=(\d+)", log):
                t, s, leaders, active, budget, wanted, allowed = map(int, entry)
                if t > end:
                    continue
                seats = [i for i in range(1,17) if leaders & (1 << (i-1))]
                if budget != spawn_budget or len(seats) < 2 or s not in seats:
                    raise ValueError(f"{path}: invalid spawn leader {entry}")
                share, extra = divmod(budget, len(seats))
                if allowed >= wanted or allowed != max(0, share + (seats.index(s) < extra) - active):
                    raise ValueError(f"{path}: wrong spawn allocation {entry}")
                rows.append(entry)
            if not rows or (capped is not None and rows != capped):
                raise ValueError(f"{path}: absent or inconsistent spawn limits")
            capped = rows
        if run[0] != 1:
            continue
        seen = set()
        for tick, mask, count, rest in re.findall(r"traffic frame=(\d+) leaders=(\d+) selected=(\d+)((?: \d+=\d+/\d+)+)", log):
            t, mask, count = int(tick), int(mask), int(count)
            if not 30 <= t <= end:
                continue
            regions = [(int(s),int(sent),int(have)) for s,sent,have in re.findall(r"(\d+)=(\d+)/(\d+)",rest)]
            if t in seen or sum(1 << (s-1) for s,_,_ in regions) != mask:
                raise ValueError(f"{path}: invalid leader set at {t}")
            seen.add(t)
            total = sum(have for _,_,have in regions)
            if count != min(total,12) or sum(sent for _,sent,_ in regions) != count:
                raise ValueError(f"{path}: incorrect packet size at {t}")
            largest = max(sent for _,sent,_ in regions)
            if any(sent > have or (sent < have and sent+1 < largest) for _,sent,have in regions):
                raise ValueError(f"{path}: uneven allocations at {t}: {regions}")
            if total > count and sum(have > 0 for _,_,have in regions) > 1:
                pressure += 1
        if seen != set(range(30,end+1,30)) or not pressure:
            raise ValueError(f"{path}: missing traffic samples or no contention")
    print(f"Shared packet capacity across districts under pressure on {pressure} samples.")
    if capped:
        print(f"All games matched {len(capped)} ambient spawn limits.")


def check_bubbles(paths, end, quota):
    """Check active trackers every second and memory samples every ten ticks."""
    reference = None
    peaks = {}
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        moves = re.findall(r"stream move slot=(\d+) frame=(\d+) xyz=(\S+)", log)
        if reference is not None and reference != moves:
            raise ValueError(f"{path}: inconsistent destinations")
        reference = moves
        split = [(s, (s-1)*150) for s in range(2, 7)]
        if [(int(s), int(t)) for s,t,_ in moves] != split + [(s, 1050) for s in range(2, 7)]:
            raise ValueError(f"{path}: missing split or regroup")
        enabled = {int(t): int(mask) for t, mask, active in re.findall(
            r"stream check frame=(\d+) leaders=(\d+) enabled=(\d+) updated=true", log) if mask == active}
        seen = set()
        for sample in re.findall(r"memory frame=(\d+) leaders=(\d+) title=(\d+) budget=(\d+) virtual=(\d+) physical=(\d+) clamps=(\d+)", log):
            t, mask, title, budget, virt, phys, clamps = map(int, sample)
            if t < 30 or t > end:
                continue
            n = min(6, t//150 + 1) if t < 1050 else 1
            if mask != (1 << n)-1 or (t%30 == 0 and enabled.get(t) != mask):
                raise ValueError(f"{path}: expected {n} active trackers at {t}, got mask {mask}")
            if t in seen or not virt or not phys or (budget and title > budget) or clamps:
                raise ValueError(f"{path}: invalid memory or grid sample {sample}")
            seen.add(t)
            row = peaks.setdefault(n, [0]*4)
            for i, size in enumerate((title, virt, phys, virt+phys)):
                row[i] = max(row[i], size)
        # A tracker can be enabled while the native district passes
        # continue to visit only two seats. Require rotation through all six.
        coverage = [0]*4
        districts = re.findall(r"district frame=(\d+) prepare=(\d+) traffic=(\d+) population=(\d+) crowd=(\d+)", log)
        for t, *masks in districts:
            if 750 < int(t) <= 1050:
                for i, value in enumerate(masks):
                    coverage[i] |= int(value)
        if coverage != [63, 63, 63, 62]:
            raise ValueError(f"{path}: incomplete district passes {coverage}")
        if quota:
            decisions = re.findall(r"crowd quota frame=(\d+) balanced=(\w+)", log)
            if decisions != [(str(t), "true") for t in range(750, 1050, 30)]:
                raise ValueError(f"{path}: incomplete or incorrect crowd quota decisions: {decisions}")
        if seen != set(range(30,end+1,10)):
            raise ValueError(f"{path}: incomplete memory sampling")
    for n, row in sorted(peaks.items()):
        print(f"Active trackers {n}, sampled peaks in MiB (title, virtual, physical, combined):",
              *(round(size/1048576, 2) for size in row))


def check_ordered_objects(source, comparison, first, end, host, slots, label="restore"):
    """Guest sums can hide cancelling differences. Compare each contribution."""
    def samples(log):
        result = {}
        for tick, row in re.findall(r"\[MP16\] objects frame=(\d+) ([^\r\n]*)", log):
            frame = int(tick)
            if frame < first or frame > end:
                continue
            if frame in result or frame % 30:
                raise ValueError(f"invalid or repeated object sample at {frame}")
            entries = row.split()
            if not all(re.fullmatch(r"[0-9A-F]{8}=[0-9A-F]{16}", item) for item in entries):
                raise ValueError(f"malformed object sample at {frame}")
            result[frame] = entries
        return result

    expected, actual = samples(source), samples(comparison)
    seats = sorted(slots)
    total = 0
    for frame in range(first, end + 1, 30):
        native, count, _ = host[frame]
        if native != "false":
            raise ValueError("object comparison requires the ordered MP16 agent and vehicle samples")
        before, after = expected.get(frame, []), actual.get(frame, [])
        if len(before) != count or len(after) != count:
            raise ValueError(f"frame {frame} expected {count} objects, reference has {len(before)}, {label} has {len(after)}")
        changed = [i for i in range(count) if before[i] != after[i]]
        if changed:
            agents = [seats[i] for i in changed if i < len(seats)]
            cars = [i - len(seats) + 1 for i in changed if i >= len(seats)]
            raise ValueError(f"{label} differs at frame {frame} for seats {agents} and vehicles "
                             f"{cars} (one-based in host ID order)")
        total += count
    print(f"Matched {total} individual object checks from frame {first} through {end}.")


def check_checkpoints(log, through, mask, live):
    captures = re.findall(r"checkpoint capture tick=(\d+) mask=(\d+) bytes=(\d+) supplies=(\d+) valid=(\w+) hash=([0-9A-F]{16})", log)
    expected = [150, *range(900, through + 1, 900)]
    seen = []
    for tick, roster, size, supplies, valid, _ in captures:
        frame = int(tick)
        if frame > through:
            if live:
                raise ValueError(f"checkpoint after admission at frame {frame}")
            continue
        if (int(roster) != mask or size != "682" or not int(supplies) or valid != "true" or
                frame % 30 or (seen and seen[-1] >= frame)):
            raise ValueError(f"incorrect campaign checkpoint at tick {frame}")
        seen.append(frame)
    if not set(expected).issubset(seen):
        raise ValueError(f"missing scheduled campaign checkpoints, found {seen}, expected {expected}")
    if live:
        kept = [int(t) for t in re.findall(r"checkpoint tick=(\d+) retained=true", log) if int(t) <= through]
        if kept != seen:
            raise ValueError(f"host retained {kept}, expected {seen}")
    print(f"Verified campaign checkpoint captures at {seen}.")


def checkpoint_timing(log, first, admission, seat):
    """Measure the live catch-up interval independently of game startup."""
    def stamp(marker):
        times = [datetime.fromisoformat(line[:23]) for line in log.splitlines() if marker in line]
        if len(times) != 1:
            raise ValueError(f"expected one timestamp for {marker}")
        return times[0]

    start = stamp(f"join checkpoint seat={seat} tick={first} ")
    restored = stamp(f"checkpoint restored tick={first} ")
    live = stamp(f"join live seat={seat} tick={admission} ")
    if not start <= restored < live:
        raise ValueError("checkpoint setup and handoff timestamps are out of order")
    setup = (restored - start).total_seconds()
    tail = (live - restored).total_seconds()
    frames = admission - first
    print(f"Checkpoint setup took {setup:.2f}s. Replayed {frames} ticks in {tail:.2f}s "
          f"({frames / tail / 30:.1f}x real time including handoff).")


def check_fast_output(log, tick):
    events = re.findall(r"replay output restored tick=(\d+) skipped_draws=(\d+) muted_frames=(\d+)", log)
    if len(events) != 1 or int(events[0][0]) != tick or min(map(int, events[0][1:])) <= 0:
        raise ValueError(f"expected one accelerated replay ending at {tick} with suppressed video and audio")
    print(f"Replay skipped {events[0][1]} draws and muted {events[0][2]} mixer frames through tick {tick}.")


def check_parked_wake(source, comparison, first, end, offered_to=None):
    """Require an actual parked-to-moving transition during checkpoint catch-up."""
    wakes = re.findall(r"\[MP16\] checkpoint wake car=(\d+) frame=(\d+)", comparison)
    if not wakes or len(wakes) != len(set(wakes)):
        raise ValueError("missing or repeated parked car activation")

    if offered_to is not None:
        offers = re.findall(
            rf"join checkpoint offer seat={offered_to} tick={first} bytes=\d+ motion=(\d+)", source)
        if len(offers) != 1 or not min(int(t) for _, t in wakes) < int(offers[0]) <= end:
            raise ValueError("expected a parked checkpoint offered after the first vehicle wake")
        print(f"Host offered checkpoint {first} after vehicle motion at {offers[0]}.")

    def cars(log):
        result = {}
        for tick, car, position, speed in re.findall(
                r"\[WORLD\] local=\d+ tick=(\d+) host=(\d+) xyz=(\S+) speed=(\S+)", log):
            tick = int(tick)
            if first <= tick <= end and tick % 30 == 0:
                if (tick, car) in result:
                    raise ValueError(f"duplicate car {car} at {tick}")
                result[tick, car] = position, float(speed)
        return result

    host, restored = cars(source), cars(comparison)
    for car, tick in wakes:
        tick = int(tick)
        before = tick // 30 * 30
        after = before + 30
        if not first <= before < after <= end:
            raise ValueError(f"activation outside verified interval at {tick}")
        for key in ((before, car), (after, car)):
            if key not in host or restored.get(key) != host[key]:
                raise ValueError(f"missing or different sample for car {car} at {key[0]}")
        if host[before, car][1] != 0 or not host[after, car][1] > 0:
            raise ValueError(f"expected car {car} to start moving after {tick}")
        print(f"Car {car} woke at {tick} and matched host position and speed at {after}.")


def check_driver_join(logs, admission, end, checkpoint=None, driver=3):
    """Compare the car attached to the selected seat on every machine."""
    reference = None
    approach = None
    for slot, log in logs.items():
        rows = {}
        for frame, car, xyz, speed, wreck in re.findall(
                rf"\[MP16\] join driver frame=(\d+) seat={driver} car=(\d+) xyz=(\S+) speed=(\S+) wreck=(\w+)", log):
            frame = int(frame)
            if frame > end:
                continue
            position = tuple(map(float, xyz.split(",")))
            if (frame in rows or frame % 30 or not int(car) or wreck != "false" or len(position) != 3
                    or not all(map(math.isfinite, position)) or not 0 <= float(speed) <= 1000):
                raise ValueError(f"slot {slot}: invalid occupied car at {frame}")
            rows[frame] = int(car), position, float(speed)
        if not rows or (not checkpoint and min(rows) > 600) or set(rows) != set(range(min(rows), end + 1, 30)):
            raise ValueError(f"slot {slot}: missing seated driver samples")
        if checkpoint:
            moves = re.findall(rf"stream move slot={driver} frame=(\d+) xyz=(\S+)", log)
            # A later capture may be ineligible. Time the first occupied
            # sample from the scripted approach, independent of export age.
            if (len(moves) != 1 or int(moves[0][0]) not in (1050, 10950) or
                    not checkpoint < int(moves[0][0]) or min(rows) != int(moves[0][0]) + 90 or
                    (approach is not None and moves[0] != approach)):
                raise ValueError(f"slot {slot}: missing or inconsistent approach for driver {driver}")
            approach = moves[0]
        if len({row[0] for row in rows.values()}) != 1:
            raise ValueError(f"slot {slot}: driver changed cars")
        if reference is not None and rows != reference:
            raise ValueError(f"slot {slot}: occupied vehicle or trajectory differs")
        if slot != driver:
            reports = [(float(error), driving, local, remote) for tick, error, driving, local, remote in
                       re.findall(rf"slot={driver} applied=(\d+) error=(\S+)m driving=(\S+) hp=(\d+)/(\d+)", log)
                       if admission <= int(tick) <= end]
            if not reports or any(not 0 <= error <= .01 or driving != "true/true" or
                                  local != remote or not int(local) for error, driving, local, remote in reports):
                raise ValueError(f"slot {slot}: missing or inconsistent live driver reports")
        reference = rows
    if checkpoint:
        offers = re.findall(rf"join checkpoint offer seat=4 tick={checkpoint} bytes=\d+ motion=(\d+)", logs[1])
        if (checkpoint >= min(reference) or len(offers) != 1 or
                not min(reference) < int(offers[0]) < admission):
            raise ValueError("expected an on-foot checkpoint offered during driving")
        sample = int(offers[0]) // 30 * 30
        if not any(reference[t][2] > 1 for t in range(sample - 60, sample + 1, 30) if t in reference):
            raise ValueError("driver stationary before the checkpoint offer")
    for start, stop in ((admission - 300, admission), (admission, admission + 300)):
        samples = [reference[t] for t in sorted(reference) if start <= t < stop]
        if (len(samples) != 10 or sum(speed > 1 for _, _, speed in samples) < 3 or
                max(math.dist(samples[0][1], point) for _, point, _ in samples) < 5):
            raise ValueError(f"insufficient driving between {start} and {stop}")
    print(f"Seat {driver} drove car {samples[0][0]} through admission at {admission}. "
          f"All four machines matched {len(reference)} occupied vehicle samples.")
    return samples[0][0]


def check_docks_join(logs, host, admission, end, restored=None):
    """Require traffic and respawn on every timeline covering the split."""
    source = logs[1]
    ready = source.find("checkpoint ready tick=900 ")
    split = source.find("stream move slot=2 frame=1050 ")
    fallback = source.find("join checkpoint fallback tick=")
    if not 0 <= ready < split:
        raise ValueError("missing parked checkpoint before the docks split")
    early = restored == 900
    if early:
        motion = re.findall(r"checkpoint idle gap tick=900 motion=(\d+)", source)
        if (len(motion) != 1 or int(motion[0]) <= 1050 or fallback >= 0 or
                source.find("join checkpoint offer seat=4 tick=900 ") <= split):
            raise ValueError("expected the pre-traffic checkpoint after vehicle motion")
    elif restored:
        if source.find(f"checkpoint ready tick={restored} ") <= split:
            raise ValueError("missing fresh checkpoint after the docks split")
    elif fallback <= split or "join checkpoint offer" in source or "join checkpoint seat=" in logs[4]:
        raise ValueError("expected launch replay after traffic invalidated the parked checkpoint")
    reference = None
    for seat, log in logs.items():
        if restored and not early and seat == 4:
            if "stream move slot=2 frame=1050 " in log:
                raise ValueError("checkpoint receiver repeated the earlier docks split")
            continue
        if (log.count("stream move slot=2 frame=1050 ") != 1 or
                "sector slot=2 frame=1200 flags=03 display=2 members=2 " not in log):
            raise ValueError(f"slot {seat}: missing docks district split")
        cars = {}
        for car, xyz, speed in re.findall(r"\[WORLD\] local=\d+ tick=1200 host=(\d+) xyz=(\S+) speed=(\S+)", log):
            x, y, z = map(float, xyz.split(","))
            if 2600 < x < 2900 and -300 < z < -100 and float(speed) > 1:
                if car in cars:
                    raise ValueError(f"slot {seat}: duplicate traffic ID {car}")
                cars[car] = xyz, speed
        respawns = re.findall(r"ring respawn slot=2 frame=(\d+) state=1\b", log)
        active = re.findall(r"respawn active seat=2 tick=(\d+) age=\d+ state=0\b", log)
        if (len(cars) < 2 or len(respawns) != 1 or len(active) != 1 or
                not 1200 < int(respawns[0]) < int(active[0]) < (admission if early else restored or admission)):
            raise ValueError(f"slot {seat}: incomplete traffic or regeneration before admission")
        if reference is None:
            reference = cars, respawns, active
        elif reference != (cars, respawns, active):
            raise ValueError(f"slot {seat}: differing traffic or respawn")
        if seat != 1 and not restored:
            boundary = (admission - 1) // 30 * 30
            check_ordered_objects(source, log, 30, boundary, host, {1, 2, 3}, f"slot {seat}")
            check_ordered_objects(source, log, boundary + 30, end, host, set(logs), f"slot {seat}")
    print(f"Matched {len(cars)} moving docks vehicles at 1200 and seat two's respawn at {respawns[0]}.")


def check_supply_blasts(logs, start, end):
    """Include local requests that host dispatch can otherwise hide."""
    def events(log):
        entries = re.findall(r"\[WORLD\] (supply blast tick=(\d+) [^\r\n]+)", log)
        if len(entries) >= 8192:
            raise ValueError("supply blast log reached its limit")
        return [event for event, tick in entries if start <= int(tick) < end]

    reference = events(logs[1])
    for slot, log in logs.items():
        if slot == 1:
            continue
        actual = events(log)
        if actual != reference:
            index = next((i for i, (a, b) in enumerate(zip(reference, actual)) if a != b),
                         min(len(reference), len(actual)))
            expected = reference[index] if index < len(reference) else "none"
            found = actual[index] if index < len(actual) else "none"
            raise ValueError(f"slot {slot}: blast #{index + 1} differs, host {expected}, guest {found}")
    if reference:
        requests = sum("kind=request " in event for event in reference)
        print(f"Matched {requests} local explosion requests and {len(reference) - requests} host dispatches on all seats.")


def check_supply_join(logs, admission, end, checkpoint, staggered):
    """Compare the actual supply spawn and every owner's location."""
    check_supply_blasts(logs, checkpoint or 0, end)
    agreed = None
    for slot, log in logs.items():
        records = re.findall(rf"join supply slot=4 frame={admission} point=(\d+) mask=(\d+) xyz=(\S+)", log)
        if len(records) != 1 or (agreed and records[0] != agreed):
            raise ValueError(f"slot {slot}: absent or divergent supply spawn")
        agreed = records[0]
        index, mask, xyz = agreed
        point = tuple(map(float, xyz.split(",")))
        if (not 1 <= int(index) <= 40 or not int(mask) & (1 << (int(index)-1)) or
                len(point) != 3 or not all(map(math.isfinite, point))):
            raise ValueError(f"slot {slot}: invalid or locked supply point")
        if slot != 4 or not checkpoint or checkpoint < 600:
            moves = [(int(s), int(t)) for s, t in re.findall(r"stream move slot=(\d+) frame=(\d+) ", log)]
            expected = [(3, 300), (2, 450), (1, 600)] if staggered else [(i, 600) for i in (1, 2, 3)]
            if (not re.search(rf"supply unlock slot=1 bank=\d point={index} mask={mask}\b", log) or
                    moves != expected):
                raise ValueError(f"slot {slot}: missing shared unlock or relocation")
            if staggered:
                for tick, leader, members in ((450, 4, 4), (600, 2, 6), (750, 1, 7)):
                    if not re.search(rf"sector slot=3 frame={tick} flags=\w+ display={leader} members={members} ", log):
                        raise ValueError(f"slot {slot}: wrong rooftop tracker group at {tick}")
        samples = {int(t): tuple(map(float, pos.split(","))) for t, pos in
                   re.findall(rf"stream owner={slot} frame=(\d+) xyz=(\S+) visible=1 ", log)}
        if slot != 4:
            before = [t for t in samples if admission - 150 <= t < admission]
            if (150 not in samples or math.dist(samples[150], point) < 350 or not before or
                    not 1.25 <= math.dist(samples[max(before)], point) <= 6):
                raise ValueError(f"slot {slot}: expected owner near remote supply before join")
        else:
            arrived = [t for t in samples if admission <= t < admission + 160]
            if not arrived or not math.dist(samples[min(arrived)], point) < .25:
                raise ValueError("late agent did not materialize at the selected supply point")
            walked = [p for t, p in samples.items() if admission + 160 <= t <= end]
            if (not walked or not all(abs(p[1]-point[1]) < 1 for p in walked)
                    or not math.hypot(walked[-1][0]-point[0], walked[-1][2]-point[2]) > 1):
                raise ValueError("expected the late agent to walk on the rooftop")
    print(f"All four machines placed seat four at unlocked supply point {index} at {xyz}.")


def check_occupied_pad(paths, third, fourth):
    offsets = set()
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        placements = re.findall(r"join placement slot=(\d+) frame=(\d+) offset=(-?\d+),(-?\d+) mm", log)
        if (len(placements) != 2 or placements[0] != ("3", str(third), "0", "0") or
                placements[1][:2] != ("4", str(fourth)) or "join placement unavailable" in log):
            raise ValueError(f"{path}: missing or inconsistent pad placements")
        delta = tuple(map(int, placements[1][2:]))
        offsets.add(delta)
        if abs(math.hypot(*delta) - 3500) > 1:
            raise ValueError(f"{path}: fourth seat did not use the launch ring")
        samples = {}
        for slot, tick, xyz in re.findall(
                r"sector slot=([34]) frame=(\d+) flags=\w+ display=1 members=15 xyz=(\S+)", log):
            if fourth <= int(tick) < fourth + 160:
                samples.setdefault(int(tick), {})[slot] = tuple(map(float, xyz.split(",")))
        if not any(len(row) == 2 and all(abs(row["4"][j] - row["3"][j] - mm / 1000) < .2
                                         for j, mm in zip((0, 2), delta)) for row in samples.values()):
            raise ValueError(f"{path}: no shared tracker sample at the selected offset before moving")
    if len(offsets) != 1:
        raise ValueError("divergent spawn choices on occupied pad")
    print(f"All four games placed seat four at {offsets.pop()} mm from seat three.")


def check_join(paths, runs, late, end, returning=False, successive=False, driver_mask=0, fourth=None):
    """Match the live grant, physical spawn and new agent movement in every game."""
    if len(paths) not in (4, 6) or not 2 <= late <= len(paths) or (not returning and not successive and late != len(paths)):
        raise ValueError("expected a four- or six-seat join or reconnect test")
    mask = (1 << (late if successive else len(paths))) - 1
    launch = (1 << (len(paths)-2)) - 1 if successive else mask if returning else mask//2
    boundary = positions = owner = loading = memberships = None
    for path, (slot, _, _, spawns) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        tick = spawns.get(late, 0)
        if tick < 150 or end < tick + 300 or "join failed" in log:
            raise ValueError(f"{path}: missing admission or less than ten seconds of live play")
        grants = re.findall(rf"join scheduled local={slot} seat={late} tick=(\d+)", log)
        hashes = re.findall(rf"join boundary local={slot} tick={tick} mask={mask} hash=([0-9A-F]{{16}})", log)
        if successive and late == len(paths):
            pools = re.findall(r"costume pool stock=\d+ presets=\d+ slots=(\d+)", log)
            skins = re.findall(rf"skin seat={slot} tick=(\d+) ready=true mesh=([0-9A-F]+)/([0-9A-F]+) alpha=255/255", log)
            if not pools or int(pools[-1]) < late:
                raise ValueError(f"{path}: too few costume slots for successive arrivals")
            if not any(tick + 150 <= int(t) <= end and int(a, 16) and int(b, 16) for t,a,b in skins):
                raise ValueError(f"{path}: local model missing after the final arrival")
        replayed = successive and slot > late
        if replayed:
            hashes = re.findall(rf"replay admission local={slot} seat={late} tick={tick} mask={mask} hash=([0-9A-F]{{16}})", log)
        if grants != ([] if replayed else [str(tick)]) or len(hashes) != 1 or boundary not in (None, (tick, hashes[0])):
            raise ValueError(f"{path}: inconsistent admission tick or hash")
        boundary = tick, hashes[0]
        # Drivers' forward-looking trackers can cross the district
        # boundary. Compare the full membership timeline and require
        # all four trackers to cover the late agent together as well.
        visible = [(int(t), int(m), tuple(map(float, xyz.split(",")))) for t, m, xyz in
                   re.findall(rf"sector slot={late} frame=(\d+) flags=\w+ display=1 members=(\d+) xyz=(\S+)", log)
                   if tick <= int(t) <= end]
        if driver_mask:
            timeline = [(t, m) for t, m, _ in visible]
            if (mask not in {m for _, m in timeline} or any((m ^ mask) & ~driver_mask for _, m in timeline)
                    or (memberships is not None and timeline != memberships)):
                raise ValueError(f"{path}: inconsistent driver sector coverage")
            memberships = timeline
        points = {t: xyz for t, m, xyz in visible
                  if driver_mask or m == (15 if fourth and t >= fourth else mask)}
        if fourth:
            before = [xyz for t, xyz in points.items() if t < fourth]
            after = [xyz for t, xyz in points.items() if t >= fourth + 160]
            if (len(before) < 2 or not after or max(math.dist(before[0], p) for p in before) > .2
                    or math.dist(before[-1], after[-1]) < 1):
                raise ValueError(f"{path}: expected seat three to wait on the pad and then move")
        # A sample just after spawn can precede the streamed model. Require
        # agreement on that state too, and still require visible movement.
        pending = {int(t): (members, xyz) for t, members, xyz in
                   re.findall(rf"sector slot={late} frame=(\d+) flags=\w+ display=0 members=(\d+) xyz=(\S+)", log)
                   if tick <= int(t) <= end}
        if (loading is not None and pending != loading) or any(t >= tick + 30 for t in pending):
            raise ValueError(f"{path}: inconsistent or prolonged model loading")
        loading = pending
        if slot == late:
            verified = (tick-1)//30*30
            if (f"join replay seat={late} mask={launch}" not in log or
                    f"join live seat={late} tick={tick} verified={verified} hash={hashes[0]}" not in log or
                    not re.search(rf"local view slot={late} camera=(\w+) expected=\1\b", log)):
                raise ValueError(f"{path}: incomplete replay or camera handoff")
            # Compare tracker samples with trackers. The character pose
            # can advance before its streaming tracker catches up.
            owner = {int(t): tuple(map(float, xyz.split(","))) for t, xyz in
                     re.findall(rf"stream owner={late} frame=(\d+) xyz=(\S+) visible=1", log)
                     if tick <= int(t) <= end and int(t) not in pending}
            if positions is not None and points != positions:
                raise ValueError(f"{path}: owner tracker differs from remote trackers")
            positions = points
            continue
        observations = [(int(t), float(error)) for t,error in
                        re.findall(rf"slot={late} applied=(\d+) error=([0-9.]+)m", log) if int(t) <= end and (not returning or int(t) >= tick)]
        if not replayed and (not observations or not tick <= observations[0][0] <= tick + 30 or
                             any(error > .01 for _, error in observations)):
            raise ValueError(f"{path}: missing or incorrect frame-matched positions {observations}")
        if positions is not None and positions != points:
            raise ValueError(f"{path}: late agent positions differ")
        positions = points
    if not owner or not positions or owner.keys() != positions.keys():
        raise ValueError("missing owner or remote observations")
    if math.dist(owner[min(owner)], owner[max(owner)]) < 1:
        raise ValueError("late owner did not move")
    if len(positions) < 2 or math.dist(positions[min(positions)], positions[max(positions)]) < 1:
        raise ValueError("no shared late agent movement")
    print(f"Seat {late} joined at {boundary[0]} with hash {boundary[1]} and moved on every machine.")
    return boundary[0]


def check_reconnect_animation(paths, seat, tick):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        samples = [(int(t), int(age), bound, int(clip)) for t, age, bound, clip in re.findall(
            rf"reconnect animation seat={seat} frame=(\d+) age=(\d+) bound=(\w+) clip=(\d+)", log)]
        if ([(t, age, bound) for t, age, bound, _ in samples] !=
                [(tick + age, age, "true") for age in (150, 180, 300)] or
                any(clip in (0, 0xffffffff) for *_, clip in samples)):
            raise ValueError(f"{path}: missing animation or detached render object")
        idle, moving, stopped = (clip for *_, clip in samples)
        if moving in (idle, stopped) or (reference is not None and samples != reference):
            raise ValueError(f"{path}: frozen or divergent reconnect animation")
        reference = samples
    print(f"Seat {seat} animation matched before, during and after movement ({idle}, {moving}, {stopped}).")


def check_reconnect_run(paths, runs, seat, tick):
    """Require the initial local pad hold to move the same agent on all peers."""
    reference = None
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        # The three logged action indices are 3, 44 and 60. Only the
        # first receives forward stick travel on the retail input bank.
        count, forward = (70, "127,0,0") if save_version(log) == 4 else (78, "127,127,127")
        if f"guest input pool initialized actions={count} " not in log:
            raise ValueError(f"{path}: unexpected guest action count")
        samples = [(int(t), int(age), pad, tuple(map(float, xyz.split(","))))
                   for t, age, pad, xyz in re.findall(
                       rf"reconnect movement seat={seat} frame=(\d+) age=(\d+) forward=(\S+) xyz=(\S+)", log)]
        if ([(t, age) for t, age, _, _ in samples] != [(tick+a, a) for a in range(150, 301, 5)] or
                any(len(xyz) != 3 or not all(map(math.isfinite, xyz)) for _, _, _, xyz in samples)):
            raise ValueError(f"{path}: missing or invalid reconnect samples")
        if reference is not None and samples != reference:
            raise ValueError(f"{path}: reconnect actions or positions differ")
        reference = samples
        if slot == seat:
            captured = [(int(t)-tick, int(missing), pad) for t, missing, pad in re.findall(
                rf"reconnect capture seat={seat} frame=(\d+) missing=(\d+) forward=(\S+)", log)]
            if any(mask for _, mask, _ in captured) or not any(
                    165 <= age <= 180 and pad == forward for age, _, pad in captured):
                raise ValueError(f"{path}: forward input missing at the returning controller")
    held = [age for _, age, pad, _ in reference if pad == forward]
    if len(held) < 6 or held[0] < 160 or held[-1] > 220:
        raise ValueError("returning seat did not receive the initial forward input")
    # Falling onto the pad alone must not count as a successful run.
    distance = math.dist(reference[0][-1][::2], reference[-1][-1][::2])
    if distance < 1:
        raise ValueError("returning agent did not move during the first run")
    print(f"Seat {seat} moved {distance:.2f} m on the first run. All peers matched {len(reference)} samples.")


def check_reconnect(paths, runs, original, before, end):
    """Require one original guest log plus the surviving and restarted processes."""
    seat, started, samples, spawns = before
    if spawns != {s: 13+s for s in range(2, len(paths)+1)} or not samples:
        raise ValueError("original guest did not start with the full roster")
    tick = check_join(paths, runs, seat, end, returning=True)
    removed = room = None
    for path, (slot, _, _, _) in zip([original, *paths], [before, *runs]):
        log = path.read_text(encoding="utf8", errors="replace")
        ids = re.findall(rf"party joined slot={slot} diag=(\w+)", log)
        if len(ids) != 1 or room not in (None, ids[0]):
            raise ValueError(f"{path}: different room or seat")
        room = ids[0]
        if path == original:
            continue
        # Closing the replacement after the measured interval can generate
        # another departure. Check both teardown events through the requested end.
        drops = [int(t) for t in re.findall(
            rf"departure slot={seat} frame=(\d+) detached=true tracking=false bound=false", log) if int(t) <= end]
        released = [int(t) for t in re.findall(rf"controller released slot={seat} frame=(\d+)", log) if int(t) <= end]
        if len(drops) != 1 or released != drops or removed not in (None, drops[0]):
            raise ValueError(f"{path}: missing or inconsistent controller removal")
        removed = drops[0]
    host = next(run for run in runs if run[0] == 1)
    if abs((started-host[1]).total_seconds()) > 10 or not 0 < removed-max(samples) <= 60 or removed >= tick:
        raise ValueError("invalid departure window or original launch time")
    for frame in range(30, max(samples)+1, 30):
        if frame not in samples or samples[frame] != host[2].get(frame):
            raise ValueError(f"departed guest differed at frame {frame}")
    print(f"Original seat {seat} matched through {max(samples)}, detached at {removed} and returned at {tick}.")
    return tick, removed


def check_departures(paths, runs, drops, end, duration):
    """Require each consecutive exit to leave ten seconds of verified play."""
    active = {run[0]: (path, run) for path, run in zip(paths, runs)}
    host = active[1][0].read_text(encoding="utf8", errors="replace")
    exits = {int(s): int(t) for s, t in re.findall(r"departure slot=(\d+) frame=(\d+)", host)}
    for i, drop in enumerate(drops):
        if drop == 1 or drop not in active or drop not in exits or len(active) < 3:
            raise ValueError(f"invalid or missing departure for slot {drop}")
        stop = exits.get(drops[i + 1]) if i + 1 < len(drops) else None
        paths, runs = zip(*active.values())
        end = check_departure(paths, runs, drop, end, stop, duration if stop is None else 10)
        del active[drop]


def check_targeting(paths, slots, end):
    """Verify a player lock before and after a synchronized PvP disable."""
    common = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        switches = [(int(t), state == "true") for t, state in
                    re.findall(r"combat tick=(\d+) pvp=(true|false)", log) if int(t) <= end]
        locks = [(int(t), int(a), int(b), blocked == "true") for t, a, b, blocked in
                 re.findall(r"\block tick=(\d+) from=(\d+) to=(\d+) blocked=(true|false)", log)]
        aim = [(int(t), int(a), int(c, 16), int(v, 16)) for t, a, c, v in
               re.findall(r"aim tick=(\d+) from=(\d+) candidate=(\w+) locked=(\w+)", log)]
        verified = set()
        for tick, source, target in re.findall(r"unlock tick=(\d+) from=(\d+) to=(\d+) cleared=true", log):
            off, src, dst = map(int, (tick, source, target))
            if src == dst or not {src, dst} <= slots or (off, False) not in switches:
                continue
            index = switches.index((off, False))
            if not index or not switches[index - 1][1]:
                continue
            on = switches[index - 1][0]
            before = {c for t, a, c, v in aim if a == src and c and c == v and max(on, off - 30) <= t < off}
            after = {c for t, a, c, v in aim if a == src and c and not v and off < t <= min(end, off + 30)}
            events = [(t, blocked) for t, a, b, blocked in locks if a == src and b == dst and t <= end]
            if before & after and any(on <= t < off and not b for t, b in events) and any(
                    off < t <= off + 60 and b for t, b in events):
                verified.add((off, src, dst))
        if not verified or (common is not None and common != verified):
            raise ValueError(f"{path}: missing or different held player lock across PvP disable")
        common = verified
    print(f"All games released and blocked the held lock (tick, attacker, target) {sorted(common)}.")


def check_mixed_routes(paths, runs):
    """Check both ends of the star at gameplay start. This cannot prove WAN traversal."""
    routes = {}
    for path, (slot, *_) in zip(paths, runs):
        links = {}
        with path.open(encoding="utf8", errors="replace") as stream:
            for line in stream:
                if "[MP16] clock slot=" in line:
                    break
                if match := re.search(r"\[NETPLAY\] peer routed slot=(\d+) transport=(\w+)", line):
                    links[int(match[1])] = match[2]
                if match := re.search(r"\[NETPLAY\] peer unrouted slot=(\d+)", line):
                    links.pop(int(match[1]), None)
        routes[slot] = links
    host = routes.pop(1)
    if host.keys() != routes.keys() or set(host.values()) != {"direct", "relay"}:
        raise ValueError(f"expected direct and relayed guests on the host, got {host}")
    for guest, links in routes.items():
        if links != {1: host[guest]}:
            raise ValueError(f"guest {guest} routes {links} disagree with the host")
    print(f"Both ends agreed on startup routes {host}.")


def check_water_entry(paths):
    """Follow the same vehicle down through sea level, including any pre-correction error."""
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        records = re.findall(
            r"tick=(\d+) host=(\d+) xyz=(\S+) speed=(\S+) hp=(\S+) wreck=(\w+) before=(\S+) after=(\S+)", log)
        # Retail traffic reaches sea level further west on the same docks road.
        dock_x = 2838 if save_version(log) == 4 else 2849
        cars = {car for tick, car, xyz, *_ in records if tick == "690"
                and abs(float(xyz.split(",")[0]) - dock_x) < 2 and abs(float(xyz.split(",")[2]) + 222) < 2}
        if len(cars) != 1:
            raise ValueError(f"{path}: expected one vehicle at the docks water entry")
        trace = [row for row in records if row[1] in cars and 685 <= int(row[0]) <= 697]
        if [int(row[0]) for row in trace] != list(range(685, 698)):
            raise ValueError(f"{path}: incomplete water entry trace")
        if not (float(trace[0][2].split(",")[1]) > 0 > float(trace[-1][2].split(",")[1])
                and float(trace[0][3]) > float(trace[-1][3])):
            raise ValueError(f"{path}: vehicle did not enter the water and slow down")
        if (reference is not None and trace != reference) or any(
                float(value) != 0 for row in trace for value in row[-2:]):
            raise ValueError(f"{path}: vehicle diverged on water entry")
        reference = trace
    print("Vehicle positions and speeds matched at log precision for frames 685 through 697.")


def check_drive_motion(paths):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        wrecked = re.findall(r"tick=900 host=(\d+) .*hp=0\.00 wreck=true", log)
        if len(wrecked) != 1:
            raise ValueError(f"{path}: expected one wreck at frame 900")
        trace = [(int(tick), tuple(map(float, xyz.split(","))), float(speed))
                 for tick, xyz, speed in re.findall(
                     rf"tick=(\d+) host={wrecked[0]} xyz=(\S+) speed=(\S+) .*wreck=false", log)
                 if 690 <= int(tick) < 900]
        if len(trace) < 3 or not any(speed > 5 and math.dist(xyz, trace[0][1]) > 1
                                     for _, xyz, speed in trace):
            raise ValueError(f"{path}: no driven motion before the wreck")
        if reference is not None and reference != (wrecked[0], trace):
            raise ValueError(f"{path}: driven vehicle or trajectory differs")
        reference = wrecked[0], trace
    print(f"All peers matched car {wrecked[0]} over {len(trace)} samples before the wreck.")


def check_driver(paths, end):
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        if (re.findall(r"driver wreck slot=3 frame=(\d+)", log) != ["900"]
                or not re.search(r"tick=900 host=\d+ .*hp=0\.00 wreck=true", log)
                or re.findall(r"ring respawn slot=3 frame=(\d+)", log) != ["990"]):
            raise ValueError(f"{path}: missing wreck or mistimed driver respawn")
        if "clock slot=3 " in log:
            continue
        states = re.findall(r"slot=3 applied=(\d+) error=0\.00m driving=(\w+/\w+) hp=(\d+/\d+)", log)
        if not any(990 < int(t) <= end and drive == "false/false" and hp == "100/100"
                   for t, drive, hp in states):
            raise ValueError(f"{path}: no healthy on-foot Agent after the wreck")
    print("All games wrecked slot 3's car at 900 and respawned the driver at 990.")


def check_docks_vehicles(paths):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        arrivals = {}
        for tick, car, x, z in re.findall(
                r"tick=(\d+) host=(\d+) xyz=([^,]+),[^,]+,(\S+) speed=", log):
            if 300 <= int(tick) < 1200 and math.hypot(float(x) - 2733, float(z) + 201) < 200:
                arrivals.setdefault(int(car), int(tick))
        if not arrivals:
            raise ValueError(f"{path}: no vehicles within 200 metres of the docks")
        if reference is not None and arrivals != reference:
            raise ValueError(f"{path}: vehicle IDs or arrival ticks differ at the docks")
        reference = arrivals
    print(f"All games matched {len(reference)} vehicle arrivals at the docks.")


def check_encounter(paths, docks, provoke=False, swap=False):
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        moves = re.findall(r"guard approach slot=(\d+) frame=(\d+) xyz=(\S+)", log)
        if moves != [(str(docks), "480", "2732,20,-187")]:
            raise ValueError(f"{path}: missing or incorrect guard approach")
        loader = 2 if swap else docks
        if not re.search(rf"city population frame=450 slot={loader} complete=true nearby=[1-9]\d*", log):
            raise ValueError(f"{path}: no NPCs before the approach")
        hits = re.findall(rf"damage from=0 to={docks} amount=\S+ blocked=false type=9 npc=true frame=(\d+)", log)
        if not provoke and "guard fire input" in log:
            raise ValueError(f"{path}: unexpected scripted fire in unprovoked encounter")
        if provoke:
            owner = re.search(r"clock slot=(\d+) frame=0 ", log)
            triggers = re.findall(r"guard fire input slot=(\d+) frame=(\d+)", log)
            if not owner or triggers != ([(str(docks), "720")] if int(owner[1]) == docks else []):
                raise ValueError(f"{path}: incorrect guard encounter fire input")
            if any(int(tick) <= 720 for tick in hits):
                raise ValueError(f"{path}: guards already hit slot {docks} before the fire input")
        if not any(480 < int(tick) < 1200 for tick in hits):
            raise ValueError(f"{path}: missing type 9 NPC hit on slot {docks} after the approach")
    print(f"All games saw NPC damage on slot {docks} after approaching the guards.")


def check_npc_hits(paths, docks, stop=1200):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        hits = [(int(frame), int(kind), float(amount)) for amount, kind, frame in re.findall(
            rf"damage from=0 to={docks} amount=(\S+) blocked=false type=(\d+) npc=true frame=(\d+)", log)
                if 300 <= int(frame) < stop]
        if not hits or any(not math.isfinite(amount) or amount <= 0 for _, _, amount in hits):
            raise ValueError(f"{path}: missing or invalid NPC hits on slot {docks}")
        if reference is not None and hits != reference:
            raise ValueError(f"{path}: NPC damage timeline differs for slot {docks}")
        reference = hits
    print(f"All games observed {len(reference)} NPC hits on slot {docks} starting at frame {reference[0][0]}.")


def route_slots(docks):
    return [docks if s == 2 else 2 if s == docks else s for s in (2, 3, 4)]


def route_masks(docks):
    order = route_slots(docks)
    return (1, 1 | (1 << (docks - 1)), 15 ^ (1 << (order[2] - 1)), 15, 1)


def check_streaming(paths, end, street=False, tunnel=False, docks=2, tag=False, swap=False):
    regroup = 1260 if tag else 1200
    """Require the guest's enabled tracker mask, not just the host's requested cap."""
    reference = combat = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        moves = re.findall(r"stream move slot=(\d+) frame=(\d+) xyz=(\S+)", log)
        order = route_slots(docks)
        expected = list(zip(order, (300, 600, 900))) + [(s, regroup) for s in (2, 3, 4)]
        withdrawals = re.findall(r"guard withdrawal slot=(\d+) frame=(\d+) xyz=(\S+)", log)
        if swap:
            expected[0] = (2, 300)
            garage = [xyz for s, t, xyz in moves if s == "2" and t == "1200"]
            approaches = re.findall(r"guard approach slot=(\d+) frame=(\d+) xyz=(\S+)", log)
            if len(garage) != 1 or withdrawals != [("2", "480", garage[0])] or approaches != [
                (str(docks), "480", "2732,20,-187")
            ]:
                raise ValueError(f"{path}: incomplete docks player swap")
        elif withdrawals:
            raise ValueError(f"{path}: unexpected docks player swap")
        if tunnel:
            expected = [(3, t) for t in (*range(300, 901, 60), 1200)]
            if "clock slot=3 " in log:
                dismissed = re.findall(r"dossier dismissed frame=(\d+)", log)
                if len(dismissed) != 1 or not 300 < int(dismissed[0]) < 1200:
                    raise ValueError(f"{path}: missing or repeated tunnel dossier")
            samples = re.findall(r"sector slot=3 frame=(450|750|1050) .*? xyz=[^,]+,([^,]+),", log)
            if [t for t, _ in samples] != ["450", "750", "1050"] or any(
                not -36 < float(y) < -10 for _, y in samples
            ):
                raise ValueError(f"{path}: missing tunnel samples or Agent above road {samples}")
        if [(int(s), int(t)) for s, t, _ in moves] != expected:
            raise ValueError(f"{path}: incomplete scripted moves")
        if reference is not None and reference != moves:
            raise ValueError(f"{path}: different scripted destinations")
        reference = moves
        # Both render buffers must still have a mesh and nonzero opacity
        # five seconds after separation. Camera flags alone missed this.
        if "skin seat=" in log:
            snapshots = re.findall(
                r"skin seat=(\d+) tick=1050 ready=(\w+) mesh=(\w+)/(\w+) alpha=(\d+)/(\d+)", log)
            if len(snapshots) != 1:
                raise ValueError(f"{path}: missing or repeated settled character sample")
            seat, ready, first, second, a, b = snapshots[0]
            if ready != "true" or not all((int(first, 16), int(second, 16), int(a), int(b))):
                raise ValueError(f"{path}: invisible character in slot {seat} at frame 1050")
        respawn = None
        if street:
            hits = re.findall(rf"damage from=0 to={docks} amount=(\S+) blocked=false type=(\d+)", log)
            returns = re.findall(rf"ring respawn slot={docks} frame=(\d+)", log)
            if not hits or len(returns) != 1 or not 300 < int(returns[0]) < regroup:
                raise ValueError(f"{path}: missing docks damage or respawn")
            respawn = int(returns[0])
            if combat is not None and combat != (hits, respawn):
                raise ValueError(f"{path}: different docks damage or respawn frame")
            combat = hits, respawn
        # Tracker indices follow allocation order. Check disjoint sector
        # membership after the sweep without assuming a seat-to-bit mapping.
        if "sector slot=" in log:
            sectors = re.findall(r"sector slot=(\d+) frame=(\d+) flags=(\w+) display=(\d+) members=(\d+)", log)
            for frame, isolated in ((450, 2), (750, 3), (1050, 4), (1350, 1)):
                if street and abs(frame - respawn) < 90:
                    continue  # The respawn transition may still be loading.
                away = {2} if swap and frame < 480 else set(order[:isolated - 1])
                if tunnel:
                    away = {3} if frame < 1200 else set()
                if street and frame > respawn:
                    away.discard(docks)
                active = set()
                observed = set()
                for seat, tick, flags, display, members in sectors:
                    if int(tick) != frame or int(seat) == 1:
                        continue
                    slot, mask = int(seat), int(display)
                    if slot in observed or int(flags, 16) & 3 != 3 or not mask or mask & (mask - 1):
                        raise ValueError(f"{path}: invalid display for slot {slot} at {frame}")
                    observed.add(slot)
                    if slot in away and (mask == 1 or int(members) != mask or mask in active):
                        raise ValueError(f"{path}: overlapping isolated sectors at {frame}")
                    if slot not in away and (mask != 1 or int(members).bit_count() != 4 - len(away)):
                        raise ValueError(f"{path}: unexpected garage membership at {frame}")
                    active.add(mask)
                if observed != {2, 3, 4}:
                    raise ValueError(f"{path}: incomplete sector coverage at {frame}")
        checks = re.findall(r"stream check frame=(\d+) leaders=(\d+) enabled=(\d+) updated=(\w+)", log)
        seen = set()
        for tick, leaders, enabled, updated in checks:
            frame = int(tick)
            if frame < 30 or frame > end:
                continue
            masks = (1, 5, 5, 5, 1) if tunnel else route_masks(2 if swap and frame < 480 else docks)
            mask = masks[4 if frame >= regroup else min(frame // 300, 3)]
            if street and frame > respawn:
                mask &= ~(1 << (docks - 1))
            if frame in seen or int(leaders) != mask or int(enabled) != mask or updated != "true":
                raise ValueError(f"{path}: unexpected trackers at {frame}: {leaders}/{enabled}/{updated}")
            seen.add(frame)
        if seen != set(range(30, end + 1, 30)):
            raise ValueError(f"{path}: incomplete streaming checks")
    if tunnel:
        print("All four games tracked slot 3 through Door 1 and back to the garage.")
    elif street:
        print(f"All four games matched docks damage, respawn at {combat[1]} and tracker transitions.")
    else:
        print("All four games enabled 1, 2, 3, 4 and then 1 streaming trackers.")


def check_districts(paths, end, docks, swap=False):
    # The district counters summarize the interval that ended at this tick.
    # The position change at 480 first contributes to the 510 sample.
    def occupied(tick):
        return 2 if swap and tick <= 480 else docks

    reference = None
    crowd_reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        rows = [tuple(map(int, row)) for row in re.findall(
            r"district frame=(\d+) prepare=(\d+) traffic=(\d+) population=(\d+)", log)
                if 30 <= int(row[0]) <= end]
        if [row[0] for row in rows] != list(range(30, end + 1, 30)):
            raise ValueError(f"{path}: missing or duplicate district counters")
        visited = [0, 0, 0]
        split = [0, 0, 0]
        leaders = dict((int(t), int(mask)) for t, mask in re.findall(
            r"stream check frame=(\d+) leaders=(\d+)", log))
        crowd = [(int(t), int(mask)) for t, mask in re.findall(
            r"district frame=(\d+) .*? crowd=(\d+)", log) if 30 <= int(t) <= end]
        if crowd_reference is not None and crowd != crowd_reference:
            raise ValueError(f"{path}: different crowd controller selections")
        crowd_reference = crowd
        if crowd:
            if [t for t, _ in crowd] != [row[0] for row in rows]:
                raise ValueError(f"{path}: incomplete crowd controller samples")
            coverage = 0
            for tick, mask in crowd:
                if 360 <= tick <= 540 and mask != 1 << (occupied(tick) - 1):
                    raise ValueError(f"{path}: wrong crowd controller at {tick}")
                if 960 <= tick <= 1170:
                    coverage |= mask
                if tick >= 1350 and mask:
                    raise ValueError(f"{path}: crowd controller still active after regroup")
            if coverage != (leaders[1050] & ~1):
                raise ValueError(f"{path}: crowd mask {coverage} missed a split region")
        for i, row in enumerate(rows):
            frame, prepare, traffic, population = row
            if reference is not None and reference[i] != row:
                raise ValueError(f"{path}: district masks differ at {frame}")
            # Both passes prepare candidates, but they run at different
            # intervals and can straddle the 31-tick rotation differently.
            if prepare != (traffic | population) or not (traffic & population & 1) or prepare > 15:
                raise ValueError(f"{path}: inconsistent district passes at {frame}: {row}")
            if 360 <= frame <= 540 and prepare != route_masks(occupied(frame))[1]:
                raise ValueError(f"{path}: district did not follow slot {occupied(frame)} at {frame}")
            if 360 <= frame <= 1170:
                for j, mask in enumerate(row[1:]):
                    visited[j] |= mask
                    if frame >= 960:
                        split[j] |= mask
        if visited != [15, 15, 15]:
            raise ValueError(f"{path}: district passes missed players during split, mask={visited}")
        # A player respawning at the garage rejoins the host's region.
        if split != [leaders[1050]] * 3:
            raise ValueError(f"{path}: district coverage {split} differs from active leaders at 1050")
        reference = rows
    print("All district passes visited all four players during the split.")
    if crowd_reference:
        print("All games published the same remote regions to the crowd manager.")


def check_regions(paths, end, street, docks):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        rows = [tuple(map(int, row)) for row in re.findall(
            r"regions frame=(\d+) pedestrian=(\d+) character=(\d+) vehicle=(\d+) "
            r"entity=(\d+) center=(\d+) owner=(\d+) selected=(\d+)", log)
                if 30 <= int(row[0]) <= end]
        if [row[0] for row in rows] != list(range(30, end + 1, 30)):
            raise ValueError(f"{path}: missing or duplicate region counters")
        expected = dict(zip((270, 540, 660, 1050, 1350), route_masks(docks)))
        if street and end >= 1050:
            # Each sample includes the previous 30 ticks. A late death
            # still contributes its district until the next full interval.
            respawn = re.search(rf"ring respawn slot={docks} frame=(\d+)", log)
            alive = {int(f): int(mask) for f, mask in re.findall(
                r"ai probe frame=(1020|1050) alive=(\d+)", log)}
            if not respawn or len(alive) != 2:
                raise ValueError(f"{path}: missing docks respawn or health probe")
            dock_bit = 1 << (docks - 1)
            for tick in (1050, 1080):
                at_docks = int(respawn[1]) > tick - 30 and alive[tick - 30] & dock_bit
                expected[tick] = 15 if at_docks else 15 & ~dock_bit
        for index, row in enumerate(rows):
            frame, _, characters, vehicles, entities, _, _, selected = row
            if reference is not None and reference[index] != row:
                raise ValueError(f"{path}: region counters differ at {frame}: {row} vs {reference[index]}")
            if not min(characters, vehicles, entities) or not 0 < selected <= 15:
                raise ValueError(f"{path}: inactive city distance checks at {frame}")
            if frame in expected and selected != expected[frame]:
                raise ValueError(f"{path}: selected regions {selected} at {frame}, expected {expected[frame]}")
        reference = rows
    totals = [sum(row[i] for row in reference) for i in range(1, 7)]
    print("City queries per game:", dict(zip(
        ("pedestrian", "character", "vehicle", "entity", "center", "owner"), totals)))


def check_supply(paths, runs, end):
    expected = None
    for path, (seat, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        starts = re.findall(r"supply start count=(\d+) mask=(\d+)", log)
        unlocks = re.findall(r"supply unlock slot=(\d+) bank=1 point=(\d+) mask=(\d+)", log)
        choices = re.findall(r"supply selected slot=(\d+) frame=(\d+) point=(\d+) xyz=(\S+)", log)
        if len(starts) != 1 or int(starts[0][0]) < 2:
            raise ValueError(f"{path}: missing supply manager")
        mask = int(starts[0][1])
        if unlocks != [("3", "1", str(mask | 1)), ("4", "2", str(mask | 3))]:
            raise ValueError(f"{path}: missing shared supply unlocks")
        if sorted((s, p) for s, _, p, _ in choices) != [("3", "1"), ("4", "2")] or \
                len({frame for _, frame, _, _ in choices}) != 1 or \
                len({xyz for *_, xyz in choices}) != 2:
            raise ValueError(f"{path}: missing simultaneous independent respawns")
        x, _, z = map(float, next(target for s, _, _, target in choices if s == "3").split(","))
        traffic = {}
        for tick, car, px, pz, speed in re.findall(
                r"tick=(\d+) host=(\d+) xyz=([^,]+),[^,]+,(\S+) speed=(\S+)", log):
            if 390 <= int(tick) <= 450 and float(speed) > 1 and math.hypot(float(px)-x, float(pz)-z) < 150:
                traffic.setdefault(car, tick)
        if len(traffic) < 2:
            raise ValueError(f"{path}: expected two moving cars at the first supply point")
        regions = {int(t): row for t, row in re.findall(r"regions frame=(\d+) (.*)", log)
                   if 390 <= int(t) <= end}
        if set(regions) != set(range(390, end + 1, 30)):
            raise ValueError(f"{path}: incomplete population samples after respawn")
        observed = starts, unlocks, choices, traffic, regions
        if expected and expected != observed:
            raise ValueError(f"{path}: supply events, traffic or population differ between peers")
        expected = observed
        if "ai probe frame=330 alive=3 " not in log or "ai probe frame=450 alive=15 " not in log:
            raise ValueError(f"{path}: expected only agents 3 and 4 down and back")
        for owner, _, _, target in choices:
            if int(owner) != seat:
                continue
            pos = re.search(rf"stream owner={seat} frame=450 xyz=(\S+) visible=1 ", log)
            if not pos or not math.dist(list(map(float, pos[1].split(","))),
                                        list(map(float, target.split(",")))) < 1:
                raise ValueError(f"{path}: agent {seat} missed selected point")
    print("All four peers shared both unlocks and agreed on two independent respawns.")


def check_campaign(paths, runs):
    world = None
    changed = False
    reference = None
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        announcements = re.findall(r"host campaign slot=(\d+) bytes=(\d+)", log)
        loads = re.findall(r"campaign load local=(\d+) world=(\d+) combined=(\d+)", log)
        if len(loads) != 1 or "campaign member unavailable" in log:
            raise ValueError(f"{path}: missing or failed campaign load")
        local, size, combined = map(int, loads[0])
        if announcements != [(str(slot), str(size))] or size > 714:
            raise ValueError(f"{path}: inconsistent campaign announcement")
        if world is not None and world != size:
            raise ValueError(f"{path}: different host campaign size")
        world = size
        if slot > 1 and combined != (local or 20):
            changed = True
        samples = re.findall(r"skill sample frame=(\d+) seat=(\d+) valid=true base=(\d+) level=(\d+) xp=(\S+)", log)
        if reference is None:
            reference = samples
        if not samples or samples != reference:
            raise ValueError(f"{path}: personal levels or XP differ between campaign peers")
    if not changed:
        raise ValueError("expected a guest with a different world record set")
    print(f"All peers loaded {world} host campaign bytes with differing local saves.")


def save_version(log):
    return 4 if "Guest build: base game" in log else 6


def sandbox_save(path, log):
    settings = re.search(r"Player settings: (.*)", log)
    if not settings:
        raise ValueError(f"{path}: missing sandbox path")
    root = Path(settings[1]).resolve().parent
    runs = Path(__file__).resolve().parents[1] / "build" / "online-instances" / "mp16"
    runs = runs / "base" / "runs" if save_version(log) == 4 else runs / "runs"
    save = (root / "B13EBABEBABEBABE" / "4D5307DC" / "00000001" / "Crackdown.sav" / "Crackdown.sav").resolve()
    if not save.is_relative_to(runs) or root.name != "user_data":
        raise ValueError(f"{path}: expected a local isolated MP16 profile")
    return save, root, runs


def check_departure_skills(paths):
    for peer in paths:
        samples = re.findall(r"skill sample frame=(30|300) seat=(\d+) valid=true base=(\d+) level=(\d+) xp=(\S+)",
                             peer.read_text(encoding="utf8", errors="replace"))
        actual = [(int(f), int(s), int(b), int(l), float(x)) for f, s, b, l, x in samples]
        if actual != [(f, s, s, s, s * .25) for f in (30, 300) for s in range(1, 5)]:
            raise ValueError(f"{peer}: incorrect skill values before departure")

def check_save_order(path, log, slot, reason):
    # DLC may already occupy save0. Require the successful campaign open
    # and its matching close, even when another container closes first.
    offset = 0
    def consume(pattern):
        nonlocal offset
        match = re.search(pattern, log[offset:])
        if not match:
            raise ValueError(f"{path}: missing or out-of-order {pattern}")
        offset += match.end()
        return match

    consume(rf"leave save requested slot={slot}\b")
    consume(rf"save skills local={slot} source={min(slot, 2)} selected={slot}\b")
    root = consume(r"XamContentCreate ok: root=(save\d+) .*?name='Crackdown\.sav' .*?result=0x0\b")[1]
    consume(rf"XamContentClose: root={root} result=0x0\b")
    consume(rf"leave save closed slot={slot}\b")
    consume(rf"party ended reason={reason} ")
    if re.search(r"XamContentCreate request: root=save\d+ .*?name='Crackdown\.sav'", log[offset:]):
        raise ValueError(f"{path}: departed world reopened the local campaign")
    return offset


def check_leave_save(paths, runs):
    check_departure_skills(paths)
    path = next(path for path, run in zip(paths, runs) if run[0] == 4)
    log = path.read_text(encoding="utf8", errors="replace")
    offset = check_save_order(path, log, 4, "left")
    check_skill_save(path, log, 4, None)
    if "skipping retired campaign save action=2" not in log[offset:]:
        raise ValueError(f"{path}: no post-departure autosave attempt observed")
    print("Slot 4 serialized its own skills and completed TU6 save I/O before leaving.")


def check_single_boss(log, path, slot, reload):
    events = ("boss probe frame=180 found=true hud=true", "boss discovered id=0 credit=15 revealed=1",
              "boss camera skipped id=0 type=2 phase=0", "boss probe frame=300 found=true hud=true",
              "boss camera skipped id=0 type=2 phase=1", "boss defeated id=0 credit=15 frame=300",
              f"leave save closed slot={slot} ")
    if reload:
        events = ("boss probe frame=180 found=true hud=true revealed=1 dead=1",
                  "boss probe frame=300 found=true hud=true revealed=1 dead=1", events[-1])
        if "boss defeated id=0 " in log or "boss discovered id=0 " in log:
            raise ValueError(f"{path}: boss encounter repeated on reload")
    elif log.count("Achievement unlocked: 00000043") != 1:
        raise ValueError(f"{path}: expected one First Blood achievement")
    pos = 0
    for event in events:
        found = log.find(event, pos)
        if found == -1 or log.count(event) != 1:
            raise ValueError(f"{path}: missing, duplicate or misordered {event}")
        pos = found + len(event)


def check_boss_pair(log, path, slot, reload, end):
    probes = re.findall(r"boss probe frame=(\d+) found=true hud=true revealed=(\d+) dead=(\d+) id=(\d+)", log)
    expected = [(str(t), str(int(reload or t == 300)), str(int(reload)), str(i))
                for t in (180, 300) for i in (7, 0)]
    if probes != expected:
        raise ValueError(f"{path}: incorrect boss state before discovery or defeat")
    for kind, suffix in (("discovered", "credit=15 revealed=1"), ("defeated", "credit=15 frame=300")):
        events = re.findall(rf"boss {kind} id=(\d+) {suffix}\b", log)
        if events != ([] if reload else ["7", "0"]) or log.count(f"boss {kind} id=") != len(events):
            raise ValueError(f"{path}: incorrect shared {kind} events")
    notices = [tuple(map(int, row)) for row in re.findall(r"boss notice id=(\d+) frame=(\d+) slot=(\d+)", log)]
    if reload:
        if notices or "Achievement unlocked: 00000043" in log:
            raise ValueError(f"{path}: repeated boss reward or notice on reload")
    else:
        if log.count("Achievement unlocked: 00000043") != 1:
            raise ValueError(f"{path}: expected First Blood once")
        for i in (7, 0):
            for phase in (0, 1):
                if f"boss camera skipped id={i} type=2 phase={phase}" not in log:
                    raise ValueError(f"{path}: missing camera suppression for boss {i}")
        if ([(i, s) for i, _, s in notices] != [(0, slot), (7, slot)] or
                not 300 < notices[0][1] <= 305 or not 120 <= notices[1][1] - notices[0][1] <= 125 or
                notices[1][1] + 120 > end):
            raise ValueError(f"{path}: missing, duplicate, late or misordered boss notices")
    if log.count(f"leave save closed slot={slot} ") != 1:
        raise ValueError(f"{path}: expected a completed save")


def check_boss(paths, runs, reload, pair=False, end=510):
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        if pair:
            check_boss_pair(log, path, slot, reload, end)
        else:
            check_single_boss(log, path, slot, reload)
        data = sandbox_save(path, log)[0].read_bytes()
        records = campaign_records(path, data, 15, save_version(log))
        if slot == 1:
            if len(records) != 1 or len(records[0][1]) != (378 if save_version(log) == 4 else 399) or records[0][1][:2] != b"\x01\x01":
                raise ValueError(f"{path}: host did not save boss discovery and defeat")
            if pair:
                flags = [records[0][1][i*18:i*18+2] for i in range(21)]
                if flags != [b"\x01\x01" if i in (0, 7) else b"\0\0" for i in range(21)]:
                    raise ValueError(f"{path}: unexpected campaign changes outside the two bosses")
            if [d for _, d in campaign_records(path, data, 19, save_version(log))] != [bytes([2 if pair else 1, 0])]:
                raise ValueError(f"{path}: incorrect defeated boss count or finale flag")
        elif records or campaign_records(path, data, 19, save_version(log)):
            raise ValueError(f"{path}: new guest inherited host boss progression")
    print("All four peers matched the boss state. Only the host saved the world progression.")


def check_orb_reconnect(path, log, slot, returning, index, skills):
    # Catch-up creates the original character and removes it before
    # spawning the local owner. Compare the whole live profile both times.
    events = [(flag == "true", int(t), bytes.fromhex(data)) for flag, t, data in re.findall(
        rf"reconnect agent seat={returning} departing=(true|false) frame=(\d+) state=([A-F0-9]+)", log)]
    initial = bytearray(1) + bytearray.fromhex("01010000000000000000") * 5 + bytearray(100)
    resumed = skills + bytearray(100)
    resumed[51 + index // 8] = 1 << (index % 8)
    drops = re.findall(rf"departure slot={returning} frame=(\d+) detached=true", log)
    joins = re.findall(rf"join boundary local={slot} tick=(\d+) mask=15 ", log)
    if (not drops or len(joins) != 1 or
            events[:3] != [(False, 13 + returning, initial), (True, int(drops[0]), resumed),
                           (False, int(joins[0]), resumed)]):
        raise ValueError(f"{path}: skill or orb state changed across the reconnect")
    # On fresh TU6 profiles an agility orb has no autosave. A hidden
    # orb writes one before departure and the host must respect it.
    if slot == 1:
        restores = re.findall(r"reconnect restored profile seat=(\d+) frame=(\d+)", log)
        if restores != ([] if index == 793 else [(str(returning), str(int(joins[0])-45))]):
            raise ValueError(f"{path}: unexpected host profile recovery")
    if slot == returning:
        loads = re.findall(r"campaign load local=(\d+) world=0 combined=\d+ staged=(\w+)", log)
        if len(loads) != 1:
            raise ValueError(f"{path}: expected one local campaign load")
        size, staged = loads[0]
        if (index == 793 and (int(size) <= 20 or staged != "true")) or (index != 793 and loads[0] != ("20", "false")):
            raise ValueError(f"{path}: unexpected reconnect save source")


def check_orbs(paths, runs, reload, hidden, returning=None):
    index, kind = (793, 4) if hidden else (496, 1)
    if returning and (returning not in (3, 4) or reload):
        raise ValueError("orb reconnect requires a fresh collector in seat 3 or 4")
    initial = bytearray(1) + bytearray.fromhex("01010000000000000000") * 5
    earned = initial.copy()
    for offset in ((3, 17, 27, 37, 47) if hidden else (3,)):
        struct.pack_into(">f", earned, offset, 10.0 if hidden else 20.0)
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        approaches = re.findall(r"orb approach slot=(\d+) frame=(\d+) object=([0-9A-Fa-f]+)", log)
        if ([(s, f) for s, f, _ in approaches] != [("3", "180"), ("4", "270"), ("3", "360")]
                or len({obj for _, _, obj in approaches}) != 1
                or f"orb catalog bound=true slot={1 if slot == returning else slot}" not in log):
            raise ValueError(f"{path}: missing orb catalog or inconsistent pickup route")
        collected = re.findall(r"orb collected slot=(\d+) index=(\d+) type=(\d+) first=(\w+) frame=(\d+)", log)
        expected = [] if reload else [(s, str(index), str(kind), "true", f) for s, f in (("3", "182"), ("4", "272"))]
        if collected != expected:
            raise ValueError(f"{path}: unexpected orb awards {collected}")
        if f"leave save closed slot={slot} " not in log:
            raise ValueError(f"{path}: missing save completion")
        data = sandbox_save(path, log)[0].read_bytes()
        words = [1] * 800
        if slot in (3, 4):
            words[index] = 0
        if [d for _, d in campaign_records(path, data, 12, save_version(log))] != [struct.pack(">800I", *words)]:
            raise ValueError(f"{path}: incorrect personal orb availability")
        if returning:
            check_orb_reconnect(path, log, slot, returning, index, earned)
        skills = earned if slot in (3, 4) else initial
        if [d for _, d in campaign_records(path, data, 3, save_version(log))] != [skills]:
            raise ValueError(f"{path}: incorrect personal orb XP")
    print("All four peers matched the orb route, personal availability and XP.")


def stock_catalog(log):
    return (19, 0x020007) if save_version(log) == 4 else (24, 0xfa0007)


def check_weapon_save(path, log, mask):
    count, _ = stock_catalog(log)
    data = sandbox_save(path, log)[0].read_bytes()
    weapons = campaign_records(path, data, 17, save_version(log))
    flags = bytes((mask >> i) & 1 for i in range(count))
    if len(weapons) != 1 or weapons[0][1] != flags + struct.pack(">III", 2, 1, 18):
        raise ValueError(f"{path}: incorrect personal weapon unlocks or selections")


def check_reconnect_weapons(paths, runs, original, seat, tick):
    if len(paths) != 4:
        raise ValueError("weapon reconnect requires four seats")
    _, stock = stock_catalog(original.read_text(encoding="utf8", errors="replace"))
    masks = {s: stock for s in range(1, 5)}
    launch = list(masks.items())
    masks[seat] |= 1 << (2 + seat)
    for path, (slot, *_) in zip([original, *paths], [(seat,), *runs]):
        log = path.read_text(encoding="utf8", errors="replace")
        rows = re.findall(r"weapon manifest seat=(\d+) mask=(\d+)", log)
        copies = [launch, launch * 2] if slot == seat and path != original else [launch]
        if [(int(s), int(m)) for s, m in rows] not in copies:
            raise ValueError(f"{path}: unexpected launch armory {rows}")
        if path == original:
            continue
        admitted = re.findall(r"join armory seat=(\d+) tick=(\d+) mask=(\d+)", log)
        if [tuple(map(int, row)) for row in admitted] != [(s, tick, m) for s, m in masks.items()]:
            raise ValueError(f"{path}: inconsistent armory at admission {admitted}")
        check_skill_save(path, log, slot, None)
        check_weapon_save(path, log, masks[slot])
    print(f"All four peers admitted seat {seat}'s new unlock and saved individual skills and weapons.")


def check_weapons(paths, runs):
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        _, stock = stock_catalog(log)
        masks = {s: stock | (1 << (2+s)) for s in range(1, 5)}
        rows = re.findall(r"weapon manifest seat=(\d+) mask=(\d+)", log)
        if [(int(s), int(mask)) for s, mask in rows] != list(masks.items()):
            raise ValueError(f"{path}: incorrect weapon unlocks in launch manifest {rows}")
        check_weapon_save(path, log, masks[slot])
    print("All four manifests and campaign files matched their individual Agency weapon unlocks.")


def check_room_save(paths, runs):
    check_departure_skills(paths)
    starts = set()
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        check_skill_save(path, log, slot, None)
        rows = re.findall(rf"room save start slot={slot} tick=(\d+) mask=15\b", log)
        if len(rows) != 1 or int(rows[0]) < 420:
            raise ValueError(f"{path}: expected one four-player shutdown")
        starts.add(int(rows[0]))
        offset = check_save_order(path, log, slot, "left" if slot == 1 else "host_left")
        if slot == 1 and not re.search(r"room save progress tick=\d+ mask=15 waiting=0\b", log[:offset]):
            raise ValueError(f"{path}: host closed without all guest confirmations")
    if len(starts) != 1:
        raise ValueError("shutdown requests reached different ticks")
    print(f"All four agents saved and confirmed host shutdown initiated at tick {starts.pop()}.")


def check_first_supplies(paths, runs):
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        if not re.search(r"supply start count=16 mask=32769\b", log):
            raise ValueError(f"{path}: expected a host with the starting point and point 1 unlocked")
        if slot == 1:
            continue
        if not re.search(r"campaign load local=(0|20) ", log) or "restored first guest supply record bytes=36" not in log:
            raise ValueError(f"{path}: first guest save not observed")
        data = sandbox_save(path, log)[0].read_bytes()
        supplies = campaign_records(path, data, 10, save_version(log))
        if len(supplies) != 1 or supplies[0][1] != bytes(30) + bytes.fromhex("010100000001"):
            raise ValueError(f"{path}: first guest save differs from the original starting bank")
    print("Every new guest used the host unlocks and saved only the starting supply point.")


def campaign_records(path, data, target, expected_version=6):
    pos = 0
    records = []
    while pos + 20 <= len(data):
        magic, version, kind, check, size = struct.unpack_from(">5I", data, pos)
        pos += 20
        if magic != 0x4352414B or version != expected_version or size > len(data) - pos:
            raise ValueError(f"{path}: malformed campaign chunk for version {expected_version}")
        if kind == 1:
            if size or pos != len(data):
                raise ValueError(f"{path}: invalid campaign terminator")
            return records
        if kind == target:
            payload = data[pos:pos+size]
            for byte in payload:
                check ^= byte
            if check:
                raise ValueError(f"{path}: invalid checksum for record {kind}")
            records.append((pos - 20, payload))
        pos += size
    raise ValueError(f"{path}: missing campaign terminator")


def check_skill_save(path, log, seat, baselines):
    save, root, runs = sandbox_save(path, log)
    data = save.read_bytes()
    skills = campaign_records(path, data, 3, save_version(log))
    expected = b"\0" + struct.pack(">BBff", seat, seat, seat * .25, 0) + struct.pack(">BBff", 1, 1, 0, 0) * 4
    if len(skills) != 1 or skills[0][1] != expected:
        raise ValueError(f"{path}: saved skill record differs from slot {seat}")
    if baselines and seat > 1:
        run = baselines[seat - 2]
        if not re.fullmatch(r"[a-zA-Z0-9_-]{1,40}", run):
            raise ValueError(f"{path}: invalid baseline run")
        prior = (runs / run / "abcd"[seat - 1] / "user_data" / save.relative_to(root)).resolve()
        if not prior.is_relative_to(runs) or prior == save:
            raise ValueError(f"{path}: invalid prior campaign")
        original = prior.read_bytes()
        if f"preserved campaign bytes={len(original)} " not in log:
            raise ValueError(f"{path}: guest autosave was not observed")
        if not campaign_records(prior, original, 17, save_version(log)) and "guest weapon save mask=" in log:
            # The original two-bank writer omitted the guest armory. The
            # street route starts with stock weapons and earns no unlocks.
            weapons = campaign_records(path, data, 17, save_version(log))
            count, mask = stock_catalog(log)
            stock = bytes((mask >> i) & 1 for i in range(count)) + struct.pack(">III", 2, 1, 18)
            if weapons != [(len(original) - 20, stock)] or len(data) != len(original) + 20 + len(stock):
                raise ValueError(f"{path}: legacy save did not gain exactly one stock Agency armory")
            data = data[:-(40 + len(stock))] + data[-20:]
            print(f"Seat {seat} added the missing stock weapon record.")
        skill_start = skills[0][0]
        end = skill_start + 20 + len(expected)
        if data[:skill_start] != original[:skill_start] or data[end:] != original[end:]:
            raise ValueError(f"{path}: guest campaign changed outside the skill record")


def check_skills(paths, runs, distinct, saves, baselines):
    profiles = {}
    logs = []
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        logs.append((path, log))
        rows = re.findall(r"campaign skills slot=(\d+) valid=true mode=[01] levels=([1-5](?:,[1-5]){4})", log)
        if len(rows) != 1 or int(rows[0][0]) != slot:
            raise ValueError(f"{path}: missing or invalid campaign skill record")
        profiles[slot] = rows[0][1]
        if saves:
            check_skill_save(path, log, slot, baselines)
    for path, log in logs:
        rows = re.findall(r"\[MP16\] skills slot=(\d+) applied=(\w+) levels=([1-5](?:,[1-5]){4})", log)
        if len(rows) != len(profiles) or {int(s): v for s, ok, v in rows if ok == "true"} != profiles:
            raise ValueError(f"{path}: applied skills differ from submitted profiles")
        if distinct:
            samples = re.findall(r"skill sample frame=(\d+) seat=(\d+) valid=true base=(\d+) level=(\d+) xp=(\S+)", log)
            actual = [(int(f), int(s), int(b), int(l), float(x)) for f, s, b, l, x in samples]
            expected = [(f, s, s, s, s * .25) for f in (30, 300, 1800) for s in range(1, 5)]
            if actual != expected:
                raise ValueError(f"{path}: skill samples differ from the scripted assignments: {actual}")
    print("All agents matched their submitted skills on every peer.")
    if distinct:
        print("Distinct skill levels and XP matched at frames 30, 300 and 1800.")
    if saves:
        print("Each sandbox save contains only its own 51-byte skill record.")
    if baselines:
        print("All three guest campaigns retained their prior records outside the skill update.")


def check_gangs(paths, end, events):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        ticks = [tuple(map(int, row)) for row in re.findall(
            r"gang decay frame=(\d+) gangs=(\d+) elapsed=(\d+)", log)
            if 30 <= int(row[0]) <= end]
        if [t[0] for t in ticks] != list(range(30, end + 1, 30)) or any(
                count != 9 or delta not in (33, 34) for _, count, delta in ticks):
            raise ValueError(f"{path}: missing or invalid gang timer samples")
        probes, changes = [], []
        if events:
            for row in re.findall(
                    r"gang probe frame=(\d+) gang=(\d+) seat=(\d+) limit=(\d+) rating=([.\d]+) "
                    r"elapsed=(\d+) active=(\w+) owner=(\d+) alerts=(\d+)", log):
                frame, gang, seat, limit = map(int, row[:4])
                rating, elapsed, active, owner = float(row[4]), int(row[5]), row[6], int(row[7])
                if int(row[8]) != (0 if frame == 1830 else 1 << (seat - 1)):
                    raise ValueError(f"{path}: gang alert leaked or missing for slot {seat} at {frame}")
                if (owner != seat or gang != seat + 2 or not 0 < rating <= limit or
                        (frame == 1830 and (rating != limit or elapsed or active != "false")) or
                        (frame > 1830 and (active != "true" or elapsed <= 0))):
                    raise ValueError(f"{path}: wrong gang rating or owner: {row}")
                probes.append((frame, seat, limit, rating, elapsed))
            expected = [(f, s) for f in range(1830, 2101, 30) for s in (2, 3, 4)]
            if [(p[0], p[1]) for p in probes] != expected:
                raise ValueError(f"{path}: incomplete gang probes")
            for frame, seat, _, _, elapsed in probes:
                if not (frame - 1830) * 33 <= elapsed <= (frame - 1830) * 34:
                    raise ValueError(f"{path}: slot {seat} gang clock drift at {frame}")
            districts = [tuple(map(int, row)) for row in re.findall(
                r"gang district frame=(\d+) gang=([456]) home=(\d+) remote=(\d+) tracker=(\d+)", log)
                if 1830 <= int(row[0]) <= 2100]
            if districts != [(f, s + 2, s, 0, 0) for f, s in expected]:
                raise ValueError(f"{path}: wrong dispatch owners after regrouping")
            changes = re.findall(
                r"gang change frame=1830 gang=(\d+) bank=1 owner=(\d+) active=true", log)
            if sorted(changes) != [("4", "2"), ("5", "3"), ("6", "4")]:
                raise ValueError(f"{path}: missing gang activations: {changes}")
        if reference is not None and reference != (ticks, probes, changes):
            raise ValueError(f"{path}: gang timers or transitions disagree")
        reference = (ticks, probes, changes)
    print("Matched nine gang timers across all four games.")
    if events:
        print("Matched three scripted gang activations, timers and district owners through frame 2100.")


def check_gang_departures(paths, runs, drops):
    survivors = {run[0]: path for path, run in zip(paths, runs)}
    for seat in drops:
        del survivors[seat]
        reference = None
        for path in survivors.values():
            log = path.read_text(encoding="utf8", errors="replace")
            departure = int(re.search(rf"departure slot={seat} frame=(\d+)", log)[1])
            releases = re.findall(
                rf"gang change frame=(\d+) gang={seat + 2} bank=1 owner=0 active=false", log)
            if len(releases) != 1 or not departure <= int(releases[0]) <= departure + 1:
                raise ValueError(f"{path}: gang alert for slot {seat} not cleared at departure {departure}")
            sample = (departure // 30 + 1) * 30
            owners = [tuple(map(int, row)) for row in re.findall(
                rf"gang district frame={sample} gang=([456]) home=(\d+) remote=(\d+) tracker=(\d+)", log)]
            if sorted(owners) != [(s + 2, s, 0, 0) for s in sorted(survivors) if s != 1]:
                raise ValueError(f"{path}: wrong surviving gang alerts at frame {sample}: {owners}")
            if reference is not None and reference != releases:
                raise ValueError(f"{path}: peers cleared slot {seat} alert on different frames")
            reference = releases
        print(f"Matched removal of slot {seat} gang alert and preserved the surviving owners.")


def check_population(paths, docks, swap=False):
    # Compare the period after streaming starts and before the control
    # agent dies. A nearby pedestrian may have no interest in the agent.
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        samples = []
        for row in re.findall(
                r"city population frame=(\d+) slot=(\d+) complete=(\w+) nearby=(\d+)", log):
            frame, slot, nearby = map(int, (row[0], row[1], row[3]))
            if 330 <= frame <= 660:
                if slot != (2 if swap and frame < 480 else docks) or row[2] != "true" or not 0 < nearby <= 512:
                    raise ValueError(f"{path}: invalid docks population at {frame}: {row}")
                samples.append((frame, nearby))
        if [s[0] for s in samples] != list(range(330, 661, 30)):
            raise ValueError(f"{path}: incomplete docks population samples")
        if reference is not None and samples != reference:
            raise ValueError(f"{path}: docks population differs across games")
        reference = samples
    counts = [n for _, n in reference]
    print(f"All games matched {min(counts)} to {max(counts)} nearby NPCs at the docks.")


def check_indexed(paths, end):
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        samples = []
        for row in re.findall(
                r"indexed probe frame=(\d+) occupied=(\d+) matched=(\d+) bounded=(\w+) "
                r"owner=(\d+) leaders=(\d+) tick=(\d+)", log):
            frame, occupied, matched, owner, leaders, tick = map(int, (*row[:3], *row[4:]))
            if not 30 <= frame <= end:
                continue
            if occupied != 15 or matched != 65535 or row[3] != "true":
                raise ValueError(f"{path}: indexed controller lookup failed at {frame}: {row}")
            regions = [s for s in (2, 3, 4) if leaders & (1 << (s - 1))]
            expected = regions[(tick // 31) % len(regions)] if regions else 2
            if owner != expected or not 0 < leaders <= 15 or abs(frame - tick) > 1:
                raise ValueError(f"{path}: unexpected district owner at {frame}: {row}")
            samples.append((frame, owner, leaders, tick))
        if [s[0] for s in samples] != list(range(30, end + 1, 30)):
            raise ValueError(f"{path}: incomplete indexed controller probes")
        if reference is not None and samples != reference:
            raise ValueError(f"{path}: indexed controller timelines differ")
        reference = samples
    print("All games resolved occupied and empty controller slots and matched district owners.")


def check_ai(paths, end, street, docks):
    reference = None
    down = 15 ^ (1 << (docks - 1))
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        probes = {}
        for tick, alive, matched, protected in re.findall(
                r"ai probe frame=(\d+) alive=(\d+) matched=(\d+) protected=(\w+)", log):
            frame = int(tick)
            if not 30 <= frame <= end:
                continue
            expected_protection = "true" if int(alive) & 4 else "false"
            if (frame in probes or int(alive) not in (down, 15) or matched != alive
                    or protected != expected_protection):
                raise ValueError(f"{path}: AI probe failed at {frame}: {alive}/{matched}/{protected}")
            probes[frame] = int(alive)
        if set(probes) != set(range(30, end + 1, 30)):
            raise ValueError(f"{path}: incomplete AI probe timeline")
        if probes[30] != 15 or probes[end] != 15 or (down in probes.values()) != street:
            raise ValueError(f"{path}: unexpected active agents on AI route")
        if reference is not None and probes != reference:
            raise ValueError(f"{path}: AI probe health timeline differs from first game")
        reference = probes
        calls = [(int(f), int(q), int(t), int(r)) for f, q, t, r in re.findall(
            r"ai check frame=(\d+) queries=(\d+) targets=(\d+) recycled=(\d+)", log)
                 if 30 <= int(f) <= end]
        targets = 0
        if [f for f, *_ in calls] != list(range(30, end + 1, 30)):
            raise ValueError(f"{path}: incomplete AI gameplay counters")
        for _, queries, mask, _ in calls:
            if mask > 15 or mask.bit_count() > queries:
                raise ValueError(f"{path}: invalid target mask {mask} for {queries} calls")
            targets |= mask
        print(f"{path.name}: gameplay queries {sum(q for _, q, _, _ in calls)}, "
              f"target mask {targets}, crowd selections {sum(r for _, _, _, r in calls)}")
    print("All four games passed the nearest-controller and synthetic crowd probes.")


def check_keys_saves(paths, sessions, baselines):
    for path, (slot, _, _, _) in zip(paths, sessions):
        log = path.read_text(encoding="utf8", errors="replace")
        save, root, runs = sandbox_save(path, log)
        run = baselines[slot - 1]
        if not re.fullmatch(r"[a-zA-Z0-9_-]{1,40}", run):
            raise ValueError(f"{path}: invalid baseline run")
        original = (runs / run / "abcd"[slot - 1] / "user_data" / save.relative_to(root)).resolve()
        if not original.is_relative_to(runs) or original.samefile(save):
            raise ValueError(f"{path}: expected a separate campaign copy")
        if f"host campaign slot={slot} bytes=0" not in log or "room save start" in log or "leave save closed" in log:
            raise ValueError(f"{path}: unexpected campaign exchange or save")
        data = original.read_bytes()
        if len(data) <= 20 or data != save.read_bytes():
            raise ValueError(f"{path}: missing or changed campaign progress for seat {slot}")
    print("All four Keys campaign copies match the original saves byte for byte.")


def check_keys_xp(paths, runs, end):
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        if ("Keys load ready=1 bytes=10453 version=4" not in log or
                f"orb catalog bound=true slot={slot}" not in log or
                re.findall(r"Keys activate slot=(\d+) index=(\d+)", log) != [("4", "1")]):
            raise ValueError(f"{path}: missing Keys setup or incorrect Fast Skill Development selection")
        awards = re.findall(r"orb collected slot=(\d+) index=(\d+) type=(\d+) first=(\w+) frame=(\d+)", log)
        if awards != [("2", "496", "1", "true", "182"), ("3", "496", "1", "true", "362")]:
            raise ValueError(f"{path}: expected the same orb for both agents, got {awards}")
        for tick in range(30, end + 1, 30):
            fast = int(tick >= 300)
            state = (f"Keys tick={tick} local={slot} valid=15 open={8 if tick == 270 else 0} "
                     f"god=0 fast={fast} menu_god=0 menu_fast={8 * fast}")
            if log.count(state) != 1:
                raise ValueError(f"{path}: incorrect Keys settings at {tick}")
        # Awards arrive over multiple simulation ticks. Check the settled
        # values before the next pickup and again at each later sample.
        for tick in [30, 180, 300, 360, *range(480, min(end, 900) + 1, 60)]:
            rows = re.findall(rf"skill sample frame={tick} seat=(\d+) valid=true base=1 level=1 xp=(\S+)", log)
            expected = [(1, 0), (2, 20 if tick >= 300 else 0), (3, 20 if tick >= 480 else 0), (4, 0)]
            if [(int(s), float(x)) for s, x in rows] != expected:
                raise ValueError(f"{path}: unexpected personal agility awards at {tick}: {rows}")
    print("All four games awarded 20 raw agility XP to slots 2 and 3 only. Compare the two HUDs for progress.")


def roadside_pair(log, path, end, roadside):
    samples = [(int(t), int(s), float(hp), tuple(map(float, xyz.split(",")))) for t, s, hp, xyz in re.findall(
        r"roadside frame=(\d+) seat=(\d+) hp=(\S+) xyz=(\S+)", log) if int(t) <= end]
    if [(t, s) for t, s, _, _ in samples] != [(t, s) for t in range(roadside, end+1, 30) for s in (3, 4)]:
        raise ValueError(f"{path}: incomplete roadside pair")
    for (_, _, hp3, a), (_, _, hp4, b) in zip(samples[::2], samples[1::2]):
        if not (hp3 > 0 and hp4 > 0 and len(a) == len(b) == 3 and 2 <= math.dist(a, b) <= 10):
            raise ValueError(f"{path}: both roadside agents must be alive and close together")
    return samples


def campaign_respawn(log, path, clear, end):
    respawns = [int(t) for t in re.findall(r"ring respawn slot=3 frame=(\d+) state=1", log) if int(t) <= end]
    if len(respawns) != 1 or not clear < respawns[0] < end:
        raise ValueError(f"{path}: expected seat 3 to respawn after its alert cleared")
    revived = respawns[0]
    health = [(int(t), int(s), float(hp)) for t, s, hp in re.findall(
        r"roadside frame=(\d+) seat=(\d+) hp=(\S+)", log) if clear <= int(t) <= end]
    if ([(t, s) for t, s, _ in health] != [(t, s) for t in range((clear+29)//30*30, end+1, 30) for s in (3, 4)]
            or not any(t < revived and s == 3 and hp == 0 for t, s, hp in health)
            or not any(t > revived and s == 3 and hp == 100 for t, s, hp in health)
            or any(s == 4 and not hp > 0 for _, s, hp in health)):
        raise ValueError(f"{path}: incomplete campaign death or recovery")
    return revived, health


def alert_members(log, path, activation, end, spawns):
    cars = [(int(t), car) for t, car in re.findall(
        r"district spawn frame=(\d+) gang=5 bank=1 owner=3 car=([0-9A-F]{8})", log)
        if activation < int(t) <= end]
    if [t for t, _ in cars] != [t for t, _, _ in spawns] or len(set(cars)) != len(cars):
        raise ValueError(f"{path}: missing or ambiguous alert vehicle")
    # Addresses are recycled. Match the vehicle within its creation tick and
    # the attacker by both sides of the controller link plus the body serial.
    cars = {key: i for i, key in enumerate(cars)}
    members = {}
    for t, car, index, ordinary, npc, body, serial in re.findall(
            r"traffic occupant frame=(\d+) car=(\w+) index=(\d+) ordinary=(\d+) npc=(\w+) body=(\w+) serial=(\w+)", log):
        key = (int(t), car)
        if key not in cars:
            continue
        actor = (npc, body, serial)
        if ordinary != "0" or serial == "00000000" or actor in members:
            raise ValueError(f"{path}: expected a unique alert occupant")
        members[actor] = (cars[key], int(index))
    seats = set(members.values())
    if len(seats) != len(members) or any((i, 0) not in seats for i in range(len(cars))):
        raise ValueError(f"{path}: missing driver or duplicate vehicle seat")
    return members


def alert_crew(log, path, activation, end, spawns, sustained, bystander, roadside, until):
    """Resolve process-local object references before comparing the four runs."""
    z = -221 if roadside == 690 else -215
    if f"guard approach slot=3 frame={roadside} xyz=2732,16,{z}" not in log:
        raise ValueError(f"{path}: missing roadside move")
    members = alert_members(log, path, activation, end, spawns)
    hits = []
    shooters = set()
    for t, npc, body, serial, target, kind, amount, focus in re.findall(
            r"alert damage frame=(\d+) npc=(\w+) body=(\w+) serial=(\w+) target=(\d+) type=(\d+) amount=(\S+)(?: focus=(\d+))?", log):
        member = members.get((npc, body, serial))
        if not member or int(t) > end or kind != "9":
            continue
        if (int(t) <= spawns[member[0]][0] or not 0 < float(amount) < math.inf or
                (target != "3" and not (bystander and int(t) > roadside and target == "4"))):
            raise ValueError(f"{path}: invalid alert crew hit")
        if bystander and roadside < int(t) <= until and focus != "3":
            raise ValueError(f"{path}: missing or incorrect squad focus at {t}")
        # A bullet may strike the adjacent Agent. Compare the actual victim
        # and amount on every peer, independently of the squad's first target.
        hits.append((int(t), member, float(amount), int(target)))
        if roadside < int(t) <= until and target == "3":
            shooters.add(member)
    if bystander:
        if not re.search(r"squad defer frame=\d+ gang=5 seat=4", log):
            raise ValueError(f"{path}: no squad deferred the bystander")
        active = [h for h in hits if roadside < h[0] <= until]
        if sum(hit[3] == 3 for hit in active) <= sum(hit[3] == 4 for hit in active):
            raise ValueError(f"{path}: the bystander took as many hits as the alerted agent or more")
        if len(shooters) < 2:
            raise ValueError(f"{path}: expected multiple gang attackers with the bystander present")
    elif sustained:
        if not any((car, 0) in shooters and index > 0 for car, index in shooters):
            raise ValueError(f"{path}: no driver and passenger from one alert vehicle hit seat 3 at the roadside")
    elif not (any(index == 0 and spawns[car][0] < 900 for car, index in shooters)
              and any(index > 0 and spawns[car][0] > 900 for car, index in shooters)):
        raise ValueError(f"{path}: missing attacks from a prior driver and a newly arriving passenger")
    return sorted(members.values()), hits


def earned_dispatch(log, path, end, ratings, activation):
    if not activation or activation + 300 > end:
        raise ValueError(f"{path}: need ten seconds after an earned alert")
    gains = [r for r in ratings if r[0] <= activation]
    if (len(gains) < 30 or gains[-1][4] != 30 or activation - gains[-1][0] not in (0, 1) or
            any(after > before + 1.00001 for _, _, _, before, after, _ in gains) or
            any(b[3] > a[4] or b[0] < a[0] for a, b in zip(gains, gains[1:]))):
        raise ValueError(f"{path}: alert not explained by combat gains from zero")
    # Active decay is one point every 240 passes after a 30-second
    # delay. Both passes run even on a single 33 ms simulation tick.
    clear = gains[-1][0] + 30000 // 33 + 30 * 240 // 2 + 1
    changes = [(int(t), int(bank), int(owner), flag) for t, bank, owner, flag in re.findall(
        r"gang change frame=(\d+) gang=5 bank=(\d+) owner=(\d+) active=(true|false)", log)
        if int(t) <= end]
    expected = [(activation, 1, 3, 'true')]
    if end >= clear:
        expected.append((clear, 1, 0, 'false'))
    if changes != expected:
        raise ValueError(f"{path}: unexpected earned alert transitions {changes}")
    until = min(end, clear - 1)
    districts = [tuple(map(int, row)) for row in re.findall(
        r"gang district frame=(\d+) gang=5 home=(\d+) remote=(\d+) tracker=(\d+)", log)
        if activation <= int(row[0]) <= until]
    if districts != [(t, 0, 3, 3) for t in range((activation + 29) // 30 * 30, until + 1, 30)]:
        raise ValueError(f"{path}: missing owner or wrong tracker after earned alert")
    spawns = [tuple(map(int, row)) for row in re.findall(
        r"district spawn frame=(\d+) gang=5 bank=(\d+) owner=(\d+)", log)
        if activation < int(row[0]) <= until]
    if not spawns or any((bank, owner) != (1, 3) for _, bank, owner in spawns):
        raise ValueError(f"{path}: missing or misdirected earned dispatch")
    members = alert_members(log, path, activation, until, spawns)
    return activation, districts, spawns, sorted(members.values()), changes


def check_patrol(log, path, end, ratings, rapid=False, activation=0):
    moves = [(name, int(slot), int(t), xyz) for name, slot, t, xyz in re.findall(
        r"(guard approach|guard withdrawal|stream move) slot=(\d+) frame=(\d+) xyz=(\S+)", log) if int(t) <= end]
    if rapid:
        expected = [(300, 'stream move'), (480, 'guard approach')]
        expected.extend((t, name) for t in range(780, min(end + 1, activation or 42000), 60)
                        for offset, name in [(0, 'guard withdrawal'), (120, 'stream move'), (240, 'guard approach')]
                        if (t - 780) % 420 == offset)
    else:
        expected = sorted((t, name) for start, name in
                          [(300, 'stream move'), (480, 'guard approach'), (900, 'guard withdrawal')]
                          for t in range(start, min(end + 1, 6000), 780))
    if ([(t, name) for name, _, t, _ in moves] != expected or
            any(slot != 3 or (name == 'guard approach' and xyz != '2732,20,-187')
                for name, slot, _, xyz in moves)):
        raise ValueError(f"{path}: incorrect docks patrol")
    samples = [(int(t), float(r), int(ms), int(delay), int(decay), active, int(owner))
               for t, r, ms, delay, decay, active, owner in re.findall(
                   r"patrol frame=(\d+) gang=5 seat=3 rating=(\S+) elapsed=(\d+) delay=(\d+) "
                   r"decay=(\d+) active=(true|false) owner=(\d+)", log) if 480 <= int(t) <= end]
    if ([row[0] for row in samples] != list(range(480, end + 1, 30)) or
            any(not 0 <= r <= 30 or (t <= 600 and r != 0) or owner != (3 if active == "true" else 0)
                for t, r, _, _, _, active, owner in samples)):
        raise ValueError(f"{path}: missing or inconsistent patrol threat samples")
    leaders = {int(t): int(mask) for t, mask in re.findall(r"memory frame=(\d+) leaders=(\d+) ", log)}
    for name, _, t, _ in moves:
        # Check the tracker mask after streaming has had three seconds to adjust.
        if t + 90 <= end and leaders.get(t + 90) != (1 if name == 'guard withdrawal' else 5):
            raise ValueError(f"{path}: incorrect tracker mask after {name} at {t}")
    # The first pass of each tick logs the rating. Decay also runs on
    # the second pass with zero elapsed time. Compare the actual guest
    # values across peers separately from this float estimate.
    for t, r, ms, delay, decay, active, _ in samples:
        last = next((row for row in reversed(ratings) if row[0] < t), None)
        if not last:
            continue
        age = t - last[0]
        passes = max(0, 2 * (age - delay * 1000 // 33) - 1)
        # After a full alert the inactive rate resumes only at zero.
        rate = 8 if last[4] == 30 else 15
        expected = max(0, last[4] - passes / (30 * rate))
        # Rounding the 7,200 single-precision subtractions at full
        # alert introduces up to 0.003 points of accumulated error.
        tolerance = .004 if rate == 8 else .001
        if (delay != 30 or decay != (8 if active == 'true' else 15) or ms != age * 33 or
                (active == 'true') != (rate == 8 and passes <= 30 * 240) or abs(r - expected) > tolerance):
            raise ValueError(f"{path}: gang threat timer or decay differs at {t}")
    # Require a full cooldown followed by another combat gain on a
    # different visit. Two hits on the original landing are insufficient.
    if not rapid and not any(
            r == 0 and ratings[0][0] < t < ratings[-1][0] and
            any(frame > t and before == 0 for frame, _, _, before, _, _ in ratings)
            for t, r, *_ in samples):
        raise ValueError(f"{path}: no renewed combat threat after the first cooldown")
    health = [(int(t), float(h), god) for t, h, god in re.findall(
        r"Keys health tick=(\d+) local=\d+ seat=3 hp=(\S+) god=(\w+)", log) if 480 <= int(t) <= end]
    # The first scripted Firearms promotion raises the health ceiling.
    upgrade = 2190 if rapid else end + 1
    if health != [(t, 100 if t < upgrade else 125, 'true') for t in range(480, end + 1, 30)]:
        raise ValueError(f"{path}: incomplete patrol health or God Mode interrupted")
    return moves, samples


def check_retaliation(paths, runs, end, staged=False, sustained=False, bystander=False, retail=False, patrol=False, rapid=False, earned=False):
    """Check ordinary combat credit independently of the scripted gang probes."""
    reference = None
    for path, (slot, _, _, _) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        roadside = 690 if retail else 900
        if retail and ("Guest build: base game" not in log or "Keys health tick=" in log):
            raise ValueError(f"{path}: expected retail campaign")
        if "guard approach slot=3 frame=480 " not in log or ("gang probe frame=" in log) != staged:
            raise ValueError(f"{path}: unexpected docks route or gang probe")
        if staged and "gang probe frame=570 gang=5 seat=3 limit=30 rating=29 elapsed=0 active=false owner=3 alerts=0" not in log:
            raise ValueError(f"{path}: expected a dormant alert one point below the threshold")
        fire = [(int(s), int(t)) for s, t in re.findall(r"retaliation fire slot=(\d+) frame=(\d+)", log)]
        bursts = [600] if staged and not sustained else range(600, 2100, 60)
        activation = 0
        if rapid:
            activation = next((int(t) for t in re.findall(
                r"gang change frame=(\d+) gang=5 bank=1 owner=3 active=true", log) if int(t) <= end), 0)
        if patrol:
            bursts = [t for t in range(600, min(end + 1, 6000), 60) if (t - 600) % 780 < 300]
            if rapid:
                bursts = [600, 660, 720] + [t for t in range(1080, min(end + 1, activation or 42000), 60)
                                             if (t - 1080) % 420 < 120]
            fire = [(s, t) for s, t in fire if t <= end]
        if fire != ([(3, t) for t in bursts] if slot == 3 else []):
            raise ValueError(f"{path}: wrong firing seat or incomplete bursts")
        ratings = [(int(t), int(g), int(s), float(a), float(b), int(limit))
                   for t, g, s, a, b, limit in re.findall(
                       r"retaliation rating frame=(\d+) gang=(\d+) seat=(\d+) before=(\S+) after=(\S+) limit=(\d+)", log)
                   if int(t) <= end]
        if staged:
            # The event logger can throttle the setup burst. The probe above
            # captures the complete result before the first combat input.
            setup = [r for r in ratings if r[0] == 570]
            if setup != [(570, 5, 3, i, i + 1, 30) for i in range(len(setup))]:
                raise ValueError(f"{path}: unexpected staged threat history")
            ratings = [r for r in ratings if r[0] != 570]
        if (len(ratings) < (1 if staged else 2) or ratings[0][3] != (29 if staged else 0) or
                any(t <= 600 or (g, s, limit) != (5, 3, 30) or not 0 <= a < b <= limit
                    for t, g, s, a, b, limit in ratings)):
            raise ValueError(f"{path}: expected repeated gang 5 threat gains by seat 3")
        if staged:
            trigger = ratings[0][0]
            changes = [tuple(map(int, row)) for row in re.findall(
                r"gang change frame=(\d+) gang=(\d+) bank=(\d+) owner=(\d+) active=true", log)
                if int(row[0]) <= end]
            if (ratings[0][4] != 30 or len(changes) != 1 or changes[0][1:] != (5, 1, 3)
                    or not trigger <= changes[0][0] <= trigger + 1):
                raise ValueError(f"{path}: expected a single combat-triggered alert for seat 3")
            districts = [tuple(map(int, row)) for row in re.findall(
                r"gang district frame=(\d+) gang=5 home=(\d+) remote=(\d+) tracker=(\d+)", log)
                if int(row[0]) <= end]
            clear = [int(t) for t in re.findall(
                r"gang change frame=(\d+) gang=5 bank=1 owner=0 active=false", log) if int(t) <= end]
            until = end + 1
            if retail:
                if len(clear) != 1 or not changes[0][0] < clear[0] <= end:
                    raise ValueError(f"{path}: expected one campaign alert clear")
                until = clear[0]
            if districts != [(t, 0, 3, 3) for t in range((changes[0][0]+29)//30*30, until, 30)]:
                raise ValueError(f"{path}: missing or misdirected gang 5 district alert")
            spawns = [tuple(map(int, row)) for row in re.findall(
                r"district spawn frame=(\d+) gang=5 bank=(\d+) owner=(\d+)", log)
                if changes[0][0] < int(row[0]) <= end]
            if not spawns or any((bank, owner) != (1, 3) for _, bank, owner in spawns):
                raise ValueError(f"{path}: missing or misdirected gang 5 vehicle request")
            if bystander != ('roadside frame=' in log):
                raise ValueError(f"{path}: unexpected bystander configuration")
            crew = alert_crew(log, path, changes[0][0], end, spawns, sustained, bystander, roadside, until)
            if bystander:
                crew += (roadside_pair(log, path, until - 1, roadside),)
                if retail:
                    crew += (until, campaign_respawn(log, path, until, end))
        observation = (ratings, changes, districts, spawns, crew) if staged else (ratings,)
        if earned:
            dispatch = earned_dispatch(log, path, end, ratings, activation)
            observation += (dispatch,)
        if patrol:
            observation += (check_patrol(log, path, end, ratings, rapid, activation),)
        if reference is not None and observation != reference:
            raise ValueError(f"{path}: gang threat or district event history differs")
        reference = observation
    if earned:
        print(f"Earned gang 5 alert at {dispatch[0]} with {len(dispatch[2])} vehicles and {len(dispatch[3])} occupants.")
        if len(dispatch[4]) == 2:
            print(f"Alert cleared on all peers at {dispatch[4][1][0]}.")
    if patrol:
        moves, samples = observation[-1]
        check_npc_hits(paths, 3, end + 1)
        print(f"Matched {len(samples)} threat samples and {len(moves)} patrol moves across all four games.")
    if staged:
        if bystander:
            active = [h for h in crew[1] if roadside < h[0] <= until]
            print(f"Squad focus stayed on seat 3 at {len(active)} active roadside hits. Seat 4 took {sum(h[3] == 4 for h in active)} of them.")
            if retail:
                print(f"Campaign alert cleared at {until}, seat 3 respawned at {crew[-1][0]}.")
        print(f"Seat 3 triggered the staged alert at {changes[0][0]} with {len(spawns)} vehicles, {len(crew[0])} occupants and {len(crew[1])} matching bullet hits.")
    else:
        print(f"Seat 3 earned {len(ratings)} matching gang 5 threat increases. Peak {max(r[4] for r in ratings)}/30.")


def keys_damage(log, path, slot, end):
    if "guard approach slot=3 frame=480 " not in log:
        raise ValueError(f"{path}: missing dock guards")
    health = [(int(t), float(h), flag == "true") for t, h, flag in re.findall(
        rf"Keys health tick=(\d+) local={slot} seat=3 hp=(\S+) god=(true|false)", log)
        if 480 <= int(t) <= end]
    if ([t for t, _, _ in health] != list(range(480, end+1, 30)) or
            any(not math.isfinite(h) or flag != (t <= 1200) or (flag and h != 100)
                for t, h, flag in health)):
        raise ValueError(f"{path}: incomplete health history or God Mode failed")
    deaths = [t for t, h, _ in health if h == 0]
    respawns = [int(t) for t in re.findall(r"ring respawn slot=3 frame=(\d+) state=1", log) if int(t) <= end]
    if (not deaths or len(respawns) != 1 or not 1230 < deaths[0] <= deaths[-1] < respawns[0] < end
            or health[-1][1] != 100):
        raise ValueError(f"{path}: missing death and recovery after disabling God Mode")
    hits = [(int(t), float(a)) for a, t in re.findall(
        r"damage from=0 to=3 amount=(\S+) blocked=false type=9 npc=true frame=(\d+)", log)
        if 480 <= int(t) <= deaths[0]]
    protected = [a for t, a in hits if t <= 1200]
    exposed = [a for t, a in hits if t >= 1230]
    if (not exposed or any(not math.isfinite(a) or a <= 0 for _, a in hits)
            or sum(protected) <= sum(exposed)):
        raise ValueError(f"{path}: require more incoming damage while protected than during the lethal interval")
    return health, hits, respawns[0]


def check_keys(paths, runs, end, damage=False, rapid=False):
    """Check the TU6 KeysSmoke selections, stat effects, car and movement."""
    seats = len(paths)
    mask = (1 << seats) - 1
    expected = [(3, 0), (seats, 1), (seats, 13), (seats, 20)]
    reference = None
    if rapid:
        expected.extend([(3, 6)] * 4 + [(3, 9)])
    if damage:
        expected.append((3, 0))
    car = None
    for path, (slot, _, _, _) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        if "Keys load ready=1 bytes=10453 version=4" not in log:
            raise ValueError(f"{path}: missing stock Keys save")
        actions = [(int(s), int(i)) for s, i in re.findall(r"Keys activate slot=(\d+) index=(\d+)", log)]
        if (actions if rapid else actions[:len(expected)]) != expected:
            raise ValueError(f"{path}: unexpected Keys actions {actions}")
        samples = {int(t): tuple(map(int, state)) for t, local, *state in re.findall(
            r"Keys tick=(\d+) local=(\d+) valid=(\d+) open=(\d+) god=(\d+) fast=(\d+) menu_god=(\d+) menu_fast=(\d+)",
            log) if int(local) == slot}
        for tick in range(60, end + 1, 30):
            if tick == 150:
                continue  # The two toggles straddle this sample.
            active = tick >= 180
            last = 1 << (seats - 1) if active else 0
            god = 4 if active and (not damage or tick <= 1200) else 0
            opened = 4 if damage and tick == 1230 else last if tick <= 480 else 0
            if rapid and 2100 <= tick <= 2280:
                opened = 4
            state = (mask, opened, god, int(active), god, last)
            if samples.get(tick) != state:
                raise ValueError(f"{path}: Keys frame {tick} expected {state}, saw {samples.get(tick)}")
        if damage:
            observation = keys_damage(log, path, slot, end)
            if reference is not None and reference != observation:
                raise ValueError(f"{path}: slot 3 hit, health or respawn history differs")
            reference = observation
        cars = re.findall(rf"\[WORLD\] local={slot} car=(\d+) type=BDEE8 spawn=(\S+) hp=700\.00", log)
        if not cars or (car is not None and cars[0] != car):
            raise ValueError(f"{path}: missing or inconsistent Agency Supercar")
        car = cars[0]
        if slot == 2:
            poses = {int(t): tuple(map(float, xyz.split(","))) for t, xyz in re.findall(
                r"sector slot=2 frame=(150|300) .*? xyz=(\S+)", log)}
            if len(poses) != 2 or math.dist(poses[150], poses[300]) < 3:
                raise ValueError(f"{path}: no slot 2 movement")
    if reference:
        _, hits, respawn = reference
        print(f"Slot 3 held 100 health through {sum(t <= 1200 for t, _ in hits)} protected hits, "
              f"then died and respawned at {respawn} on every peer.")
    print(f"Keys actions, stat settings and supercar {car} agreed. Check the barrel visually.")


def check_road_combat(paths, end):
    """All four simulations must agree on drivers under fire and regeneration."""
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        rows = re.findall(r"road combat tick=(\d+) seat=(\d+) hp=(\d+) driving=(true|false) xyz=(\S+)", log)
        poses = {}
        for tick, seat, hp, driving, xyz in rows:
            key = int(tick), int(seat)
            position = tuple(map(float, xyz.split(",")))
            if key in poses or int(hp) > 100 or len(position) != 3 or not all(abs(v) < 32768 for v in position):
                raise ValueError(f"{path}: invalid combat sample {key}")
            poses[key] = int(hp), driving == "true", position
        seats = range(1, 5)
        ticks = range(1890, 3301, 15)
        if list(poses) != [(t, s) for t in ticks for s in seats]:
            raise ValueError(f"{path}: incomplete road combat samples")
        respawns = [(int(t), int(s)) for s, t in re.findall(
            r"ring respawn slot=(\d+) frame=(\d+) state=1", log) if 1890 <= int(t) <= end]
        active = {}
        for s, t, age, state in re.findall(r"respawn active seat=(\d+) tick=(\d+) age=(\d+) state=(\d+)", log):
            if not 1890 <= int(t) <= end:
                continue
            event = int(t) - int(age), int(s)
            if event not in respawns or event in active or int(age) < 122 or state != "0":
                raise ValueError(f"{path}: invalid activation for seat {s} at {t}")
            active[event] = int(t)
        if not respawns or set(active) != set(respawns):
            raise ValueError(f"{path}: missing activation after respawn")
        blasts = [(int(t), event, kind, xyz) for event, kind, xyz, t in re.findall(
            r"explosion=(\d+) type=(\d+) xyz=(\S+) frame=(\d+)", log) if 1890 <= int(t) <= end]
        if not blasts:
            raise ValueError(f"{path}: no explosion after the finish")
        evidence = poses, respawns, active, blasts
        if reference is not None and evidence != reference:
            raise ValueError(f"{path}: driver states, explosions or respawn timing differ")
        reference = evidence
        hits = {(int(s), int(t)) for s, amount, t in re.findall(
            r"damage from=0 to=(\d+) amount=(\S+) blocked=false type=\d+ npc=true frame=(\d+)", log)
            if 1890 <= int(t) <= 3300 and float(amount) > 0}
        recovered = set()
        for tick, seat in respawns:
            if seat not in seats or not any(s == seat and t < tick for s, t in hits):
                continue
            dead = any(poses[t, seat][0] == 0 for t in ticks if tick - 90 <= t < tick)
            standing = any(poses[t, seat][0] and not poses[t, seat][1] for t in ticks if t >= active[tick, seat])
            if dead and standing:
                recovered.add(seat)
        if len(recovered) < 2:
            raise ValueError(f"{path}: fewer than two agents recovered on foot after NPC damage")
        # Stop counting movement when the driver dies. The blast can
        # launch a wreck with the body still attached.
        moving = set()
        for seat in seats:
            for tick in range(2880, 2941, 15):
                hp, driving, position = poses[tick, seat]
                if not hp or not driving:
                    break
                if math.dist(poses[2880, seat][2], position) > 3:
                    moving.add(seat)
        if not moving:
            raise ValueError(f"{path}: no driver moved after the delayed throttle")
    print(f"NPC combat, regeneration on foot for {sorted(recovered)} and driving for {sorted(moving)} agreed.")


def check_road_exit(paths, runs):
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        rows = re.findall(rf"road exit tick=(\d+) local={slot} driving=true xyz=(\S+)", log)
        if [int(t) for t, _ in rows] != list(range(1950, 2011, 15)):
            raise ValueError(f"{path}: missing post-finish driving samples")
        points = [tuple(map(float, xyz.split(","))) for _, xyz in rows]
        if any(len(p) != 3 or not all(map(math.isfinite, p)) for p in points):
            raise ValueError(f"{path}: invalid driver position")
        distance = math.dist(points[0], points[-1])
        if distance < 3 or any(math.dist(a, b) > 20 for a, b in zip(points, points[1:])):
            raise ValueError(f"{path}: insufficient or discontinuous movement after finish")
        print(f"Driver {slot} moved {distance:.2f} m after finishing.")


def check_road_tie(paths, runs, end):
    reference = None
    for path, (slot, *_) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        gates = re.findall(r"road course=9 gate=(\d+) xyz=(\S+)", log)
        if [int(n) for n, _ in gates] != list(range(1, 31)):
            raise ValueError(f"{path}: incomplete Road 9 registration")
        staged = re.findall(r"road tie tick=(\d+) seat=(\d+) gate=(\d+) car=([0-9A-F]+) moved=(\w+)", log)
        expected = [(540+45*i, s, i+1, "true") for i in range(30) for s in range(1, 5)]
        if [(int(t), int(s), int(g), ok) for t, s, g, _, ok in staged] != expected:
            raise ValueError(f"{path}: expected four occupied cars at all 30 gates")
        # Chassis addresses identify objects within one process only.
        cars = [car for _, _, _, car, _ in staged]
        if len(set(cars[:4])) != 4 or cars != cars[:4] * 30:
            raise ValueError(f"{path}: a car changed or two drivers shared a car")
        boards = []
        steps = []
        for t, course, order, scores in re.findall(
                r"race board tick=(\d+) course=(\d+) order=([\d,]+) progress=([\d,]+)", log):
            tick = int(t)
            if tick > end:
                continue
            values = [int(x) for x in scores.split(",")]
            if (course != "9" or sorted(order.split(",")) != ["1", "2", "3", "4"]
                    or values != [values[0]] * 4 or (boards and tick <= boards[-1][0])):
                raise ValueError(f"{path}: inconsistent road tie standings at {tick}")
            boards.append((tick, order, values[0]))
            if not steps or steps[-1][1] != values[0]:
                steps.append((tick, values[0]))
        if [step for _, step in steps] != list(range(31)) or boards[-1][1] != "1,2,3,4":
            raise ValueError(f"{path}: incomplete race or incorrect finish order")
        if reference is not None and reference != (gates, boards):
            raise ValueError(f"{path}: route or standings differ between peers")
        reference = gates, boards
        if [t for t, _ in steps[1:]] != [542+45*i for i in range(30)]:
            raise ValueError(f"{path}: unexpected gate timing {steps}")
        if slot == 1 and re.findall(r"road finish ticks=([\d,]+)", log) != ["1846,1846,1846,1846"]:
            raise ValueError(f"{path}: missing simultaneous host finish times")
        for driver in {1, 2, 3, 4} - {slot}:
            observations = [(int(t), float(err), state) for t, err, state in re.findall(
                rf"slot={driver} applied=(\d+) error=([\d.]+)m driving=(\S+)", log)
                if 540 <= int(t) <= 1846]
            samples = [540, *(t for t, _, _ in observations), 1846]
            if (any(b-a > 180 for a,b in zip(samples, samples[1:])) or
                    any(err > .01 or state != "true/true" for _,err,state in observations)):
                raise ValueError(f"{path}: missing or inconsistent observations of driver {driver}")
    print("Four distinct occupied cars tied on Road 9 at tick 1846. All peers matched the gates and standings.")


def check_road(paths, runs, end):
    """Check a single grid placement followed by continuous driving."""
    reference = None
    for path, (slot, _, _, _) in zip(paths, runs):
        log = path.read_text(encoding="utf8", errors="replace")
        stages = re.findall(r"road driver tick=(\d+) slot=3 gate=(\d+) moved=(\w+)", log)
        if stages != [("540", "1", "true")] or "driver wreck" in log:
            raise ValueError(f"{path}: expected only the initial placement")
        gates = [(int(n), tuple(map(float, xyz.split(",")))) for n,xyz in
                 re.findall(r"road course=9 gate=(\d+) xyz=(\S+)", log)]
        if [n for n,_ in gates] != list(range(1,31)):
            raise ValueError(f"{path}: expected all 30 road gates")
        boards = []
        for tick, course, order, scores in re.findall(
                r"race board tick=(\d+) course=(\d+) order=([\d,]+) progress=([\d,]+)", log):
            if int(tick) > end:
                continue
            if (course != "9" or sorted(order.split(",")) != ["1", "2", "3", "4"] or
                    not re.fullmatch(r"0,0,\d+,0", scores)):
                raise ValueError(f"{path}: unexpected course, roster or on-foot credit at {tick}")
            boards.append((int(tick), order, int(scores.split(",")[2])))
        if reference is not None and reference != (gates, boards):
            raise ValueError(f"{path}: different route or standings")
        reference = gates, boards
        progress = []
        for t,order,step in boards:
            if step and not order.startswith("3,"):
                raise ValueError(f"{path}: driver did not lead at {t}")
            if not progress or progress[-1][1] != step:
                progress.append((t,step))
        if [step for _,step in progress] != list(range(len(gates)+1)):
            raise ValueError(f"{path}: incomplete road race {progress}")
        finish = progress[-1][0]
        if slot == 3:
            actions = [int(m) for t,m in re.findall(r"road input tick=(\d+) .* motion=(\d+)", log)
                       if 600 <= int(t) <= finish]
            if not all(any(m & button for m in actions) for button in (4, 8, 16)):
                raise ValueError(f"{path}: missing steering or throttle")
        else:
            observations = [(int(t), float(err), state) for t,err,state in re.findall(
                r"slot=3 applied=(\d+) error=([\d.]+)m driving=(\S+)", log) if 540 <= int(t) <= finish]
            times = [540, *(t for t,_,_ in observations), finish]
            if (any(b-a > 180 for a,b in zip(times, times[1:])) or
                    any(err > .01 or state != "true/true" for _,err,state in observations)):
                raise ValueError(f"{path}: missing or inconsistent driver observations")
        if slot != 1:
            continue
        points = {int(t): tuple(map(float, xyz.split(","))) for t,xyz in
                  re.findall(r"road sample tick=(\d+) xyz=(\S+)", log)}
        for tick in range(540, finish+1, 6):
            if tick not in points or not all(map(math.isfinite, points[tick])):
                raise ValueError(f"{path}: missing road sample at {tick}")
            if tick > 540 and math.dist(points[tick], points[tick-6]) > 10:
                raise ValueError(f"{path}: discontinuous driving at {tick}")
        for tick,step in progress[1:]:
            sample = points[(tick-2)//6*6]
            if math.dist(sample, gates[step-1][1]) > 15:
                raise ValueError(f"{path}: car too far from gate {step}")
    print(f"All games matched the {len(gates)} road gates through finish at {finish}.")


def check_race(paths, driver=False, tie=False):
    finishes = []
    reference = None
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        starts = sorted(re.findall(r"race start course=(\d+) rooftop=(\w+) xyz=(\S+)", log))
        boards = [row for row in re.findall(
            r"race board tick=(\d+) course=(\d+) order=([\d,]+) progress=([\d,]+)", log)
                  if int(row[0]) <= 900]
        if {int(s[0]) for s in starts} != set(range(1, 36)):
            raise ValueError(f"{path}: missing TU6 courses")
        if reference is not None and reference != (starts, boards):
            raise ValueError(f"{path}: divergent course starts or race standings")
        reference = starts, boards
        kinds = {int(course): roof for course, roof, _ in starts}
        if kinds[14] != "false" or kinds[16] != "true":
            raise ValueError(f"{path}: expected Road 14 and Rooftop 16")
        if driver:
            staged = re.findall(r"road driver tick=(\d+) slot=3 gate=(\d+) moved=true", log)
            if staged != [("540", "1"), ("600", "2"), ("660", "3")]:
                raise ValueError(f"{path}: missing seated driver at a road gate")
            wrecked = set(re.findall(r"tick=900 host=(\d+) .*hp=0\.00 wreck=true", log))
            moving = {car for car, speed in re.findall(
                r"tick=7[2-6]\d host=(\d+) xyz=\S+ speed=([\d.]+) .*wreck=false", log)
                      if float(speed) > 5}
            if not wrecked.intersection(moving):
                raise ValueError(f"{path}: no moving race car before the wreck")
            progress = []
            for tick, course, order, scores in boards:
                if course != "14" or not re.fullmatch(r"0,0,\d+,0", scores):
                    raise ValueError(f"{path}: unexpected course or on-foot credit")
                step = int(scores.split(",")[2])
                if step and not order.startswith("3,"):
                    raise ValueError(f"{path}: driver must lead after crossing the gate")
                if not progress or step != progress[-1]:
                    if step and not 480 + 60 * step <= int(tick) < 540 + 60 * step:
                        raise ValueError(f"{path}: road gate credited outside its test window")
                    progress.append(step)
            if progress != [0, 1, 2, 3]:
                raise ValueError(f"{path}: road gate sequence {progress}")
            continue
        rooftop = [row for row in boards if row[1] == "16"]
        if tie:
            finishes.extend(re.findall(r"rooftop finish ticks=([\d,]+)", log))
            first = next((i for i, row in enumerate(rooftop) if "17" in row[3].split(",")), None)
            if not first or rooftop[first - 1][3] != "16,16,16,16" or rooftop[first][3] != "17,17,17,17":
                raise ValueError(f"{path}: expected all four finishes in a single update")
            if not 648 <= int(rooftop[first][0]) < 690:
                raise ValueError(f"{path}: finish outside the final gate window")
        order = "1,2,3,4" if tie else "4,3,2,1"
        if not rooftop or rooftop[-1][2:] != (order, "17,17,17,17"):
            raise ValueError(f"{path}: incomplete or incorrect rooftop finish")
        for seat in range(4):
            progress = [int(row[3].split(",")[seat]) for row in rooftop]
            sequence = [v for i, v in enumerate(progress) if not i or progress[i-1] != v]
            if sequence != list(range(18)):
                raise ValueError(f"{path}: skipped or repeated gate for seat {seat+1}")
        if boards[-1][1:] != ("14", "1,2,3,4", "0,0,0,0"):
            raise ValueError(f"{path}: road race did not reset the on-foot roster")
    if tie and finishes != ["648,648,648,648"]:
        raise ValueError(f"expected four host finish ticks at 648, got {finishes}")
    print(f"All games matched 35 course starts and {len(boards)} leaderboard changes.", flush=True)


def check_tag(paths, launchers):
    blast_reference = None
    reference = None
    shot_reference = None
    locals_seen = set()
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        if "Getting Busy: setting=on effective=on" not in log:
            raise ValueError(f"{path}: Getting Busy not active")
        records = re.findall(r"rocket tag local=(\d+) tick=(\d+) owner=(\d+) pvp=(true|false)", log)
        expected = [1, 4, 3, 2, 0, 1, 4, 0]
        times = [90, 120, 180, 240, 300, 1500, 1545, 1710]
        if launchers:
            expected.extend([1, 4, 0])
            times.extend([1800, 1930, 2100])
            for event in [r"tag launcher seat=(\d+) equipped=true saved=3 primary=true",
                          r"tag restore seat=(\d+) original=true empty=true"]:
                if re.findall(event, log) != ["1", "2", "3", "4"]:
                    raise ValueError(f"{path}: incomplete equipment cycle for {event}")
            blast = re.findall(r"damage from=4 to=(\d+) amount=(\S+) blocked=false type=7 npc=false frame=(19\d\d)", log)
            if len(records) != len(expected):
                raise ValueError(f"{path}: missing launcher round events")
            if not re.search(r"\[WORLD\] local=\d+ explosion=\d+ type=1 xyz=\S+ frame=19\d\d", log):
                raise ValueError(f"{path}: missing rocket explosion")
            if not any(s == "1" and float(amount) > 0 and 1930 <= int(frame) <= int(records[9][1])
                       for s, amount, frame in blast):
                raise ValueError(f"{path}: missing credited blast before transfer")
            if blast_reference is not None and blast_reference != blast:
                raise ValueError(f"{path}: different rocket damage")
            blast_reference = blast
        else:
            records = [record for record in records if int(record[1]) < 1800]
        if [int(row[2]) for row in records] != expected:
            raise ValueError(f"{path}: unexpected tag sequence {records}")
        if len({row[0] for row in records}) != 1:
            raise ValueError(f"{path}: tag changed local seat")
        locals_seen.add(int(records[0][0]))
        events = [(int(tick), int(owner), pvp) for _, tick, owner, pvp in records]
        for (tick, owner, pvp), start in zip(events, times):
            if not start <= tick <= start + (60 if start in (1545, 1930) else 12) or (pvp == "true") != bool(owner):
                raise ValueError(f"{path}: invalid tag timing or PvP {events}")
        hits = re.findall(r"damage from=4 to=1 amount=(\S+) blocked=false type=9 npc=false frame=(15\d\d)", log)
        if not hits or not 1545 <= int(hits[0][1]) <= events[6][0] or not float(hits[0][0]) > 0:
            raise ValueError(f"{path}: missing live firearm hit before transfer")
        if shot_reference is not None and hits != shot_reference:
            raise ValueError(f"{path}: firearm hits differ between agents")
        shot_reference = hits
        if reference is not None and reference != events:
            raise ValueError(f"{path}: tag transfer disagrees with host")
        reference = events
    if locals_seen != {1, 2, 3, 4}:
        raise ValueError("Expected four distinct Rocket Tag agents")
    print(f"All four agents matched controlled and live tag transfers {reference}")


def check_audio(paths, probe):
    skipped = probes = 0
    for path in paths:
        log = path.read_text(encoding="utf8", errors="replace")
        samples = re.findall(r"audio wave distance=(\S+) skip=(true|false) probe=(true|false)", log)
        if not any(flag == "false" for _, flag, _ in samples):
            raise ValueError(f"{path}: missing nearby spatial waves")
        for distance, flag, forced in samples:
            meters = float(distance)
            if not math.isfinite(meters) or (meters > 250) != (flag == "true"):
                raise ValueError(f"{path}: invalid audio decision at {distance} m, skip={flag}")
            if forced == "true":
                if flag != "true":
                    raise ValueError(f"{path}: distant wave probe failed")
                probes += 1
            else:
                skipped += flag == "true"
    if probe and probes != 1:
        raise ValueError(f"Expected one controlled wave skip, got {probes}")
    if not probe and not skipped:
        raise ValueError("No distant spatial waves skipped in this session")
    print(f"Every listener kept nearby effects. Distant skips: {skipped} natural, {probes} controlled.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--seconds", type=int, default=600)
    parser.add_argument("--replay", type=Path, help="compare an independent ReplayRun log with the recording peers")
    parser.add_argument("--stage-a", action="store_true",
                        help="also verify two distinct Agents, combat, respawn, explosives and driving")
    route = parser.add_mutually_exclusive_group()
    route.add_argument("--supply", action="store_true", help="check two simultaneous supply respawns")
    route.add_argument("--street-level", action="store_true", help="require docks combat and synchronized return")
    parser.add_argument("--docks-slot", type=int, choices=(2, 3, 4), default=2)
    parser.add_argument("--launchers", action="store_true", help="also require the live tag launcher round")
    parser.add_argument("--keys-baselines", nargs=4, metavar=("A", "B", "C", "D"),
                        help="compare four KeysSmoke campaigns with the isolated FromRun IDs")
    parser.add_argument("--keys-xp", action="store_true", help="verify personal orb awards before and after Fast Skill Development")
    parser.add_argument("--keys-damage", action="store_true", help="verify slot 3 immunity and death under NPC fire")
    parser.add_argument("--bystander", action="store_true", help="verify alert targeting with a nearby fourth Agent")
    parser.add_argument("--sustained-fire", action="store_true", help="check the earlier 25-burst roadside alert recording")
    parser.add_argument("--retail-alert", action="store_true", help="use retail campaign for --alert --bystander")
    parser.add_argument("--alert", action="store_true", help="verify the staged TU6 alert threshold crossing")
    parser.add_argument("--earned-alert", action="store_true", help="require combat to earn a gang 5 vehicle dispatch")
    parser.add_argument("--rapid-patrol", action="store_true", help="check repeated 14-second combat visits")
    parser.add_argument("--patrol", action="store_true", help="compare unstaged gang threat on the landing and road")
    parser.add_argument("--retaliation", action="store_true", help="verify combat threat on the TU6 docks route")
    parser.add_argument("--keys-smoke", action="store_true", help="verify TU6 KeysSmoke actions and stat settings")
    parser.add_argument("--road-combat", action="store_true", help="verify post-race NPC damage, respawns and delayed throttle")
    parser.add_argument("--road-exit", action="store_true", help="also require all four drivers moving after a RoadTie finish")
    parser.add_argument("--road-tie", action="store_true", help="require four simultaneous finishes on staged Road 9")
    parser.add_argument("--road-test", action="store_true", help="require continuous driving through every road gate")
    parser.add_argument("--race-tie", action="store_true", help="require four simultaneous rooftop finishes")
    parser.add_argument("--race-test", action="store_true", help="check rooftop finish and road reset, or seated road gates with --driver")
    parser.add_argument("--tag-test", action="store_true", help="require controlled Rocket Tag transfers")
    parser.add_argument("--audio-probe", action="store_true", help="require one controlled distant wave skip")
    parser.add_argument("--audio", action="store_true", help="require nearby and distant TU6 wave decisions")
    parser.add_argument("--perception", action="store_true", help="verify a distinct AI profile entry for every player at 450")
    parser.add_argument("--swap", action="store_true", help="require slot 2 to load the docks before the approach")
    parser.add_argument("--provoke", action="store_true", help="require a single player fire input before NPC hits")
    parser.add_argument("--encounter", action="store_true", help="require the lower landing approach and linked NPC damage")
    parser.add_argument("--npc-hits", action="store_true", help="require damage from linked non-player controllers")
    parser.add_argument("--docks-vehicles", action="store_true", help="compare vehicle arrivals near the docks")
    parser.add_argument("--drive-motion", action="store_true", help="compare the driven car before the scripted wreck")
    route.add_argument("--driver", action="store_true", help="require a seated death and synchronized recovery")
    route.add_argument("--tunnel", action="store_true", help="check the Door 1 road samples and return")
    route.add_argument("--streaming", action="store_true", help="require all four live tracker transitions")
    parser.add_argument("--water-entry", action="store_true", help="check the docks vehicle across sea level")
    parser.add_argument("--ai-probes", action="store_true", help="verify bound AI queries on the four-agent route")
    parser.add_argument("--indexed", action="store_true", help="verify all controller indices and district owners")
    parser.add_argument("--population", action="store_true", help="compare live NPC counts at the docks")
    parser.add_argument("--gang-timers", action="store_true", help="verify live TU6 gang update timing")
    parser.add_argument("--skills", action="store_true", help="compare each submitted skill profile with all creations")
    parser.add_argument("--campaign", action="store_true", help="require a host world exchange with differing saves")
    parser.add_argument("--first-supplies", action="store_true", help="check fresh guests with extra host point 1")
    parser.add_argument("--leave-save", action="store_true", help="verify slot 4 LeaveTest with SkillTest")
    parser.add_argument("--room-save", action="store_true", help="verify EndRoomTest with SkillTest")
    parser.add_argument("--weapons", action="store_true", help="verify WeaponTest launch and saved unlocks")
    parser.add_argument("--orbs", action="store_true", help="verify a fresh four-seat OrbTest")
    parser.add_argument("--boss-pair", action="store_true", help="check both simultaneous defeats and HUD notices")
    parser.add_argument("--boss", action="store_true", help="verify a fresh four-seat BossTest and campaign saves")
    parser.add_argument("--boss-reload", action="store_true", help="verify BossTest from the first run's saves")
    parser.add_argument("--orb-reload", action="store_true", help="verify OrbTest replay from the first run's saves")
    parser.add_argument("--hidden", action="store_true", help="use the HiddenOrbTest route and XP with either orb check")
    parser.add_argument("--distinct-skills", action="store_true", help="verify SkillTest levels and progress")
    parser.add_argument("--skill-saves", action="store_true", help="also read isolated SkillTest campaign saves")
    parser.add_argument("--guest-baselines", nargs=3, metavar=("B", "C", "D"),
                        help="compare reloaded guest campaigns with their three FromRun IDs")
    parser.add_argument("--gang-events", action="store_true", help="verify scripted GangTest events and timing")
    parser.add_argument("--regions", action="store_true", help="compare live city distance checks and region selection")
    parser.add_argument("--districts", action="store_true", help="verify all three district passes on the split route")
    parser.add_argument("--drop", type=int, action="append", help="guest slot closed after the interval, repeat in order")
    parser.add_argument("--survivor-seconds", type=int, default=10,
                        help="minimum time to verify after the final departure (at least 10 seconds)")
    parser.add_argument("--targeting", action="store_true", help="require a held player lock across PvP disable")
    parser.add_argument("--mixed-routes", action="store_true", help="require both relay and direct links at launch")
    parser.add_argument("--traffic-budget", action="store_true", help="verify on-foot traffic packet shares")
    parser.add_argument("--spawn-quota", type=int, choices=(8, 32), help="require matching spawn limits at this budget")
    parser.add_argument("--crowd-quota", action="store_true", help="also verify full-list BubbleTest recycling")
    parser.add_argument("--bubbles", action="store_true", help="verify six-seat BubbleTest and summarize memory")
    parser.add_argument("--reconnect-weapons", action="store_true", help="verify changed unlocks and all four saves")
    parser.add_argument("--reconnect-animation", action="store_true", help="also verify render binding and animation changes")
    parser.add_argument("--reconnect-run", action="store_true", help="verify the returning player's first forward input")
    parser.add_argument("--reconnect-from", type=Path, help="original dropped guest log, with the replacement in the main logs")
    parser.add_argument("--stagger-supply", action="store_true", help="verify staggered rooftop arrivals before a supply join")
    parser.add_argument("--supply-join", action="store_true", help="verify late spawn at an unlocked distant supply point")
    parser.add_argument("--occupied-pad", action="store_true", help="verify successive arrivals with seat three waiting on the pad")
    parser.add_argument("--successive", action="store_true", help="verify two successive admissions ending at --late-seat")
    parser.add_argument("--rolling-join", action="store_true", help="require a checkpoint prepared after launch history expired")
    parser.add_argument("--driver-setup", type=int, choices=(330, 900), help="expected checkpoint setup ticks for two drivers")
    parser.add_argument("--two-driver-join", action="store_true", help="require two separate cars during checkpoint admission")
    parser.add_argument("--driver-join", action="store_true", help="require seat three driving across a four-player admission")
    parser.add_argument("--docks-join", action="store_true", help="require docks traffic, regeneration and full object parity")
    parser.add_argument("--offer-after-wake", action="store_true", help="require a new live offer after a parked car starts moving")
    parser.add_argument("--parked-wake", action="store_true", help="verify a parked car wakes during checkpoint catch-up")
    parser.add_argument("--idle-join", action="store_true", help="require a stationary launch and a checkpoint for seat four")
    parser.add_argument("--checkpoint-join", action="store_true", help="require a checkpoint transfer to a late or returning player")
    parser.add_argument("--late-seat", type=int, choices=(4, 6), help="verify JoinTest replay and live handoff")
    parser.add_argument("--fast-output", action="store_true", help="require skipped draws and silent mixer frames during catch-up")
    parser.add_argument("--resume-objects", action="store_true", help="require exact individual agent and car checks throughout a checkpoint replay")
    parser.add_argument("--resume-from", type=Path, help="checkpoint export log or originating live host log")
    parser.add_argument("--checkpoints", action="store_true", help="check on-foot campaign snapshots in a replay or before a late join")
    args = parser.parse_args()
    if args.offer_after_wake:
        if not (args.checkpoint_join or args.rolling_join):
            parser.error("--offer-after-wake requires --checkpoint-join or --rolling-join")
        args.parked_wake = True
    if args.parked_wake and not (args.resume_objects or args.checkpoint_join or args.rolling_join):
        parser.error("--parked-wake requires --resume-objects, --checkpoint-join or --rolling-join")
    if args.resume_objects and not args.resume_from:
        parser.error("--resume-objects requires --resume-from")
    if args.resume_from and (not args.replay or args.checkpoints):
        parser.error("--resume-from requires --replay without --checkpoints")
    if args.stagger_supply:
        args.supply_join = True
    if args.two_driver_join != (args.driver_setup is not None):
        parser.error("use --two-driver-join with --driver-setup 330 or 900")
    if args.two_driver_join:
        if not (args.checkpoint_join or args.rolling_join):
            parser.error("--two-driver-join requires --checkpoint-join or --rolling-join")
        args.driver_join = True
    if args.supply_join:
        if (args.late_seat != 4 or len(args.logs) != 4 or args.successive or args.replay or
                args.reconnect_from or args.docks_join or args.driver_join):
            parser.error("--supply-join requires four seats and --late-seat 4")
        args.fast_output = True
    if args.driver_join:
        if (args.late_seat != 4 or len(args.logs) != 4 or args.successive or args.replay or
                args.reconnect_from or args.docks_join):
            parser.error("--driver-join requires four seats and --late-seat 4")
        args.fast_output = True
    if args.docks_join:
        if (args.late_seat != 4 or len(args.logs) != 4 or args.successive or args.replay or
                args.reconnect_from):
            parser.error("--docks-join requires four seats and --late-seat 4")
        args.checkpoints = args.fast_output = True
    if args.occupied_pad and (not args.successive or len(args.logs) != 4):
        parser.error("--occupied-pad requires --successive and four games")
    if args.successive and (args.late_seat != len(args.logs) or args.checkpoints):
        parser.error("--successive requires --late-seat matching the room size and no checkpoint test")
    if (args.checkpoint_join or args.rolling_join) and args.replay:
        parser.error("checkpoint transfers require live room logs without --replay")
    if args.checkpoints and not (args.replay or args.late_seat or
                                 (args.reconnect_from and (args.checkpoint_join or args.rolling_join))):
        parser.error("--checkpoints requires replay, late join or checkpoint reconnect")
    if args.fast_output and not (args.replay or args.late_seat or args.reconnect_from):
        parser.error("--fast-output requires a replay or admission test")
    if args.docks_slot != 2 and not (args.streaming or args.street_level):
        parser.error("--docks-slot requires --streaming or --street-level")
    if args.swap and (args.docks_slot not in (3, 4) or args.tunnel or args.tag_test):
        parser.error("--swap requires a docks route with slot 3 or 4")
    if args.provoke and not args.encounter:
        parser.error("--provoke requires --encounter")
    if args.encounter and not (args.streaming or args.street_level):
        parser.error("--encounter requires --streaming or --street-level")
    if args.npc_hits and not args.street_level:
        parser.error("--npc-hits requires --street-level")
    if args.survivor_seconds < 10 or (not args.drop and args.survivor_seconds != 10):
        parser.error("survivor checks require --drop and at least ten seconds")
    if args.drop and (min(args.drop) < 2 or len(args.logs) < 3):
        parser.error("dropout requires a guest and at least three logs")
    if args.stage_a and (len(args.logs) != 2 or args.seconds < 600):
        parser.error("Stage A requires two logs and at least 600 seconds")
    if not 2 <= len(args.logs) <= 16 or args.seconds <= 0:
        parser.error("provide 2 to 16 logs and a positive duration")
    versions = {save_version(p.read_text(encoding="utf8", errors="replace")) for p in args.logs}
    if len(versions) != 1:
        parser.error("base and TU6 logs must belong to separate sessions")
    end = args.seconds * 30
    if args.race_tie:
        if args.driver:
            parser.error("--race-tie requires the on-foot route")
        args.race_test = True
    if args.race_test:
        if len(args.logs) != 4 or end < 900:
            parser.error("--race-test requires slots 1 to 4 and at least 30 seconds")
        check_race(args.logs, args.driver, args.race_tie)
    returning = None
    if args.reconnect_weapons and not args.reconnect_from:
        parser.error("--reconnect-weapons requires --reconnect-from")
    if args.reconnect_animation and not args.reconnect_run:
        parser.error("--reconnect-animation requires --reconnect-run")
    if args.reconnect_run and not args.reconnect_from:
        parser.error("--reconnect-run requires --reconnect-from")
    if args.reconnect_from:
        if args.late_seat or args.reconnect_from in args.logs:
            parser.error("--reconnect-from needs a separate original guest log and no --late-seat")
        before = read(args.reconnect_from, 0, len(args.logs))
        returning = before[0]
    resumed = None
    if args.idle_join and (not (args.checkpoint_join or args.rolling_join) or args.late_seat != 4 or len(args.logs) != 4):
        parser.error("--idle-join requires --checkpoint-join or --rolling-join, --late-seat 4 and four logs")
    if args.checkpoint_join or args.rolling_join:
        seats = len(args.logs)
        late_join = seats in (4, 6) and args.late_seat == seats
        reconnect = seats == 4 and returning in (2, 3, 4)
        if args.successive or not (late_join or reconnect):
            parser.error("checkpoint transfer requires the last seat in a four- or six-seat room, or a four-seat reconnect")
        recipient = returning or seats
        launch_mask = (1 << (seats if returning else seats - 1)) - 1
        args.checkpoints = True
        logs = {p: p.read_text(encoding="utf8", errors="replace") for p in args.logs}
        transfers = [(p, *m) for p, log in logs.items() for m in re.findall(
            rf"join checkpoint seat={recipient} tick=(\d+) bytes=(\d+) hash=([0-9A-F]{{16}})", log)]
        if len(transfers) != 1:
            raise ValueError("expected one completed checkpoint transfer")
        resumed, tick, size, digest = transfers[0]
        first = int(tick)
        log = logs[resumed]
        setup = 900 if first == 900 and "checkpoint restored tick=900 setup=900 " in log else 330
        if args.two_driver_join and setup != args.driver_setup:
            raise ValueError(f"expected driver setup {args.driver_setup}, got {setup}")
        if (not 330 < first < end or first % 30 or not 0 < int(size) <= 256*1024 or
                log.count(f"checkpoint restored tick={first} setup={setup} mask={launch_mask} hash={digest}") != 1 or
                log.count(f"checkpoint campaign tick={first} matched=true") != 1):
            raise ValueError("missing or inconsistent live checkpoint restore")
    runs = [read(p, end, len(args.logs), returning, first if p == resumed else 30) for p in args.logs]
    if resumed:
        by_slot = {run[0]: p for run, p in zip(runs, args.logs)}
        if by_slot.get(recipient) != resumed or 1 not in by_slot:
            raise ValueError("unexpected checkpoint receiver")
        log = logs[by_slot[1]]
        if (setup == 900) != ("checkpoint idle gap tick=900 " in log):
            raise ValueError("host and guest disagree on idle simulation")
        if (log.count(f"join checkpoint offer seat={recipient} tick={first} bytes={size}") != 1 or
                not re.search(rf"checkpoint capture tick={first} mask={launch_mask} bytes=682 supplies=\d+ valid=true hash={digest}", log) or
                f"checkpoint tick={first} retained=true" not in log):
            raise ValueError("checkpoint does not match host capture and offer")
        if args.two_driver_join and setup == 330:
            offered = log.index(f"join checkpoint offer seat={recipient} tick={first} bytes={size}")
            settled = re.findall(rf"garage settled tick=(\d+) capture={first} wake=(\d+)", log[:offered])
            approach = re.search(r"stream move slot=2 frame=(\d+)", log[:offered])
            entry = re.search(r"join driver frame=(\d+) seat=[23] ", log[:offered])
            if not (approach and entry and any(int(approach[1]) + 30 <= int(t) < int(entry[1])
                                               and int(wake) for t, wake in settled)):
                raise ValueError("missing suspension recovery between approach and entry")
        if args.rolling_join:
            offered = log.index(f"join checkpoint offer seat={recipient} tick={first} bytes={size}")
            ready = [tuple(map(int, row)) for row in re.findall(
                r"checkpoint ready tick=(\d+) first=(\d+) frames=(\d+)", log[:offered])]
            if first < 9000 or not ready or ready[-1][0] != first:
                raise ValueError("expected the newest eligible checkpoint after launch history expired")
            for t, oldest, count in ready:
                if count != min(t + 1, 9000) or oldest + count != t + 1:
                    raise ValueError(f"invalid history bounds at frame {t}")
            if "join checkpoint fallback" in log or ready[-1][1] <= 0:
                raise ValueError("rolling join used launch history")
            print(f"Host retained {ready[-1][2]} frames starting at {ready[-1][1]} when preparing {first}.")
        print(f"Seat {recipient} restored {size} bytes at tick {first} with hash {digest}.")
    slots = {s for s, _, _, _ in runs}
    if 1 not in slots or len(slots) != len(runs) or not slots <= set(range(1, 17)):
        raise ValueError("expected one host and distinct guest slots")
    expected = {seat: 15 + i for i, seat in enumerate(sorted(slots - {1}))}
    late_seats = set()
    if args.late_seat:
        late_seats.add(args.late_seat)
        expected[args.late_seat] = check_join(args.logs, runs, args.late_seat, end, successive=args.successive,
                                             driver_mask=6 if args.two_driver_join else 4 if args.driver_join else 0)
        if args.successive:
            first = args.late_seat - 1
            late_seats.add(first)
            last = expected[args.late_seat]
            expected[first] = check_join(args.logs, runs, first, end if args.occupied_pad else last-1,
                                         successive=True, fourth=last if args.occupied_pad else None)
            if args.occupied_pad:
                check_occupied_pad(args.logs, expected[first], last)
    if returning:
        expected[returning], removed = check_reconnect(args.logs, runs, args.reconnect_from, before, end)
        if args.reconnect_weapons:
            check_reconnect_weapons(args.logs, runs, args.reconnect_from, returning, expected[returning])
        if args.reconnect_run:
            check_reconnect_run(args.logs, runs, returning, expected[returning])
            if args.reconnect_animation:
                check_reconnect_animation(args.logs, returning, expected[returning])
    if args.checkpoints and args.late_seat:
        path = next(p for p, run in zip(args.logs, runs) if run[0] == 1)
        source = path.read_text(encoding="utf8", errors="replace")
        if args.idle_join:
            if "checkpoint stationary host tick=150" not in source:
                raise ValueError(f"{path}: missing stationary launch")
            print("Host stayed within one metre of its launch position during checkpoint setup.")
        through = expected[args.late_seat] - 1
        if args.driver_join:
            # Captures require every seat on foot. Verify the full schedule
            # until entry and reject any later capture while occupied.
            entry = re.search(r"join driver frame=(\d+) seat=3 ", source)
            if not entry or int(entry[1]) > through:
                raise ValueError("missing driver before admission")
            through = int(entry[1]) - 1
        check_checkpoints(source, through, (1 << (args.late_seat-1))-1, True)
    if args.fast_output and (returning or args.late_seat):
        seat = returning or args.late_seat
        for path, run in zip(args.logs, runs):
            log = path.read_text(encoding="utf8", errors="replace")
            if run[0] == seat or run[0] in late_seats:
                check_fast_output(log, expected[run[0]])
            elif "replay output restored" in log:
                raise ValueError(f"{path}: live peer unexpectedly entered replay")
    for slot, _, _, spawns in runs:
        if spawns != expected:
            raise ValueError(f"slot {slot} created agents at {spawns}, expected {expected}")
    starts = [t for slot, t, _, _ in runs if slot != returning and slot not in late_seats]
    if (max(starts) - min(starts)).total_seconds() > 10:
        raise ValueError("logs have different session start times")
    host = next(samples for slot, _, samples, _ in runs if slot == 1)
    for frame in range(30, end + 1, 30):
        for slot, _, samples, _ in runs:
            if resumed and slot == recipient and frame < first:
                continue
            if samples[frame] != host[frame]:
                raise ValueError(f"slot {slot} differs from host at frame {frame}")
    if args.occupied_pad:
        logs = {run[0]: path.read_text(encoding="utf8", errors="replace") for run, path in zip(runs, args.logs)}
        start = 30
        for count, stop in ((2, (expected[3]-1)//30*30), (3, (expected[4]-1)//30*30), (4, end)):
            for seat in (2, 3, 4):
                check_ordered_objects(logs[1], logs[seat], start, stop, host, set(range(1, count+1)), f"slot {seat}")
            start = stop + 30
    if args.driver_join or args.supply_join:
        drivers = {run[0]: path.read_text(encoding="utf8", errors="replace") for run, path in zip(runs, args.logs)}
        if args.supply_join:
            check_supply_join(drivers, expected[4], end, first if resumed else None, args.stagger_supply)
        else:
            car = check_driver_join(drivers, expected[4], end, first if resumed else None)
            if args.two_driver_join and car == check_driver_join(drivers, expected[4], end, first, 2):
                raise ValueError("two drivers reported the same car")
        if not resumed:
            boundary = (expected[4] - 1) // 30 * 30
            for seat in sorted(slots - {1}):
                check_ordered_objects(drivers[1], drivers[seat], 30, boundary, host, slots - {4}, f"slot {seat}")
                check_ordered_objects(drivers[1], drivers[seat], boundary + 30, end, host, slots, f"slot {seat}")
    if args.docks_join:
        docks = {run[0]: path.read_text(encoding="utf8", errors="replace") for run, path in zip(runs, args.logs)}
        check_docks_join(docks, host, expected[4], end, first if resumed else None)
    if resumed:
        boundary = (expected[recipient] - 1) // 30 * 30
        if expected[recipient] >= first + 9000:
            raise ValueError("admission exceeds the five-minute replay window")
        if first > boundary:
            raise ValueError("checkpoint follows the last verified pre-admission sample")
        checkpoint_timing(logs[resumed], first, expected[recipient], recipient)
        if args.parked_wake:
            check_parked_wake(logs[by_slot[1]], logs[resumed], first, boundary,
                              recipient if args.offer_after_wake else None)
        if returning:
            source = logs[by_slot[1]]
            if first >= removed:
                raise ValueError("reconnect must replay the original departure")
            check_checkpoints(source, removed - 1, launch_mask, True)
            check_ordered_objects(source, args.reconnect_from.read_text(encoding="utf8", errors="replace"),
                                  30, max(before[2]), host, slots, "original guest")
        for seat in sorted(slots - {1}):
            start = first if seat == recipient else 30
            if returning:
                last_full = ((removed - 1) // 30) * 30
                check_ordered_objects(logs[by_slot[1]], logs[by_slot[seat]], start, last_full,
                                      host, slots, f"slot {seat}")
                start = last_full + 30
            for lower, upper, roster in ((start, boundary, slots - {recipient}), (boundary + 30, end, slots)):
                if lower > upper:
                    continue
                check_ordered_objects(logs[by_slot[1]], logs[by_slot[seat]], lower, upper,
                                      host, roster, f"slot {seat}")
    if args.replay:
        path = next(p for p, run in zip(args.logs, runs) if run[0] == 1)
        recorded = path.read_text(encoding="utf8", errors="replace")
        hashes = re.findall(rf"record finished valid=true ticks={end+1} hash=([0-9A-F]{{16}})", recorded)
        if len(hashes) != 1:
            raise ValueError(f"{path}: missing exact recording endpoint")
        log = args.replay.read_text(encoding="utf8", errors="replace")
        first = 30
        if args.resume_from:
            source = args.resume_from.read_text(encoding="utf8", errors="replace")
            exports = re.findall(rf"checkpoint exported tick=(\d+) limit={end} hash=([0-9A-F]{{16}})", source)
            live_source = args.resume_from.samefile(path)
            if live_source:
                exports = re.findall(rf"live checkpoint captured tick=(\d+) agents={len(slots)} cars=\d+ hash=([0-9A-F]{{16}})", source)
            mask = sum(1 << (s-1) for s in slots)
            restores = re.findall(rf"checkpoint restored tick=(\d+) setup=(?:150|180|330) mask={mask} hash=([0-9A-F]{{16}})", log)
            if len(exports) != 1 or restores != exports or log.count("checkpoint restored") != 1:
                raise ValueError("missing or inconsistent checkpoint export and restore")
            first = int(exports[0][0])
            for duration in (180, 330):
                if f"checkpoint restored tick={first} setup={duration} " not in log:
                    continue
                marker = f"checkpoint animation tick={first} agents={len(slots)} resumed="
                if first < duration or log.count(marker) != 1 or log.count("checkpoint inputs=150 ") != 1:
                    raise ValueError("invalid animation setup before restore")
            proof = f"checkpoint capture tick={first} mask={mask} bytes=682 "
            result = (f"live checkpoint tick={first} limit={end} valid=true" if live_source else
                      f"replay result=matched applied={end+1} verified={end} hash={hashes[0]} ")
            if (source.count(proof) != 1 or source.count(result) != 1 or
                    not re.search(rf"{re.escape(proof)}supplies=\d+ valid=true hash={exports[0][1]}", source) or
                    log.count(f"checkpoint campaign tick={first} matched=true") != 1):
                raise ValueError("missing verified export or restored campaign state")
            if not 150 <= first < end or first % 30:
                raise ValueError("invalid checkpoint tick")
            if args.resume_objects:
                check_ordered_objects(source, log, first, end, host, slots)
                if args.parked_wake:
                    check_parked_wake(source, log, first, end)
        slot, _, playback, spawns = read(args.replay, end, len(slots), first_frame=first)
        if slot != 1 or spawns != expected:
            raise ValueError("replay roster or spawn timing changed")
        for frame in range(first, end+1, 30):
            if playback[frame] != host[frame]:
                raise ValueError(f"replay differs from the recorded host at frame {frame}")
        if args.checkpoints:
            check_checkpoints(log, end, sum(1 << (s-1) for s in slots), False)
        if args.fast_output:
            check_fast_output(log, end + 1)
        marker = f"replay result=matched applied={end+1} verified={end} hash={hashes[0]} elapsed="
        if log.count(marker) != 1 or "party joined slot=" in log:
            raise ValueError("expected a completed independent replay with the same final input hash")
        if first <= 150 <= end and "active input tick=" in recorded:
            initial = re.search(r"detail seat=1 xyz=(\S+)", recorded)
            position = r"render seat=1 tick=150 .*? xyz=(\S+)"
            actual, original = re.search(position, log), re.search(position, recorded)
            if not initial or not actual or not original or actual[1] != original[1] or initial[1] == actual[1]:
                raise ValueError("recorded input did not reproduce host movement at tick 150")
            print(f"Replay reproduced host movement from {initial[1]} to {actual[1]}.")
        print(f"Replay matched all {(end-first)//30+1} samples, spawn times and input hash {hashes[0]}.")
    if args.traffic_budget or args.spawn_quota:
        check_traffic(args.logs, runs, end, args.spawn_quota)
    if args.bubbles or args.crowd_quota:
        if slots != set(range(1, 7)) or end < 1140:
            parser.error("BubbleTest requires seats 1-6 and at least 38 seconds")
        check_bubbles(args.logs, end, args.crowd_quota)
    if args.targeting:
        check_targeting(args.logs, slots, end)
    if args.mixed_routes:
        check_mixed_routes(args.logs, runs)
    if args.keys_baselines:
        if not args.keys_smoke or slots != {1, 2, 3, 4}:
            parser.error("--keys-baselines requires --keys-smoke with four seats")
        check_keys_saves(args.logs, runs, args.keys_baselines)
    if args.keys_xp:
        if slots != {1, 2, 3, 4} or end < 600 or args.keys_damage or args.keys_smoke:
            parser.error("--keys-xp requires a separate four-seat run of at least 20 seconds")
        check_keys_xp(args.logs, runs, end)
    if args.keys_damage and (slots != {1, 2, 3, 4} or end < 1350):
        parser.error("--keys-damage requires four seats and at least 45 seconds")
    if args.retail_alert and (not args.bystander or args.keys_smoke):
        parser.error("--retail-alert requires --alert --bystander without Keys")
    if args.bystander and (not args.alert or args.sustained_fire):
        parser.error("--bystander requires --alert without --sustained-fire")
    if args.sustained_fire and not args.alert:
        parser.error("--sustained-fire requires --alert")
    if args.earned_alert:
        args.rapid_patrol = True
    if args.rapid_patrol:
        if end < 2400:
            parser.error("the rapid patrol requires at least 80 seconds to verify the Keys sequence")
        if args.patrol:
            parser.error("select one patrol route")
        args.patrol = True
    if args.patrol:
        if not args.rapid_patrol and end < 4200:
            parser.error("--patrol requires at least 140 seconds to check renewed threat after cooldown")
        args.retaliation = True
    if args.retaliation and args.alert:
        parser.error("select either --retaliation or --alert")
    if args.retaliation or args.alert:
        if slots != {1, 2, 3, 4} or end < 2100 or args.keys_damage or args.keys_xp:
            parser.error("Combat validation requires a four-seat run of at least 70 seconds without damage or XP tests")
        check_retaliation(args.logs, runs, end, args.alert, args.sustained_fire, args.bystander,
                          args.retail_alert, args.patrol, args.rapid_patrol, args.earned_alert)
    if args.keys_smoke or args.keys_damage or args.retaliation or (args.alert and not args.retail_alert):
        if slots not in (set(range(1, 5)), set(range(1, 7))) or end < 600:
            parser.error("--keys-smoke requires four or six seats and at least 20 seconds")
        check_keys(args.logs, runs, end, args.keys_damage, args.rapid_patrol)
    if args.road_combat and (not args.road_tie or args.road_exit or end < 3300):
        parser.error("--road-combat requires --road-tie, no --road-exit and at least 110 seconds")
    if args.road_exit and (not args.road_tie or end < 2010):
        parser.error("--road-exit requires --road-tie and at least 67 seconds")
    if args.road_tie:
        if slots != {1, 2, 3, 4} or args.driver or args.race_test or args.road_test or end < 1890:
            parser.error("--road-tie requires four slots and 63 seconds on the dedicated RoadTie route")
        check_road_tie(args.logs, runs, end)
        if args.road_exit:
            check_road_exit(args.logs, runs)
        if args.road_combat:
            check_road_combat(args.logs, end)
        if args.road_exit or args.road_combat:
            source = next(p for p, run in zip(args.logs, runs) if run[0] == 1).read_text(encoding="utf8", errors="replace")
            for path, (slot, *_) in zip(args.logs, runs):
                if slot != 1:
                    check_ordered_objects(source, path.read_text(encoding="utf8", errors="replace"),
                                          30, end, host, slots, f"slot {slot}")
    if args.road_test:
        if slots != {1, 2, 3, 4} or args.driver or args.race_test:
            parser.error("--road-test requires four slots without staged race or wreck tests")
        check_road(args.logs, runs, end)
    if args.drive_motion and not args.driver:
        parser.error("--drive-motion requires --driver")
    if args.driver:
        if slots != {1, 2, 3, 4} or end < 1200:
            parser.error("driver test requires slots 1 to 4 and at least 40 seconds")
        check_driver(args.logs, end)
        if args.drive_motion:
            check_drive_motion(args.logs)
    if args.docks_vehicles:
        if not (args.streaming or args.street_level) or end < 1350 or slots != {1, 2, 3, 4}:
            parser.error("docks vehicles require the four-player split for at least 45 seconds")
        check_docks_vehicles(args.logs)
    if args.streaming or args.street_level or args.tunnel:
        if slots != {1, 2, 3, 4} or end < 1350:
            parser.error("streaming requires slots 1 to 4 and at least 45 seconds")
        check_streaming(args.logs, end, args.street_level, args.tunnel, args.docks_slot, args.tag_test, args.swap)
    if args.water_entry:
        if not args.street_level:
            parser.error("water entry requires --street-level")
        check_water_entry(args.logs)
    if args.launchers and (not args.tag_test or end < 2250):
        parser.error("--launchers requires --tag-test and at least 75 seconds")
    if args.tag_test:
        if not args.street_level or end < 1800:
            parser.error("--tag-test requires --street-level and at least 60 seconds")
        check_tag(args.logs, args.launchers)
    if args.audio or args.audio_probe:
        check_audio(args.logs, args.audio_probe)
    if args.perception:
        if end < 450:
            parser.error("--perception requires at least 15 seconds")
        expected = sum(1 << (seat - 1) for seat in slots)
        for path in args.logs:
            linked = re.findall(r"perception frame=450 linked=(\d+)", path.read_text(encoding="utf8", errors="replace"))
            if linked != [str(expected)]:
                raise ValueError(f"{path}: expected AI perception mask {expected}, got {linked}")
        print(f"All games linked {len(slots)} players to distinct AI perception entries.")
    if args.encounter:
        check_encounter(args.logs, args.docks_slot, args.provoke, args.swap)
    if args.npc_hits or args.encounter:
        check_npc_hits(args.logs, args.docks_slot)
    if args.supply:
        if slots != {1, 2, 3, 4} or end < 450:
            parser.error("--supply requires four agents and at least 15 seconds")
        check_supply(args.logs, runs, end)
    if args.first_supplies:
        if slots != {1, 2, 3, 4}:
            parser.error("--first-supplies requires four agents")
        check_first_supplies(args.logs, runs)
    if args.campaign or args.first_supplies:
        check_campaign(args.logs, runs)
    if args.guest_baselines:
        args.skill_saves = True
    if args.skill_saves:
        args.distinct_skills = True
    if args.skills or args.distinct_skills:
        if args.distinct_skills and (not (args.street_level or args.supply) or end < 1800):
            parser.error("distinct skills require a 60-second street-level or supply test")
        check_skills(args.logs, runs, args.distinct_skills, args.skill_saves, args.guest_baselines)
    if args.gang_timers or args.gang_events:
        if not (args.street_level or args.streaming) or (args.gang_events and end < 2100):
            parser.error("gang checks require the four-agent split and at least 70 seconds for --gang-events")
        check_gangs(args.logs, end, args.gang_events)
    if args.population:
        if not (args.street_level or args.streaming):
            parser.error("population checks require --street-level or --streaming")
        check_population(args.logs, args.docks_slot, args.swap)
    if args.indexed:
        if not (args.street_level or args.streaming):
            parser.error("indexed checks require --street-level or --streaming")
        check_indexed(args.logs, end)
    if args.ai_probes:
        if not (args.street_level or args.streaming):
            parser.error("AI probes require --street-level or --streaming")
        check_ai(args.logs, end, args.street_level, args.docks_slot)
    if args.districts:
        if not (args.street_level or args.streaming):
            parser.error("district checks require --street-level or --streaming")
        check_districts(args.logs, end, args.docks_slot, args.swap)
    if args.regions:
        if not (args.street_level or args.streaming):
            parser.error("region checks require --street-level or --streaming")
        check_regions(args.logs, end, args.street_level, args.docks_slot)
    if args.boss_pair and (not (args.boss or args.boss_reload) or end < 600):
        parser.error("--boss-pair requires --boss or --boss-reload and at least 20 seconds")
    if args.boss or args.boss_reload:
        if slots != {1, 2, 3, 4} or end < 510 or args.boss == args.boss_reload:
            parser.error("choose one boss test with four seats and at least 17 seconds")
        check_boss(args.logs, runs, args.boss_reload, args.boss_pair, end)
    if args.orbs or args.orb_reload or args.hidden:
        if slots != {1, 2, 3, 4} or args.orbs == args.orb_reload:
            parser.error("choose one orb test with four seats")
        check_orbs(args.logs, runs, args.orb_reload, args.hidden, returning)
    if args.weapons:
        if slots != {1, 2, 3, 4} or not args.room_save:
            parser.error("--weapons requires four agents and --room-save")
        check_weapons(args.logs, runs)
    if args.room_save:
        if slots != {1, 2, 3, 4} or args.drop:
            parser.error("--room-save requires four agents without dropouts")
        check_room_save(args.logs, runs)
    if args.leave_save:
        if slots != {1, 2, 3, 4} or args.drop != [4]:
            parser.error("--leave-save requires four agents and --drop 4")
        check_leave_save(args.logs, runs)
    if args.drop is not None:
        check_departures(args.logs, runs, args.drop, end, args.survivor_seconds)
        if args.gang_events:
            check_gang_departures(args.logs, runs, args.drop)
    if args.stage_a:
        a, b = [stage_a(path, end) for path in args.logs]
        if a[0] != b[0] or not a[2].intersection(b[2]):
            raise ValueError("different combat events, respawns, explosions or moving cars")
        if not (a[1] | b[1]):
            raise ValueError("no player observed entering and exiting a vehicle")
        agents = Path(__file__).with_name("mp16-check-agents.py")
        result = subprocess.run([sys.executable, str(agents), "--presets", "--min-frame", str(end), *args.logs])
        if result.returncode:
            raise ValueError("physical Agent checks failed")
        print("Stage A action checks passed.")
    if resumed:
        print(f"{len(slots) - 1} continuous seats matched from frame 30 and seat {recipient} from {first} through {end}.")
    else:
        print(f"{len(slots)} seats matched for {args.seconds} seconds through frame {end}.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, OSError) as error:
        raise SystemExit(str(error))
