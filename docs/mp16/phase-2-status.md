# Phase 2 validation

## Current scope

The [Phase 2 plan](phase-2.html) is in progress on `codex/mp16-phase-2`.
The primary test uses one four-player room. Six-player runs are short
smoke tests. The 16-seat limit has guest and headless coverage only.
The sections below record experiments chronologically, including
failed attempts that later runs superseded.

| Area | Verified in live games | Still to verify or implement |
| --- | --- | --- |
| 2A · City and combat | Multiple streaming regions, traffic, separate gang alerts, unprovoked guard attacks, combat-earned threat, cooldown and renewed threat after repeated district changes, and attacks on seat 3 by newly dispatched gang vehicle occupants after a staged alert. Combat alone raised a TU6 alert from zero and dispatched 16 vehicles to seat three before cooldown | Repeatability of retail targeting and the TU6 roadside hit distribution with a bystander. Verify which dispatched occupants land hits after an earned alert |
| 2B · Campaign | Personal skills, changed weapon unlocks on reconnect in TU6 and retail, recovery of unsaved orb XP on reconnect, pickups, supply points, boss credit, simultaneous defeat notices and save reloads on tested routes | Full campaign progression and synchronized presentation across missions |
| 2C · Joining in progress | Confirmed first movement and animation after reconnecting with agility and hidden orbs in TU6. Successive late joins, including an occupied pad, or one reconnect by replaying from launch in a short session. Restored a live host’s frame 1500 checkpoint in a separate process with all 273 object checks matching through 2100. A fourth TU6 peer joined from a rolling checkpoint after seven minutes in the garage, moved and disconnected cleanly. Seats two and three returned from checkpoints in separate four-player tests. Seat three kept a changed weapon profile after launch history expired. A sixth TU6 peer restored a checkpoint and moved in a five-player world. A fourth TU6 player joined from tick 1800 after a stationary garage launch. A fourth player joined during docks traffic from an earlier garage checkpoint after a verified interval of neutral inputs. Other traffic routes can still require launch replay. A fourth player joined after docks traffic and regeneration by launch replay and in a separate run from a newer parked checkpoint. Seat four joined during two simultaneous drives after launch history expired, using the previous eligible garage checkpoint when a newer capture was unavailable. Seat four joined at a shared rooftop supply point after staggered departures and in two consecutive TU6 release runs after simultaneous relocation | Further routes and navigation loads across different four-tick windows. Direct restores during traffic and stationary launches away from the garage remain unverified. A parked checkpoint can now handle the tested garage cars waking during transfer. The host must still capture both drivers on foot |
| 2D · Streaming and modes | Six separate regions, dropout, Rocket Tag transfers, simultaneous rooftop finishes, a complete driven Road 9 race, a staged four-car tie with post-finish driving, combat, regeneration and movement on foot, and lobby access to Keys to the City with shared spawns, God Mode under fire and personal agility awards with Fast Skill Development | Longer continuous drives and further combat routes |
| 2E · Retail build | Four-player shared world, campaign reload, driving, staged squad targeting through death and respawn, reconnect animation and a sixth player joining and leaving a live world | Broader gameplay coverage. Retail and TU6 use separate rooms |

