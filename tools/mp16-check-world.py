"""Compare the native vehicle and explosion logs from a four-game garage test."""
import argparse
from collections import defaultdict
import math
from pathlib import Path
import re


def point(value):
    xyz = tuple(map(float, value.split(",")))
    if len(xyz) != 3 or not all(map(math.isfinite, xyz)):
        raise ValueError(f"invalid point {value}")
    return xyz


def read(path):
    cars = defaultdict(dict)
    events = {}
    agents = set()
    ready = set()
    impact = wreck = slot = view = None
    for line in path.open(encoding="utf8", errors="replace"):
        if "GUEST_FAULT" in line or "crackdown crash report" in line:
            raise ValueError(f"{path} guest fault")
        if match := re.search(r"registered slot=(\d+) tracker=([0-9A-F]+)", line):
            agents.add(int(match[1]))
        if match := re.search(r"slot=(\d+) age=\d+ state=0 flags=\w+/(\w+) loaded=true", line):
            if int(match[2], 16) & 3 == 3:
                ready.add(int(match[1]))
        if match := re.search(r"local view slot=(\d+) camera=([0-9A-F]+) expected=([0-9A-F]+)", line):
            if view or match[2] != match[3] or not int(match[2], 16):
                raise ValueError(f"{path} incorrect local view")
            view = int(match[1])
        if "[WORLD]" not in line:
            continue
        fields = dict(re.findall(r"(\w+)=(\S+)", line))
        if "local" in fields:
            local = int(fields["local"])
            if slot and local != slot:
                raise ValueError(f"{path} multiple sessions")
            slot = local
        if "test impact" in line or "staged car" in line:
            impact = tuple(int(fields[k]) for k in ("car", "other", "frame")) + ("staged car" in line,)
        if "test destruction" in line:
            wreck = (int(fields["car"]), int(fields["frame"]))
        if "tick" in fields:
            cars[int(fields["host"])][int(fields["tick"])] = (
                point(fields["xyz"]), float(fields["speed"]), float(fields["hp"]), fields["wreck"] == "true")
        if "explosion" in fields:
            key = int(fields["explosion"])
            if key in events:
                raise ValueError(f"{path} duplicate explosion {key}")
            events[key] = (int(fields["type"]), point(fields["xyz"]), int(fields["frame"]))
    if view and (view != slot or slot == 1):
        raise ValueError(f"{path} unexpected local view")
    expected = {1, 2, 3, 4} if view else {1, 2, 3, 4} - {slot}
    if agents != expected or ready != agents:
        raise ValueError(f"{path} missing physical agents or models")
    return slot, (cars, events, impact, wreck)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs=4)
    runs = dict(read(path) for path in parser.parse_args().logs)
    if set(runs) != {1, 2, 3, 4}:
        raise ValueError("expected four distinct slots")
    cars, blasts, impact, wreck = runs[1]
    if not impact or not wreck or impact[1] != wreck[0] or impact[2] >= wreck[1]:
        raise ValueError("expected host impact followed by destruction of the struck car")
    first, second, start, staged = impact
    if staged:
        # Exclude the placement step. Require a stationary sample of both
        # cars before the driver starts, then measure only the actual drive.
        start = min((t for t, row in cars[first].items()
                     if start < t < wreck[1] and row[1] > 1), default=wreck[1])
        for observed, _, _, _ in runs.values():
            for car in (first, second):
                if not any(impact[2] < t < start and row[1] < .2
                           for t, row in observed[car].items()):
                    raise ValueError(f"missing stationary staged car {car}")
    end = wreck[1]
    if not blasts or not any(end <= t <= end+90 for _, _, t in blasts.values()):
        raise ValueError("missing host explosion")
    casualties = {key for key, states in cars.items()
                  if any(t >= end and row[3] for t, row in states.items())}
    for slot, (observed, events, _, _) in runs.items():
        wrecks = {key for key, states in observed.items()
                  if any(t >= end and row[3] for t, row in states.items())}
        if wrecks != casualties:
            raise ValueError(f"slot {slot} wrecks {wrecks} differ from host {casualties}")
        if events.keys() != blasts.keys():
            raise ValueError(f"slot {slot} missed or added explosions")
        for key, (kind, pos, tick) in blasts.items():
            actual, location, frame = events[key]
            if actual != kind or math.dist(location, pos) > 0.1 or abs(frame-tick) > 12:
                raise ValueError(f"slot {slot} explosion {key} mismatch")
        for vehicle in sorted(casualties | {first, second}):
            data = observed[vehicle]
            before = [t for t in data if t < start]
            moving = [t for t in data if start <= t < end]
            settled = [t for t in data if end+60 <= t <= end+180]
            if not before or not moving or not settled:
                raise ValueError(f"slot {slot} incomplete observations for car {vehicle}")
            origin = data[max(before)][0]
            travel = max(math.dist(origin, data[t][0]) for t in moving)
            if vehicle in (first,second) and (travel < .25 or max(data[t][1] for t in moving) < .2):
                raise ValueError(f"slot {slot} car {vehicle} did not move during impact")
            if vehicle in (first, second):
                shared = [t for t in moving if t in cars[vehicle] and cars[vehicle][t][1] > .2]
                if not shared:
                    raise ValueError(f"slot {slot} missing shared motion for car {vehicle}")
                peak = max(math.dist(data[t][0], cars[vehicle][t][0]) for t in shared)
                if peak > .5 or any(abs(data[t][2]-cars[vehicle][t][2]) > .1 for t in shared):
                    raise ValueError(f"slot {slot} impact mismatch car {vehicle}, peak {peak:.3f} m")
            if (vehicle == second or vehicle in casualties) and not data[max(settled)][3]:
                raise ValueError(f"slot {slot} struck car did not become a wreck")
            common = [t for t in settled if t in cars[vehicle]]
            if not common:
                raise ValueError(f"slot {slot} no shared post-explosion samples")
            error = max(math.dist(data[t][0], cars[vehicle][t][0]) for t in common)
            if vehicle in (first,second):
                print(f"slot {slot} car {vehicle} impact travel {travel:.2f} m, moving error {peak:.3f} m, settled error {error:.3f} m")
            if error > .5 or any(data[t][3] != cars[vehicle][t][3] or
                                abs(data[t][2]-cars[vehicle][t][2]) > .1 for t in common):
                raise ValueError(f"slot {slot} car {vehicle} diverged")
    print(f"Four games agreed on both impacted vehicles and {len(blasts)} explosion(s), {len(casualties)} wreck(s).")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as error:
        raise SystemExit(str(error)) from error
