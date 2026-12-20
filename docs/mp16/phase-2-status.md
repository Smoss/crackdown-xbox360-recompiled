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
    Start-Sleep -Seconds 2
}
```

Profile a hosts. The guests join Roam-a and select the preset for their
assigned slot. Wait for tick 1830 or later. Set `$logs` to the paths of
the four game logs for the same session.

```powershell
python tools/mp16-check-parity.py --street-level --npc-hits --water-entry --ai-probes --regions --districts --docks-vehicles --indexed --population --seconds 60 @logs
python tools/mp16-check-agents.py --presets @logs
```

For the slot 3 or 4 comparison add `-DocksSlot 3` or `-DocksSlot 4` to
all four launches. Replace `--street-level --npc-hits --water-entry`
with `--streaming --docks-slot 3` or `--streaming --docks-slot 4` in
the checker. These comparisons require traffic and population agreement
without assuming an explosion, NPC damage or a respawn.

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

## 2A · District traffic and population

TU6 prepares spawn candidates at 8257B9B0 and visits two embedded
trackers in 82578968 and 8257A0B8. The district counters and density
records have room for two entries. MP16 keeps the host in the first
entry and rotates the second among the other active region leaders
every 31 applied ticks, in slot order. Six index loads map external
trackers to the second district entry without changing streaming IDs.
The passes retain their native frequencies. Each client records the
union of the trackers each pass visited over the last 30 ticks.

Use `-StreetLevel -DocksSlot 3` on all four instances to swap the
docks and rooftop assignments for slots 2 and 3. Slot 4 can also take
the docks. The default is 2. In the parity checker, `--districts`
compares the three sets of tracker visits and requires coverage of
every active region. `--streaming` checks a split without a death.
`--street-level --npc-hits` requires both the death and return and
at least one hit with a reciprocal non-player controller and character
link. Supply the same `--docks-slot` as the launcher.

Logs 335–338 passed the slot 3 streaming, district, region and AI probe
checks through frame 1800. Both natural nearest-controller queries
selected slot 2 at the other location. Slot 3 took no damage, so the
street combat check failed. Visiting the tracker alone does not prove
that enemies can acquire the player.

Logs 339–342 passed the slot 2 street combat, district, region, AI probe
and vehicle water-entry checks through frame 1800. All peers recorded
three NPC hits at frames 670, 674 and 676, an explosion at 678 and
respawn at 767. No natural calls to 82567A18 were recorded during
that run. The attackers can hit an agent without using that query.

Logs 343–346 passed the same checks as the slot 3 run with slot 4 at
the docks. No damage or respawn occurred. All three runs passed the
12 directed position checks. Between ticks 300 and 1200 the world
logs recorded 11 vehicle IDs within 200 metres of the docks destination
in the slot 2 run and none for slots 3 or 4. District coverage is
verified, but local vehicle population and combat remain open.

TU6 82379BA0 checks the original network member list before loading
the second controller for the crowd manager. During a split, MP16
supplies the member and controller of the rotating region through
registers. The network roster and camera globals stay unchanged.
The district check also compares these controller masks on builds
that log them. Use `--docks-vehicles` to require a nonempty set of
matching vehicle IDs and first observation ticks within 200 metres
of the street destination. This check passes on logs 339–342 and
rejects the empty vehicle set on 335–338.

Logs 347–350 repeated the slot 3 route with the crowd change. All
four clients selected slot 3 during the first split, covered slots
2–4 during the full split and cleared the remote source on regroup.
Checksums and all 12 agent paths passed through frame 1800. The city
query totals were identical to 335–338. The docks vehicle and combat
checks still failed.

## 2A · Streaming grid and vehicle activation

TU6 initializes 18 bytes at grid offset 61952 for records of six
bytes each. The radius at 61970 and coordinate scales at 61972 and
61976 immediately follow them. Using tracker ID 3 as an array index
overlaps the radius. MP16 supplies a private record per external
tracker at 8214818C. The tracker ID still selects the membership bit.
The guest test runs 82148090 on an empty grid for IDs 0–15 with
synthetic coordinates. It checks each cell and its four bounds, then
verifies the radius and both scale factors.

Temporary diagnostics showed that slot 3 had eight road candidates
and a persistent request for traffic. In log 363, 39 attempts returned
a car from 8257D2C8 over ticks 299–360. Vehicle updates ran without
a physics body. During the slot 2 comparison (355), three cars
entered the tracker and became active on frame 308.

Logs 367–370 tested only the grid change. Slot 3 still had no active
cars at the docks. Moving the external updates to the native streaming
pass in 371–374 produced three active cars. At frame 330 a new car
was already present locally but had no host ID when the guests
computed their checksums. MP16 now pairs vehicles in packet order
before hashing. Corrections still run after the checksum.

The final hook at 82141C9C runs each enabled external tracker through
its remaining entity classes before the manager processes activation
requests. It stops at the list sentinel, on a stalled iterator or at
16 steps. An inactive tracker advances once. Processing a single class
per turn in 375–378 and 379–382 left slot 4 without traffic.

Logs 383 and 385–387 passed the slot 4 streaming and vehicle checks,
all 12 directed position checks and 60 checksum comparisons through
frame 1800. All four processes observed seven vehicles at the docks.
The first arrived on tick 307. The failed profile launch in log 384
was replaced before play. Slot 4 took no damage.

Logs 388–391 repeated those checks for slot 3. All peers matched
eight arrivals, all 12 directed paths and all checksums through 1800.
Frame 330 had 16 objects and none missing on every peer. Slot 3
also took no damage. These runs establish vehicle activation for both
external trackers. Enemy acquisition remains unverified.

Logs 392–395 passed the slot 2 control run through frame 1800,
including all 12 directed paths, 12 vehicle arrivals, the water
entry at 685–697, four linked NPC hits, explosive damage and the
respawn at frame 781. The nearest-controller probes excluded slot 2
at 720, 750 and 780 and included it again at 810.

## 2A · Controller lookup and live population

The TU6 controller getter at 82215298 now resolves zero-based indices
from the MP16 roster during fixed steps with external agents. Only the
district caller returning to 82577144 interprets index 1 as the rotating
remote region. The other callers use stable player indices. The
`--indexed` check compares all 16 indices, two out-of-range lookups and
the district owner on every peer every 30 frames.

The street test walks the same controller list as 8236BD5C and counts
living non-player characters within 120 m with reciprocal body links.
`--population` checks every sample from frame 330 through 660, before
the control agent dies. A complete list traversal and matching positive
counts are required on all four peers. This measures proximity only.

Logs 401–404 passed 60 seconds of checksums, all 12 physical paths,
indexed lookups, 12 vehicle arrivals, water entry and respawn at 781.
All games counted 11 to 17 nearby NPCs in the sample window. A temporary
probe of the lock and candidate fields still read zero at 690, between
linked NPC hits at 682, 688 and 692. Those fields were removed from the
probe. This run used the earlier log label `city targets`.

Logs 405–408 passed the same checksum, path and lookup checks with
slot 3 at the docks. All four games agreed on 9 to 11 nearby NPCs
and eight vehicle arrivals. Slot 3 took no damage.

Logs 409–412 passed the same checks for slot 4 with 9 to 11 nearby
NPCs and seven vehicle arrivals. Slot 4 also took no damage. Neither
run establishes hostile target selection.

### Gang retaliation audit

At 82554A98 the controller in r25 supplies its bank at +8044 to
8240D520. Both calls to 82215298 in that function check the selected
controller byte at +7504. The caller still has the actual controller
before the bank lookup. The bank also indexes two floats at gang
offsets 84 and 88, immediately followed by active flags at 92 and 93.
8240D800 updates those banks and 82410F20 posts event 130. Passing
a higher player index directly would overwrite the flags.

During event type zero from 82554A98, MP16 preserves the initiating
controller for both eligibility checks. The override applies only to
the remote bank and only to a registered controller in slots 3–16.
The TU6 guest test executes 8240D520 and 824110E0 with the initiator
and slot 2 set to opposite eligibility states. For each external seat
it checks both outcomes, nested events, the original host rating and
the flags immediately after the remote rating. The two native ratings
are still shared. Per-agent decay and squad dispatch remain open.

Logs 413–416 repeated the slot 2 control on the Release build with
the gang hook enabled. All four games matched through 1800, including
all 12 directed paths, 11 to 17 NPCs, 12 vehicle arrivals, four NPC
hits, water entry, explosive damage and respawn at 781. This route
does not establish that a player triggered a gang event.

### Per-agent gang ratings

TU6 8240D800 iterates the gang vector twice, once per bank. Each bank
uses the same gang+60 elapsed time, and the second consumes zero
additional milliseconds. The enforcer manager calls the entire routine
twice per update. Each call past the delay subtracts one thirtieth of
the reciprocal of the configured idle or active duration.

MP16 keeps each agent's rating, elapsed time and active state separately.
The original event routine sees the initiating controller's values and
still decides which gangs to update. The campaign bank retains slot 1.
The remote bank displays the highest active remote rating, with ties
going to the lowest slot. The original event 130 handles bank changes.

The guest test compares 360 passes at each of two initial ratings
against 8240D800, including the frozen flag and zero-delta updates.
It uses a stub for the event and HUD callback. A separate sequence
activates the same gang for slots 16 and 3 while slot 2 cools down,
then disconnects slot 3. The other player's alert must continue.

Logs 417–420 passed the slot 2 control through frame 1800 and all 12
directed paths. The `--gang-timers` check compared the update interval
and gang count (nine) at every 30th frame on all four clients.

The spawn checks in 82578E38 and 82577B00 read the two low bits at
gang+12209. MP16 maps each alert to the nearest living region leader,
then enables only the bits for the regions currently being processed.
If several agents in one region are active, the highest rating wins,
with the lowest seat winning ties. The skill query at 82577108 uses
the corresponding agent's controller, even when the leader differs.

For the optional loopback regression, add `-GangTest` to each
`-StreetLevel -AutoRoom` launch above. Wait until frame 2130, use
`--seconds 70` and add `--gang-events`. At 1830 the diagnostic
reports type-zero events through the bound TU6 routine for seats
2, 3 and 4 against gangs 4, 5 and 6 respectively. This exercises the
rating changes and game event path. It does not prove that a naturally
spawned squad attacks the intended agent.

Logs 421–424 recorded three simultaneous activations at 1830.
The shared log budget dropped some reports at 2100. The complete
interval check failed. Each gang now has its own diagnostic budget.

Logs 425–428 passed the complete 70-second test. All four games
agreed on the three activations at 1830, ratings of 30, timers and
district owners through 2100. All three alerts used the shared home
region after regrouping. This run did not exercise live dispatch
while agents were in different regions.

Once a session has external controllers, the gang table stays active
until session teardown. Otherwise the aggregate remote rating could
be assigned to slot 2 when the final external player leaves.

Logs 429–432 repeated the 70-second check and all 12 directed paths.
The three survivors released slot 4 at 2306, cleared its gang alert
at 2307 and matched through 2610. The two survivors released slot 3
at 2724, cleared its alert at 2725 and matched through 3030. Slot 2
kept its alert. To repeat, close slot 4 after tick 2130, wait at least
12 seconds of simulation, close slot 3, then wait another 12 seconds.
Append `--drop 4 --drop 3` to the 70-second gang check.