Start with the [Windows setup](status.md#running-the-diagnostic-on-windows).
Use matching builds on all machines. The scripted tests use disposable
profiles and a dedicated loopback service. The production service is
excluded.

## 2A · Nearest agents and crowd recycling

TU6 82567A18 takes a vector and returns a controller. The calls from
821B5F30, 821B88D0 and 821C45D8 can now select a living controller in
any occupied slot. Exact distance ties go to the lowest slot. This
does not establish which enemies use this query for targeting.

At capacity, 82375FB0 calls 82375E90 to choose a crowd member to remove.
MP16 compares eligible members with the closest active streaming leader.
For a partial list the member furthest from its nearest leader is
selected. Full lists now apply the 2D region share described below. The fallback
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

## 2B · Agent skill exchange

TU6 reads and writes five skill records in 825AD778 and 825AD858.
The 51 bytes include one mode byte and five pairs of levels and two
progress floats per pair. The guest test runs both routines against
the MP16 representation. Event handlers, temporary modifiers and
guest pointers are excluded.

The host locks seats and presets before XUI opens the campaign. Each
game suspends at the first ready campaign frame and submits only
its own row, from the staged save or the new agent. The host publishes the complete
start packet after all rows arrive and waits for every guest to echo
it before advancing. The largest start packet is 846 bytes before
the acknowledgement byte. All peers need the new handshake.

The campaign character takes the host row. Additional characters get
their rows at creation, in seat order on ticks 15 onward. The original
level setter resets progress, so both progress counters are restored
after the setter. The session agrees on the profiles before tick zero.
The agents themselves still spawn during the opening formation.

For the controlled test add `-SkillTest` to all four street launches.
Each agent's first skill takes its slot number and one quarter of that
number in XP. Use `--distinct-skills` to compare the four creation
records and each peer's reads at frames 30, 300 and 1800. Use
`--skills` alone for ordinary campaign profiles.

Logs 433–436 passed all 12 physical paths and checksums through
1800. The agents retained the distinct values across slot 2's death
and regeneration. The separate on-disk check failed. TU6 wrote the
second controller's skills to both slot 3 and slot 4 saves. Logs
437–440 passed the same route with unmodified fresh profiles.

TU6's skill serializer callback at 825679B8 now selects the local
controller's save interface during MP16 play. In logs 441–444 all four
agents kept their distinct levels and XP across the 60-second route.
All 12 remote paths passed. After the docks encounter triggered a
save, `--skill-saves` checked each sandbox's type 3 record against
its own expected 51 bytes. The title still controls when saves occur.
See the graceful-leave and Agency weapon tests below.

Use `-FromRun <run-id>` with the corresponding seat and a loopback
AutoRoom route to copy an isolated test save into a new sandbox.
Logs 445–448 reloaded levels 1 through 4 without overrides. The guests
agreed with one another but diverged from the host by frame 30.
The host save included world records absent from the guest saves.

Closing the host while the agents were spread out exposed a separate
crash in 82579870. Lockstep had ended but TU6 still queried an unloaded
district through a registered tracker. Keep the district check active
until the last MP16 controller is released. Repeating the host exit
after frame 1080 in logs 449–452 left all three guests running.

### Reloading a campaign

Logs 453–456 used four temporary copies of the same host campaign,
each with the complete type 3 record from that seat's prior save.
All nine starting vehicles matched. Only the first agent differed.
TU6 applies the loaded skills to the campaign agent before the HUD
appears. The initial hook at 825AD778 staged those values for the lobby and
restored the initial skills before TU6 derived the character stats.
Fresh games without a record use the original agent at the HUD.

Logs 457–460 passed all 60 checksums and 12 paths with that change.
The normal damage log suppressed different hits on each machine.
Scripted runs now use a separate budget for the exact hit comparison.
These tests supplied matching world data locally. The next tests
isolate which records the lobby needs to transfer.

TU6's guest save branch in 825B8E28 copies the initial group of
campaign records but drops later records including types 13 and 14.
For a supported existing TU6 guest save, MP16 captures the original
container at 825B90D8 and replaces only the skill record with the
title's serialized result before the end marker at 825B94A8. TU6
still writes the file. Use `--guest-baselines B C D` with the three
guest `-FromRun` IDs to verify their autosaves against the originals.

Logs 461–464 passed the shared-campaign reload through frame 1800.
All 12 remote paths, 60 checksums, 148 NPC hits and 13 vehicle
arrivals agreed. The three autosaves matched the 11,629-byte guest
baselines exactly. The scripted agents earned no new XP on this
route. A separate test substitutes a changed skill record and checks
that every other byte survives. The region check uses the previous
health sample and respawn tick to cover both the early respawn at
781 in logs 441–444 and the later one at 1128 here.

### Host campaign transfer

In logs 465–468 the host loaded its original campaign. Guest 2 had
all six world records, guest 3 had only the first three and guest 4
only the last three. Guests 2 and 3 matched all 60 host checksums.
Guest 4 matched none. These were diagnostic copies in separate test
directories, made before the lobby could distribute the records.

The host now reads the selected TU6 campaign at launch and sends only
records 4, 5, 6, 15, 19 and 8 in native order. This is the group
retained by the stock guest save loop. Type 6 lobby packets carry
the initial settings and up to 682 bytes of records. Each guest echoes
them with its skill row. The host rejects a different reply. The final
skill manifest uses a separate packet. All peers need the new protocol.

At 823C97D0 the game constructs the campaign controller and runs two
load passes. The MP16 hook temporarily supplies the host world followed
by the local personal records. It restores the original member buffer
before returning. The shared copy never becomes the source file for
the guest's next autosave. Unsupported layouts reject launch.

Logs 469–472 repeated the failed reload in 445–448 from the same
independent saves. Each guest combined 682 bytes from the host with
its own 5,450 bytes. All 60 checksums, 12 physical paths, 13 docks
vehicles, 148 NPC hits and the respawn at 1128 matched. All four
skill profiles passed the level and XP checks. All three guest
autosaves retained their original non-skill bytes. Add `--campaign`
to the parity checker to require distinct local and loaded sizes
on at least one guest, alongside the usual world checksum checks.

Logs 473–476 mixed new and returning players. The two returning
players agreed with each other but differed from both new players
on the campaign agent. Logs 478–481 split the guest records into
three groups. Only the game loading type 3 differed. TU6 refreshes
character stats at 82567928 even if the level values are reset.
The load hook at 823C97D0 now validates and removes the skill record
from the temporary buffer, stages it for the lobby and leaves the
original member and save intact. The earlier 825AD778 hook is gone.

Logs 482–485 passed 60 seconds with a fresh host, two returning
guests and one new guest. All checksums and 12 paths matched, with
12 docks vehicles, four hits and respawn at 781. The two existing
guest saves were byte-identical after autosave. Logs 486–489 on
the same build repeated the saved host test, including the three
guest baseline comparisons, 148 hits and respawn at 1128. These
campaigns cover initial progression. Late-game boss flags, weapon
unlocks and supply point changes still need dedicated live tests.

## 2B · Shared supply points and individual respawns

TU6 initializes room for 40 transforms at 823D1298. The tested campaign
uses 16. The launch packet carries the host's unlock bits from record
10 and leaves visit counters local. With a fresh host, TU6 supplies
the starting unlock. The setter at 823D16A0 mirrors new unlocks into
both native banks. Each agent can use left or right on the keyboard or
D-pad during the eight-second respawn countdown. Zero keeps the original
formation. The choice travels beside the 80 native input bytes and is
validated against the shared mask before the guest receives the transform.

Use `-AutoRoom -StreetLevel -SupplyTest` for all four isolated instances
and `--seconds 30 --skills --supply` with the parity checker. The test
calls the native setter from two bank-one controllers at tick 240, downs
those two agents at 300 and sends different destinations through their
own inputs. It checks both positions after recovery. This exercises the
setter and selection protocol. Walking into the trigger and choosing a
point manually are separate checks.

### Traffic at supply point 1

In 490–493 and 494–497, both cars arrived in all games, yet the first
comparison after respawn failed on slot 3. Logs 514–517 showed opposite
steering requests. Logs 530–533 showed that an extra pedestrian on
slot 3 had consumed three IDs before traffic spawned. A later comparison
in 558–561 showed why the population diverged. Slots 1 and 2 used the
gameplay projection for the rotating district, while slots 3 and 4 used
a 4:3 placeholder with different clipping distances.

The crowd pass now takes its primary controller from slot 1 on both
paths in 82379BA0. The second controller follows the rotating district.
At 8237AA40 only the two scratch views owned by the crowd manager get
the actors' simulation transforms and TU6's standard 16:9 projection.
The player's actual viewport and camera remain independent.

Logs 562–565 passed 60 seconds with additional traffic interventions.
The comparison run in 566–569 removed the experimental ID assignment,
AI control exchange, road heading and random stream changes. Traffic
uses the original vehicle packets and the same pre-correction checksum.

Logs 566–569 passed 60 seconds of fresh supply testing with both
independent respawns at frame 389. All 12 directed paths, traffic
arrivals, population samples and 60 world comparisons matched.
Logs 570–573 repeated the saved street route through frame 1800.
All four games saw 14 docks vehicle arrivals, 151 NPC hits, the same
water entry and a respawn at 1128. All three guest autosaves matched
their prior files outside the skill record.

Logs 574–577 repeated the supply route with the saved host and
three returning guests. The starting mask was 32768 and became
32771 on every machine. All 12 paths and 60 comparisons matched,
including population samples after the split. Levels and XP matched
at frames 30, 300 and 1800. Use `--supply --campaign --distinct-skills
--seconds 60` for this check. This route did not cause guest autosaves.

### First guest save and multiple starting destinations

Logs 578–581 used an isolated copy of the host from 441 with point 1
also unlocked. The host stayed on a black screen before the HUD
barrier while all three new guests reached it. A new guest loaded a
20-byte end marker. Treat this as an empty campaign.

For the 16-point TU6 city, both native load passes now see the Agency
starting destination. The session still holds the complete host mask
and publishes it to both banks at tick zero. Before that publication,
each new guest captures the starting unlocks, visits and count. Its
first save restores those bytes and the type 10 checksum. Existing
guests continue to retain their original records. The replacement
skill record must also pass its XOR check.

To repeat the first-save test, use a sandbox host with only points 1
and 16 unlocked and three fresh guests on the four-player street route.
Add `--first-supplies --skills --seconds 60` to the parity check.
Logs 582–585 matched through frame 1800 on all 12 directed paths.
All games started with mask 32769, observed 14 vehicle arrivals and
143 NPC hits and respawned seat 2 at 1121. The host saved both points.
All three 5,450-byte guest files had only point 16 unlocked, one visit
and a valid checksum.

Logs 586–589 repeated the same host with the returning guest profiles
from 442–444. All 60 comparisons and 12 paths passed. The four games
agreed on levels and XP, 151 NPC hits, 14 vehicle arrivals and the
respawn at 1128. Each guest autosave matched its entire original file.
The route earned no XP. The headless save test exercises a changed
skill record and rejects a bad skill checksum.

### Saving before leaving a room

The in-game MP16 Leave room button keeps pumping inputs while the
guest thread requests a TU6 mode 2 autosave. The coordinator at
827167A8 must be idle. The current agent's skill writer and the
success continuation from 826EFBD8 must both run before the online
service leaves. If the save is still unconfirmed after 20 seconds,
the player can retry or explicitly leave without saving.

Logs 590–593 caught a later overwrite. Slot 4 wrote its own skills at
420, finished at 507 and left. All three remaining games released it
at 515. The disconnected game stayed in the world and opened save0
again five seconds later with slot 2's skills. Once the party ends,
the old campaign now uses TU6's no-write continuation for subsequent
save requests. The next campaign load restores normal saving.

Use `-StreetLevel -AutoRoom -SkillTest -LeaveTest` in four fresh
sandboxes. Seat 4 requests a save and leaves at the first opportunity
after tick 420. Run the parity checker with `--seconds 14 --drop 4
--leave-save`. It requires an actual post-departure autosave attempt,
checks the final file in the isolated profile and compares the three
survivors' checksums for at least ten more seconds.

Logs 594–597 passed with `--survivor-seconds 60`. Slot 4 kept level
4 and 1.0 XP even after the extra save request. Logs 598–601 used
`-FromRun` with these same four saves and no skill override. Every
agent's levels and XP matched on all four machines at 30 and 300.
Both runs completed the write at 507 and removed seat 4 at 515.
All three remaining games matched through frame 2340 in both runs.
The later write attempt came 16 seconds after the second departure.
All three returning guest files matched their inputs byte for byte.

This covers an explicit guest departure through the same request
as the room button. It does not test disk faults, quitting to the
frontend or closing the process. The disconnected world remains
visible with saving disabled.

### Coordinated host shutdown

The host's Leave room action requests a save through the lockstep
input stream. The extra control byte follows the 80 native actions
and respawn selection. A full 16-seat bundle occupies 1,333 bytes.
The opening packet changed to type 8 so earlier builds with shorter pads
cannot launch into this session.

Only the host can initiate shutdown. Each guest keeps servicing
inputs and repeats its acknowledgement after TU6 closes the save.
The host waits for its own close and every active guest. A dropped
seat leaves the waiting set on the synchronized removal frame. After
20 seconds the UI offers an explicit exit without all confirmations.
An abrupt loss of the host cannot use this handshake.

Run four isolated clients with `-StreetLevel -AutoRoom -SkillTest
-EndRoomTest`. Use `--seconds 17 --room-save --skills` with the parity
checker. Logs 602–605 matched through frame 510. All four games
observed the shutdown request at tick 424 and completed their saves
at frame 511. The host received all three replies at tick 514 before
closing the party. All four files held the expected personal skills.
Every client later suppressed another autosave in the old world.

Logs 606–609 repeated the shutdown with the four previous saves via
`-FromRun` and no skill override. The same request, completion and
confirmation frames passed with `--campaign`. All three guest files
remained byte-identical. The host updated records 6, 7 and 14. All
four blocked a later save attempt about 16 seconds after room closure.

### Agency weapon unlocks

TU6 registers the local Agency catalog as type 17 in 82556C10.
Its writer at 826BE0E0 emits one flag at offset 9 in each 88-byte
entry, then three selected equipment IDs. The supported TU6 catalog
has 24 entries. Other sizes reject launch. Type 25 is the garage.

The lobby reads each local catalog after loading the campaign. The
opening packet is now type 9. The locked manifest carries three bytes
per agent for unlocks, bringing the 16-agent packet to 894 bytes before
the confirmation byte. Each client checks its own row and acknowledges
the entire manifest. The native menu and selected equipment IDs stay
local. The guest save merge updates or appends type 17 before the
terminator. TU6 still writes the host's record.

Logs 610–613 used `-AutoRoom -StreetLevel -EndRoomTest -SkillTest
-WeaponTest`. This sets one distinct unlock per agent directly in
the catalog. Logs 614–617 used those saves with `-FromRun`, without
either profile override. Both passed `--room-save --skills --weapons
--seconds 17`. Every peer saw the same four distinct masks. Each file
contained its own mask and the original selections. All three returning
guest files matched byte for byte after shutdown. Natural delivery of a
weapon to a supply point and switching weapons in the menu remain untested.

Logs 618–621 repeated the 60-second street route with older saves from
441–444. The three guests each gained exactly one 56-byte record with
the stock unlocks and selections. The prior records survived. All 60
world comparisons and 12 paths passed, including the 14 vehicle arrivals,
151 NPC hits and seat 2's respawn at frame 1128.

### 2B · Personal orb collection (TU6)

The lobby exchanges one 100-byte collection per agent. Opening version
10 requires the host's orb pages before the final acknowledgement.
Each page covers up to eight seats and fits in 808 bytes. A 16-seat
headless test delivers page two first and rejects conflicting repeats.

The load hook stages type 12 outside TU6's two native pickup banks.
All peers index the same 800 permanent pickups in native save order.
Walking and driving queries use the collecting controller's availability.
Rendering and the orb map use the local agent's collection. The effect
hook restores the native availability byte before XP and autosave.
End-of-room saves write the local collection back to type 12.

Logs 622–625 used four fresh profiles with `-AutoRoom -StreetLevel
-EndRoomTest -OrbTest`. The test positions agents at the pickup and
lets TU6 handle collision and rewards. Seats 3 and 4 collected agility
orb 496 at frames 182 and 272. Seat 3 returned at frame 360 without
another award. Only those two saves had the collected flag and 20 XP.
Logs 626–629 replayed the route with copies of those saves. No new
awards occurred. Both runs matched all 17 world samples through frame
510. Verify with `--skills --seconds 17` and either `--orbs` or
`--orb-reload`.

Logs 630–633 and 634–637 repeated the fresh and returning tests with
`-HiddenOrbTest` and the verifier's `--hidden` flag. Both matched for
17 seconds. Only seats 3 and 4 collected hidden orb 793, with one
10-point award in each skill. All four files retained their expected
type 3 and type 12 contents on replay.

These routes exercise on-foot collection. Vehicle pickup, visible
effects, lifetime statistics and the achievement UI remain unverified.
The session uses per-player collection with no shared-mode toggle.

### 2B · Boss discovery, credit and presentation (TU6)

The TU6 script registration for `cBossInfo.OnKilled` leads to 824129E8.
Its native path updates two controllers, changes gang state, marks the
boss dead and calls 826C88E8. MP16 keeps that path and credits the
active roster's discovery and defeat words. Each peer queues the same
defeat notice from its simulated event. The HUD consumes the queue
without stopping input.

With an extra tracker active, 826C8618 skips boss presentation types
2 and 4 for known bosses. Discovery still calls 824126A8 for the
campaign flag and autosave. Gang and finale presentation stay native.

Logs 642–645 used `-AutoRoom -StreetLevel -EndRoomTest -BossTest` on
four fresh profiles. The probe invokes the boss introduction dispatcher
at frame 180 and the native defeat handler at 300. Every peer credited
all four controllers and unlocked First Blood once. Seat 4 displayed
the toast while gameplay continued. Only the host saved discovery and
defeat in type 15. All 17 world samples through frame 510 matched
with `--skills --boss --seconds 17`. The verifier also rejected logs
638–641, where the probe failed to locate a boss.

The first reload (646–649) rejected a legitimate type 19 record.
82688338 registers the reader 826883D0 and writer 82688468 for this
record. It contains a defeated-boss count and a finale flag. The old
validator treated those bytes as a string length. With the corrected
validator, logs 650–653 loaded the same saves from 642–645. Each peer
saw boss zero revealed and dead at both frames 180 and 300. No encounter
replayed. The host kept the two flags and a count of one. The guests
retained their personal saves without records 15 or 19. All 17 samples
matched with `--skills --boss-reload --seconds 17`.

The simultaneous defeat test appears below. Natural encounter triggers remain untested.
WASAPI failed to initialize on the test machine, so the Agency Director
voiceover is unverified.

### 2C · Catch-up replay diagnostic (TU6, loopback)

Use `-AutoRoom -StreetLevel` on four fresh sandboxes. Add
`-RecordTicks 1800` on Roam-a only. Wait for `record finished valid=true`.
After closing the four games, launch a fresh Roam-a with
`-AutoRoom -StreetLevel -ReplayRun <host-run-id>` and optionally
`-FastReplay`. Use the same loopback Worker. The verifier starts a
campaign without joining a party, disables saves and stops at the final
sample. Pass the four recording logs plus `--seconds 60 --replay <log>`
to `tools/mp16-check-parity.py`. The duration must match RecordTicks / 30.

The recording pairs the host's ordered pad bundles with its vehicle,
explosion and checksum packets by applied tick. It starts at the launch
barrier with the roster, host world prefix, supply mask and personal
profiles. The stream rejects gaps, stale sessions, mismatched input
history and missing one-second samples. Replay uses the same street
route settings as the recorder. It runs every TU6 update, removing
the integer frame sleep and swap interval during accelerated playback.

Logs 654–657 matched through frame 1800, including the district split,
12 vehicle arrivals, four NPC hits and respawn at frame 781. This first
recording contained neutral pads. Log 658 reproduced the 60 samples in
57.68 seconds. Batching simulation updates diverged on all four agents
at frame 60 in log 659 and was removed. Log 660 lacked some comparison
lines due to rate limiting. With the complete frame loop and a dedicated
log budget, log 661 reproduced all 60 samples, the spawn schedule and
input hash 768F11502DD77E9F in 10.85 seconds, excluding campaign load.
These are TU6 object checksum sums with the native manager disabled.

The recorder now holds forward for 1.5 seconds at tick 90 through
the local controller path. Playback only gets the captured actions.
Logs 662–665 contained 44 nonzero host frames. Replay 666 matched all
ten samples, the host position at tick 150 and the final input hash
in 2.35 seconds.

For a six-seat smoke run use `-AutoSeats 6` on profiles a–f and
`-RecordTicks 300` on a. This tests a clustered start. Logs 667–672
contained 45 nonzero host frames. Seat 6 closed after recording and
all five survivors released it at frame 395, matching through frame
720. Replay 673 reproduced all ten samples, the approximately 11.9 m
movement, the spawn schedule and hash 6FF516526E524FF2 in 3.21 seconds.
Use `--seconds 10 --drop 6 --replay <log>` with the six live logs.
Only the live games ran the dropout portion.

#### Accelerated replay output

On TU6, `-FastReplay` and live catch-up now skip Xenos draw commands
and silence the six-channel mixer buffer before submission. The game
still executes the complete frame loop. The graphics thread processes
packets, fences and swaps so the overlay can display progress, pump
the network and feed the next window of inputs. The last picture may
stay on screen until admission. Ending replay, leaving or failing the
join clears suppression without changing the user's audio settings.
The counter measures skipped draw commands, including copies. It does
not imply the GPU is idle. Use this only for simulations independent
of GPU readback. The Windows runtime needs the patched rexgpu import
library in addition to the Xenos modules.

Add `--fast-output` to a parity check with `--replay`, `--late-seat`
or `--reconnect-from` to require nonzero skipped draw and muted mixer
counts, and restoration at the exact end of the replay. Log 961
replayed the recording from 654–657 in 8.59 seconds, matching all 60
samples, spawn ticks and the final input hash. It skipped 8,395,952
draws and muted 1,610 mixer frames. Timing excludes campaign load.

Four live games (962–965) agreed on admission at 1,636. The fourth
client spent 8.15 seconds catching up, skipped 8,837,370 draws and
muted 1,179 mixer frames. The overlay continued updating and the
game view returned at admission. All four matched through 2,250 and
observed movement. Seat 4 left at 2,507 and the three remaining
clients matched through 2,820.

In the six-seat smoke run (966–971), slot 6 caught up in 6.44 seconds
after loading, skipped 4,807,161 draws and muted 1,201 mixer frames.
All six agreed on tick 822 and hash 56C335120DE3A11C and observed
the late Agent move. The logs matched through tick 1,500. The five
survivors removed the controller at 1,543 and matched through 1,860.
These are short loopback tests with different history lengths.
The ten-minute, six-agent live recording is still outstanding.

#### In-memory campaign checkpoint capture

The TU6 port 7940 path is a session restart request. The listener at
8246F570 creates it and 8246FA38 reads a RestartGame token, eight
bytes and a 32-byte name. The apparent 7940 references in 821B6D28
are branches to 821B7940. This path did not provide a dynamic world
serializer.

Instead, the simulation thread walks the two shared record maps
used by 825B8E28. It calls the registered TU6 writers for types 4,
5, 6, 15, 19 and 8 with a separate memory stream. The two boss
writers get copies of their receivers to keep their temporary
bookkeeping private. The type 8 script callback needs the script
interface installed by 825B7D88. Omitting it crashed logs 973–974.
825B7E20 releases the buffer and script references. No checkpoint
calls the disk save coordinator.

Eligible hosts sample at tick 150, every 900 ticks and on changes to
the supply mask at the next one-second boundary. All starting agents
must still be present, alive and on foot outside a race or Rocket Tag.
The capture includes the 682-byte shared prefix, supply mask, current
skills and orb profiles, launch weapon unlocks, seat positions, yaw,
health, tick and input hash. The host round-trips the bounded encoding
and checks the roster and input hash against a recorded world sample
before replacing the previous capture. Use `--checkpoints` with
`--replay` or `--late-seat` on the standard on-foot diagnostic route.

Log 976 reproduced the 654–657 recording through frame 1,800 with
valid captures at 150, 900 and 1,800. The shared prefix does not
include all dynamic traffic, combat, random state or physics objects.
Restoring and proving the tail against a running host is still open.
No live join discards the launch history based on this capture.

Logs 977–980 retained both scheduled pre-admission captures and
matched through tick 2,400. The fourth player joined at 1,657 and
left at 2,629. The three remaining games matched through 2,940.
Recreating the original three-player roster also triggered an
unneeded capture at 2,700. Scheduling admission now disarms the
capture and clears any pending sample. The checker rejects further
captures after handoff. Logs 981–984 repeated the test with captures
retained at 150 and 900. Seat 4 joined at 1,628, moved on all four
machines and left at 2,371. All three survivors matched through
2,700 without taking another checkpoint.

#### Offline checkpoint and replay tail test

On a fresh StreetLevel replay add `-ExportCheckpoint 150` (or another
whole-second tick before the endpoint). Use the **exporting** run ID
with `-ReplayRun <id> -ResumeCheckpoint` in a fresh test profile.
The only replay file copied is `mp16.tail`. It contains the CP16
checkpoint, the endpoint and new-campaign flag, and paired input
and world records starting at the checkpoint. Use `--resume-from
<export-log> --replay <restore-log>` with the original recording
logs and duration in the parity checker.

TU6 initializes some parked cars and the host differently on new
campaigns and loaded saves. A new campaign takes the original launch
path. A saved game uses the checkpoint's world records. After 150
neutral setup ticks the test restores the eight-byte type 6 counter
at receiver offset 32 (825D1AC0 and 825D1AD8), reserializes the
campaign and requires all six records and the supply state to match.
At setup tick 30 it moves agents over 80 m away to their saved
locations so their trackers can start loading traffic. At the
boundary it restores positions and approximate health, then
checks the live TU6 objects against the recorded sample immediately
and every second thereafter. It does not restore agent yaw, animation
state, or the complete traffic simulation. Any mismatch blocks
success. This diagnostic is isolated from network admission.

Logs 992 and 993 exported ticks 150 and 900 from recording 654–657.
Each export matched all 60 samples. Log 996 resumed at 150 with
56 exact comparisons through tick 1,800 and final input hash
768F11502DD77E9F. This exercises the file boundary without saving
simulation time. The later restore matched the campaign and clock
but found 13 of 16 objects in log 995. Preloading districts raised
that to 14 of 16 in log 997. The diagnostic now rejects the first
incomplete sample immediately. Doubling setup to 300 ticks in
log 999 produced the same 14 objects. The tick-900 packet was
missing local matches for host cars 25 and 27. Car 21 joined the
packet selection at 902 and was outside the tick-900 set. The
diagnostic keeps 150 setup ticks, queued at most eight at a time.
With that queue limit, log 1000 matched all 56 samples and log
1001 rejected the incomplete set immediately at tick 900.
Recreating traffic after the agents have split up remains open.
Live admission still uses launch history.

### 2C — successive late seats from launch history (experimental)

In F8, host a room with at least two players in consecutive seats
starting at 1. Leave one or more seats open at the end of the roster.
Select **Allow late joins** before starting. Leave this
unchecked to keep the usual private lock at launch. Keep everyone on
foot near the Agency pad with its center clear. Each newcomer in turn finds
the room, chooses a preset and readies up. Stay in the room until the
new agent appears. An unsuccessful replay requires leaving the room.

By default the host keeps at most 9,000 input and world pairs from launch in memory. The
public room closes to new joins when full, on departure of an active
player or on expiration. Catch-up must finish before the five-minute
limit. A new guest downloads a paged launch manifest, pulls windows
of 16 ticks, replays as the host with saving disabled, and submits its
own skills, weapons and orbs alongside a recent input hash and object
checksum. The host checks both before scheduling a roster change 45
ticks ahead. All games allocate the character on the same guest tick,
with space reserved at load for each vacant seat up to eight models.
The new owner switches camera, controller and world role without
restarting the simulation. Later arrivals replay each earlier roster
change at its original tick, including the new agent's preset, skills,
weapons and orbs. Missing roster packets trigger a retry before the
replay can advance across that tick.

This is the replay portion of 2C. Full rooms can now opt into a
single reconnect instead (see below). For the experimental rolling
window see [TU6 checkpoint controls](#tu6-checkpoint-controls).
A slow machine can fail to catch up.
The checks cover tracked objects and inputs, not every AI
or Havok internal. Spawning away from the landing pad, while driving
or during combat is unverified. Test on a trusted network.

#### Returning to a full room

A full room with at least three players can enable **Allow one
reconnect** before launch. The guest must use the same online
identity, find the same room and ready up again. The room stays
public during the five-minute window. A different player can occupy
a directory vacancy, but the host checks the original player ID
before serving history for a vacated seat. This does not reserve
the seat in the directory. Host migration is unsupported.

The host keeps recording when one guest leaves. The returning game
replays the original full roster and the departure. The live host
verifies the replay before granting a new admission tick. The engine
clears the previous eviction at that tick, initializes only the
returning seat's delayed inputs, and rejects packets from earlier
ticks. The Agent returns at the launch pad. This is a fresh spawn,
so a car and combat state are lost. See the later orb reconnect tests
for recovery of unsaved skills and pickups.

For a local test choose a fresh run name. Launch a through d with
`-Run reconnect1 -AutoRoom -StreetLevel -ReconnectTest`, close one
guest after the first movement and wait for its controller removal.
Relaunch that guest with the same arguments. This test explicitly
reuses its isolated profile and identity. Use the original guest log
as a separate argument and include the replacement in the live logs.

```powershell
python tools/mp16-check-parity.py --reconnect-from $original --seconds 120 @live
```

Logs 926–930 matched all 120 seconds. Slot 3 detached at 411 and
returned at 2,221. Logs 931–935 exposed a failure for slot 2.
Guests controlling slots 3 and 4 mistook their host camera pointer
for an occupied second tracker. They now restore TU6's slot 2
factory conditions during that spawn and keep their selected cameras.
Logs 936–940 matched all 120 seconds with slot 2 detached at 409 and
returning at 2,113. Logs 941–944 also passed a two-minute late join
with seat 4 entering at 2,076.

A longer run (945–949) exposed a delay in remote position reports.
After seat 2 left at 1,250 and returned at 3,266, the host ignored
the new process's packets until 4,573 because its sequence counter
had restarted. World checksums and tracker positions agreed during
that gap. The returning guest now uses the upper half of the packet
sequence range. The host rejects old packets and the parity check
requires the first frame-matched report within 30 ticks of admission.

In logs 950–954 seat 2 detached at 1,324. All four games agreed on
tick 3,333 and input hash 318A067DA57B5570 at admission. The host
and both other guests measured 0.00 m error on that very tick.
All four matched through frame 3,900 (130 seconds), including the
returning Agent's movement.
These were controlled window closes on loopback.
A connection loss with a long directory grace period may take longer.

#### Joining a room with a spare seat

For a repeatable loopback run start profiles a–c with
`-AutoRoom -StreetLevel -JoinTest`, then start d with the same flags
after the host has moved. For six, add `-AutoSeats 6` to every launch,
start a–e and launch f after movement. Wait at least 15 seconds after
the late agent spawns, close that instance and keep survivors running
another 12 seconds. Pass the logs to `tools/mp16-check-parity.py` with
`--late-seat 4 --drop 4 --seconds N` (use 6 for both seat arguments in
the larger test). N counts from host launch, must include at least ten
seconds after admission and must end before the departure.

After the position sequence fix, logs 955–960 matched through tick
2,460. Seat 6 entered at 1,811 (hash 2806B8D1F1969056). All five
peers measured 0.00 m error for that tick and observed the Agent
move. They removed seat 6 at 2,473 and matched through 2,790.
This was a late join into a spare seat, not a six-seat reconnect.

Six-seat diagnostic logs 678–683 matched through frame 4,140. Slot 6
entered at 3,699 with input hash 75AA139BCE56B996, moved about 11.9 m
and departed at 4,242. All five survivors matched through frame 4,560.
Catch-up took about 78 seconds with six instances sharing this machine.
This run preceded the interactive host option and automatic privacy
change on admission.

Four-seat logs 684–687 used the updated launch flag and room closure.
The host moved before the last game started. All four recorded the
same spawn at 2,463, hash 6BD61311BE028D06, and about 11.6 m of new
agent movement. All 98 object comparisons through 2,940 matched.
Slot 4 left at 3,116 and the three survivors matched through 3,420.
The first pose datagram still described the replay host at handoff.
The send now waits for the first live tick. In logs 700–703,
all three peers measured 0.00 m error at 1,918, one tick after
admission at 1,917. Their subsequent frame-matched observations also
agreed during movement. Compare tracker positions with other trackers
since they can lag the character by a step. All four games matched
through frame 2,400, released seat 4 at 2,585 and the three remaining
games matched through 2,910. The revised checker rejects logs 684–687
for the original 14.33 m handoff error.

### 2D — six streaming regions and guest memory

Run profiles a–f on the loopback Worker with
`-AutoRoom -AutoSeats 6 -StreetLevel -BubbleTest`. This raises the
cap for the test only. The ordinary setting remains four. Starting
at tick 150, one agent moves to a new supply point every 150 ticks.
The supply table is sampled in a fixed order to maximize distance
from existing leaders. At 1,050 all five return to the Agency.
Use `python tools/mp16-check-parity.py --seconds 38 --bubbles @logs`.
The check requires an identical route, leader masks, actual enabled
tracker bits, zero visibility-grid clamps and complete checksums.
The game samples committed pages every ten ticks. The title counter
overlaps the heap measurements and the physical views alias the
same backing memory, so neither is added to the combined number.

Logs 688–693 matched through tick 1,140 but rate limiting dropped
memory readings. With a separate log budget, logs 694–699 matched
all 38 checks with complete sampling. Sampled peak MiB across six
instances (maximum per process, measured at the same tick for
virtual plus physical) were as follows.

| Enabled trackers | Title | Virtual | Physical | Combined |
| --- | ---: | ---: | ---: | ---: |
| 2 | 496.14 | 173.63 | 363.36 | 536.93 |
| 4 | 496.29 | 173.63 | 363.44 | 537.07 |
| 6 | 496.77 | 174.01 | 363.55 | 537.55 |

The runtime reported no fixed title budget. These are sampled
commitments over a short run. They cannot establish how much free
space remains inside a preallocated TU6 pool, or whether a long
session can sustain six districts without eviction.

The 18-entry TU6 crowd recycler now gives each active region an
equal share when the list is full. It reclaims eligible entries
from the largest region over its share first, preferring greater
distance within that group. Unused places remain available to
other regions. Audio culling remains open.

Use `--crowd-quota` in place of `--bubbles` to include a full-list
test. Logs 704–709 matched through frame 1,140. With six leaders the
guest hook saw an isolated test list with one member 60 m from seat
one and 17 close to seat three. The most distant of those 17 was
ineligible. All six games selected the next furthest member of that
group on all ten checks. The test never inserts test controllers into
the city. It verifies selection but does not demonstrate a natural
recycle under load. District preparation, traffic and population
visited every leader and the rotating crowd source covered seats 2–6.
The sampled six-region peak was 537.52 MiB in this run.

### 2D — traffic requests and physical vehicle updates

The call to 82579350 handles three ambient vehicle counts in r5–r7.
82579114 subtracts existing vehicles from 32. MP16 divides that
allowance between active streaming leaders in slot order, assigning
one extra place to each of the first leaders until the remainder
is exhausted. Each simulation tick snapshots observed vehicles by
nearest leader. The hook reduces the largest pending count first if
the requested total exceeds the region's remaining share. This does
not remove existing cars or cap player-created vehicles. It limits
requests based on observed bodies, not all pending allocations.

Independently, a world packet has space for 12 vehicle records.
Occupied vehicles take precedence, then places go to regions with
the fewest selected cars. Empty shares flow to other districts.
Above twelve occupied cars the host cycles through sorted vehicle
IDs. Headless tests cover uneven districts, occupied cars and
sixteen-way contention.

Use `--traffic-budget` with the on-foot split tests. In logs 710–713,
four games matched through tick 1,800 with 16 samples under packet
pressure and 12 shared vehicle arrivals near the docks. At tick 330
the Agency received six of nine available records and the docks six
of seven. This run preceded the ambient request cap. Six-seat logs
714–719 included the cap and matched through tick 1,140. Six samples
had packet contention but no ambient request reached its limit.

Adding `-DocksSlot 6` to BubbleTest sends the second player to the
sixth destination and the last player to the docks. Logs 720–725
matched through tick 1,140 with 12 samples under packet pressure.
No native request exceeded its regional allowance on this route.

To force the native admission limit, launch profiles a–d with
`-AutoRoom -StreetLevel -TrafficTest`. This uses an eight-car request
budget on the local Worker. Existing vehicles are left alone. All
four processes must use the same flag. Use `--spawn-quota 8` in the
parity checker to compare each reduced request across the four games.
Use `--spawn-quota 32` to require natural pressure in a standard run.

Logs 726–729 on the reduced budget matched all 121 suppressed requests,
14 samples under packet pressure, nine vehicle arrivals at the docks
and the respawn on frame 791. All 60 comparisons matched through 1,800.
The first suppressed request was at 310 with four active cars.
By 450 the docks had six active cars. This is an admission limit,
not an instantaneous maximum on traffic already in flight.

```powershell
python tools/mp16-check-parity.py --street-level --spawn-quota 8 --ai-probes --regions --districts --docks-vehicles --indexed --population --seconds 60 @logs
```

### 2D-1 · Local spatial wave cutoff

TU6 checks queued one-shot effects against the local X3DAudio listener.
At 0x822754BC, before the bank reference is taken, a valid spatial wave
over 250 m away takes the guest completion path at 0x822755A4. That path
updates the completion byte and recycles the entry. Playing voices, loops,
nonspatial sounds and unknown positions keep their original handling.

For a repeatable four-client test, launch the street route with
`-StreetLevel -AutoRoom -DocksSlot 2` on all four and add `-AudioProbe`
only on a. This offsets a copy of the listener by 600 m for one eligible
effect on the loopback test. It leaves the camera and audio device alone.
Use `--audio` instead of `--audio-probe` to require an unforced skip.

```powershell
python tools/mp16-check-parity.py --audio-probe --street-level --npc-hits --water-entry --ai-probes --regions --districts --docks-vehicles --indexed --population --seconds 60 @logs
```

Logs 742–745 matched through frame 1,800, including 12 vehicle arrivals,
four NPC hits and a respawn at frame 781. All listeners retained nearby
waves. The host skipped the controlled 655.89 m effect and then retained
effects at 38.49 and 68.49 m. No unforced distant skip was observed.
The test verifies queue decisions and simulation parity. It does not
establish audible dialogue quality or voice-pool savings under load.

### 2D-2 · Rocket Tag ownership

In a running TU6 room with verified Free-For-All and Getting Busy enabled,
the host can toggle **Rocket Tag** in F8. The HUD names the current owner.
The first active seat starts with the tag. A positive blast or firearm hit
on the owner from another active agent transfers it to the shooter.
These are the damage types checked by TU6 at 0x82229990. The host reads
the source controller at damage record +104. It uses the lowest seat for
simultaneous hits and allows one second of immunity after a transfer.
Ending the round restores the room's PvP setting. A departing owner gives
the tag to the first remaining seat.

Frame byte 11 uses bit zero for PvP and bits 1–5 for the one-based owner
(zero means inactive). That keeps ordinary sessions byte-compatible and
includes tag changes in repairs, history, input hashes and recordings.
Use the same build on every client. Older clients reject tagged frames.

The overlay equips the DLC TagRocketLauncher for all active participants.
Frame byte 11 bit 6 selects this loadout. Each client resolves the profile
locally and uses TU6's minigame inventory routines to set aside and restore
weapons. The host sends the two explosion entity references as seat and
entity-kind codes in the upper bytes of the existing source field.
TU6's 16-bit source stays in the low half. Native mission entry, timer
and trophy flow remain separate from this overlay.

Pass `-AutoRoom -StreetLevel -TagTest` to each of four loopback instances.
This copies the installed Free-For-All directory and matching header into
each isolated profile. The first round injects scoring events using live
controller links, including one during immunity. In the second round
Agent 4 aims down and fires the starting pistol through the normal pad
path. The DLC route regroups at 1,260 to allow a longer docks firefight.
Its traffic differed from the route without DLC, including no observed
vehicle water entry in logs 754–757.

```powershell
python tools/mp16-check-parity.py --tag-test --street-level --npc-hits --ai-probes --regions --districts --docks-vehicles --indexed --population --seconds 60 @logs
```

Logs 770–773 matched Agent 4's 2.5 damage to Agent 1 at frame 1,570
and transfer at tick 1,571. The fourth log lacked the first two checksum
samples, so this run only verifies the tag events.

Logs 774–777 repeated the live hit at 1,570 and transfer at 1,571,
with all 60 comparisons matching through 1,800. All four games matched
the 1 → 4 → 3 → 2 controlled round, the live 1 → 4 round, both PvP
restores, 13 vehicle arrivals, 152 NPC hits and the respawn at 1,208.

The third round starts at tick 1,800 and returns the weapons at 2,100.
Logs 786–789 matched all 75 comparisons through frame 2,250. Agent 4's
rocket exploded at 1,939. All four games credited the same blast damage
to Agent 4 at 1,940, including 98.23588 to Agent 1. The tag passed to
Agent 4 at 1,941. All four copies of each agent equipped the launcher,
emptied the temporary inventory and recovered their original primary.

```powershell
python tools/mp16-check-parity.py --tag-test --launchers --street-level --npc-hits --ai-probes --regions --districts --docks-vehicles --indexed --population --seconds 75 @logs
```

### 2D-2 · TU6 rooftop and road standings

In the host's F8 room panel choose a race, then travel to its start.
Select Off to end the race or clear results before restarting the same
course. Rocket Tag and races are mutually exclusive. The selector lists
only courses registered by the current TU6 campaign scripts. The isolated
test with both installed packs registered 35 missions and 951 gates per
copy. Without the optional test pack the same launch listed Rooftop 10 only.

The host tracks up to 16 physical Agents on the registered route, starting
at gate zero. Each living Agent must reach each gate in sequence, on foot
within 4 m for rooftops or in a vehicle within 9 m for roads. These radii
are MP16 rules. The board ranks by checkpoints, then distance to the next
gate, with earlier finishes first and seat number breaking ties. The host
sends the course, order and per-seat progress in 33 optional bytes per
input frame (1,366 bytes total at 16 seats). Clients display their own
distance to the next gate even when the room panel is hidden. Drivers
see a direction arrow relative to the chassis and a turn angle. On foot,
or without a usable vehicle heading, the panel shows coordinate offsets.
This is an MP16 competition over campaign routes. Native mission timers
and local rewards remain separate.

Use four isolated launches with `-AutoRoom -StreetLevel -RaceTest` and
distinct names on one loopback Worker. The test stages real bodies six
ticks apart at each of Rooftop 16's 17 gates and switches to Road 14
with everyone still on foot. It exercises scoring and replication, not
player navigation or driving a road course.

```powershell
python tools/mp16-check-parity.py --race-test --seconds 120 @logs
```

The earlier runs below used inverted course labels and eligibility.
They tested world synchronization and standings only.
Logs 810–813 matched all 35 start positions and 66 board changes.
All four Agents finished in order 4, 3, 2, 1 by tick 619. Course 33
cleared the standings at tick 721. The four games stayed up through
frame 1,290. The run found three failure paths during development.
The TU6 crowd grids now allocate 8,192 links each in MP16 and check
for exhaustion. The legacy XL leaderboard reader tolerates an empty
result. The facing check at 821C19B0 resolves the chosen tracker
against the entire roster and skips detached trackers.

**Original failure (810–813).** The strict command above reported
matching standings and then failed on the traffic checksum at frame
510. Agent hashes matched through the finish, then differed at 780.
Logs 814–817 tested delaying ambient requests for 12 frames after
a jump over 180 m. The first traffic difference moved to frame 570
and Agent differences still appeared at 780, so that change was
removed. Keep the world checks enabled when investigating this route.

The build before the traffic fixes also passed the four-seat Rocket Tag and city regression
in logs 818–821. All 75 world comparisons matched through frame 2,250,
including the split and regroup, 13 vehicle arrivals, 152 NPC hits,
respawn, live tag transfers at ticks 1,571 and 1,941 and weapon restore.

### Race traffic and pedestrian searches

Logs 854–857 matched 1,838 spatial queries by center, radius and
result count. Logging the node IDs in 858–861 showed different lists
at tick 172 for identical inputs. TU6 writes search results into the
index's shared array. In MP16 the crowd filter at 82375450 now owns
a private result buffer until it finishes reading the IDs returned by
82AADA80. The index and the node data remain shared.

Logs 862–865 and 866–869 then matched through the course switch.
In both runs all guests paired host car 88 with local car 89 at the
same spawn point. The first correction moved the wrong car 21.6 m
at tick 1,120 and the world checksum differed at frame 1,140.
For equal spawn distances the matcher now prefers the nearest live
position, then matching creation ID, then the lowest local ID.

With both fixes, logs 870–873 passed the strict 120-second run through
frame 3,600. All guests paired cars 88 and 89 correctly. All 35 course
starts, 66 leaderboard changes and 120 world samples matched.

### TU6 course types and seated driving

Course 6's second gate is 358 m above sea level. The first driving
fixture (874–877) exposed that the selector had the types reversed.
TU6 function 8222F9B8 resolves bit 0 at race +504 to string 2165
when set and 2166 when clear. Logs 882–885 confirmed the localized
strings Road Race and Rooftop Race respectively. The selector, HUD
and host now use that mapping.

For Road 14 use four isolated launches with
`-AutoRoom -RaceTest -DriverTest` and run

```powershell
python tools/mp16-check-parity.py --race-test --driver --seconds 40 @logs
```

Agent 3 enters a garage vehicle using the regular Y input. The test
moves its chassis to the first three registered gates at ticks 540,
600 and 660, then accelerates with normal input. It covers scoring,
movement and recovery. Driving the entire course remains untested.
Logs 882–885 matched all five board changes and 40 world samples.
Only the driver earned credit. The car reached 13.77 m/s at tick 750,
wrecked at 900 and the driver respawned on foot at 990.

**Rooftop 16 before the district merge fix.** Logs 886–889 matched all 70
standings changes through the 17-gate finish and the Road 14 reset.
All recorded Agent hashes matched through frame 1,200. The strict test
failed on car 66 at frame 690 for slots 3 and 4. Its first logged
position difference was 0.001 m at tick 679. Car 74 later spawned
with different health. Keep the full world comparison enabled.

Logs 890–893 showed car 66 spawned identically but steered differently
at tick 678. In 894–897 the first divergence was the last update of
the secondary crowd view at tick 171. Once the two districts merged,
the remote district selector returned zero and two machines kept a
local camera in the secondary view. The hook now anchors that view to
the host for the final pass. Unknown views are still left alone.

With the host fallback alone logs 898–901 matched all 545 traced grid passes,
27,019 cell updates and 467 vehicle motion samples. All four games
agreed through the 17-gate finish, the Road 14 reset, 70 board changes
and 75 seconds of strict world checks.

The Road 14 release repeat (902–905) passed. Rooftop 16 failed again
at 690 without tracing (906–909), then passed with lighter tracing
(910–913). Reading the roster a second time during projection still
allowed the job to see a different transform. The crowd hook now
captures the two actor transforms when TU6 prepares the trackers at
82379BA0 and uses the copies during projection at 8237A5D0. Each
pass resets the copies. Session checks prevent reuse across rooms.

Two fresh four-player rooms on the release build without tracing
(logs 914–917 and 918–921) passed 120 seconds each through frame
3,600. Both runs matched all 35 starts and 70 standings changes.
Agents finished Rooftop 16 in order 4, 3, 2, 1 by tick 649 and
reset on Road 14 at 721. All 120 host checksums were identical
between launches. The checks cover the tracked Agents and selected
traffic, not the entire city.

The same release build passed the Road 14 repeat (922–925) through
frame 1,200, including all three driver credits, movement, wreck and
on-foot recovery. The nine focused headless tests also passed.

### 2E · Base game streaming trackers

The base registration routine at 825034C8 loads the streaming manager
at 82DE2338. Like TU6 it iterates two 160-byte records from manager
offset 288. The shared hooks now select that global and the fade
constants by build. Eleven paired functions have identical instruction
skeletons. The base constructor at 82134BB0 uses dedicated allocation
helpers for its two 24-byte tree heads. Its transform, trees and flags
still start at offsets 48, 112, 124 and 136.

Run `./tools/test.ps1 -Filter "mp16_guest|guest_layout|guest_isolation"`
after generating both builds. The base guest test runs the original
tracker constructor, registration, activation, release, destructor,
proximity and fade routines. It exercises all 16 membership bits on
one sector and checks the controller lists and tree allocations after
teardown. The node allocators, free callbacks and work queue are test
doubles. These are isolated guest tests. The base game still has no
live MP16 launch path.

#### Registration and private event tables

825034C8 (base) and 82566D60 (TU6) attach the controller's tracker
reference at different offsets. The registered target is at 5388 in
base and 5280 in TU6. Both load five initial skill levels. The TU6
host implementation previously read 82E38AFC instead of the native
82C38AFC. The profile application that follows registration hid the
difference on fresh agents. The address verifier now checks the
upper and signed lower immediates, the tracker field, skill virtual,
getter, and registration result on both pinned images.

The base-game member binder at 824F6098 registers remote listeners
3 and 16. TU6 at 82556C10 also registers 25. Both use bank one at
event manager offset 36. TU6's remote dispatcher additionally looks
in the shared tree at 60. The bindings use separate layouts for
controller and member links, the data buffer and the ready flag.
The guest tests compare the private binder against each native map
and detach in mixed order. The base test covers 16 tables and TU6
covers six. Synthetic member tables do not exercise a saved base-game
campaign or its remote dispatcher.

Worker build 3 now supports separate base and TU6 host-routed rooms.
The guest and build must both match. The MP16 service tests exercise
four, six and 16 synthetic seats in each pool, slot reuse, and refusal
of mixed versions in both directions. This does not enable base-game
clients to launch MP16. The executable still gates live play to TU6.

### TU6 regression after the shared binder changes

Four live games in one local Worker room matched all 60 one-second
samples through frame 1800 on the scripted district route both before
(logs 1002–1005) and after (1006–1009) the skill address correction.
All 12 observer directions passed. The games agreed on 12 vehicle
arrivals, four NPC hits on seat 2 and its respawn at frame 781.

A separate four-game driving run (1010–1013) also matched through
frame 1800, including 35 course starts, five leaderboard changes,
seat 3's wreck at frame 900 and its return on foot at 990. This run
uses staged gate crossings and ordinary driving input. A full road
race driven between gates remains open.

The Release build, 12 focused tests, 451 address checks and all
517 Worker tests (Node 24) passed. The Worker was tested locally.

### Base-game input banks

Eight paired input routines have identical instruction skeletons.
The native apply-pad loop reads its bound from 82DE2920 on the base
game and 82E79D98 on TU6. The verifier checks both addresses against
the instructions in the pinned images.

The base guest test constructs all 16 providers with two banks each.
It passes a distinct negative action to each seat, then releases the
odd seats while skipping the even ones. It checks all 80 action values
and both edge flags per seat. This covers native playback in guest
memory. Physical input capture and controller routing still need a
live base-game session.

### Base-game player creation

The base build now binds the controller tick and release, transform
setup and three pool hooks. Seven guest calls cover member creation
and reset, controller creation and registration, positioning, activation
and display. The base name starts at member +416, the spawn matrix at
controller +4912 and the costume at +5361. TU6 uses +424, +5296 and
+5967 respectively. The image verifier follows the native registration
call to check both paths that supply the transform.

The base fixture runs the guest constructor, reset and controller
factory for 16 members. It checks the published controller, links and
listener maps before mixed-order detach. The fixture supplies the
entity allocation and string operations. The native position setter
updates both history matrices and the physics position with the Havok
call stubbed. These tests do not run the full level spawn sequence,
asset loading or controller teardown in a live base campaign.

The display test covers both an unowned character and the indirect
controller link at +5148. The Release build, all 12 focused tests and
461 image checks passed. Four live TU6 games (1014–1017) in one room
matched through frame 1800, including all 12 observer paths, presets,
12 vehicle arrivals, four NPC hits and the frame 781 respawn. The
scripted district route exercised synthetic targeting probes and
recorded zero natural targeting queries.

### Camera ownership on both builds

The base camera allocation is 7584 bytes and TU6 allocates 7632.
The shorter camera_bytes spans used for recovery remain unchanged.
The player camera flag, active mask, ownership links, manager and
input flag now come from the build layout. The base spectator switch
calls 82284CB8. The similar routine at 82284D60 selects by camera
state instead of controller ownership.

Both guest tests insert 16 cameras into a manager list, attach one
to each controller, check exhaustion, then switch through the 15
guest views in nonsequential order. They exercise native list
insertion, attachment, player publication and camera selection with
the same local view helper used during launch. They verify that only
the selected camera is active and all tracker pointers survive.
Allocation, camera effects, observer registration and follow targets
are supplied by the fixture. Live base play was gated at this stage.

Release built successfully. All 12 focused tests and 475 image checks
passed. In the four-game TU6 driving run (1018–1021), all three guest
views matched their intended camera. All 12 observer paths passed
through frame 1800 and the other three games observed seat 3 driving
and exiting. All games agreed on the staged race results, wreck at
900 and respawn at 990. The respawning model was still disabled at
age 120 and enabled at age 300. The 60-second comparison passed.

### Base-game controller queries and gang alerts

The base build now binds nearest and indexed controller lookup,
crowd recycling, district skill, gang events, rating changes and
decay. The native indexed lookup is at 825042D8, called by the
district rule at 825103F8. The base crowd candidate reads eligibility
at +2697. The corresponding TU6 field is at +2689.

Base gang ratings start at +80, active bytes at +88 and district
dispatch at +12193. TU6 uses +84, +92 and +12209. Only TU6 checks
the pause byte at +80. The reset caller owns the controller in r29
on base and r30 on TU6. Both enforcer callers pass the bank from r25.
The base type-zero event at 823C69E8 directly updates ratings without
the two controller eligibility queries made by TU6.

The base guest test compares 720 native decay passes, exercises the
type-zero event across all 15 remote seats and checks dispatch to
seat 16 with adjacent data intact. It compares native indexed,
nearest and crowd lookups with the expanded algorithms, including
a distance tie and all four eligibility combinations for two
candidates. Virtual controller positions and alert notifications
are supplied by the fixture.

Release, 12 focused tests and 504 image checks passed. Four live TU6
games (1022–1025) in one room matched through frame 2100 on all 12
observer paths. They agreed on nine gang timers, three scripted alert
owners, 12 vehicle arrivals, four hits on seat 2 and respawn at frame
781. Seat 3 left on frame 3029. All three survivors cleared its alert
at 3030, retained the seat 2 and 4 alerts and matched through 3330.
The nearest and crowd probes passed. No natural nearest-controller
calls were observed, so enemy acquisition of seats 3 and 4 remains
unverified. Live base-game play was gated at this stage.

### Base world synchronization

The vehicle tick, water query, explosion dispatch and entity removal
hooks now have base bindings. The chassis is at +676 on both builds.
The base wreck byte is at +3056 and TU6 uses +3040. The two motion
vtables have the same transform and velocity slots but different
function addresses. The base respawn event at 83071034 sets controller
state at +5912, where TU6 uses +8052.

Both guest tests run the native rigid body move, matrix conversion,
velocity setters, point explosion wrapper and checksum pass. The tests
supply the physics notification, blast dispatch, critical section and
per-object checksum callbacks. The base test also passes a respawn
transform through the character handler to the controller and checks
the physics arguments, state and position history. Its two water
texture samples differ while the mean height stays fixed. The base
game lacks the TU6 option to skip wave sampling. MP16 uses the mean
for open water in both builds.

The Release build, 12 focused tests and 532 image checks passed.
Four TU6 games in one local room with the eight-car request limit
(logs 1026–1029) matched all 121 reduced requests, nine arrivals,
three NPC hits, two explosions at frames 700 and 701 and seat 2's
respawn at 791. All 12 observer paths and the 60-second world
comparison passed.

The standard traffic run (logs 1030 to 1033) passed the water-entry
check. All four games matched 12 arrivals, four NPC hits, seat 2's
respawn at frame 781 and the streaming transitions. All 12 observer
paths passed and world checksums matched through 60 seconds.

### 2E continued with input handlers and the streaming grid

The stock input banks start at manager +7712 in both games. Each
build's native constructor now runs in tests for all 14 cases. They
cover 12 vtables and three allocation sizes. Both banks have separate
button state for all 16 seats. Opening placement checks the build's
position setter, body pointer and dirty flag range.

Four live TU6 games (1034 to 1037) each initialized 78 actions and
132 handlers. All three observers saw seat 3 drive and exit. The
four games matched the wreck at frame 900, respawn at 990, five
leaderboard changes and the first 60 seconds of world checksums.
All 12 observer paths passed. The road gates were scripted.

Base code generation now calls the external tracker update at
821317C4 with the manager in r31. The grid hook at 82137454
redirects r25 before the first cell read. The native grid test
checks 16 distinct cells, bounds and intact radius and scale fields
on each build. Release built, 534 image checks and 12 focused tests
passed. The remaining bindings were still pending at this stage.

### 2E crowd views and district traffic

Base now has 15 city and crowd hook sites, nine district hook sites
and a district spawn wrapper. The verifier checks both native calls
to the district lookup, the map field and the three references to the
two crowd view pointers. The two builds use different view arrays.

The native crowd publisher test supplies controllers at the generated
hook boundaries. It checks controller and tracker positions for one
region, two regions and one again. The district test rotates seats
2 through 16 through the second pointer in the native loop, checking
the positions and bank numbers without changing any tracker ID.
Release, 12 focused tests and 564 image checks passed.

The TU6 crowd regression (logs 1038 to 1041, before adding the base
district hooks) matched all 12 observer paths and 60 seconds of world
checksums. Each district pass visited all four seats. Every game
reported the same regions, 161286 character queries, 175991 vehicle
queries and 20416 entity queries. The pedestrian, center and owner
sites did not fire. Natural target selection above seat 2 remains
unverified. These live results cover TU6 only.

### 2E spatial queries and tracker ownership

Base now allocates the same expanded crowd link capacity as TU6 and
guards an empty free list. The allocator differs, so the verifier
checks the capacity source, link stride and head operations in each
image. Native grid insertion updates the per-cell list at +56 on
base and +28 on TU6. The guest tests verify those lists and counts
after a successful cell lookup. Both builds ran native bounds and
query routines over 1,024 points. A second three-point query left
the first result and the original scratch buffer intact.

The nearest-tracker hook uses the controller that owns the selected
tracker. In both builds, native facing tests visited all 16 controller
slots and took the no-target exit after each detachment. The guest
test extractor now carries conditional hook declarations. Population
sampling accounts for the base character's controller +32 link.
Release, 589 image checks and all 12 focused tests passed.

One TU6 room with six live guests (logs 1042 to 1047, host included)
matched through 38 seconds of split and regroup. All 30 observer paths
passed. No visibility clamps were recorded. With six active trackers
the combined virtual and physical peak was 537.71 MiB. The five
survivors released seat 4 at frame 1375 and agreed through frame 1680.

### Base game supply and personal save routines

Both executable fixtures now run the native controller and skill
serializers with preallocated buffers. They round-trip the 51-byte
skill payload and verify the record checksum, the 0x19000 writer limit
and rejection of repeated unlocks across both 40-point supply banks.
The base game writes version 4 and TU6 writes version 6. The later retail loopback tests exercise both formats separately.

In one four-player TU6 room (1048 to 1051), seats 3 and 4 unlocked
different supply points and respawned at frame 389. All games agreed
on their levels and XP through frame 1800. The docks run (1052 to
1055) matched four NPC hits, vehicle movement, water entry and respawn
at frame 781. Each of the four saves contained its own skill payload.

Reloading copies of those four profiles without skill overrides (1056
to 1059) added the host's 682 world bytes to each 5506-byte guest save
in memory. All four agreed on both supply unlocks, independent respawns
and distinct skill levels and XP through 60 seconds. All 12 observer
paths passed. These runs used one local Worker and one room per run.

### Campaign and replay formats

The selected executable determines the expected save version. Retail
version 4 uses a 378-byte type 15 boss record and a 19-entry catalog
with a 112-byte stride. TU6 version 6 adds 21 boss flags and has 24
entries with an 88-byte stride. Both native boss writers and both
weapon writers ran against fixture data. Weapon records matched the
multiplayer writer byte for byte, including all three equipped slots.
The six retail records total 661 bytes in the live save from run 1096. TU6 uses 682 bytes.

The lobby opening and replay manifest distinguish builds even for
empty worlds. TU6 retains opening type 10 and manifest version 1.
Retail uses opening type 12 and manifest version 2. Tests reject
mixed saves, lobby openings, replays and checkpoints. The address
verifier checked 633 entries, including the six writer slots for both
games. Retail multiplayer is now available for loopback testing.

TU6 logs 1060 to 1063 matched through frame 510. All four launch
manifests and sandbox files matched the distinct weapon unlocks and
equipment. The host began shutdown at tick 424 and had received all
three guest confirmations by tick 515.

### Per-agent pickup filters

The retail collector compares r10 with both members and keeps the
bank in r28. TU6 uses r8 and r26. Retail walking uses r9 for the
pickup and driving uses r30. TU6 uses r30 in both queries. Both guest
fixtures execute the walking and driving queries for each bank, with
a fixed grid cell and a filter that rejects an already collected orb.
The address verifier checks the manager load and the indexed byte
clear preceding the effect call. All 650 checks passed.

Seats 3 and 4 in one TU6 room collected agility orb 496 at frames 182
and 272 (1064 to 1067). Seat 3 returned at 360 without a second award.
Only those two files had the pickup and 20 agility XP. Replaying the
route with copies of all four saves (1068 to 1071) gave no additional
awards. All four peers agreed through frame 510 in both sessions.

### Save coordination and shutdown

Both games call their completion handler from the no-write path as
well as after closing a file. The shutdown barrier accepts only the
latter call site, with return addresses 82673ACC and 826EFCEC. The
verifier checks the reason lookup, action store, busy byte and both
callback paths. The two native fixtures run a busy request and then a
mode 2 request with account saving disabled. They verify the busy
request changed nothing and the no-write continuation cleared the
flags and invoked completion once. These tests do not perform disk I/O.

Position, vehicle, targeting and logical tick reads now select the
running layout. The retail call table includes the original target
lock handler. The TU6-only Rocket Tag loadout remains to be ported.

After this change the four-player hidden orb run (1072 to 1075)
matched through frame 510. Only seats 3 and 4 collected orb 793.
Their saves recorded 10 XP in each skill and no duplicate award.
All four file-close callbacks arrived at frame 511 before room exit.

### Boss credit and campaign presentation

Retail stores discovery at controller +4468 and the statistics pointer
at +4888. The low defeat word is at statistics +196. TU6 uses +4492,
+5248 and +364. Each native discovery fixture visits all 21 bosses
twice, preserves unrelated flags and observes one save request per
boss. The verifier checks both native defeat stores, the presentation
call to discovery, the two dossier pointers and the video enable byte
after each of the four movie singleton lookups.

The scripted four-player TU6 encounter in logs 1076 to 1079 matched
through frame 510. Discovery and defeat credited all four players.
Only the host's file recorded the world change. This test invokes the
game's encounter handlers directly. It does not test a natural trigger.

Reloading those four files (1080 to 1083) preserved discovery and
defeat on every peer without repeating either event through frame
510. All 12 focused headless groups and 690 pinned-image checks
passed. The 10 Worker tests also passed, including isolation of retail,
TU6 and standard co-op. The 16-seat Worker cases simulate routing
without launching game processes.

## 2E · Four-player retail loopback

Use four separate launches with names a through d and a local Worker.
For example, start the host using
`tools/mp16-instance.ps1 -Base -Name a -AutoRoom -StreetLevel`.
Retail profiles live under `build/online-instances/mp16/base/runs`.
The launcher leaves out TU6 and its downloadable modes. Both games
use protocol build 3 in separate guest pools. Standard co-op still
advertises at most two seats.

The initial retail run (1084 to 1087) exposed the two-seat cap in the
client. After fixing that, all four joined but stopped at the skill
barrier. The live player vtable at 8208D850 dispatches slot +1220 to
82299350, which returns character +9056. The previous getter returned
+6368 for a different class. Both pinned images now have an explicit
player vtable check.

Logs 1096 to 1099 matched for 60 seconds, including all 12 observer
paths, distinct agent presets, tracker changes and slot 2 respawn at
830. Each extra controller registered two private listeners. Event 25
is TU6-only. Retail traffic crossed sea level farther west on the
same road. All 13 samples from 685 to 697 matched across the four
processes with zero pre-correction error. The retail saves contained
version 4 records and 19 weapon flags followed by three selections.

Logs 1100 to 1103 repeated the retail street test after switching the
NPC damage probe to the current build's owner offset. All four saw
five NPC hits beginning at frame 734, 11 nearby NPCs, eight vehicle
arrivals and the same respawn and water crossing. Checksums matched
for 60 seconds and all 12 observer paths had zero peak error at log
precision. All listeners kept nearby effects. The controlled distant
sound was skipped. No natural distant skips were observed.

### Retail campaign reload and supply selection

Use the four individual run IDs from a prior street test, each with
the matching profile name and `-Base -AutoRoom -StreetLevel -SupplyTest
-FromRun <id>`. Check with `--supply --campaign --skills --seconds 60`.

In logs 1104 to 1107 both agents reached their selected supply points,
but the stream probe read TU6 character fields. The visibility byte
is at +888 on retail and +892 on TU6. The verifier checks the offsets
for visibility, model, actor, distance and LOD in both pinned images.
The empty XL view guard also applies to the retail reader at 8242A910.

Logs 1108 to 1111 repeated the reload with those probes. All four
loaded the same 661 bytes of host world records. Each guest retained
4,680 bytes of personal data. Everyone saw both unlocks. Slots 3 and 4
respawned independently at points 1 and 2 and were visible locally at
450. Skills and world checksums matched through 1,800 ticks. All 12
observer paths matched at log precision.

Manual retail sessions can also specify a dedicated MP16 WSS Worker
with `-Base -Worker`. Automated routes remain loopback only. The
10 Worker tests cover pool separation. Live tests used loopback.

### Retail driving

Logs 1112 to 1115 used `-Base -AutoRoom -DriverTest`. Agent 3 entered
car 4 using Y and accelerated across the garage. At tick 750 the
car had moved over 20 metres from its position at 690 and reached
18.974 m/s. All four matched 108 position and speed samples before
the scripted wreck at 900. The driver respawned at 990 and all three
observers saw the return to healthy on-foot play. The 12 observer
paths matched and the world checksums agreed for 45 seconds.
Recheck with `--driver --drive-motion --skills --seconds 45`.

### Six-seat retail smoke tests

In logs 1116 to 1121 all six joined a single room and the 30 observer
paths agreed. NPC damage killed slot 2 at 1049, so only four returning
players moved at the scheduled regroup at 1050. The strict bubble
test failed and the preset check caught a pending respawn transition.
All six agreed on respawn at 1138 and one active region at 1140.
Slot 4 disconnected at 1362 and all five survivors matched through
1680. The standard checksum and departure checks passed.

Logs 1122 to 1127 used `-Base -AutoRoom -StreetLevel -AutoSeats 6
-BubbleTest -DocksSlot 6`. All six trackers were active together,
with district coverage across all seats. All returned to one region
at 1050. The preset and model checks and all 30 observer paths passed.
Slot 4 departed at 1253. The five survivors matched through 1560.
Check with `--seconds 38 --bubbles --drop 4` and the separate agent
checker with `--presets`. No 16-process live run was attempted.

### 2A · AI tracker lookup for a character or driver

TU6 821B5CB8 and retail 821A1D00 return the controller associated
with an AI subject or a vehicle occupant. The TU6 caller at 821B7138
uses its tracker at +5280 to test a position. This is not a direct
boss announcement or enemy target selection call. The hook keeps
native successes and resolves a miss against registered seats 3–16,
requiring the character link in both directions and a live tracker.
The verifier checks the subject, vehicle, seat and driver offsets.
The retail guest test runs the original driver branch with all 16
identities. Only the first two resolve natively. The combined lookup
returns each of the 16 controllers. Lockstep tests exercise both
layouts, stale links, missing trackers and direct subjects.

Retail logs 1128–1131 before the hook and 1132–1135 after it used
`-Base -AutoRoom -StreetLevel -DocksSlot 3`. Both runs matched eight
vehicle arrivals, 11 nearby NPCs, all 12 observer paths and 60 seconds
of world checksums. Neither produced an NPC hit on slot 3. No external
tracker lookup was recorded. The caller first checks both network
members at +1048 and +1052 and compares two tracker radii. Extending
the lookup alone does not establish that the caller considers every
region or that enemies engage the third player.

### 2A · Search all active trackers in the facing test

The old owner hook at TU6 821C19B0 could resolve an external tracker,
but 821C17E8 selected candidates from only two pointers at streaming
+608 and +612. The next byte at +616 is the count. The new hook at
821C190C (retail 821AB9C4) runs after the subject position getter.
When an external region is active it searches the active roster's
tracker centers, checks the owner reference, ignores the inactive
sentinel and applies the original squared range. Exact ties go to the
lower seat. The original code resumes at its null check and performs
the facing test.

Both guest tests keep the manager's list at two entries and execute
the original routine with each of 16 owners nearest in turn. They
also cover a tie, a disabled tracker, a broken back reference and the
strict distance cutoff. Retail logs 1136 to 1139 repeated the slot 3
route for 60 seconds with eight vehicle arrivals, 11 nearby NPCs and
all 12 observer paths matching. No facing selection or NPC hit on
slot 3 was logged on this route.

### 2A · Individual gang alerts in AI decisions

Three checks previously selected the host or guest alert byte after
finding the nearest player. Two use the actor's gang and one scans
every gang before the facing check. They now read the active flag for
the selected controller and gang in the current session. An unknown
controller, replaced seat or missing gang preserves the guest path.
The two shared bytes stay in place for the original game.

Use four `-AutoRoom -StreetLevel -GangTest` launches on the local
Worker. Add `-Base` to all four for retail. The parity checker with
`--street-level --npc-hits --population --gang-events --skills --seconds 70`
now requires an alert mask at each of the ten samples for each gang.
Older logs that omit these masks cannot prove isolation. The probes
trigger the original event routine after regrouping. They verify
ratings and dispatch ownership independently of natural NPC attacks.

Retail logs 1140 to 1143 matched all 70 seconds, nine timers, three
activations, all 12 observer paths, five NPC hits on slot 2 and its
respawn at 830. At 1860 the alert masks were 2, 4 and 8 for gangs
4, 5 and 6. The checker rejected an in-memory copy that changed the
second mask to 6, which would also alert slot 2.

TU6 logs 1144 to 1147 passed the same 70-second command. All four
observed the same alert masks and dispatch owners, four NPC hits on
slot 2 and its respawn at 781. All 12 observer paths agreed. The
controlled alert reads do not demonstrate natural enemy acquisition
of an external seat. No natural facing selection was logged.

### 2A · District counters in the nearest-player AI query

The AI routine at 821B5F30 (retail 821A1F98) asks for the nearest
controller and uses the tracker ID as an eight-byte record index.
TU6 82578380 initializes three records at +484. The next table begins
at +508. The population pass at 82578E38 projects external trackers
onto the second record. The reader now applies the same projection
in r10 before reading the halfwords at +488 and +490.

Both guest tests execute the original query with IDs 0 through 15.
With known halfword pairs in the first two banks and different values
in the following records, ID 0 returned 2 and all guests returned 5.
The tracker IDs in guest memory remained unchanged.

### 2A · Close encounter at the docks

Temporary host traces on retail showed five guards on the landing
around (2732, 20, -182) for both slots 2 and 3. Their creation order
and health differed. In logs 1152 to 1155, three of those guards
dealt all five linked hits to slot 2. None hit slot 3 in 1156 to 1159.
Placing slot 3 beside them at 300 instead of waiting for the landing
to populate left no nearby NPCs at 330 in logs 1160 to 1163. The
temporary probes were removed.

With `-AutoRoom -StreetLevel -EncounterTest -DocksSlot 3 -Base`,
the route waits until frame 480 to move the player onto that landing.
In 1164 to 1167 the guards remained passive until I fired manually
around frame 945. All four retail games recorded the same 87 NPC hits
starting at 1031, death at 1163 and respawn at 1252. The 60 world
samples, skills and 12 observer paths agreed. This late respawn missed
the strict street test's regroup at 1200. The tracker mask was 5 at
1200 and 1230 and returned to 1 at 1260.

Add `-ProvokeTest` to request a 150 ms trigger press on the selected
player at frame 720. The other players receive the input through the
regular session. The route sets no NPC targets or damage. Check with
`--street-level --encounter --provoke --docks-slot 3 --skills --seconds 60`.
Use 4 for both slot arguments to exercise the fourth seat. The checker
rejects trigger requests on other seats, hits before the trigger,
inconsistent damage timelines and a missed regroup.

Retail logs 1168 to 1171 passed with slot 4. All four copies recorded
92 linked NPC hits starting at 733 and respawn at 922. All tracker
transitions, 60 seconds of world samples, the skill profiles and the
12 observer paths matched. The checker rejected modified copies with
an incorrect firing seat, a hit at 700 or a move at 481.

TU6 logs 1172 to 1175 passed with slot 3. All four copies recorded
89 linked NPC hits starting at 733 and respawn at 924. The same
tracker, world, skill and observer checks passed. These tests establish
retaliation after firing. They do not establish independent target
acquisition.

For a matched TU6 control, omit `-ProvokeTest` on all four launches.
Logs 1176 to 1179 had 11 nearby NPCs at 450, the same landing move at
480 and no hit on slot 3. All 24 per-second world samples through 720
were identical to the firing run on each peer. The first difference
between the runs appeared at 750. Within the control room all 60
samples, skills, tracker transitions and 12 observer paths agreed.
The `--streaming --docks-slot 3 --skills --seconds 60` check passed
and adding `--encounter` correctly failed on missing NPC damage.

With the same unprovoked TU6 route on slot 2, logs 1180 to 1183
passed the full street and encounter checks. All four games observed
91 NPC hits starting at 688 and respawn at 891. The 60 world samples,
skills, tracker transitions and 12 observer paths matched. The two
routes differ before the approach. Slot 2 had 15 nearby NPCs at 450
while slot 3 had 11. This comparison alone cannot distinguish
different guards or sight lines from a player selection bug.

### 2A · Same population before the guard approach

Use `-AutoRoom -StreetLevel -EncounterTest -SwapTest -DocksSlot 3`
on all four TU6 instances. Slot 2 loads the docks as in the control
run. At frame 480 it returns to its garage position and slot 3 moves
onto the landing. The streaming check expects the new leader on that
tick. The district counters for the preceding interval still refer
to slot 2. They must follow slot 3 by the next sample at 510.

In logs 1184 to 1187, each of the 15 world samples through 450 matched
the slot 2 control in 1180. The nearby NPC counts also matched through
660. Both routes had 13 nearby at 480 and nine at 510 through 660.
At 690 there were seven in the swap run and five in the control.
There was no NPC damage to slot 3. Equal starting counts and world
samples do not guarantee identical internal NPC decisions.

`--streaming --swap --docks-slot 3 --population --districts --regions --skills --seconds 60`
passed. All 12 observer paths agreed. Adding `--encounter` failed on
missing NPC damage as expected. Retain that assertion when testing
changes to unprovoked targeting. Use `--street-level` in place of
`--streaming` if the player dies and respawns before regroup.

### 2A · AI perception profile capacity

Temporary TU6 probes ruled out three explanations for the passive
guards. In 1188 to 1191 the host had gang 2 and all guests had gang 3.
The five nearby guards belonged to gang 5 and marked both Agency
gangs hostile. In 1192 to 1195 the guards faced slot 2 before it
fired. In 1196 to 1199 they kept their initial headings with slot 3.
In 1204 to 1207 the AI spatial grid contained all four players in the
expected cells. In 1208 to 1211 the separate `Player` perception
profile reported 2/2 members. The AI actors for slots 3 and 4 both
had null profile and membership pointers at +96 and +104. The probes
were removed.

TU6 82AA08C8 clears the actor's profile and refuses membership when
the list is full. 821956A8 computes a perception matrix index from
the two actors' list nodes. The stride at +112 is computed from the
profile capacities in 82197928. Increasing just the controller or AI
actor count leaves this limit in place. MP16 now changes the stock
`Player` capacity from 2 to 16 at profile construction (TU6 82AA0748,
retail 82A17828), before the game builds the lists and matrices.
Other names and capacities retain their original values.

The `--perception` check at frame 450 follows each controller's actor,
confirms the reverse link, a shared 16-entry profile and separate
aligned membership nodes pointing back to each actor. The lockstep
test exercises all 16 seats in reverse allocation order, a stock
two-entry profile, missing membership, out-of-range and stale links.

For the unprovoked regression use four fresh `-AutoRoom -StreetLevel
-EncounterTest -DocksSlot 3` profiles. Leave `-ProvokeTest` off.
Check the four logs with `--street-level --encounter --perception
--population --districts --regions --docks-slot 3 --skills --seconds 60`
and the agent checker with `--presets`. The encounter check now rejects
a scripted shot unless `--provoke` was requested.

TU6 1212 to 1215 passed. Slot 3 took 92 linked hits starting at 741
and respawned at 906. The same route had no hits in 1176 to 1179
before the fix. All four copies agreed on 60 seconds of world samples,
all tracker changes, district passes, skills, nearby population and
12 observer paths. The checker rejected modified copies with only
two linked seats or a scripted shot.

Retail 1216 to 1219 used `-Base` and slot 4 with the same checks.
All four copies linked all players, observed 95 NPC hits starting at
725 without a trigger request and respawned slot 4 at 912. All world,
tracker, district, population, skill and agent checks passed for 60
seconds. These are ordinary guard encounters. Natural dispatch of a
hit squad in response to escalating notoriety remains a separate test.

TU6 1220 to 1225 used `-AutoRoom -StreetLevel -AutoSeats 6
-BubbleTest -DocksSlot 6`. All six games reported six distinct
perception entries at 450 and kept matching through the split and
regroup. All 30 observer paths passed. Slot 4 released at 1242 and
the five survivors matched through 1560. Check with `--seconds 38
--perception --bubbles --drop 4` and the agent checker with
`--presets`. This verifies six memberships, not six simultaneous
firefights.

### 2C · Replaying an earlier arrival

Use `tools/mp16-instance.ps1 -AutoRoom -StreetLevel -MultiJoinTest` with
the loopback worker. Launch a and b first, then c after the host starts
moving, then d once c is live. This creates one four-seat room. The
last guest must reproduce the first arrival before requesting its own
admission. The earlier grant travels separately from the input bundle
to keep the datagram size bounded. It carries the original tick and
profile. A conflicting duplicate cannot overwrite the stored grant.

TU6 logs 1226–1229 matched through 130 seconds but showed only three
costume slots for four presets. Logs 1230–1233 reserved four slots and
all four local models loaded. Slot 2 lacked a comparison at frame 3360.
Its vehicle log showed the host sample applied one tick late. At a
comparison tick a guest now waits up to 100 ms for the exact packet
before allowing the normal backlog or newer-packet fallback. The
verifier still rejects any missing comparison.

After the timing change, TU6 logs 1234–1237 matched all 129 one-second
samples through frame 3870, including frame 3360. Seat 3 joined at
1673 and seat 4 reproduced that admission with hash CC85C06F7DDB2CCB
before joining at 3344 with hash 85AACF02E1F676B7. Each new player
moved on every machine. All four games reserved four costume slots
and reported both local meshes ready and opaque after the final join.
All three survivors released seat 4 at 4079 and matched through 4380.

```powershell
$logs = 1234..1237 | ForEach-Object { "build/mp16-evidence/1234/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 129 --late-seat 4 --successive --fast-output --drop 4 @logs
```

### 2D-2 · Driving between checkpoints

Use four isolated TU6 profiles on the same loopback worker with
`-AutoRoom -RoadTest`. Seat 3 enters an Agency car. The test places it
at the start of Road 9 once at tick 540, facing the first checkpoint.
From tick 600 the test sends throttle, brake, reverse and variable stick
deflection through the driver's local controller. The other players
receive the usual lockstep inputs. The target through the alley near
checkpoint 5 is offset to avoid a parked obstruction. The test leaves
the registered gate positions and the host's scoring radii unchanged.

`tools/mp16-check-parity.py --road-test` requires the start and all 29
checkpoints, the same standings on every client, no on-foot credit,
steering in both directions, moving vehicle samples every six ticks
and remote observations of the driver. The verifier rejects extra
placements and checks the host car's position at each crossing. The
older staged Road 14 run (1010–1013) and partial Road 9 run (1246–1249)
both failed the new completion check as expected.

TU6 logs 1254–1257 passed all 270 comparisons through frame 8100.
Seat 3 finished at 8062 with order 3, 1, 2, 4 on all four screens.
The other three seats stayed on foot. I adjusted the driver's steering
targets in two alleys during this run. Those adjustments used controller
input and left the physical car and scoring untouched. The largest
six-tick displacement after initial placement was 3.32 m or less. Each
observer recorded 51 driving samples by frame 8112 with 0.00 m reported
error. The driver and host HUDs both showed 29 checkpoints finished.

```powershell
$logs = 1254..1257 | ForEach-Object { "build/mp16-evidence/1254/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 270 --road-test @logs
```

The scripted driver can hit traffic and spend several attempts
reversing out of a narrow lane. The first unattended repeat (1258–1261)
cleared the alley only after several reversals. I separated the entrance
and exit targets for the next run. A partial run does not pass
`--road-test` even when every world sample agrees.

The next unattended run (1262 to 1265) matched for 100 seconds.
The driver got stuck behind an SUV after checkpoint 5. A full
unattended Road 9 finish is still unverified.

### 2D-2 · Keys to the City in a shared TU6 room

In an F8 room with TU6, Free-for-All and Getting Busy installed, the
host can check **Keys to the City** before starting. Campaign is the
default. Everyone must ready up again when the mode changes. Choose
The Keep on each deployment screen. With F8 hidden, press Z to open
or close Keys, I or K to move and P to activate. Returning to the
main menu ends the sandbox. Campaign saving, races, Rocket Tag,
late joins and reconnects are unavailable during Keys play.

For an interactive loopback test, add `-FreeForAll` to each
instance command in the Windows setup. For automated room creation
use `-KeysTest -StreetLevel -AutoRoom` on each isolated loopback
instance. This loads the Free-For-All pack's stock version 4
`Cheat Mode.sav` through the game's own TU6 loader. Deploy each
agent to The Keep. The F8 local pad also
has Keys, Up, Down and Y buttons. This mode skips campaign writes.
Keep every instance on the same test settings.

In logs 1274 to 1277 the four seats agreed for 135 seconds. Slot 3
selected Spawn Agency Supercar. All four recorded vehicle 10,
type BDEE8 at (1894.33, 10.89, -1817.49). Slot 2 drove it. At
frame 2850 all four reported (1917.490, 10.891, -1787.905) and
speed 17.404. Slot 3 then selected Spawn Explosive Barrel. Both
the spawning player and slot 4 saw the barrel beside slot 3.
That prop check was visual. The world checksum alone cannot
establish that the barrel exists.

For a short repeat use `-KeysSmoke -StreetLevel -AutoRoom -AutoSeats 6`
with names a through f. Slot 3 selects God Mode, slot 2 runs, and
the last seat selects Fast Skill Development, Agency Supercar and
Explosive Barrel. After 20 seconds of gameplay close slot 4 and
let the rest play another 15 seconds.

In logs 1278 to 1283 all six joined room 1d168f13d032. Slot 2 moved
9.2 m between frames 150 and 300. Each client recorded car 10
at (1899.56, 10.89, -1820.54) and slot 6 activating the barrel
at frame 468. Slot 6 saw both objects. The first 600 frames matched.
Slot 4 left at frame 785 and all five survivors matched through
frame 1110. These logs had incomplete per-player flag diagnostics.

```powershell
$logs = 1278..1283 | ForEach-Object { "build/mp16-evidence/1278/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 20 --drop 4 @logs
```

The second six-seat run (1288 to 1293) checked the native menu
dispatches and the resulting settings. God Mode is per character.
Fast Skill Development changes the shared table selected by TU6
function 82570958. Its check compares the active and fast tables
inside each process. It does not compare pointers across games.

All six games agreed through frame 600 on God Mode for slot 3,
the shared fast table selected by slot 6, and the same Supercar.
The host and slot 6 saw the barrel next to the car. Slot 4 left
at frame 703. Five survivors matched through frame 1020 and retained
both settings at frame 1050. Actual XP awards and immunity under
fire were outside this smoke test.

```powershell
$logs = 1288..1293 | ForEach-Object { "build/mp16-evidence/1288/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 20 --keys-smoke --drop 4 @logs
```

The four-seat repeat (1294 to 1297) passed the same check for
42 seconds, with slot 4 using the menu and the host driving the
resulting car. All four observed car 10 at (1912.207, 10.891,
-1796.238), speed 10.319 and 697.62 HP at frame 1200. Slot 4
still saw the barrel after the host drove away.

```powershell
$logs = 1294..1297 | ForEach-Object { "build/mp16-evidence/1294/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 42 --keys-smoke @logs
```

### 2D-2 · Interactive lobby and save isolation

Logs 1298 to 1301 used Host, Find rooms and Join with four interactive
windows and no AutoRoom. Three guests readied for Campaign. Changing
the mode cleared all three votes and displayed the no-save notice.
After all four players readied, every game loaded the 10453-byte
DLC file with zero campaign records exchanged. Slot 3 spawned an
Agency Supercar and slot 2 drove it. All four recorded car 10 at
(1912.560, 10.889, -1794.199) with speed 21.897 at frame 900.
Slot 4 left at frame 1265. All three survivors matched through 1590.
The four 20-byte startup saves retained their pre-launch timestamps.

Logs 1302 to 1305 repeated KeysSmoke with four different existing
campaigns copied by `-FromRun`. The guest left at frame 726 and
the survivors matched through 1050. After the host left and all
four games closed, each 11629-byte campaign matched its source
byte for byte. To repeat with new isolated saves, pass the four
source run IDs in seat order to the checker.

```powershell
$logs = 1298..1301 | ForEach-Object { "build/mp16-evidence/1298/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 40 --drop 4 @logs
$logs = 1302..1305 | ForEach-Object { "build/mp16-evidence/1302/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 20 --drop 4 --keys-smoke --keys-baselines $a $b $c $d @logs
```

Logs 1306 to 1309 used the same source saves and DLC with Campaign
selected. All four received 682 host world bytes. They matched for
60 seconds on the street route, including damage, respawn at frame
1058, tracker transitions and each seat's submitted skills. Host
shutdown started at tick 1888. All four campaigns opened and closed
on save1 because the DLC occupied save0. Each saved skill record
matched its source, and the host received all replies at tick 1982.

The headless 16-seat tests cover both modes through profile exchange
and final confirmation. They also reject wrong-mode ready votes,
campaign records in a Keys launch, missing DLC, retail Keys and
a Keys launch with late joins enabled.

### 2D-2 · Four finishes on the same tick

Use `-RaceTie -StreetLevel -AutoRoom` for a staged Rooftop 16 tie.
The first 16 placements use the staggered route. Four physical
agents enter the last gate together at tick 648. The host records
all four finish times. Each client must advance the four scores
from 16 to 17 together, rank equal times by seat number, and
reset the board on Road 14.

Logs 1310 to 1313 matched all 35 starts, 67 standings changes and
30 seconds of world checks. The host recorded four finishes at
648, every game showed order 1, 2, 3, 4 on tick 649, and both
the host and slot 4 HUDs showed all four finished. Road 14 reset
at 721. The earlier staggered logs 914 to 917 still pass the
ordinary race test and fail the simultaneous-finish requirement.
Headless tests also cover 16 simultaneous finishes on foot and in
vehicles, board serialization and removal of a tied racer.

```powershell
$logs = 1310..1313 | ForEach-Object { "build/mp16-evidence/1310/crackdown_$_.log" }
python tools/mp16-check-parity.py --race-tie --seconds 30 @logs
```

### 2C · Checkpoint setup with recorded movement

Logs 1315 to 1318 ran four seats together for 70 seconds. The
street route matched damage, respawn at 805, streaming transitions,
skills and all 70 samples. With this recording the host had already
moved by tick 150. Neutral setup in log 1324 failed at that tick
for seats 1 and 4 and seven parked cars.

New offline tails include the first 150 input bundles and their
ending hash in addition to the checkpoint and paired records from
the checkpoint onward. The 13-byte metadata record extends the
old five-byte record, which still selects neutral setup. The reader
checks the epoch, roster, tick order and rolling input hash before
loading the campaign. Setup still queues at most eight ticks at a
time. At the boundary, the game corrects even small changes in car
transforms and velocities. Live traffic keeps its existing thresholds.

Logs 1325 and 1326 exported ticks 150 and 1500. Both full replays
matched through 2100. Log 1327 loaded only the first tail, reproduced
the host movement and matched 943 individual checks across 66
samples and final input hash 6162DFD075FC9DB2. This test saves no
simulation time. Log 1328 rejected tick 1500 immediately. All 13
objects were present. Seven vehicles now matched, compared with
none in log 1321. All four agents and host cars 27 and 28 still
differed despite correcting the two 5.3 cm chassis offsets. Live
admission continues to replay from launch.

For new StreetLevel exports, add `--resume-objects` to compare
each guest contribution in seat order followed by sorted host car
IDs. Vehicle numbers in the error are one-based positions within
that sample's sorted vehicle list. Older logs can lack these rows.

```powershell
$logs = 1315..1318 | ForEach-Object { "build/mp16-evidence/1315/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 70 --street-level --skills @logs
python tools/mp16-check-parity.py --seconds 70 --resume-objects --resume-from build/mp16-evidence/1323/crackdown_1325.log --replay build/mp16-evidence/1323/crackdown_1327.log @logs
```

### 2D-2 · God Mode under guard fire

Launch four fresh TU6 profiles with `-KeysDamage -StreetLevel -AutoRoom`
and deploy each to The Keep. This extends KeysSmoke with a dock visit
for seat 3 at 300, an approach to the guards at 480 and a second
God Mode menu action beginning at 1200. The test moves the agent.
The guards choose whether and when to shoot.

In logs 1329 to 1332 the first route switched off protection after
101 hits. Logs 1333 to 1336 extended the protected interval to cover
more incoming damage than the lethal interval. All four games saw
the same 237 unblocked NPC bullet hits while seat 3 stayed at 100
health. At 1230 both the menu and character flags were off. Health
reached zero at the 1500 sample. Seat 3 regenerated at 1589 and all
four worlds matched through 1800. The checker compares ordered hits,
health and flag samples and the respawn tick across peers.

```powershell
$logs = 1333..1336 | ForEach-Object { "build/mp16-evidence/1333/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 60 --keys-damage @logs
```

### 2D-2 · Personal Keys awards and the second agent

Use `-KeysXp -StreetLevel -AutoRoom` on four fresh TU6 profiles.
Deploy everyone to The Keep. The test places seat 2 and then seat 3
at the same agility orb. Between visits seat 4 selects Fast Skill
Development. The TU6 pickup collision, XP award and skill table
selection run normally.

Logs 1337 to 1340 matched world checks but only seat 3 got credit.
The second physical controller can exist without a second native
network member. The MP16 pickup hook now routes seat 2 through
the same remote availability bank as the other guests while keeping
the actual collecting controller for the award.

In logs 1341 to 1344 every peer credited orb 496 to seat 2 at 182
and seat 3 at 362. The native menu changed the shared skill table
between the 270 and 300 samples. By 480 each collector had 20 raw
agility XP and the two other agents had zero. The HUD showed 20
progress for seat 2 and 40 for seat 3. The HUD comparison was
visual. The checker verifies the table, both pickups, personal XP
and exact world samples through 900. It rejects logs 1337 to 1340.

```powershell
$logs = 1341..1344 | ForEach-Object { "build/mp16-evidence/1341/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 30 --keys-xp @logs
```

### 2D-2 · Four drivers finishing together

Use `-RoadTie -AutoRoom` for four fresh TU6 loopback profiles. The
agents enter different Agency cars through the normal vehicle action.
The test places the four occupied chassis in parallel lanes at the
registered Road 9 start and each of the 29 checkpoints. It leaves
the character update, 9 m scoring radius, finish times and standings
to gameplay. Unlike `-RoadTest`, this run tests simultaneous scoring,
not continuous driving between gates.

Logs 1345 to 1348 staged gates 15 ticks apart. The four finish
times agreed at 976 but seat 3 diverged at 660. The race failed
parity. With 45 ticks between placements, logs 1349 to 1352 matched
through 2100. The host recorded four finishes at 1846 and all four
boards changed to order 1, 2, 3, 4 at 1847. The host and seat 4
HUDs showed all four finishers. The checker requires four separate
cars throughout, all 30 simultaneous scoring steps, identical
standings and remote driving observations on all twelve paths.

The same session continued after that capture. Under fire, seats
2 and 1 respawned at 2759 and 2837. During manual throttle inputs
all three guests diverged at 2940 with 16 of 16 objects present.
Seat 2 measured a 0.004 m position difference on vehicle 8. That
alone does not establish the cause. The longer logs are in the
1350 evidence directory. The checker rejects those logs. RoadTie
now keeps individual object diagnostics beyond frame 1200.

```powershell
$logs = 1349..1352 | ForEach-Object { "build/mp16-evidence/1349/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 70 --road-tie @logs
```

The extended route gives every driver 1.5 seconds of throttle at
1950 without any further placements. Add `--road-exit` to require
movement on all four local controllers after the finish and compare
individual object contributions on all three guest machines.

Logs 1353 to 1356 recorded 16.42, 16.84, 16.72 and 17.52 metres
of post-finish travel. The full run failed at 1350. Only slot 4's
last vehicle in host ID order (traffic car 109) differed. The
four agents and four driven cars agreed. The aggregate sums agreed
again at 1380 and through 3030. This does not erase the failure.

Logs 1357 to 1360 reproduced the same slot 4 discrepancy at
1350. Logs 1361 to 1364 isolated the difference to the vehicle
control block copied by TU6 `82530808`. The float at +2008 and
the byte at +2015 account for the full checksum difference in
`8252F1D0`. The Havok motion data matched. This identifies the
fields, but does not establish which upstream decision diverged.
In that diagnostic run, two other vehicle contributions diverged
at 1890 and slot 4 continued to disagree through frame 3000.
The temporary memory tracing was removed before rebuilding.

Logs 1365 to 1368 passed the extended check on the release build.
All four cars finished at 1846 and travelled 16.42, 16.84, 16.72
and 17.52 metres after the finish. The three guests matched all
4,440 individual comparisons over 100 seconds. Seat 4's HUD showed
all four finishers in order. As in the earlier passing run, I
focused seat 4 and hid its F8 panel near tick 900. Camera position
at 1350 matched that of the failing run. The cause remains open.
This route did not reproduce the earlier combat respawns.

```powershell
$logs = 1365..1368 | ForEach-Object { "build/mp16-evidence/1365/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 100 --road-tie --road-exit @logs
```

### 2A · Traffic driver history during the four-car race

The same test failed at frame 1350 in three more TU6 rooms. The
affected seats were 4 in logs 1369 to 1372, 2 and 3 in 1373 to
1376 and all three guests in 1377 to 1380. Focus alone does not
explain the results.

In the latter two rooms, the first recorded control update for
traffic car 109 came from TU6 `82603340` with the world frame
counter at 1348. Steering, speed and the second float agreed. The
third float was 0.47022426 on the host and 0.45884135 on the
affected guests. At 1349 the values were 0.60266817 and 0.594131.
At 1350 the speed and steering started to differ as well.
`825FFC08` saves the third float in the AI driver at +2536.
`825FFA18` blends it into the next update. The previous control
sample therefore affects the next vehicle checksum and motion.

An experimental reset at vehicle assignment (TU6 `825FEF78`)
found no nonzero samples to clear. The run in logs 1381 to 1384
failed at frame 1350 on seats 2 and 4. That hook was removed.

Logs 1385 to 1388 captured the input to the filter directly. For
car 109 at 1348 the raw value was zero and the saved value was
0.9404485. The filter halved the saved value. At 1349 it blended
25% of the new command with 75% of the previous result. This
diagnostic run passed 70 seconds with all four initial values equal.
The temporary filter trace was removed.

MP16 now initializes the previous pedal sample to the constructor
value of zero on the first filter call for each tracked vehicle
and when the AI driver changes. The guest still calculates and
smooths the controls. This runs during fixed steps in an MP16
session on TU6 and retail. The address map records both functions.
It does not change the packet or checksum comparison.

In logs 1389 to 1392 all four games cleared 40 nonzero samples on
the same vehicles at the same ticks through 3000. Only car 109 at
1348 had different starting values. Seat 2 had `3F7C39D3` and the
other three had `3F73B3A0`. All four agreed at 1350 and every other
one-second comparison. The four drivers finished at 1846 and
travelled 16.42, 16.83, 16.77 and 17.52 metres under throttle.
The three guests matched all 4,437 individual object comparisons.

```powershell
$logs = 1389..1392 | ForEach-Object { "build/mp16-evidence/1389/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 100 --road-tie --road-exit @logs
```

Logs 1393 to 1396 repeated the test with all windows left alone.
This time seats 2 and 3 had `3F7C39D3` for car 109 and the host and
seat 4 had `3F73B3A0`. The same 100-second check passed, including
all 4,437 individual comparisons. The four cars moved 16.42, 16.84,
16.76 and 17.52 metres after the simultaneous finish. Both tests
used staged gates and ordinary throttle after the finish. Neither
tested the earlier combat respawn sequence.

Retail smoke logs 1397 to 1402 used `-Base -AutoRoom -StreetLevel
-AutoSeats 6 -BubbleTest -DocksSlot 6`. All six shared one room.
All 30 observer paths passed, the six regions regrouped, and the
five survivors matched through 1530 after seat 4 departed at 1228.
This run logged no nonzero history resets, so the direct evidence
for the pedal correction comes from TU6.

```powershell
$logs = 1397..1402 | ForEach-Object { "build/mp16-evidence/1397/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 38 --bubbles --drop 4 @logs
python tools/mp16-check-agents.py --presets @logs
```

### 2D-2 · Driving and regeneration under guard fire

Use `-RoadCombat -AutoRoom` with four fresh TU6 profiles. This
variant of RoadTie leaves the cars exposed after the finish and
sends two seconds of throttle at tick 2880. It does not inject
damage, explosions or deaths. Each game samples all four agents
every 15 ticks from 1890 to 3300.

In logs 1403 to 1406, seat 2 regenerated at 2445. Seats 3 and 4
each drove more than four metres before explosions at 2917, 2919
and 2920. The other three respawn events occurred at 3007 and 3009
on all four machines. The last matching pose sample was 3120.
Seats 2 and 3 saw the returning agents move slightly earlier at
3135. At 3150 the checksums differed for all four agents and two
parked vehicles. This occurred after the agents returned to the
Agency, beyond the previous frame 2940 failure.

TU6 `825646A0` and retail `82500E20` start a 4,000 ms timer at
controller spawn state +4 when the first local resource check
passes. They compare the level clock at +628 then +32 to that
timestamp plus 4,000 before a second resource check. The native
comparison is strict. The MP16 harness checks for driver movement
while alive, so an explosion carrying a dead driver cannot satisfy
the driving check.

MP16 now measures the four-second delay from the shared respawn
event. After 120 ticks it makes the strict time comparison pass
on the next controller update. Both native readiness checks still
apply. An agent whose resources remain unavailable can still be
delayed. Initial character creation and ordinary solo play do not
use the new timer.

In logs 1407 to 1410 all four games recorded activation for seat 2
at 2567, seats 1 and 4 at 3129 and seat 3 at 3131. Each was 122
ticks after the matching event. Three explosions and all 380
samples of health, position and driving state per process agreed.
Seats 3 and 4 drove before the blasts. After all four agents
returned on foot, I used Run in each window. The four agents each
travelled about 16 metres as seen on the roster. The games matched
through 4950, including 6,192 individual object comparisons.

```powershell
$logs = 1407..1410 | ForEach-Object { "build/mp16-evidence/1407/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 165 --road-tie --road-combat @logs
```

In logs 1411 to 1414 the isolated host launcher reported a save
version switch failure before gameplay. I closed the instances
and repeated with fresh profiles. In 1415 to 1418 the same three
explosions, four respawn events and four activation ticks matched
the first successful run. All 4,707 individual object comparisons
passed through 3300. The checker rejected the original failure
and in-memory changes to health, activation age, explosion type
and missing pose samples.

```powershell
$logs = 1415..1418 | ForEach-Object { "build/mp16-evidence/1415/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 110 --road-tie --road-combat @logs
```

Retail logs 1419 to 1422 used `-Base -DriverTest -AutoRoom`.
All four matched 108 samples of car 4, the wreck at 900, the
explosion at 901 and seat 3's respawn at 990. The controller
returned to state 0 on tick 1112 on all four machines. The
45-second comparison, skills and all 12 observer paths passed.

```powershell
$logs = 1419..1422 | ForEach-Object { "build/mp16-evidence/1419/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 45 --driver --drive-motion --skills @logs
python tools/mp16-check-agents.py --presets @logs
```

### 2C · Settling parked cars before an offline restore

TU6 logs 1423 to 1426 ran four seats in one StreetLevel room.
All 70 samples matched, including the docks fight, respawn at 805,
tracker transitions and individual skills. Full playback in log 1427
exported tick 1500 and matched through 2100 with input hash
`6162DFD075FC9DB2`.

On a restore past the setup prefix, preview the first input and
world records and validate them against the checkpoint before
starting setup. Rewind for the normal replay checks. At setup tick
30, move only stationary intact cars with a unique local match by
type and proximity within half a metre at spawn and at rest. This
gives the suspension four seconds of simulation. During the final
correction, update the parked vehicle's game transform as well as
the chassis. The preview does not dispatch events or assign IDs.

Log 1428 found all 13 objects but cars 27 and 28 were still in
their original spawn poses. Correcting the transforms alone in
1429 left stale wheel state. Waking the cars at spawn in 1433
produced larger errors than starting at the saved position.
With the saved positions, the chassis and game transforms agreed
for car 27 in log 1434. The wheel contacts and cached forward
directions still differed. In release log 1435 the absolute differences
in the individual guest sums fell from about 0.636 each to 0.000050
and 0.000674. The strict comparison still rejected tick 1500 for
all four agents and two cars. The seven other cars matched.
The four agents' positions alone do not recreate their animation,
view and combat state. Live joins continue replaying from launch.

Release log 1436 matched the full recording and exported tick 150.
Log 1437 stayed in the launcher. A fresh profile in log 1438 loaded
the tick 150 tail, matched all 943 individual checks across 66 samples
and finished with the original hash. This control skips no simulation
ticks. All 13 selected headless tests passed.

### 2C · Combat and level time in offline checkpoints

CP17 adds the level clock in milliseconds and 24 bytes per occupied
seat for exact health, health capacity, last damage time and the three
view values. It still fits one 4096-byte record at 16 seats. CP16
retains its original layout and percentage-based restore. Active
rooms continue to admit players by replaying from launch.

Damage stores the level clock at character+9016 on retail and +7020
on TU6. Regeneration compares that timestamp to level+628 then +32.
The simulated frame number alone did not advance this clock. Both
fixed-step routines use 33 ms per tick. Reject a different time gap,
a future damage timestamp, a changed health capacity or an inconsistent
percentage. The earlier trial in log 1440 incorrectly assumed that
clock+36 also accumulated elapsed time. It was zero at 1500 and is
excluded from the format.

Four-seat TU6 replays 1441 and 1444 matched all 70 samples through
tick 2100. Logs 1443 (CP16) and 1445 (CP17) each matched 943
individual object checks from tick 150. The new 1530-byte header
held 9801 ms at tick 150 and 54351 ms at tick 1500. Seat 2 had last
taken damage at 28611 ms in the later snapshot.

Logs 1442 and 1447 reproduced the same tick 1500 failure with all
13 objects present. Log 1446 stayed in the launcher. On the retry,
the view triples agreed with the export for all four seats. The
absolute difference in seat 2's guest contribution fell from about
27648 to 963. All four agent checks and the same two vehicle checks
still differed. Retain the exact comparison. The next investigation
should separate the character animation and equipment contributions
from the remaining transform differences. All 13 selected tests
passed, including a 16-seat CP17 round trip with fractional health.

### 2C · Parked vehicle history at the restore boundary

TU6 logs 1448 and 1449 traced individual guest contributions at
tick 1500. The two parked cars differed in the common object float
at +228, the two cached direction vectors and the filtered wheel
vectors. The per-part contributions matched. Temporary probes were
removed before the release runs.

The offline exporter now waits for the complete world step and
captures these values before normal packet smoothing. A 14-byte
metadata record indicates an extra PAR1 record before the input
prefix. The record binds up to 12 entries to a frame and guest sum.
Each entry uses the host car ID and 39 floats. It contains no object
addresses. Only stationary, intact TU6 BD790 cars with initialized
wheel history qualify. Both the current local body and recorded
world packet must match. Older tails and the live transport are
unchanged.

Full replay 1450 matched all 70 samples of the four-player recording.
Log 1451 stayed in the launcher. Restore 1452 applied all nine entries
from the 1456-byte record. Every vehicle contribution matched exactly,
including cars 27 and 28. The original verification rejected the
four agent differences before advancing the replay. This establishes
vehicle parity at the boundary only.

The largest remaining agent differences in the trace were inside
8230F2C0 (agent+4368, including 82239A88) and 82303F68 (agent+3200).
All four also differed at the indirect call via agent+1260. Seats
3 and 4 differed in the transform and 8214EED0 contributions. Seat 2
had a one-unit difference at the end of 822C7DB0.

Log 1453 exported tick 150. Log 1454 restored 9/9 cars and matched
943 individual checks through 2100, including the original movement
and input hash. All 13 selected tests passed. Live admission still
uses replay from launch.

### 2C · Agent animation layers

In TU6 logs 1455 and 1456, the last of six animation layers on
seats 3 and 4 still referred to the districts those players had
visited. The shortened replay held identity transforms there. The
guest checks this layer three times in 82239A88. The host was
still in clips 6002 and 6102 at the end of the setup prefix,
while the recording at 1500 used 2001 and 2101.

New offline TU6 exports use bit 1 of the extra record flags for one
545-byte ANI1 record per occupied seat in order. Each record binds
the seat, checkpoint tick and input hash to the upper, root and six
layer transforms. Playback restores the previous and current times,
rate and event bits only for a matching active clip. The game retains
its clip IDs and resource pointers. Invalid transforms and nonfinite
timing are rejected. Old files keep their original setup.

Log 1457 matched all 70 samples and exported 1500. In 1458 the
four agents restored six matching clips. The absolute differences
for seats 3 and 4 fell from 5054 and 13078 to 3123 and 8153.
Seat 2 increased from 963 to 1228. Its two largest component errors
partly cancelled before the layer correction. The host was unchanged.

Log 1459 added one second of neutral controls after the 150 recorded
inputs when all primary clips were 2001. The host difference fell
from 8725 to 25. Log 1460 tried two seconds, which still resumed
only six clips and increased drift on all three clients. Keep one
second for these idle snapshots at tick 180 or later. The verifier
requires the recorded prefix and matching animation roster for
the longer setup and retains every individual world comparison.

Release log 1461 exported tick 150. Log 1462 resumed all eight active
clips, restored all nine vehicles and matched 943 object samples
through 2100 with input hash 6162DFD075FC9DB2. Log 1463 repeated the
tick 1500 result from 1459 exactly. The four agent differences
remain, while all nine cars match. All 13 selected tests passed.
Live admission still replays from launch. The next target is the
agent+3200 state, particularly the indirect calls in 82303F68 and
the contribution of 8230D068.

### 2C · TU6 action pose after a district change

Logs 1464 and 1465 split each agent's contribution at the indirect
calls in 82303F68. Logs 1468 and 1469 located the largest difference
for seats 3 and 4 in action 12 (character+3280). Its transform and
four sample points still described the previous district. The float
at character+3604 also retained the old height. The temporary probes
were removed before building the release used below.

ANI2 adds 100 bytes to ANI1 for those values. Validate the local
action's vtable, owner and ID before accessing it. Leave the fourth
word of each vector alone because some contain guest addresses.
ANI1 remains readable. Only the offline TU6 checkpoint test writes
these records.

Log 1470 reproduced the four-seat run from logs 1423 through 1426
for all 70 samples. Log 1471 restored all nine parked cars but
failed at tick 1500. The raw differences in the four agent checksum
contributions were +24.87, −1685.40, −5.40 and +6.22. For seats 3
and 4 these were previously −3126.67 and −8156.60. Seat 2 lost
a cancellation between action 12 and the inventory. Its inventory
at character+3616 contributes −1812 after the docks respawn.
Investigate the native equipment lifecycle before attempting to
restore it. The guest's linked list and equipment pointers cannot
be copied across instances.

Logs 1472 and 1473 exported and restored tick 150. All 943 object
checks and 66 world samples matched through 2100 with input hash
`6162DFD075FC9DB2`. All 13 selected tests passed. Live joins
continue to replay from launch.

### 2C · Equipment after a TU6 respawn

The four-seat docks run recreated three weapons for seat 2. In
logs 1474 to 1477 the two equipped slots lost their old weapons
at tick 720 and had replacements by 810. The profiles matched.
The serials returned by 8214B4C0 (object+192) changed by −453.
8238CC10 visits the current firearm twice, once through the slot
and once through the inventory, the thrown weapon once and the
stowed firearm once. Restoring just the two slots in log 1479
removed 1359 of the 1812 discrepancy.

EQP1 saves three serials and their 16-byte profile identifiers per
seat plus the offline counter. It only applies to the two-firearm
list with a separate thrown weapon. The loader resolves each
character's own inventory and validates both list nodes, owners,
profiles and serials across the roster before assigning any ID.
823D23B0 initializes the counter at −1000. 823D9E00 issues
decreasing IDs for offline objects. Changed IDs must come from the
unissued interval between the local counter and the saved one.
Reject duplicate IDs, positive IDs, network-backed weapons and
counter rewinds. No guest pointers are serialized. Older tails
without the equipment flag retain their previous behavior.

Logs 1482 and 1483 tested the final three-weapon record. The full
replay matched 70 samples through 2100. At tick 1500 the restore
changed exactly three serials, reserved through −3761 and left
−3762 next. Seat 2's difference moved from −1685.39558 to
+126.60442. The other three stayed at +24.86747, −5.40098
and +6.22250. All nine parked cars matched. The strict check
rejected the four agents. In the earlier trace, action 15 at
character+3292 differed by 117 for seat 2. Its byte at +113 is
generated by 82335C18 and read by 82336098 and 82334E78.

Logs 1484 and 1485 verified the tick 150 control, including all
943 individual object checks through tick 2100 and input hash
`6162DFD075FC9DB2`. All 13 selected tests passed. These are
offline replays of the four-player recording. Live admission
continues to replay from launch.

### 2C · Movement, action variation and animation history

TU6 logs 1486 through 1489 compared the full and restored agent
components. The byte at action 15 +113 accounted for exactly 117
on seat 2. Restoring it, the movement timers, contact points,
target, skeleton and blend values brought the four differences to
−18.337, +5.376, −8.522 and +3.586 in logs 1490 and 1491.

Logs 1492 and 1493 localized the remaining animation differences.
Logs 1494 and 1495 confirmed that 82239A88 reads the active
animation clock twice. 82243878 swaps the buffers. Bind each
40-byte entry to its local owner at +36 and store the two clocks
in active-first order. Only restore them for the same primary
clip. Preserve the two prior states from 8223DF68, both blend
transforms and the shared fallback pose for inactive layers.
Reject conflicting fallback poses. ANI3 is 930 bytes per seat.
ANI1 and ANI2 are still accepted. Temporary probes were removed.

Log 1496 matched all 70 samples from logs 1423 through 1426.
Log 1498 matched all nine cars and seats 3 and 4 bit for bit at
tick 1500. Seat 1 differed by +2.34668071754 with clip 2013 in
place of 2001. Seat 2 differed by +1 in the damage history at
character+2448. The original has an expired source and the two
16-bit values 1 and 0. The restored list is empty.

Logs 1499 and 1500 exported and restored tick 150. All 943 object
checks matched through tick 2100. All 13 selected tests passed.
The rolling checkpoint remains offline pending exact parity.

### 2C · Expired damage sources

TU6 822CCAD0 keeps up to ten damage entries per character. A weak
reference can expire while the two trailing 16-bit fields still
contribute to 822C7DB0. DMG1 stores those fields for lists whose
sources have all expired. Validate the tick, hash, seat mask and
list lengths. Use 82349958 to reconstruct entries in an empty
list. An existing list must match the saved entries. Never copy
or disconnect a live reference. This change is offline only.

Log 1501 exported tick 1500 with one expired entry for seat 2 and
matched all 70 samples. Log 1502 restored it using the native
routine. All nine vehicles and seats 2, 3 and 4 matched exactly.
Only the host differed, by +2.34668071754.

### 2C · Exact late boundary and first second after restore

Log 1503 traced setup for 450 ticks. The host left the launch
animation around tick 180 and returned to idle by 310. The
loopback test also replayed the docks teleport for seat 2 at 300,
during neutral input. For an all-idle restore with room for 330
setup ticks, use the 150 recorded inputs and 180 neutral ticks.
Exclude scripted stream moves only during the neutral interval.
Keep the recorded prefix, restored frame and subsequent checks.

Log 1504 restored the DMG1 export from 1501. All eight active
clips resumed and each of the 13 object contributions matched at
tick 1500, including all four agents. Both world checksums were
`C1B0DC5A997E7623`. The next check at 1530 rejected seats 1
and 4 (+0.002037 and −17.148141) and the eighth and ninth cars
(+0.000815 and +0.001398). A matching boundary alone is insufficient
for admission. Keep live joins on replay from launch.

Logs 1505 and 1506 matched all 943 object checks from tick 150
through 2100. Log 1507 repeated the exact match at 1500 and the
same four differences at 1530. All 13 selected tests passed.
Next compare the first second of seat 4's simulation and the
suspension of cars 8 and 9 against the uninterrupted run.

### 2C · Parked suspension after the late restore

At tick 1500 cars 27 and 28 were asleep, each about 0.14 mm from
the recorded pose. A normal move woke the chassis. For offline
TU6 restores of intact, sleeping BD790 cars within 1 mm and with
near-identical axes, use the motion setter without the world wake
notification. Logs 1512–1514 showed that this fixed the chassis.
Only the vertical components of the four filtered wheel vectors
still changed on each car.

Logs 1515–1518 tested saving the local wheel heights (experimental
PAR2). TU6 8253F7F8 calls 824F7080 before filtering, replacing those
heights from the suspension lengths on every update. PAR3 saves
the four lengths instead. Check ownership, class, wheel count and
the difference from local lengths before writing. PAR1 remains
readable. Reject the discarded PAR2 format. Live packets are unchanged.

Log 1519 matched all 70 samples of the original four-player session.
Log 1520 restored all 13 objects at 1500. All nine vehicle checksums
were still exact at 1530. Seats 1 and 4 differed by +0.002037 and
−17.148141. The late restore remains offline with full verification.
Logs 1508–1511 localized those character differences to the camera
distance and angle measurements and seat 4's target position.
Compare the cameras used by 822C9F60, especially the difference in
seat 4's camera distance from the character, before enabling late joins
from this checkpoint.

Logs 1521 and 1522 repeated the early control with PAR3. The
tick 150 restore matched all 943 individual object checks through
2100, including all 66 samples, spawn times and the input hash.
The release build and 13 selected headless tests passed.

### 2C · Camera obstruction history

Logs 1523 and 1524 traced TU6 822B4190 during 822B45D0. At 1501
and 1529 the fourth camera hit the same class of obstacle at the
same ray fraction (0.67953545). The full run retained a shorter
distance fraction (0.34508982) and a timer of 0.88. The restore
had 0.6795193 and zero. This also changed the best viewing angle
for seat 1 because 822C9F60 iterates all player cameras.

ANI4 adds four bounded floats per seat for the ordinary on-foot
camera. Require the controller and camera links in both directions,
a player camera and the same mode. No collision objects, pointers
or presentation matrices are serialized. ANI1–ANI3 remain readable.

Logs 1525 and 1526 matched all four seats and nine vehicles from
1500 through 1620. Logs 1527 and 1528 reproduced the next failure.
At 1650 only seat 3 differed. Its original first and fifth animation
layers changed clips from 2001 and 2101 to 113006 and 113106.
The restored character stayed idle. The late path is still offline.

### 2C · Exact replay from the late TU6 checkpoint

Logs 1529 and 1531 identified the armed deadline on action 2.
Log 1530 stayed in the launcher. TU6 8233B888 schedules the
variation 500–1999 frames ahead and 8233BEA0 starts it after the
deadline. ANI5 stores the remaining frames, including zero, on
the guest's action clock. Require the same action owner and armed
flag. At tick 1500 seats 1–4 had 165, 956, 135 and 710 frames left.

Logs 1532–1535 matched through 1650. At 1680 the host's clip
time was exactly 0.5 seconds in both runs but the game picked
113004 instead of 113006. The random state differed at the
boundary. The TU6 offline CP18 header adds that single shared
32-bit value to CP17. Restore it once after setting up the players.
No future choices or later frame values are supplied to the guest.

Log 1536 reproduced the original four-player session for all 70
samples. Log 1537 loaded its tick 1500 snapshot after 330 setup
ticks. All 273 object comparisons (four agents and nine vehicles
at 21 sample times), the campaign, spawn times and the final input
hash `6162DFD075FC9DB2` matched through tick 2100. The simulation
reported 4.28 seconds including setup, excluding initial level load.
This proves one offline route. It does not resolve the missing
traffic at tick 900 or establish live checkpoint admission.

On the cleaned release build logs 1538 and 1539 matched all 943
object comparisons from tick 150 through 2100. Log 1540 restored
the late export again and matched all 273 comparisons in 4.59
simulation seconds. All 13 selected headless tests passed with no
compiler warnings. These checks replay one recorded shared world
in isolated processes. They do not exercise a new network admission.

### 2C · Checkpoint capture on the live host

TU6 hosts with late joins enabled now retain the action stream,
camera and animation state, equipment and expired damage entries
at eligible captures. The physics pass uses the host's own car IDs
to capture suspension after the world checksum. The render thread
pairs the snapshot with the matching session and world tick.
History rejects suspension records that disagree with the recorded
vehicle identities or world checksum.

To test the live exporter, start the [loopback service](status.md#running-the-diagnostic-on-windows)
and use four fresh profiles with the same build.

```powershell
.\tools\mp16-instance.ps1 -Name a -AutoRoom -StreetLevel -Port 18791 -RecordTicks 2100 -ExportCheckpoint 1500
foreach ($name in 'b','c','d') {
    .\tools\mp16-instance.ps1 -Name $name -AutoRoom -StreetLevel -Port 18791
}
```

Wait for both the live checkpoint and full recording to report
`valid=true`. Save the four logs and close the test instances.
Use the run ID printed for Roam-a. The host writes `mp16.tail`
beside `mp16.replay`. If the checkpoint is unavailable or cannot
be written, the full recording continues independently.

```powershell
.\tools\mp16-instance.ps1 -Name a -AutoRoom -StreetLevel -Port 18791 -ReplayRun $hostRun -ResumeCheckpoint -FastReplay
```

Pass the host log as both the checkpoint source and one of the
four live logs. For example, with logs 1541–1545 archived locally,

```powershell
$logs = 1541..1544 | ForEach-Object { "build/mp16-evidence/1541/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 70 --resume-objects --resume-from $logs[0] --replay build/mp16-evidence/1545/crackdown_1545.log @logs
```

Logs 1541–1544 matched all 70 samples in one four-player room,
including the docks encounter and seat 2's respawn at 806. The
host captured tick 1500 with all four agents and nine cars. Log
1545 restored that file without first replaying from launch.
All 273 object comparisons and the final hash `AA8C04E24965BB6F`
matched. The checker rejected altered copies of the capture tick,
completion flag, campaign validation flag and object row.
Network delivery to a joining player still uses replay from launch.

Logs 1546–1549 repeated the 70-second live run in a new room after
separating checkpoint write failures from the full recording. Log
1550 matched all 273 comparisons in 4.29 simulation seconds with
the same final input hash. All 13 selected headless tests passed.
The two live tests used the same scripted route. Neither transferred
a checkpoint to a fifth player or exercised a write failure on disk.

### 2C · Checkpoint transfer to a fourth player

Use one local TU6 room. Launch a, b and c with `-AutoRoom -StreetLevel
-CheckpointJoinTest` on the same port. Wait for the host to log
`checkpoint tick=900 retained=true` before launching d with those
switches. The test is opt-in and uses the existing admission proof.
A host without a suitable capture can still serve the full launch
history. The replay window still ends at 9,000 ticks.

The host pins a single export for the transfer. It contains the CP18
records, the first 150 inputs and the authoritative input and world
pair at the checkpoint. The receiver requests up to eight 1,200-byte
pages at a time starting at the first hole. It checks the room epoch,
tick, offsets, exact sizes and 256 KiB limit before decoding. Setup
takes 330 ticks. It then compares the checkpoint and every subsequent
30-tick sample before taking control. This path requires idle agents,
complete equipment and parked vehicles with matching history.

Logs 1551–1554 used the launch fallback and admitted seat four at
3,442. All peers observed movement. The three survivors released
seat four at 4,015 and matched through 4,320. The first sector sample
was eight ticks after admission while the streamed model was pending
on all four machines. The checker compares pending tracker samples
separately during the first second and requires visible movement.

Logs 1559–1562 restored frame 900 and matched through 2,400. After
the grant at 2,422, only agent four differed at 2,430. Logs 1563–1566
confirmed the host spawned that agent at 85,767 ms and the joining
peer at 66,957 ms. The difference was exactly (900 − 330) × 33 ms.
TU6 823C900C copies the shared simulation milliseconds into the level
clock each step. CP18 now verifies both agree before advancing both.

Logs 1567–1570 passed after the clock fix. The host offered 47,536
bytes at frame 900 and retained a new capture at 1,800 while seat four
was loading. The receiver restored all nine parked cars, matched 636
individual object checks through 2,460 and joined at 2,486 with hash
`C78E0DA8D14A18FC`. Every guest matched all 247 agent and vehicle
checks from 2,490 through 3,030. The new agent moved on all machines.
The three remaining peers released seat four at 3,080 and agreed
through 3,390. To check the archived logs from the repository root, run

```powershell
$logs = 1567..1570 | ForEach-Object { "build/mp16-evidence/1567/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 101 --late-seat 4 --checkpoint-join --fast-output --drop 4 @logs
```

The local test covers one late join with three existing agents in the
garage. Moving vehicles, the docks route, reconnects from checkpoints
and rolling history beyond five minutes remain open.

Offline replay 1571 also matched the live capture from 1546 through
frame 2,100 after the clock change. All 273 individual object checks,
21 world samples, spawn times and the final input hash agreed.

### 2C · Bounded replay history

The TU6 checkpoint test now keeps a moving window of at most 9,000
input and world pairs. Each pair retains its original tick and input
hash. The 150 startup inputs are stored separately for setup. The host
prepares each eligible checkpoint as it arrives, keeps the last usable
one when a capture is unsuitable and pins the selected export during
transfer. Evicting a frame also expires its checkpoint and prior grant.
Once tick zero is gone, the host no longer advertises a replay from
launch. The five-minute limit on ordinary launch replay is unchanged.

The headless test advances through tick 18,900, rejects requests before
the retained range and verifies the transferred checkpoint, input hash,
world proof and admission at 18,945. The non-rolling control expires
at 9,000. The parity checker accepts `--rolling-join` in place of
`--checkpoint-join` to require a full 9,000-frame window with tick
zero evicted, the newest eligible export and a bounded replay tail.
Setup and replay timings exclude process startup and world loading.

Logs 1572–1575 exercised the rolling transfer after the launch
frames expired. At tick 11,700 the host kept ticks 2,701–11,700 and
sent a 47,536-byte checkpoint. The receiver rejected the first world
check. The three agents and seven cars matched, but the first two
parked cars were 0.053 m higher on the host and their checksum
contributions each differed by 0.525. Their resting positions had
changed between 4,500 and 5,400. The live path skipped the parked
vehicle setup used by disk replay. It now runs the same unique-match
preload at tick 30. A checkpoint test host can also record the initial
three-player timeline for independent replay. End that recording before
granting the fourth seat because disk replay cannot grow its roster.

Logs 1576–1579 passed the same 11,700 boundary with hash
`D60A0D11E12939E0`. The host recorded through 12,000 with
`-RecordTicks 12000 -ExportCheckpoint 11700`. Both original guests
matched all 4,800 object checks through that recording. The new
guest preloaded cars 1 and 2, restored all nine parked cars and
matched 672 checks from 11,700 through 13,350. Setup took 1.75 s
and the 1,659-tick replay took 8.08 s including handoff. These
timings exclude launch and world loading.

Seat four joined at 13,359 with hash `2D977F646B14B86B` and moved
on every machine. Each guest matched all 286 agent and vehicle
contributions from 13,380 through 14,010. The three survivors
released the seat at 14,054 and matched through 14,370.

```powershell
$logs = 1576..1579 | ForEach-Object { "build/mp16-evidence/1576/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 467 --late-seat 4 --rolling-join --fast-output --drop 4 @logs
```

This is one opt-in loopback test with an idle roster in the Agency
garage. It does not establish moving traffic, long-distance streaming
or checkpoint reconnects. Ordinary rooms still use launch replay.

Offline replay 1580 restored the live host's saved tick 11,700
checkpoint. All 132 object contributions and 11 world samples through
12,000 matched, as did the final input hash `733B9DD3D507873F`.

### 2C · Returning to an occupied four-seat room from a checkpoint

For a full TU6 loopback test, launch a through d with the same fresh
`-Run` name and `-AutoRoom -StreetLevel -CheckpointJoinTest -ReconnectTest`.
Wait for `checkpoint ready` on the host. Close one guest, wait for
controller release and restart that guest with the same name and
arguments. The host checks the directory identity and seat against the
launch roster before sending the checkpoint. The returning process
replays the original four agents, the controller removal and the
three-player interval before asking to spawn again. The character
respawns at the launch pad. These runs predate the recovery of
unsaved skills and pickups tested below.

A full room needs the checkpoint before departure. Once a guest leaves,
new captures with fewer agents cannot substitute for it. The host
stops accepting grants when it can no longer fit the 45-tick handoff
in that checkpoint's 9,000-tick history. Without a usable checkpoint,
the deadline is still 9,000 ticks from launch. The host accepts only
one return and cannot migrate.

Logs 1581–1585 recorded seat three leaving at 1,089. The replacement
restored a 61,125-byte checkpoint at 900, replayed the departure and
returned at 2,638. Setup took 2.25 s and replay took 8.55 s. All four
games observed movement. Each guest matched 299 individual checks from
2,640 through 3,300. The host and seat two recorded another departure
at 3,415 as the test windows closed. The checker requires exactly one
departure and matching controller release within the measured interval.

Logs 1586–1590 repeated the test for seat two. The guest detached at
1,132, restored tick 900 and returned at 2,579 with its own camera.
Setup took 2.29 s and replay took 7.96 s. The three guests each matched
286 individual object checks after the return through tick 3,210.
Both runs used parked cars at the Agency garage. Recovery while
driving, subsequent disconnects and a return in a public game remain
untested.

```powershell
$dir = "build/mp16-evidence/1581"
$logs = 1581,1582,1585,1584 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 110 --checkpoint-join --fast-output --reconnect-from "$dir/crackdown_1583.log" @logs
$dir = "build/mp16-evidence/1586"
$logs = 1586,1590,1588,1589 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 107 --checkpoint-join --fast-output --reconnect-from "$dir/crackdown_1587.log" @logs
```

### TU6 checkpoint controls

On matching TU6 builds, use F8 in a trusted room with at least three
seats. Start with the last seat empty for one late join, or fill the
room for one reconnect. Enable **Allow late joins** or **Allow one
reconnect**, then **Offer rolling checkpoints** before starting. The host should
run a few steps about three seconds into gameplay, then stop. Without
early movement, the room switches to launch replay with the usual
five-minute deadline. Keep cars parked and agents on foot near the Agency pad. The host panel
shows when a checkpoint is ready. For a reconnect, wait for that
indicator before leaving. The returning player needs the original
online identity.

If a tracked vehicle moves or rotates after the last parked checkpoint,
new arrivals use launch replay until a newer usable checkpoint is ready.
After launch history expires, wait for a fresh checkpoint. Keep vehicles
parked during a transfer. Movement after the host begins sending can
still cause the receiver to reject the restore.

The newcomer selects **Use host checkpoints** before **Ready**.
Both options start off in manual rooms. Retail, Keys and rooms starting
with multiple vacancies have no rolling export. Guests can still replay
from launch while that history is available. After launch history expires,
joining requires a usable checkpoint. A failed restore requires leaving
and retrying. The host releases the export when a pending guest leaves.
A stalled partial transfer times out after 15 seconds without progress.

Logs 1591–1595 used the F8 controls with no automated input. The host
offered 47,536 bytes at tick 900. The fourth game restored all nine
parked cars but rejected the first checksum with 12 objects on each
side. The original three kept playing. A fresh fourth process left
checkpoints off, replayed from launch and entered at 4,881. All four
agreed on all 188 world samples through 5,640. After a two-second run,
all three observers showed the fourth player at (1905, -1809) with
0.00 m error, up from (1895, -1822). All three detached the controller
at 5,684 and matched through 6,000. This run compares aggregate world
checksums. It predates per-object logging at manual checkpoint boundaries.

Logs 1596–1599 repeated the four-player test on the revised build
with automated movement. Seat four restored the tick 900 checkpoint
in 1.82 s, replayed 1,114 ticks in 5.80 s and joined at 2,014. All
peers observed movement. The newcomer matched 456 object checks
before admission and 208 afterwards through 2,490. The original two
guests each matched 1,012 checks. The scripted host runs briefly near
the start, so this does not resolve the idle manual mismatch.

```powershell
$logs = 1596..1599 | ForEach-Object { "build/mp16-evidence/1596/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 83 --late-seat 4 --checkpoint-join --fast-output @logs
```

Logs 1600–1603 tested a guest requesting a checkpoint from a host
with offers disabled. The host retained the 150, 900 and 1,800
captures locally. The guest automatically replayed from launch,
joined at 1,985 and moved on every machine. All four matched through
2,460.

```powershell
$logs = 1600..1603 | ForEach-Object { "build/mp16-evidence/1600/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 82 --late-seat 4 --checkpoints --fast-output @logs
```

### 2C · Stationary host at launch

Logs 1604–1608 used a manual F8 host and three scripted guests.
The initial guest at seat four reproduced the rejected tick 900
checkpoint from log 1594 with the same hash. Only the host character
differed, by exactly +1.0. All other characters and cars matched.
After the guest quit, the panel advanced from tick 900 to 1,800.
The host ran for two seconds around tick 2,055. The next guest
received 2,700 and again differed only on the host character, this
time by about +20. The game blocked both admissions. Moving after
the recorded 150-tick prefix did not correct this launch.

Logs 1609–1612 tested a longer neutral interval. The campaign
comparison passed but setup failed before restoring tick 900.
The 600-tick experiment was removed. The host now checks for at
least one metre of horizontal movement on foot between tick 30
and the end of the 150-tick prefix. This is a conservative filter
for a known failed restore. The receiver still checks the exact
world state before admission.

Logs 1613–1615 and 1617 repeated the stationary F8 launch with
both options enabled. Log 1616 stopped at the launcher before joining
because its disposable save directory could not switch versions.
The host switched to launch replay at 150 and displayed the deadline.
It retained the same tick 900 hash as the failed runs without offering
that checkpoint. A fresh guest automatically replayed from launch
and joined at 3,070. The host observed movement with 0.00 m error.
All four matched 115 consecutive world samples through 3,450.

Logs 1618–1621 verified the moving-host path after adding the
fallback. The guest restored tick 900 in 1.83 s, replayed 1,205
ticks in 6.24 s, and joined at 2,105. All four observed movement.
The newcomer matched 687 individual object checks through 2,550.
Each original guest matched 1,035. All three survivors released
seat four at 2,644 and stayed synchronized through 2,970.

```powershell
$logs = 1618..1621 | ForEach-Object { "build/mp16-evidence/1618/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 85 --late-seat 4 --checkpoint-join --fast-output --drop 4 @logs
```

### 2C · Six-player checkpoint smoke test

Logs 1622–1627 used one loopback room with five starting agents.
The host offered its newest eligible checkpoint at tick 1,800
(74,714 bytes, hash `8B01A4B05752AEA9`). Seat six restored all
five agents and nine parked cars in 2.96 s, replayed 715 ticks in
4.64 s including handoff, and joined at 2,515. Every game observed
movement. The arriving player matched 336 individual object checks
before joining and 195 after joining through 2,880. Each of the four
original guests matched 1,357. All five survivors detached seat six
at 2,975 and agreed through 3,300.

The verifier now derives the launch mask and checks every original
guest plus the newcomer. Changing only the first character's object
contribution in temporary copies of seat five's log made it fail at
the altered frame, separately at 1,800 and 2,760. Four-seat checkpoint
join and reconnect evidence from 1618 and 1581 also passed.

Use the loopback service on port 18791 and a fresh run name. Start
profiles a through e with the same options, wait for `checkpoint ready`
in the host log, then launch f. After admission and at least ten seconds
of gameplay, close f and allow the survivors another ten seconds.
The scripted checkpoint reconnect route remains four-seat only.

```powershell
$run = [guid]::NewGuid().ToString('N')
foreach ($name in 'a','b','c','d','e') {
    .\tools\mp16-instance.ps1 -Name $name -AutoRoom -StreetLevel -Port 18791 -CheckpointJoinTest -AutoSeats 6 -Run $run
    Start-Sleep -Milliseconds 1300
}
# After checkpoint ready
.\tools\mp16-instance.ps1 -Name f -AutoRoom -StreetLevel -Port 18791 -CheckpointJoinTest -AutoSeats 6 -Run $run

# Recorded run
$logs = 1622..1627 | ForEach-Object { "build/mp16-evidence/1622/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 96 --late-seat 6 --checkpoint-join --fast-output --drop 6 @logs
```

### 2C · Joining after traffic streams in at the docks

The TU6 loopback route `-DocksJoinTest` starts three agents in a
four-seat room and moves seat two to the docks at tick 1,050.
The test repeats the same move during replay. The game handles
traffic, combat and regeneration. No scripted traffic is injected.

Logs 1628–1631 restored the garage checkpoint at 900. At 1,080
all three agents and the six sampled garage cars matched, but all
six docks vehicles differed. One chassis was 0.040 m out of position.
The receiver rejected the comparison with all 15 objects present.

The host now records the last tick with nonzero vehicle velocity
or spin. It skips older exports for new requests and keeps an
in-flight export immutable. A stationary packet alone cannot make
an older checkpoint eligible again.

Logs 1632–1635 repeated the same tick 900 hash and used launch replay
automatically. Seat four replayed the district split, matched the
IDs, positions and speeds of five moving docks vehicles at 1,200,
and saw seat two respawn at 1,743 and become active at 1,865. The
newcomer joined at 2,158 and moved on every machine. Each guest matched
921 object checks before admission and 195 afterwards through 2,580.
The survivors released seat four at 2,780 and matched through 3,090.
The verifier rejected separate edits to one moving vehicle ID, the
respawn frame and the first agent contribution at 1,080.

Use a fresh run name with `-AutoRoom -StreetLevel -DocksJoinTest
-Port 18791` for a, b and c. Start d with those options around host
tick 600 so that it requests a checkpoint after traffic starts and
before tick 1,800. Close d at least ten seconds after admission and
allow another ten seconds for the survivors.

```powershell
$logs = 1632..1635 | ForEach-Object { "build/mp16-evidence/1632/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 86 --late-seat 4 --docks-join --drop 4 @logs
```

Logs 1636–1639 requested the join after seat two respawned. The
2,700 capture had nine parked cars but did not qualify for the idle
animation setup. The host offered launch replay and prepared a new
checkpoint at 3,600 while the guest was catching up. The guest matched
through 4,170 and entered at 4,183. This run failed at 4,200. The
host and both original guests agreed. The newcomer had identical
logged positions and view values but different character checksum
contributions. At 4,200 the first three differed by −0.0090332 each
and the newcomer by +0.4423703. The aggregate matched again at 4,410.
A later match does not clear a failed comparison.

### Parked checkpoint after a docks respawn

In logs 1640–1644 two successive attempts to join the same host failed
at the first restored sample, at 4,500 and 6,300 respectively. All nine
cars and the two agents who stayed in the garage matched. Seat two,
who had respawned, contributed exactly 8 less on the newcomer.

Logs 1645–1647 recorded a three-seat start with `-DocksJoinTest`,
`-RecordTicks 3900` and `-ExportCheckpoint 3600` on the host. Full
playbacks 1649 and 1651 both verified all 3,900 ticks with hash
`C84A2883B21CBCDA`. Resumes 1648, 1650 and 1652 reproduced the same
difference of −8 at 3,600 before any further player input. This isolates
the restore failure from network timing and the fourth player's spawn.

Logs 1653–1654 traced the first difference to the action controller
at 82303F68. The active lists in 1655–1656 did not explain it. In
1657–1658 the subtotal immediately before action 15 matched at
4303835.908576700. The action added 149 in full playback and 141 in
the restore. Logs 1659–1660 showed that the two selectors at offsets
110 and 111 were (9, 3) after regeneration and (0, 4) on restore.
The variation byte at 113 already matched. TU6 initializes the pair
in 82335C18 and includes both values in 82334E78.

ANI6 appends these two bytes to ANI5. It accepts only those observed
pairs on an idle capture. Other pairs prevent that capture from
being used for a live join. Restore uses the checked local action 15
object after validating its owner, type and action number. Earlier
records remain readable with their original behavior. The temporary
subtotal and field logging was removed before the next live test.

Logs 1661–1663 reproduced the original three-player recording with
the same tick 3,600 and final hashes. Guest 1664 received 4,500.
All three agents now matched, including seat two. At 5,010 two
garage cars moved on the host while the checkpoint was in flight.
Car one rose from 12.002 to 12.063 on the host and stayed at 12.002
on the guest. The guest rejected admission. The traffic guard checks
motion before the offer and cannot predict later motion.

Guest 1665 retried in the same room and restored the 47,573-byte
5,400 checkpoint. Setup took 1.72 seconds. The guest caught up 1,380
ticks in 6.49 seconds and moved on every machine after admission at
6,780. All 552 catch-up and 208 post-admission object checks matched
through 7,230. The two original guests each matched 2,769 checks
before admission and 208 afterwards. All three survivors released
seat four at 7,393 and matched through 7,710.

```powershell
$logs = 1661,1662,1663,1665 | ForEach-Object { "build/mp16-evidence/1661/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 241 --late-seat 4 --docks-join --checkpoint-join --drop 4 @logs
```

Offline resume 1666 used the new 3,600 export from host 1661.
Compared against the original recording (1645–1647), it matched all
132 object checks, 11 world samples and the final input hash through
3,900. The original reference ends before any fourth spawn. The new
host log includes the later live join and is verified separately above.

```powershell
$logs = 1645..1647 | ForEach-Object { "build/mp16-evidence/1645/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 130 --resume-objects --resume-from $logs[0] --replay build/mp16-evidence/1666/crackdown_1666.log @logs
```

### TU6 parked cars waking during checkpoint catch-up

The 12,000-tick garage recording from 1576–1578 reproduced the
in-flight motion failure without a live network. Full replay 1667
exported 4,500. The first two parked cars started moving at 4,853.
Resume 1668 failed at 4,860. Reapplying the transform in 1669 woke
both cars but introduced a rounding difference on the first car.

TU6 82A140F8 activates a sleeping simulation island without touching
the pose. During checkpoint catch-up the input queue holds one frame
until the following host sample is buffered, then releases the last
input at the replay or admission boundary. Match stable ID, type and
origin across consecutive packets. Only previously restored, intact,
sleeping garage cars can request activation. No extra network fields
or changes to checksum comparison are needed.

Logs 1670–1671 passed 4,860 but failed at 9,030. The restored
character contact path at 822E088C delivered zero impulses at 9,021
and 9,023. The first one woke the cars a second time. Diagnostic 1672
matched after skipping those empty contacts. The TU6 hook now checks
that call site, an exactly zero impulse, a current replica and a
sleeping restored garage car. Other impulses use the original routine.

The release build in 1673 matched all 3,012 individual checks across
251 samples from 4,500 through 12,000 with final input hash
`733B9DD3D507873F`. All 400 samples on each of the original three
machines agreed with full playback through the recording endpoint.
The later fourth player in those live logs joined after the recording
ended. The parked wake verifier rejected a missing activation, an
incorrect vehicle ID and an altered position.

### Streaming priority during checkpoint catch-up

In the docks route, the previous solution still failed at 5,010 during
a fourth player's live join (1674–1677). The host's scripted first move
could vary by one sample with rendering cadence. The docks diagnostic
now applies its forward actions on ticks 94 through 138. Recording
1681–1683 reproduced the failure in offline resume 1685. The first
difference was the first garage car's shared streaming priority at
+228. Poses, suspension and wheel histories agreed.

TU6 82141C30 advances an ordered class iterator at manager +772 each
tick. At 4,500 the full replay in 1686 was at the end sentinel. Resume
1687 was one class behind. The two refreshed vehicle priorities on
5,007 and 5,008 respectively. PAR4 adds one word to PAR3 with the
iterator's one-based rank or zero for the sentinel. The receiving game
walks its own bounded class tree to resolve the rank. Legacy PAR1 and
PAR3 records remain readable. The ordinary world packet is unchanged.

Replay 1688 exported 4,500 from the same recording. Resume 1689 restored
nine parked cars and class 0/5. The first car woke at 5,002 and matched
the host's position and speed at 5,010. All 372 individual checks in
31 samples through 5,400 agreed, with final hash `C79789952FDFFD62`.

The interrupted 1690–1692 session ended with three players. In
1693–1696 the host offered tick 4,500 before the cars moved. Seat
four restored class 0/5 and all nine parked cars. It reproduced the
wake at 5,002 and the host's speed of 0.102 at 5,010. All four logs
recorded the same admission at 5,731, mask 15 and input hash
`FA4D47CF13652A7E`. The three survivors detached seat four at 6,864
and agreed at 7,050. The host log lacks the 3,150 comparison, so the
full-run verifier rejected this batch.

Run 1697–1700 preserved the 3,150 sample and joined seat four at
5,429. During a slowdown the late player's 1.5-second input produced
only 0.16 m of movement. The verifier correctly rejected it. The
docks diagnostic now schedules 45 forward samples for the late owner
starting 164 ticks after admission, independently of render rate.
Other routes continue using ordinary input capture.

The repeat in 1701–1704 passed the full verifier. Three players agreed
on five moving docks vehicles at 1,200 and seat two's respawn at 1,742.
The guest restored 47,577 bytes at 4,500, woke car one at 5,002 and
matched its position and speed at 5,010. Setup took 1.83 seconds.
Replaying 1,106 ticks took 5.81 seconds including handoff. Seat four
joined at 5,606 with hash `9EB081B06F37F6A5` and moved 11.88 m on all
four machines. Each guest matched 247 individual object checks from
5,610 through 6,150. All three survivors released the fourth agent at
6,173 and matched through 6,480. The checkpoint was captured while
parked. This does not validate capturing a moving vehicle or replaying
a driver in transit.

```powershell
$logs = 1701..1704 | ForEach-Object { "build/mp16-evidence/1701/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 205 --late-seat 4 --docks-join --checkpoint-join --parked-wake --fast-output --drop 4 @logs
```

### Offering a checkpoint after garage cars settle

The earlier wake test started the transfer before the wake. A new
request after motion previously had to wait for the next checkpoint
or replay from launch. The host now tracks the complete vehicle list
from a current PAR4 capture. Until the next capture, small suspension
movements can use the existing wake replay. The host compares every
frame with the captured pose, including when vehicle order changes.
An ID, type, origin, health or roster change, a wreck or a blast ends
the exception. Limits are 0.10 m from the parked position, 0.25 m/s,
0.10 rad/s and a 0.02 difference in each basis vector. These limits
select a replay source only. All object checks still require exact
agreement.

For logs 1705–1708, launch the first three docks players and start the
fourth around host tick 4,410. The offer must occur after the wake and
before the next checkpoint. The host offered 4,500 after motion through
5,024. Seat four restored in 1.69 seconds, replayed 1,425 ticks in
6.62 seconds and joined at 5,925 with hash `BDC960C9AD5E2D0A`.
The receiver matched 576 individual checks before admission. Each
guest matched 247 checks after admission through 6,480. All three
survivors detached seat four at 6,558 and matched through 6,870.
The check rejected the earlier offer in 1701–1704 and changes to the
motion timestamp that put it outside the replayed wake interval.

```powershell
$logs = 1705..1708 | ForEach-Object { "build/mp16-evidence/1705/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 216 --late-seat 4 --docks-join --checkpoint-join --offer-after-wake --fast-output --drop 4 @logs
```

### Admission with a driver in the room

The launch-replay driving route starts three players, positions seat
three beside a garage car on tick 300 and presses the entry button at
360. Only the driver supplies pedal input. The fourth game reconstructs
the original approach and consumes the recorded actions. No checkpoint
is substituted for vehicle entry.

In 1709–1712 all four games accepted the same tick 2,305 grant. Only
the driver's game failed to register seat four. It tested the new
character's launch position against its own seated controller, so it
counted 12 objects instead of 13 at 2,340. A scheduled admission now
checks simulated agents from the previous shared frame. An agent
inside a car can establish proximity to the pad. A vacant area is
still required and the entering character must be alive and on foot.
Initial launch retains its original placement checks.

Logs 1713–1716 showed the fourth tracker registered on every machine
at 2,937. The car got stuck and accelerated replay exhausted the
ordinary event log allowance. A separate sample budget in 1717–1720
recorded the same car trajectory on all four machines through 2,790.
The verifier rejected that run for insufficient movement after 2,459.
The driver now releases the pedal above 5 m/s and anticipates braking
using longitudinal speed. This changes test inputs only.

Logs 1721–1724 passed with one TU6 room. Seat three drove car 4
while seat four replayed from launch and joined at 2,248 with hash
`CFF805CA3AABD2AE`. At 2,250 all four reported the same speed of
8.10 m/s. All 128 once-per-second occupied-car samples from 390
through 4,200 matched. Each guest matched 888 individual checks before
admission and 858 afterward. Seat four moved on all machines. At 4,258
the three survivors detached seat four and agreed through 4,560,
including 11 more identical driving samples.

The driver tracker looks ahead of the car. At 2,400 and 2,550 the
fourth character's sector membership was 11 on every machine, with
the driver tracker outside the sector. At 2,700 it was 15 on all four.
The driver verifier compares the membership sequence, allows only
the driver's bit to vary and requires full coverage as well. The
ordinary join check still requires the full mask. Changing a vehicle
ID, removing a sample, changing the occupied position or reporting
an unseated driver each failed verification.

Start a dedicated loopback server and launch a, b and c with the
same flags. Start d once the host log shows seat three driving near
tick 720. Close d after at least ten seconds of live movement. Allow
ten more seconds of simulation before closing the other seats. Set
the verifier duration to a whole second before the departure.

```powershell
.\tools\mp16-instance.ps1 -Name a -Port 18791 -AutoRoom -DriverJoinTest
$logs = 1721..1724 | ForEach-Object { "build/mp16-evidence/1721/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 140 --late-seat 4 --driver-join --drop 4 @logs
```

This exercises the launch history within five minutes of startup.
A rolling checkpoint with a seated driver still lacks vehicle-entry
and control state. The occupied pad case is covered below. A room with no one near the
original pad still needs an alternative placement strategy.

### Replaying vehicle entry after an on-foot checkpoint

The host associates each outgoing game frame with the occupied car ID
for each seat. This stays local to the host. A complete PAR4 garage
capture can now cover a driver entering a known car after the
checkpoint. Track the same ID and seat on every frame. The driven car
must stay within 32 m of its captured position. The limits on all
other cars, health, wrecks, blasts and changes of vehicle roster still
apply. At this stage the first exit, switch, additional occupant or unknown vehicle
ends this exception. This is a bounded replay of vehicle entry, not
serialization of a seated driver.

For 1725–1728, use `-DriverJoinTest -CheckpointJoinTest` with the same
loopback setup. Start seat four near tick 1,500. The host offered
tick 900 after vehicle motion at 2,219. Seat four restored all nine
cars, replayed entry and drove through 2,187 recorded frames in
11.54 seconds after 2.05 seconds of setup. Seat four joined at 3,087
with hash `F83FB8E0BDEF1D9B`. The three original machines and the
joining one matched 118 occupied-car samples. Each guest matched 689
object checks from 3,090 through 4,650. The survivors detached seat
four at 4,677 and matched through 4,980. The verifier requires every
scheduled capture before vehicle entry and rejects a later capture
while the player remains seated.

```powershell
$logs = 1725..1728 | ForEach-Object { "build/mp16-evidence/1725/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 155 --late-seat 4 --driver-join --checkpoint-join --drop 4 @logs
```

In 1729–1732 the fourth player connected to the room but did not
enter the world. The host prepared a transfer at 7,200 and retained
captures at 8,100 and 9,000 without preparing either one for transfer.
Retaining a newer capture could replace the garage tracking data while
the sender still held the earlier checkpoint. Once the car moved,
the sender could no longer use that earlier checkpoint. Garage tracking
now advances only when preparation succeeds. A headless regression
test rejects a newer capture with an incompatible animation and checks
that the prior transfer remains available after suspension motion.

The longer route uses `-RollingDriverJoinTest` on every machine.
Start three seats first. After the host logs `join driver frame=11400`,
launch the fourth seat with the same switch. Seat three approaches at
10,950, requests entry at 11,010 and begins driving at 11,340.
The host must have prepared an eligible checkpoint after launch history
expired. The verifier checks the retained range and rejects a fallback
to launch replay.

Logs 1733–1736 passed in a single four-player TU6 room. The host kept
ticks 1,801–10,800 and offered the 47,546-byte checkpoint after motion
at 12,250. Seat four restored all nine cars, spent 1.78 seconds in
setup and replayed 2,282 ticks in 10.52 seconds. It joined at 13,082
with hash `8866AD9A5C1B8ADA` and moved on every machine. All four
matched 88 samples of car 4. The late guest matched 924 object checks
through tick 13,080 and all guests matched 247 more each through
13,650. Seat four detached at 13,819. The remaining three matched
through 14,130. This run used a new eligible capture at 10,800.
Logs 2109–2112 below later verified fallback to an older eligible
capture when a newer one was unavailable.

```powershell
$logs = 1733..1736 | ForEach-Object { "build/mp16-evidence/1733/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 455 --late-seat 4 --driver-join --rolling-join --drop 4 @logs
```

### Successive joins with an occupied launch pad

A late arrival normally uses the center of the original launch pad.
If a live agent is already there, the game tries the 16 positions of
the 3.5 m launch ring in a fixed order. All peers use the same
simulated roster, including a guest replaying an earlier arrival.
The first position with at least 1.25 m of horizontal clearance from
nearby agents becomes that seat's spawn and default respawn. This
check covers agents only. It does not test for obstacles or find a new
district when everyone has left the area. A full ring or an unloaded
pad still has no safe fallback.

Use `-AutoRoom -OccupiedJoinTest` in one four-seat loopback room.
Start a and b together, c after the host starts moving, and d after
c goes live. Seat three waits on the pad until 160 ticks after seat
four joins, when both start walking. Check the placement on each
machine against the actual streaming tracker positions before they
move. Then close d and check the remaining three for ten seconds.

In logs 1737–1740 seat three arrived at 1,764. All four machines
placed seat four at offset (3500, 0) mm at 3,447. Their trackers
agreed before and after movement and the three survivors detached
seat four at 4,165. The original per-object diagnostics were sparse
after 1,200, so this test now records the full breakdown at every
comparison through both joins.

TU6 logs 1741–1744 passed with seat three admitted at 1,823 and
seat four at 3,508. Each guest matched the host on 660 object checks
before the first arrival, 672 between arrivals and 234 with all four
agents through 4,020. All four reported the same 3.5 m offset and
movement of both new agents. The three remaining games released
seat four at 4,181 and matched through 4,500.

```powershell
$logs = 1741..1744 | ForEach-Object { "build/mp16-evidence/1741/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 134 --late-seat 4 --successive --occupied-pad --fast-output --drop 4 @logs
```

### Joining near a shared supply point away from the garage

If the original formation has no usable placement, inspect the game's
respawn table. Require a matching shared supply count and an unlocked
point with a living agent within 50 m horizontally and 6 m vertically.
Reject overlap within 1.25 m and keep 5 m clear of drivers. Choose the
point closest to an agent, breaking ties in table order. Use the
supply point's XYZ for this arrival only. Default respawn still uses
the launch formation. Joining in a district without a nearby unlocked
supply point remains open.

Use `-AutoRoom -SupplyJoinTest` on four fresh TU6 instances. Start a,
b and c together and d after tick 810. At 600 the host uses the native
supply setter to open point 14. All three original agents move from
the garage to the roof about 1.6 km away. The fourth player replays
the move and must appear at the center, walk over a metre and stay on
the roof. The verifier checks every sampled vehicle and agent.

In 1745–1748 the host's test offset placed it over the edge. The
late game rejected three traffic vehicles at 690. Moving the host
inward kept all three agents on the roof in 1749–1752. Two newly
spawned cars disagreed at 720 during accelerated replay.

In 1753–1756 the replay used the guest limiter for 180 ticks after a
district jump. Seat four matched the host through replay, joined at
2,614 at supply point 14 and walked about 2 m. Seat three had already
diverged on cars 14 and 19 at 1,140. In 1757–1760 all three guests
agreed with each other but differed from the host on car 19 at 1,200.
These runs fail world parity even when the new character appears.

For the staggered test use `-AutoRoom -StaggerSupplyJoin` with the
same launch order. Seat three travels at 300, seat two at 450 and the
host at 600. This exercises both streaming groups before they merge.
During catch-up, a continuing group leader moving more than 350 m in
one tick re-enables the guest frame limiter for 180 ticks. Replay
output stays suppressed and physics still runs at a fixed step. This
adds time to catch-up and has not resolved all traffic differences.

Logs 1761–1764 passed. All machines reported rooftop membership masks
4, 6 and 7 at ticks 450, 600 and 750. Seat four joined at 2,790 with
hash `C4834779F77D58A5`. The player appeared at point 14 and walked
2.07 m across the roof. Each guest matched 1,335 individual object
checks through 2,760 and 288 more through 3,300. The remaining three
released seat four at 3,493 and matched through 3,810.

```powershell
$logs = 1761..1764 | ForEach-Object { "build/mp16-evidence/1761/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 110 --late-seat 4 --stagger-supply --drop 4 @logs
```

For the simultaneous move use `--supply-join` instead of
`--stagger-supply` and set the duration to cover the new admission.

### Simultaneous rooftop relocation and explosive timing

In logs 1765–1780 the first detected mismatch moved between frames
1,140 and 1,200. A temporary trace included every tracked car, its
driver inputs and wheel state, plus the local explosion requests
before host dispatch. In 1777–1780 the local game clocks agreed.
At tick 1,135 seat two armed an explosive at street level while
the host armed it at 1,154. The deadline equalled the current
game time in both cases. Car 19's height first differed by about
5.7 mm at 1,147. Dispatching the same host blast on every machine
did not undo the earlier local difference.

Logs 1781–1784 passed with diagnostic tracing. The second projectile
appeared at 1,029 and all machines armed it at 1,135. Seat four
joined at 2,636 with hash `6929F62B1A7F9991`, appeared at point 14
and moved on all machines. Each guest matched 1,232 object checks
through 2,610 and 288 more through 3,150. Seat four left at 3,437
and the other three matched through 3,750. This single pass does
not establish repeatability.

```powershell
$logs = 1781..1784 | ForEach-Object { "build/mp16-evidence/1781/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 105 --late-seat 4 --supply-join --drop 4 @logs
```

In 1785–1788 the second projectile appeared at 1,029 on the host
and 1,049 on seats two and three. Those two guests matched the
host's 18 dispatched explosions but made only 17 local requests.
Logs 1789–1792 passed through 3,150 with all 18 requests matching.
The three survivors matched through 3,690.

In 1793–1796 a trace of the character holding the explosive showed
the host in weapon state 11 by 909 and the two original guests still
in state 9 until 911. The action random value agreed at that point.
The two guests failed the vehicle checks at 1,200. In 1797–1800 all
four games switched to state 11 at 911 and matched through 3,150.

The default event log can drop records during accelerated playback.
For example, 1800 only logged 25 of the host's 27 dispatches. The
supply diagnostic now records local requests and dispatches in one
ordered stream with its own 8,192-line budget. The verifier rejects
a saturated trace and compares ticks, kinds, IDs, types, coordinates
and sources over the shared interval. Older logs without this stream
can still verify placement, movement and checksums.

In 1805–1808 seat two first differed at record 19. In 1809–1812
seat four differed at the same record during replay. Both requested
the second explosion at 1,135 instead of 1,154. A temporary TU6
trace found a prior difference in the NPC command at character
offset 3024. The controller stopped aiming at a moving street
target at 907 or 909. In 1813–1816 the AI instance at controller
offset 2516 changed its field at +804 from 21 to 22 on the host
at 907, while seat three still had 21. The corresponding command
at +1328 was 12 or 10. The earlier cause remains unresolved.

Logs 1817–1820 passed with tracing. All four agreed on 27 requests
and 27 dispatches, including replay. Seat four joined at 2,647
with hash `E1D0831EDCA3563B`. Each guest matched 1,247 object
checks through 2,640 and 272 more through 3,150. Seat four left at
3,340 and the three survivors matched through 3,660. The temporary
AI, projectile and wheel traces have been removed.

```powershell
$logs = 1817..1820 | ForEach-Object { "build/mp16-evidence/1817/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 105 --late-seat 4 --supply-join --drop 4 @logs
```

### 2C · First route after a district loads (TU6)

The simultaneous rooftop move exposed a difference before either
the grenade launch or the car checks. In 1845–1848 seat four
reversed the first two NPCs scanning targets at guest tick 835.
In 1849–1852 actor 72 had a different deferred-work score before
the sort at 760. Each target advances a shared four-phase scan.
TU6 only permits one task 8 weapon check per frame. At simulation
frame 905 some games had already spent that check. The same NPC
chose the same grenade two frames later, changing its flight and
the timing of damage to traffic.

Changing the weapon budget, rotating the entire actor list and
sending the host's scheduler scores all failed repeat tests.
In 1869–1872 all guests corrected scores at 612 and 620 yet
failed at 1290. None of these experiments remain in the build.

In 1881–1884 the host and seat two started paths for actors 69 and
72 at frame 611. Seats three and four started them at 612. Actors
68 and 70 differed at 619 and 620. In 1897–1900 actor 69 was
active everywhere at 611, but its pose differed by 612. In
1909–1912 the host already had a route at brain +132 at 611.
Seats two and four had no route or navigation graph until 612.
Waiting a tick on the whole NPC update still failed at 2100.

TU6 assigns a route through 821711F8. Delaying the first lookup
alone passed 1921–1924 and failed 1925–1928 at 1290. Applying
a delay to every assignment passed 1933–1936, but twelve calls
from 821A3458 had no observed retry. Those calls must run normally.

The MP16 hook only handles the retrying search at 821A41F4 after
it has checked both navigation points. It lets a new type 4 route
bind at a four-tick boundary when both route and graph are absent.
The next boundary is at most three ticks away. Existing paths,
one-shot assignments, the base build and sessions outside fixed
stepping retain the guest behavior. Starts that fall in different
four-tick windows can still diverge. No packet or checksum changes
are required.

With tracing in 1937–1940 every deferred assignment had a later
retry. Seat four joined at 2637 and moved on all four machines.
Each guest matched 1,520 object checks through 3150 and all 29
local explosion requests and host dispatches. The survivors
matched through 3660 after seat four left at 3338.

Two consecutive release runs without tracing passed with fresh
profiles. All three original players moved together at frame 600.
Seat four replayed from launch, spawned at supply point 14 and
moved on all four machines. In each run every guest matched 1,520
object checks through 3150, 29 local explosion requests and all 29
host dispatches. All 13 selected headless tests passed.

| Logs | Live at tick | Join hash | Seat four left | Survivors matched through |
| --- | ---: | --- | ---: | ---: |
| 1941–1944 | 2614 | `79BA7F1F3A3ADBFC` | 3371 | 3690 |
| 1945–1948 | 2637 | `74041B1E516127D7` | 3344 | 3660 |

```powershell
foreach ($first in 1941, 1945) {
    $logs = $first..($first + 3) | ForEach-Object { "build/mp16-evidence/$first/crackdown_$_.log" }
    python tools/mp16-check-parity.py --seconds 105 --late-seat 4 --supply-join --drop 4 @logs
}
```

### 2A · Combat threat without injected gang events

Launch four TU6 profiles with `-AutoRoom -StreetLevel -RetaliationTest`
on the loopback Worker. The test now accepts The Keep and the default
loadout automatically. The route uses Keys to
keep seat 3 alive on the docks landing and requests 25 aim and fire
bursts with the local pad. It leaves the gang threshold, threat
and event generation to the game. Check the four logs with
`--retaliation --seconds 70`.

Logs 1949 to 1952 matched through 2100. All four recorded gang 5
rating increases for seat 3 at 643 and 799, from zero to one and
then two. The checker rejected altered copies with a different
seat, gang or frame. This tests attribution below the alert threshold
of 30. It does not demonstrate a dispatched squad.

### 2A · Combat crossing a staged gang alert threshold

Use `-AlertTest` instead of `-RetaliationTest` with the same four
TU6 launches. The probe calls the game event routine 29 times at
570 for seat 3 and gang 5. The setup must end at 29 of 30 with no
active alerts. The event log may throttle individual setup lines.
The separate probe records the resulting rating and alert mask.

Logs 1953 to 1956 passed the original `--alert --seconds 70` check. Seat 3 earned
the last point at 643. At 644 the game activated gang 5 for seat 3.
All 49 district samples from 660 through 2100 selected tracker 3
and remote owner 3 with no home owner. The four processes agreed
on 11 successful gang 5 vehicle requests after activation, starting
at 660. The checker rejected changes to the staged rating, activation
tick, district tracker or vehicle owner.

TU6 82579650 returns a nonzero result on a successful district
vehicle request. Ordinary traffic uses this routine too. The owner
in this log is the gang alert owner at request time. The test does
not identify the vehicle occupants or establish pursuit by a hit
squad. A buildup from zero to 30 through combat remains unverified.

### 2A · Matching alert vehicle occupants to roadside attackers

Launch four fresh TU6 instances with `-AutoRoom -StreetLevel -AlertTest`.
The route still starts gang 5 at 29/30 using the guest event routine.
Only seat 3 requests one 1.3-second aim and fire burst at tick 600.
At 900 the route moves seat 3 from the landing to the roadside.
No further fire input is scripted. God Mode keeps the target alive.

TU6 82579650 passes the inverse of the nonzero district skill test
to 8257D2C8, which forwards it to 8257D1F0 for the driver and each
passenger. The checker pairs each successful vehicle with its occupants
by frame and vehicle address within each process. It requires the
nonzero skill path for those crews. The damage hook validates both
directions of the character link. The checker matches controller,
body and body serial because the game reuses addresses. Only the
vehicle sequence, seat index, hit frames and amounts are compared
across peers. Guards and passing traffic do not count.

Logs 1961 to 1964 passed `--alert --seconds 70` with six vehicles,
12 occupants and 129 matching bullet hits through 2100. The driver
from 676 hit seat 3 five times after the move. A passenger from 918
hit seat 3 another 124 times. The current test requires both a driver
created before the move and a passenger created afterward. It rejects
altered copies with missing serials, ordinary traffic, a different
target, mismatched damage or no roadside move.

Earlier logs 1957 to 1960 used repeated fire through 2040. For that
recording use `--alert --sustained-fire --seconds 70`. A driver and
passenger from the same vehicle at 676 hit seat 3 a combined 77 times.
The earlier stationary logs 1953 to 1956 lack the new occupant evidence.

This demonstrates attacks by freshly dispatched occupants in the
alerted district. It does not show how they choose between nearby
players or a full buildup from zero without staged events.

### 2A · Choosing between nearby Agents in a TU6 alert

Use four fresh TU6 `-AutoRoom -StreetLevel -BystanderTest` instances.
This extends the single-burst staged alert with an uninvolved seat 4
five metres west of seat 3 at frame 900. Check with `--seconds 70
--alert --bystander`. The checker requires both players alive and
within 2 to 10 metres at each 30-frame sample. It compares each
bullet's victim and amount separately from the squad's first target.
It rejects missing or wrong focus, an absent bystander, a dead or
distant player, or a bystander taking at least as many hits as seat 3.

Before the fix, 1965 to 1968 agreed on 32 hits to seat 4 from the
driver spawned at 676. The nearest-player queries in 1969 to 1972
did not account for the attackers. An individual NPC filter in 1973
to 1976 missed them too. Both experiments were removed. In 1977 the
driver and passenger from 676 shared a squad whose first target was
seat 4. Another shooter hit both players with seat 4 first on its list.

TU6 82181858 decides whether to admit a controller to the squad's
threat list. After a native acceptance MP16 checks for a linked crew
member with role 4 or 6 on the alert path. If an Agent has no alert
for that gang and a living, alerted Agent is less than 20 metres
away, the squad defers the uninvolved Agent. The 20-metre radius is
a tuning choice. Other alerted Agents stay eligible. The guest still
handles ordinary traffic, stale identities, distant players and
damage. Tests cover slot 16, multiple alerts, controller replacement,
session changes, death and the distance boundary.

Logs 1981, 1982, 1983 and 1985 matched 70 seconds with six vehicles
and 12 occupants. Log 1984 stopped at the launcher and was replaced
before the room launched. At all 295 linked bullet hits the first
squad target was seat 3. Seat 3 took 277 hits and seat 4 took 18.
The ranking check observes the first entry at impact, so it cannot
establish the aim point of every round at firing time.

Logs 1986 to 1989 matched 70 seconds of world state and the squad
ranked seat 3 first at all 31 linked impacts, but seat 4 took 29
of them. Only one crew member hit the pair. This failed the stricter
bystander test. The logs did not capture the shooter's position.

Logs 1990 to 1993 passed the same check, including all 295 hits and
the same victim counts as 1981. For all 18 hits on seat 4, the
shooter was west of both players and seat 4 was between the shooter
and seat 3, 0.61 m from their line in the horizontal plane. The
result is consistent with crossfire on that route. The earlier
failure remains unresolved. The test retains both the hit majority
and multiple attacker requirements.

## Retail squad focus and campaign respawn

Use `-Base -AutoRoom -StreetLevel -BystanderTest` for four fresh
profiles on the same loopback service. Check all four logs with
`--seconds 70 --alert --bystander --retail-alert`. Retail uses the
campaign with normal health. The three hooks for district vehicles,
occupant creation and squad candidates have matching instruction
sequences in both games. The NPC role, ordinary traffic flag and
squad pointer are 16 bytes later in the retail controller.

Logs 1994 to 1997 matched for 70 seconds but never crossed 29/30.
With earlier aim and a longer burst, logs 1998 to 2001 earned the
last point at frame 655. The first 29 points were scripted. The
alert started at 656, cleared at 1083 and seat 3 respawned at 1171.
The squad ranked seat 3 first at all 52 linked bullet impacts.
The agents ended up less than a metre apart after seat 3 was
knocked west. Seat 4 took 38 hits, failing the distribution check.
In logs 2002 to 2005 moving seat 4 toward the
water left the pair on different levels. Only one bullet landed
before seat 3 died. The next run moved seat 3 six metres inland
instead and retained the multiple attacker and hit majority checks.

Retail logs 2006 to 2009 passed 70 seconds in a single room.
Seat 3 earned point 30 at frame 655 and gang 5 activated at 656.
Five vehicles brought ten occupants. All 13 linked roadside bullet
impacts through the alert clear at frame 858 hit seat 3 with seat 3
ranked first. All four processes agreed on 60 linked impacts overall,
including 47 after the alert cleared. Two of those later impacts
hit seat 4. Seat 3 returned at frame 946 with full health at the
next sample. Seat 4 survived. This verifies the staged encounter
on this route. The test does not establish natural buildup from zero.

## Retail navigation retry

Retail now uses the same timing rule as TU6 for an initial route
assignment from the retryable navigation search. The 47 instructions
through the call match after normalizing branch destinations. The
address verifier checks the call target, controller load and route
store on both builds. The two other callers run without deferral.

Logs 2010 to 2013 passed the four-player retail encounter again.
The two hosts in runs 2006 and 2010 matched at all 70 checksum samples.
All eight logs agreed on combat history, including 13 active roadside
hits, the alert clear at 858 and the respawn at 946. This is a
regression test. It does not force a late navigation load.

## 2C · Stationary launch and the TU6 animation flags

Logs 2014 to 2017 reproduced the earlier stationary failure. The
fourth agent restored the tick 900 checkpoint. Nine cars and two
agents matched. The host character contributed exactly 1.0 more
on restore. The guest rejected admission. Logs 2018 and 2020 to
2022 reproduced it with temporary character tracing. Log 2019
stopped at the launcher. The trace was removed before retesting.

TU6 function 82239A88 reads animation state at character +4560
and adds bit 5 of byte +2412 to the checksum. Character byte
+6972 was 0 on the host and 32 on the guest. Earlier records
preserved bit 1 only. ANI7 adds one byte after the ANI6 selectors
and accepts only 0 or 1. Restore replaces bit 5 only when that
field is present and still preserves unrelated flags. Older
recordings retain their original behavior. Use matching builds
for live joins because older guests cannot decode ANI7.

Logs 2023 to 2026 tested ANI7 with a stationary scripted host.
The guest restored tick 900 in 1.86 seconds, replayed 1,231 ticks
in 6.13 seconds, joined at 2,131 and moved on every peer. All
725 object checks on the newcomer matched through 2,640. The
others released seat four at 2,709 and matched through 3,030.
This first run used a test override for the early movement rule.
The override was removed. The host now requires the saved flag
for seat one if it did not move a metre during the setup prefix.

Logs 2027 to 2030 used the regular host offer path. The first
three agents stayed in the garage. The fourth received tick 1,800,
restored it in 1.81 seconds and replayed 1,335 ticks in 6.36 seconds.
It joined at 3,135. All four saw the newcomer move. The guest matched
540 object checks through catch-up and 234 more through 3,660.
Seat four left at 3,716 and the survivors matched through 4,020.
The 13 selected headless tests passed.

Run `tools/mp16-instance.ps1` once per seat with `-Name a`, then
`b` and `c`, all with `-AutoRoom -StreetLevel -IdleJoinTest -Port 18791`
on a dedicated loopback server. Start `d` with the same options around
tick 1,400. Wait for movement and at least ten seconds of shared
play before closing seat four. Allow another ten seconds before
checking the remaining games. Adjust the comparison duration to
end after movement and before departure.

```powershell
$logs = 2027..2030 | ForEach-Object { "build/mp16-evidence/2027/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 122 --late-seat 4 --checkpoint-join --idle-join --fast-output --drop 4 @logs
```

## 2C · Joining during docks traffic from an earlier checkpoint

Logs 2031 to 2034 forced the existing 330-tick setup for a tick
900 checkpoint offered during traffic. The restored game rejected
frame 1,080 despite finding all 15 objects. The first differences
appeared just after traffic spawned. Log 2035 replayed the original
3,900-tick docks recording to completion and exported a new tail.
Logs 2036 to 2038 failed at 1,080 with 360, 388 and 420 setup ticks.
Log 2039 ran all 900 setup ticks and matched through 3,900.
The temporary overrides were removed.

For a qualifying first parked checkpoint, the host can now send
the 150-tick input prefix and request 750 additional neutral ticks
locally. The guest checks the reconstructed input hash against
the capture before use. This saves the network transfer of the
first 900 world packets, but the guest still runs those simulation
steps. The short setup remains available for parked joins. A new
request selects the longer setup only when the vehicle history
would otherwise rule out this checkpoint. A transfer already in
progress keeps its original pages.

Logs 2040 to 2043 offered the 47,549-byte checkpoint after vehicle
motion at 1,468. The fourth agent matched five moving vehicles at
1,200 and seat two's respawn at 1,742. It joined at 2,483 and moved
on all four machines. All 1,017 guest object checks through 3,180
matched. The three survivors released seat four at 3,259 and
matched through 3,570.

Logs 2044 to 2047 repeated the test with checks for PvP and
streaming settings changes. The host offered the checkpoint at
motion tick 1,381. Setup took 4.09 seconds and catch-up took
13.29 seconds. All four games agreed on the five moving vehicles
at tick 1,200 and regeneration at 1,742. Seat four joined at
2,366 and moved on every machine. Its 917 object checks matched
through 2,940. The others released it at 2,989 and agreed through
3,300. The 13 selected headless tests passed.

Use the earlier `-DocksJoinTest` procedure with a late request
during traffic. Both endpoints need the new tail format for the
extended setup. This path requires a parked capture at 900 with
a stream cursor, no previous vehicle motion, occupancy or blasts,
and unchanged neutral controls and settings from the end of the
prefix through tick 899. Capturing a moving vehicle directly is
still unverified.

```powershell
$logs = 2044..2047 | ForEach-Object { "build/mp16-evidence/2044/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 98 --late-seat 4 --checkpoint-join --docks-join --fast-output --drop 4 @logs
```

### 2B · Simultaneous boss defeats in a four-player room

Use `-AutoRoom -StreetLevel -EndRoomTest -BossPairTest -Run NAME` on
four fresh loopback profiles. Repeat with `-FromRun NAME` in place of
`-Run NAME`. Add `-Base` to both runs for retail. Check all four logs
with `--skills --boss-pair --seconds 22` and either `--boss` or
`--boss-reload`. Wait for all four saves to close and the host to leave.

The probe dispatches discovery at tick 180 and the native death handlers
at 300, first for boss 7 from seat four and then boss 0 from seat three.
The HUD waits for the simulation tick to finish, then orders defeats by
tick and boss ID. Each notice lasts 120 ticks. The game ignores repeated
camera requests for announcement purposes and skips historical notices
during catch-up.

TU6 logs 2048–2051 recorded both credits on every peer, one First Blood
unlock per profile and HUD notices 01 and 08 at ticks 301 and 421.
The first reload (2052–2055) unlocked First Blood on the host during
loading. The launcher now copies the isolated profile's title achievement
file when present. Reload 2056–2059 passed with no repeat unlock or
notice. The host retained only those two defeats and a count of two,
while guests retained neither campaign record. All 22 samples matched
across four peers in both successful runs.

Retail logs 2060–2063 showed the notices but missed both death camera
checks. Retail 82650360 can bypass the shared presentation dispatcher
and call 8264FDA8 or 82650650 directly. The retail hooks skip those
presentations while leaving the caller's event 10 intact. The dossier
hook checks the return address to avoid changing the separate queue.
Reload 2064–2067 ended early when seat four closed during its save.

With the retail hooks, logs 2068–2071 suppressed both direct dossier
calls and their retries. All four clients showed the two notices in
order. The host saved both defeats. Logs 2072–2075 restored the same
boss state with no repeated achievement or notice. All four saves
closed at tick 695 on reload. Both retail runs passed all 22 comparisons.
The target-backed cinematic branch still needs a natural encounter.
The test machine could not open its WASAPI device, so these runs do
not establish Agency Director audio playback.

### 2C · Two drivers during a checkpoint join

The garage replay tracks a continuous vehicle ID per seat. Every occupied
car must be distinct and present in the checkpoint and on every subsequent
frame. A switch, exit, unknown ID, inactive driver, wreck, damage, blast,
change in roster or displacement over 32 m invalidates the short restore.
The host keeps these assignments locally. The joining guest reconstructs
entry from inputs after an on-foot capture.

Use TU6 `-AutoRoom -TwoDriverJoinTest` with a dedicated loopback service.
Start a, b and c first. Launch d once the host logs two moving cars near
tick 1,500. Close d after at least ten seconds of live play and keep the
survivors running for ten more seconds. Logs 2076–2078 caught a missing
seat-two approach in the first fixture. The replacement host in 2082
joined the waiting guests in 2080 and 2081. The first launcher (2079)
had stopped on a save-switch warning.

In 2080–2083, the garage roster fell from nine to seven after both agents
approached their doors. The host used the longer setup with 750 neutral
ticks. Seat four restored tick 900 in 4.39 seconds and replayed 2,392 ticks
in 11.77 seconds. All peers matched 94 samples each for car 9 (seat two)
and car 4 (seat three). Seat four moved, detached at 3,965 and the other
three matched through 4,290.

```powershell
$logs = 2080..2083 | ForEach-Object { "build/mp16-evidence/2080/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 131 --late-seat 4 --two-driver-join --driver-setup 900 --checkpoint-join --drop 4 @logs
```

Adding `-IdleJoinTest` to all four launches kept the host near the
start. The original nine cars stayed loaded, but 2084–2087 still used
the longer setup. Seat four joined at 3,357 and the four machines
matched 92 samples for each car. The three survivors matched through
4,200. Verify with `--idle-join --driver-setup 900` and 129 seconds.

Logs 2088–2090 traced the loss of the short replay to suspension motion
three ticks after the approach. In 2091–2093, car 6 reached 0.741 m/s
and settled 0.194 m from its original position. Car 9 moved 0.168 m
before entry. The short replay now waits 30 ticks after a speed over
0.25 m/s or spin over 0.1 rad/s. Only cars observed crossing one of
those limits within 0.1 m of their original position get a 0.2 m limit.
The hard cutoffs are 0.8 m/s and 0.16 rad/s for unoccupied cars. The
basis check stays at 0.02. Captured order tracks each wake across packet
reordering. A new export clears both wake and driver history.

Logs 2094–2097 used both `-TwoDriverJoinTest` and `-IdleJoinTest`.
The host recovered the short replay at 1,101, then offered tick 900
while both cars were moving at 2,345. Seat four used the 330-tick
setup in 1.90 seconds and replayed 2,284 ticks in 10.60 seconds.
It joined at 3,184 with hash `81994D97D682980B`. Each car matched on
all four machines for 89 samples. Each guest matched 260 individual
object checks from 3,210 through 3,780. Seat four detached at 3,817
and the three remaining peers matched through 4,140. Specifying 330
also rejects the earlier 900-tick setup, which is still useful when
the roster changes.

```powershell
$logs = 2094..2097 | ForEach-Object { "build/mp16-evidence/2094/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 126 --late-seat 4 --two-driver-join --idle-join --driver-setup 330 --checkpoint-join --drop 4 @logs
```

### 2A and 2C · Driver tracking and seated restore experiment

The TU6 entry path at `82318938` passes the controller to `8253E290`.
Seat zero can hold controller + 32 at offset 188. The AI tracker now
resolves this through the roster and checks the character's vehicle
before using the controller. The original character link remains valid.
The retail guest test uses distinct character and controller objects.
Both layouts have tests for a mismatched car and missing tracker.

Logs 2098–2100 exposed the link type during a checkpoint experiment.
In 2101–2104 and 2105–2108 a local TU6 probe captured both drivers
at tick 1,350. Vehicle action event 6 attached seats two and three to
cars 9 and 4 in the joining game. All nine vehicles and the agent on
foot matched after 330 setup ticks. Both seated agents failed the
first physics comparison and admission stopped. In 2105–2108 the
differences already appeared inside `822E4D90`, then grew by about
149 and 37,023 respectively between the return from `8214EED0` and
entry to `82303F68`. Reinstating seat links alone cannot reproduce
that state. The probes and experimental format were removed. Live
games still use an on-foot checkpoint and replay the entry inputs.

### 2C · Two drivers after launch history expired

Logs 2109–2112 used `-AutoRoom -RollingDriverJoinTest -TwoDriverJoinTest -IdleJoinTest`
on all four TU6 instances. Start three players and launch the fourth
when both drivers reach frame 11,400. The host retained 9,000 ticks
starting at 901 when it prepared tick 9,900. It captured 10,800 but
did not prepare it for transfer. Both agents approached at 10,950,
the garage settled at 11,001 and both cars had drivers at 11,040.
The checker compares each approach across all four games and times
vehicle entry from that approach, since the export can be older.

At 12,383 the host offered the 47,549-byte export from 9,900. Setup
took 1.92 seconds and replay took 15.94 seconds for 3,486 ticks.
Seat four joined at 13,386 with hash `2469E6BFC50C2BF7` and moved on
all four machines. Cars 9 and 4 each matched for 103 samples. Seat
four matched 1,404 object checks during catch-up. Each guest matched
312 more through 14,100. Seat four detached at 14,113 and the three
remaining players matched through 14,430.

```powershell
$logs = 2109..2112 | ForEach-Object { "build/mp16-evidence/2109/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 470 --late-seat 4 --two-driver-join --driver-setup 330 --idle-join --rolling-join --drop 4 @logs
```

### 2A · Threat persists across streaming changes and returns after cooldown

Use four fresh TU6 profiles with `-AutoRoom -StreetLevel -PatrolTest`.
This test uses Keys God Mode for seat three and scripted travel.
Only seat three sends aim and fire inputs. It makes no synthetic gang
event calls. The earlier roadside experiment in logs 2113–2116 earned
two points on the landing and none at the curb. It reached zero by
tick 2,160. The final route instead leaves the district after each
fight and returns to the rooftop before approaching the landing.

Logs 2117–2120 passed 200 seconds in one room. All four peers matched
23 moves, 185 rating and timer samples, and 516 NPC hits on seat three.
The streaming leader mask changed from 5 at the docks to 1 at home
and back. Gang 5 credited seat three at 643 and 799. The rating stayed
at two through tick 1,680. It began decaying after 30,000 milliseconds
and reached zero by tick 2,160. The next gains were at 3,763, 4,585
and 5,323, reaching three of 30. Combat resumed after cooldown.
The route did not reach the squad dispatch threshold.

The verifier compares the exact samples across peers and checks the
two decay passes per tick against the configured delay and duration.
It requires a second gain from zero after cooldown. Altered logs with
a missing sample, a different timer or rating, an incorrect tracker
mask, a different returning seat or interrupted protection failed.

```powershell
$logs = 2117..2120 | ForEach-Object { "build/mp16-evidence/2117/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 200 --patrol @logs
```

### 2B and 2C · Personal progress on reconnect

For a full room with one reconnect enabled, the host reads the departing
character's five skill records and 800 orb bits before controller removal.
This stays in memory for the current session. After the directory identity,
vacated seat and replay checks, the host uses that snapshot only if the
returning skills and orbs match the launch profile. A different local
profile wins as a unit. There is no XP addition or orb merge. The
returning player supplies their own preset and weapon unlocks. Tests
cover guest slots 2–16, changed profiles, lost orb bits, session mismatch
and Keys exclusion.

Launch a through d with a fresh shared run name and
`-Run NAME -AutoRoom -StreetLevel -ReconnectTest -OrbTest`. After
tick 420 close seat three. Restart c with the same arguments once
the host has released the controller. Verify movement after returning,
then use **Leave room** on the host and wait for all four saves.
Repeat with a different run name and `-HiddenOrbTest` in place of
`-OrbTest`. The following tests use TU6 and replay from launch.

Logs 2121–2125 show seat three leaving at 559 and returning at 2,072.
Its local campaign was still the 20-byte terminator. The host recovered
orb 496 and 20 agility XP. The initial scripted input was logged but
produced no measured displacement. Using **Run 2s** in the returning
game at 5,809 moved the agent on every peer. The room saved at 6,146.

Logs 2126–2130 show seat three leaving at 594 and returning at 2,158.
The hidden orb had already triggered a local save. The 5,506-byte file
contained orb 793 and 10 XP in each category before room shutdown.
The host kept the returning profile. The scripted run moved the player
on all peers. Both tests compare the skill and orb bytes at launch,
departure and return, and check all four final saves. Only seats three
and four kept the pickup and XP.

```powershell
$dir = "build/mp16-evidence/2121"
$logs = 2121,2122,2124,2125 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 203 --fast-output --reconnect-from "$dir/crackdown_2123.log" --orbs @logs
$dir = "build/mp16-evidence/2126"
$logs = 2126,2127,2129,2130 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 96 --fast-output --reconnect-from "$dir/crackdown_2128.log" --orbs --hidden @logs
```

### 2C · First movement after reconnecting

In TU6 logs 2176–2180 the original seat three detached at 571. The
replacement rejoined at 1931. The controller supplied forward input
and all four simulations received it. The character stayed at the
garage pad. Pressing A at 2495 and then Run at 2709 moved the player
about 16 metres. The ordinary movement check accepted the later run.

Use `--reconnect-run` with `--reconnect-from` to require the first
scripted run. The checker compares the returning controller's local
input with the applied actions and positions on every peer. It checks
31 samples from 150 to 300 ticks after admission and requires at least
one metre of horizontal movement. The second command below should fail
with "returning agent did not move during the first run".

```powershell
$dir = "build/mp16-evidence/2141"
$logs = 2141,2142,2144,2145 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 87 --fast-output --reconnect-from "$dir/crackdown_2143.log" --orbs --reconnect-run @logs
$dir = "build/mp16-evidence/2176"
$logs = 2176,2177,2179,2180 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 98 --fast-output --reconnect-from "$dir/crackdown_2178.log" --reconnect-run @logs
```

Logs 2141–2145 passed with 11.92 metres of movement and all four
saves checked. The experimental original ring position failed on
repeat in 2146–2150. Changing spawn height, refreshing floor contact
and using the native respawn event also failed either movement or
visibility checks. These experiments were reverted. The later animation registration test below resolved the stall on
these routes. A manual recovery alone does not verify a fix.

### 2C · Register TU6 animations after level startup

The stall in logs 2186–2190 was a missing part of character setup.
The new controller owned its skeleton, but both animation maps at
character offsets 6240 and 6244 were null. The animation manager
had no render object at index 152. Action 8 stayed active despite
forward input. In 2181–2185 a different action allowed the player to
move with a frozen pose, so displacement alone was insufficient.

TU6 calls 822CB320 during character setup in 822C8A10 and 822C5D50.
Use that routine on late admission when the character owns its
animation controller, has a skeleton and render object, and lacks
both maps. Leave initial launch, populated maps and retail alone.
The TU6 guest test runs the extracted routine with stubbed map and
render calls. It checks setup order, the two map fields and the
render object passed to the animation controller.

In 2191–2195 seat three rejoined at 1986, the same boundary as the
failed height experiment in 2171–2175. The manager now held the
correct object. Clip 7007 progressed to running clip 5001 and then
idle clip 2013. The first run covered 11.88 metres. In 2196–2200
seat three returned at 2133 and ran 11.58 metres. All four peers
matched 31 input and position samples, render registration and the
three animation samples. The room saved at 3155. Only seats three
and four retained the agility orb and XP.

In 2201–2205 the player disconnected at 565 after the hidden orb
autosave, returned at 1978 and ran 11.58 metres. Clips 2001, 5001
and 2013 matched on all four peers. All four saves passed after
shutdown at 2605. The two final runs used the following checks.

```powershell
$dir = "build/mp16-evidence/2196"
$logs = 2196,2197,2199,2200 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 105 --fast-output --reconnect-from "$dir/crackdown_2198.log" --orbs --reconnect-run --reconnect-animation @logs
$dir = "build/mp16-evidence/2201"
$logs = 2201,2202,2204,2205 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 86 --fast-output --reconnect-from "$dir/crackdown_2203.log" --orbs --hidden --reconnect-run --reconnect-animation @logs
```

### 2C · Seat two animation after checkpoint restore

Logs 2206–2210 use the original co-op tracker for the returning player.
Seat two left at 1092, restored the 61,141-byte tick 900 checkpoint in
2.29 seconds and replayed 1,568 ticks in 7.51 seconds. It returned at
2468 and moved 11.88 metres on the first run. All four peers matched
31 movement samples, clips 2001, 5001 and 2013, and 325 individual
object checks from 2490 through 3210. The host started saving at 3218
and received the last acknowledgement at 3313.

```powershell
$dir = "build/mp16-evidence/2206"
$logs = 2206,2208,2209,2210 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 107 --fast-output --checkpoint-join --reconnect-from "$dir/crackdown_2207.log" --reconnect-run --reconnect-animation @logs
```

### 2E · Retail animation and live admission

Retail 822A2688 and TU6 822CB320 use the same setup sequence. The
state machine starts at 6368 and 4368 respectively. The animation
controller follows 192 bytes later. Its first clip is at character
offset 6804 or 4772, and the two map pointers start at 8272 or 6240.
Both routines attach the character's render object to the animation
manager. The shared guest fixture runs each extracted registration
routine against its own vtable slots and layout. The checkpoint action
format remains TU6 only.

Retail logs 2211–2215 used four fresh profiles with `-Base -AutoRoom
-StreetLevel -ReconnectTest`. Seat three detached at 583 and replayed
from launch to 1943. Registration filled both maps. All four peers
agreed on clips 113006, 5001 and 2013 and the first 11.88 metres of
movement. The checker verifies the input bank size before comparing
actions 3, 44 and 60. Forward stick produced 127/0/0 in the 70-action
retail bank and 127/127/127 in the 78-action TU6 bank.

Retail logs 2216–2221 used `-Base -AutoRoom -StreetLevel -AutoSeats 6
-JoinTest`. Seat six joined the running five-player world at 1963,
moved on all six peers and disconnected at 2518. All five remaining
games matched through 2820 and acknowledged shutdown by 3271. This
smoke test verifies movement and dropout. The animation samples above
come from the four-player reconnect.

```powershell
$dir = "build/mp16-evidence/2211"
$logs = 2211,2212,2214,2215 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 146 --fast-output --reconnect-from "$dir/crackdown_2213.log" --reconnect-run --reconnect-animation @logs
$logs = 2216..2221 | ForEach-Object { "build/mp16-evidence/2216/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 83 --late-seat 6 --fast-output --drop 6 @logs
```

The same release build restored a TU6 checkpoint in logs 2222–2226.
Seat three detached at 1065, restored tick 900, returned at 2437 and
ran 11.58 metres. All four peers matched the three animation samples
and 286 individual object checks from 2460 through 3090.

```powershell
$dir = "build/mp16-evidence/2222"
$logs = 2222,2223,2225,2226 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 103 --fast-output --checkpoint-join --reconnect-from "$dir/crackdown_2224.log" --reconnect-run --reconnect-animation @logs
```

### 2B and 2C · Personal weapons on return

Start four fresh profiles with `-AutoRoom -StreetLevel -SkillTest -ReconnectTest`
and a shared `-Run` name. Close seat three after frame 420, then restart
that profile with the same options plus `-WeaponTest`. After the first
return run, use Leave room on the host and wait for all guest saves.
Pass `--reconnect-weapons --reconnect-run --reconnect-animation` to
the parity checker with the original third log as `--reconnect-from`
and the four final logs as positional arguments.

Runs 2231–2235 exposed a test bug. Replay uses the first agent to
simulate the launch, so using the planned spawn for test data gave
the returning guest seat one's skill level and weapon bit. The test
now selects both by campaign owner. The following runs started with
stock weapons and added bit 5 to seat three during local profile loading.

| Build and logs | Detach / return | First run | Last frame checked | All saves acknowledged |
| --- | --- | --- | --- | --- |
| TU6 2236–2240 | 599 / 1960 | 16.51 m | 2640 | 2750 |
| Retail 2241–2245 | 570 / 1976 | 16.07 m | 2670 | 2798 |

In each room all four peers agreed on every seat's unlock flags at
admission, 31 movement samples and the animation changes. The four
campaign files retained individual skill records and selections 2, 1, 18.
Only seat three saved the extra flag. This exercises a staged unlock
during a short replay from launch. Earning a weapon during a mission remains unverified.

### 2B and 2C · Returning with changed weapons after launch history expires

TU6 logs 2246–2250 used the previous personal weapons test with
`-CheckpointJoinTest` on all launches. Wait for the host's first
`checkpoint ready` with a positive first frame and 9,000 retained frames
before closing seat three. This run used build 096a131.

The host retained frames 1–9000. Seat three detached at 9127 and
restored the 61,141-byte checkpoint from tick 9000. Setup took 2.32 s
and the next 1,532 ticks took 7.28 s including handoff. All peers
admitted the changed armory at 10532 and matched the 16.51 m run,
animation changes and 299 object checks per guest through 11220.
The host requested saves at 11228 and received all acknowledgements
by 11322. Each campaign retained its own skill record and only seat
three saved the staged weapon. This was a garage restore with a
short tail after the checkpoint.

```powershell
$dir = "build/mp16-evidence/2246"
$logs = 2246,2247,2249,2250 | ForEach-Object { "$dir/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 374 --fast-output --rolling-join --reconnect-from "$dir/crackdown_2248.log" --reconnect-run --reconnect-animation --reconnect-weapons @logs
```

### 2E · Retail weapon catalog checks

Retail and TU6 send the same three unlock bytes. Retail now rejects
bits 19–23 at lobby load, replay startup and join admission, including
the host's proof check and prior admissions during replay. The local
executable determines the allowed bits. The packet layout is unchanged.

The lockstep tests exercised the last retail weapon, each TU6-only
bit, a guest submission, a host manifest and replay serialization.
On the rebuilt Release executable, retail logs 2251–2255 repeated the
four-player changed weapon test with `-Base` and `--seconds 88`.
Seat three left at 572 and returned at 1892. All four peers agreed
through 2640, including 31 movement samples and the three animation
checks. All four saves passed and the host received all acknowledgements
by tick 2754.

### 2A · Combat earns a full gang alert and dispatch

Launch four fresh TU6 clients with `-AutoRoom -StreetLevel -RapidPatrolTest`
on the same loopback service. The test uses scripted travel and ordinary
Keys menu inputs for God Mode, Firearms and Infinite Ammo. Only seat three
fires. No gang probe runs and the game retains its own threshold and timers.
The agent spends four seconds at the Agency and four on the roof between
fights. Movement and firing requests stop at the first alert or tick 42000.

In the exploratory run 2256–2259 the menu was operated manually and the
host reached 16.6. Adding a burst right on arrival in 2260–2263 left the
camera looking down during combat. The rating peaked at four and fell to
zero. The final test waits two seconds on the landing before firing and
uses two bursts on each return.

Logs 2264–2267 matched for 980 seconds in one room. Seat three earned
34 increases, including recovery after partial decay. Gang 5 reached
30 at 24685 and activated at 24686. Frame 24732 was the first successful
dispatch. All four peers recorded 16 vehicles and 32 occupants, the same
district owner and tracker, 965 rating samples and 173 moves. The alert
cleared at 29195 after the 30-second delay and 7,200 decay passes. The
5,861 matching NPC hits include ordinary defenders. This run verifies
dispatch and ownership but cannot attribute individual shots to the new
occupants.

Use `--rapid-patrol` for a partial run after 80 seconds. Use
`--earned-alert` for at least ten seconds after activation. Extend the
checked interval past cooldown to require the exact clear tick.
Nine altered logs failed checks for combat credit, timing, district
ownership, missing samples, a missing driver or a missing clear.

```powershell
$logs = 2264..2267 | ForEach-Object { "build/mp16-evidence/2264/crackdown_$_.log" }
python tools/mp16-check-parity.py --seconds 980 --earned-alert @logs
```
