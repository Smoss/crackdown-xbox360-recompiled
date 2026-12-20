# Phase 2 validation

## 2A · Nearest agents and crowd recycling

TU6 82567A18 takes a vector and returns a controller. The calls from
821B5F30, 821B88D0 and 821C45D8 can now select a living controller in
any occupied slot. Exact distance ties go to the lowest slot. This
does not establish which enemies use this query for targeting.

At capacity, 82375FB0 calls 82375E90 to choose a crowd member to remove.
MP16 compares eligible members with the closest active streaming leader.
The member furthest from its nearest leader is selected. The fallback
owner in 82375FB0 is also selected by region when no explicit reference
is supplied. TU6 retains ownership of reference linking and cleanup.

The city loops in 8236B390 and 8236D428 load two player positions before
iterating. Each candidate needs a different center, so entry hooks alone
cannot select the appropriate region. TU6 instruction hooks substitute
the nearest active region leader before the original vector subtracts.
They leave the candidate, distance arithmetic, thresholds and branch
logic intact. In shared play these checks use simulation positions in
place of camera positions. Each simulation tick publishes a snapshot
for the crowd workers. When all leaders are down, living agents are
used until a leader is available again.

The city update at 8221EF28 calls 82222518 to set or clear a byte on
controllers whose agents occupy vehicles. MP16 broadcasts that flag
in seat order. The guest test compares six controllers with three calls
to the original two-member function, then checks that detached and
reassigned controllers are skipped. The companion update at 822225A0
also runs separately during the reset at 8221E5B0. It tests each
occupied vehicle through its guest type interface before setting the
state byte. The six-controller test compares this with the original
function using a stub for the virtual type query. It covers rejected
types, on-foot players, missing components and detachment during the
query. Live city transitions with occupied vehicles still need testing.

### Four-player regression

Regenerate TU6 with `.\tools\codegen-tu6.ps1` after changing the
overrides. Build Release and run the local in-memory Worker as described in
[Phase 1](status.md#running-the-diagnostic-on-windows). Use a dedicated
loopback port with no other rooms. Run these commands from PowerShell 7.

```powershell
foreach ($profile in 'a','b','c','d') {
    .\tools\mp16-instance.ps1 -Name $profile -AutoRoom -StreetLevel -Port 18791
}
```

Profile a hosts. The guests join Roam-a and select the preset for their
assigned slot. Wait for tick 1830 or later. Set `$logs` to the paths of
the four game logs for the same session.

```powershell
python tools/mp16-check-parity.py --street-level --water-entry --ai-probes --regions --seconds 60 @logs
python tools/mp16-check-agents.py --presets @logs
```

The probe calls the bound nearest-controller function at each living
agent's position once per second. A separate two-entry fixture alternates
the order of two synthetic crowd members at 0 and 30 metres from slot 3.
It checks that the closer one is retained during the split and regroup.
The gameplay counters exclude these calls. Zero gameplay calls mean the
route did not exercise that behavior naturally.

Logs 314–316 and 318 passed 60 seconds through frame 1800, including
all 12 directed position checks, 60 probe samples per process, the
water-entry trajectory and slot 2's respawn at frame 761. The probe
found three living agents at 690, 720 and 750 and four again at 780.
Both gameplay counters stayed at zero. The failed title-update launch
in log 317 was replaced with a fresh profile before match start.

Logs 323–326 passed the same route with the city hooks enabled. The
four games reported identical per-second counts and selected-region
masks through frame 1800. Each processed 141,085 character checks,
83,149 vehicle checks and 18,150 other entity checks. At frame 660
the loops used regions 1, 2 and 3. At 1050 they used 1, 3 and 4.
After regrouping the mask returned to 1. No pedestrian distance,
camera-center or fallback-owner calls were observed on this route.
The checks do not measure population density or validate enemy aggro.

The headless lockstep runs include region selection in each peer's
simulation hash for 1,800 ticks with two, four, six and sixteen peers.
They vary controller insertion order and include loss, timeouts and
departures. These are input-driven synthetic positions.
