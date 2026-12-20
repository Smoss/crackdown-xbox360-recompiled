# Phase 2 validation

## 2A · Nearest agents and crowd recycling

TU6 82567A18 takes a vector and returns a controller. The calls from
821B5F30, 821B88D0 and 821C45D8 can now select a living controller in
any occupied slot. Exact distance ties go to the lowest slot. This
does not establish which enemies use this query for targeting.

At capacity, 82375FB0 calls 82375E90 to choose a crowd member to remove.
MP16 compares eligible members with the closest active streaming leader.
The member furthest from its nearest leader is selected. This only changes
recycling. The placement and traffic loops in 8236B390 and 8236D428
still contain paired reads.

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

Build Release and run the local in-memory Worker as described in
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
python tools/mp16-check-parity.py --street-level --water-entry --ai-probes --seconds 60 @logs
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
