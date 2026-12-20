"""Check all-to-all agent logs from one MP16 session. This does not check world parity."""
import argparse
import math
from datetime import datetime
from pathlib import Path
import re
import sys


SAMPLE = re.compile(
    r"slot=(\d+) applied=(\d+) error=([\d.]+)m driving=(true|false)/(true|false) hp=(\d+)/(\d+)"
)


def read_log(path, args):
    starts = []
    slots = []
    samples = {}
    cameras, trackers, handlers = {}, {}, {}
    displayed = set()
    costumes = {}
    view = None
    private_events = 3
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if "GUEST_FAULT" in line or "crackdown crash report" in line:
                raise ValueError(f"{path}: game fault at {line[:23]}")
            if args.models and "[NAN_GUARD]" in line and "camera" in line.lower():
                raise ValueError(f"{path}: camera repair at {line[:23]}")
            if "Guest build: base game" in line:
                # Retail binds events 3 and 16. Only TU6 adds event 25.
                private_events = 2
            if "[MP16]" not in line:
                continue
            # A camera switch may evict a model that was initially present.
            # Keep the most recent observation for each seat.
            if match := re.search(r"slot=(\d+) age=\d+ state=(\d+) flags=\w+/(\w+) loaded=(true|false)", line):
                seat = int(match[1])
                if match[2] == "0" and match[4] == "true" and int(match[3], 16) & 3 == 3:
                    displayed.add(seat)
                else:
                    displayed.discard(seat)
            if args.presets and (match := re.search(
                r"costume slot=(\d+) selected=(\d+) actual=(\d+) info=([0-9A-F]+)", line
            )):
                seat, selected, actual = map(int, match.groups()[:3])
                info = int(match[4], 16)
                if seat in costumes or not info or selected != actual or not 0 <= actual < 8:
                    raise ValueError(f"{path}: invalid costume selection for seat {seat}")
                costumes[seat] = (selected, info)
            if "input pool initialized" in line:
                starts.append(datetime.fromisoformat(line[:23]))
            if match := re.search(r"local spawn slot=(\d+)", line):
                slots.append(int(match[1]))
            if match := re.search(r"local view slot=(\d+) camera=([0-9A-F]+) expected=([0-9A-F]+)", line):
                if view or match[2] != match[3]:
                    raise ValueError(f"{path}: repeated or incorrect local camera switch")
                view = int(match[1]), int(match[2], 16)
            if match := re.search(r"slot=(\d+) camera=([0-9A-F]+) private events=(\d+)", line):
                peer = int(match[1])
                if peer in cameras:
                    raise ValueError(f"{path}: repeated camera registration for slot {peer}")
                cameras[peer] = int(match[2], 16)
                handlers[peer] = int(match[3])
            if match := re.search(r"registered slot=(\d+) tracker=([0-9A-F]+)", line):
                peer = int(match[1])
                if peer in trackers:
                    raise ValueError(f"{path}: repeated tracker registration for slot {peer}")
                trackers[peer] = int(match[2], 16)
            if match := SAMPLE.search(line):
                samples.setdefault(int(match[1]), []).append(match.groups())
            elif " applied=" in line and " error=" in line:
                raise ValueError(f"{path}: malformed physical sample at {line[:23]}")
    if len(starts) != 1 or len(slots) != 1 or not samples:
        raise ValueError(f"{path}: expected one launch, one local spawn and physical peer samples")
    slot = slots[0]
    registered = set(samples)
    if view:
        # All peers create the same ordered set of bodies. The guest then
        # takes control of one of the new bodies, leaving seat 1 remote.
        if slot == 1 or view != (slot, cameras.get(slot)) or slot in registered or 1 not in registered:
            raise ValueError(f"{path}: camera does not belong to the local seat")
        registered.add(slot)
    for label, ids in (("camera", cameras), ("tracker", trackers)):
        if ids.keys() != registered or not all(ids.values()) or len(set(ids.values())) != len(ids):
            raise ValueError(f"{path}: missing or shared {label}")
    stock = 2 if view else 1
    if sorted(handlers.values()) != [0] * stock + [private_events] * (len(registered) - stock):
        raise ValueError(f"{path}: incorrect stock or private event table counts")
    if args.models and displayed != registered:
        raise ValueError(f"{path}: missing loaded and enabled models for {sorted(registered - displayed)}")
    for peer, records in samples.items():
        check_path(path, slot, peer, records, args)
    if args.presets:
        if set(costumes) != set(samples) | {slot}:
            raise ValueError(f"{path}: incomplete costume roster")
        presets = {preset for preset, _ in costumes.values()}
        if len(presets) < 2 or len({info for _, info in costumes.values()}) != len(presets):
            raise ValueError(f"{path}: missing distinct costume definitions")
        for a, first in costumes.values():
            for b, second in costumes.values():
                if (a == b) != (first == second):
                    raise ValueError(f"{path}: inconsistent costume mapping")
    return starts[0], slot, set(samples), {s: v[0] for s, v in costumes.items()}


def check_path(path, slot, peer, samples, args):
    last = 0
    peak = 0
    drove = exited = False
    for remote, frame, error, drive, reported, hp, health in samples:
        tick = int(frame)
        if int(remote) != peer or tick <= last or (last and tick - last > 300):
            raise ValueError(f"{path}: discontinuity at frame {tick}")
        if drive != reported or hp != health:
            raise ValueError(f"{path}: state mismatch at frame {tick}")
        last = tick
        distance = float(error)
        if not math.isfinite(distance):
            raise ValueError(f"{path}: nonfinite position error at frame {tick}")
        peak = max(peak, distance)
        drove |= drive == "true"
        exited |= drove and drive == "false"
    print(f"{path.name}  local {slot}  peer {peer}  samples {len(samples)}  "
          f"last frame {last}  peak {peak:.2f} m  drove {drove}  exited {exited}")
    if last < args.min_frame or peak > args.max_error or (args.driving and not exited):
        raise ValueError(f"{path}: missed physical agent target for slot {peer}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    parser.add_argument("--min-frame", type=int, default=0)
    parser.add_argument("--max-error", type=float, default=0.5, help="metres")
    parser.add_argument("--driving", action="store_true", help="require entry and exit for each peer")
    parser.add_argument("--models", action="store_true", help="require loaded, enabled characters and no camera repairs")
    parser.add_argument("--presets", action="store_true",
                        help="require loaded models, distinct costume definitions and matching seat choices")
    args = parser.parse_args()
    args.models |= args.presets
    expected_presets = None
    if args.min_frame < 0 or not math.isfinite(args.max_error) or args.max_error < 0:
        parser.error('frame and error limits must be finite and nonnegative')
    players = {}
    starts = []
    for path in args.logs:
        start, slot, peers, presets = read_log(path, args)
        if expected_presets is not None and expected_presets != presets:
            raise ValueError(f"{path}: player presets differ between windows")
        expected_presets = presets
        if not 1 <= slot <= 16 or any(not 1 <= peer <= 16 for peer in peers):
            raise ValueError(f"{path}: invalid slot")
        if slot in players or slot in peers:
            raise ValueError(f"{path}: duplicate player or self reference")
        players[slot] = peers
        starts.append(start)
    if (max(starts) - min(starts)).total_seconds() > 5:
        raise ValueError("input pumps started more than five seconds apart")
    for slot, peers in players.items():
        expected = set(players) - {slot}
        if peers != expected:
            raise ValueError(f"slot {slot} simulated {sorted(peers)}, expected {sorted(expected)}")
    print(f"All {len(players)*(len(players)-1)} physical paths passed. World checksums are outside this check.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        sys.exit(str(exc))
