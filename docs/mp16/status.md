# MP16 Phase 1 implementation status

The local TU6 diagnostic shares input frames, positions, health and driver status. Each game still runs its own simulation.
The experimental lobby automatically requests one physical agent for every
other occupied slot. A roster entry or map marker alone does not establish that
the agent was created.

## Milestone check

- M1 and M2 passed local Worker and headless transport, loss, dropout and drift tests through 16 peers.
- M3 passed the Stage A campaign test on TU6 with distinct Agents, combat,
  regeneration, explosives and driving in one ten-minute session. Checksums
  cover the active agents and shared vehicles, excluding ambient NPCs.
- M4 has one-room four-player movement, vehicle and dropout evidence.
  Four different costumes and physical cleanup worked on the latest test.
  Stage B passed on fresh profiles. Four-cluster streaming and distant character
  rendering passed on elevated supply points. The docks route now passes
  with a fixed ocean height. Use fresh profiles, since mixed campaign
  progress can still change the starting world.
- M5 passed the revised six-player live smoke test for join, movement and
  dropout. This does not establish sustained six-player performance.
  Sixteen seats are tested in the Worker and headless engine only.
- Stage D still needs a mixed direct/relay test on separate PCs over WAN.

### Live tracker transitions

Use four fresh loopback launches with `-StreamingTest` on every instance.
Choose four distinct presets and leave the controllers idle for 50 seconds.
The scripted test moves slots 2, 3 and 4 to supply points at frames 300,
600 and 900 and returns them to the garage at 1200. Check all four logs
with `tools/mp16-check-parity.py --streaming --seconds 50` and
`tools/mp16-check-agents.py --presets`. Tab toggles the panel in play.
F8 works in the lobby and in play.

Logs 201–204 exposed a null district record during population spawning.
The TU6 hook now skips the affected group when its district is absent.
Logs 205–208 passed all 12 physical paths and all 50 checksum comparisons
through frame 1500 with masks 1, 3, 7, 15 and 1. This first route used
three supply points on one side of the city. Some surfaces took time to
appear after teleporting and local bodies were not visible in every view.

Use `-StreetLevel` instead to reproduce the farthest-point route including
the docks. Logs 209–212 failed at frame 690 during NPC combat. All four
games recorded slot 2 regenerating at frame 775. That returned slot 2 to
the garage early, so only three clusters remained at frame 900. The
checksums matched again at frame 810. Sampled positions alone passed
all 12 paths despite this failure. Later runs isolate the vehicle failure below.

Logs 213–216 passed the elevated cross-district route. All four clients
recorded masks 1, 3, 7, 15 and 1, with exact checksums through frame 1500
and 0.00 m peak sampled error on all 12 paths. The host panel showed four
bubbles. Slots 3 and 4 rendered the distant environment without their own
body despite nonzero model pointers and visibility byte 1. Slot 4 was
visible again at the garage. This is a rendering failure even though
the automated parity and preset checks passed.

Logs 217–220 and 221–224 reproduced the missing bodies with the display
flag enabled, a distinct sector per distant player and matching checksums.
The second run includes the expanded TU6 tracker proximity queries at
82146FE0 and 82146F60. Both preserve the stock search and check the
external trackers on a miss using the same XZ test at 82140258. The second
query also preserves the caller's excluded tracker.

Logs 225–228 passed `--street-level --seconds 50`. Slot 2 took matching
NPC damage on all four machines and returned to the garage at frame 761.
The checker requires identical damage events, the same regeneration frame
and a corresponding change to the tracker mask. Exact world checksums
matched through frame 1500. This route tests early regrouping. It does
not replace the four simultaneous regions tested by `--streaming`.
Slot 3 was invisible on the same roof where slot 2 had rendered correctly
in the elevated test, despite a normal camera distance.

Logs 229–232 failed again at frame 690 after the same change. The per-object
dumps match for the four Agents and the first eight vehicles. The only
difference is car 19 (TU6 sync vtable 820BDDF4), entering the water at
(2849.3, -1.6, -221.8). Slots 1 and 2 measured 29.564 m/s, and slots 3
and 4 measured 29.606 m/s. Position error was 0.001 m at that frame.
Respawn still matched at frame 761. This rules out the Agent damage
checksums as the source of this particular failure.

Logs 233–236 exposed a separate distance-based opacity limit. Slots 3
and 4 had loaded meshes in both render buffers with opacity zero. TU6's
82147058 reads only the contiguous trackers when calculating the maximum
opacity. MP16 now also evaluates external trackers with the same squared
distance curve, leaving the character's own fade intact. The guest test
compares the curve against TU6 at eight distances and three scales.

Logs 237–240 passed after this change. Both previously invisible players
were visible in their distant regions. All four recorded 255/255 opacity
at frame 1050, with one shared garage cluster after frame 1200. The
58-second checker passed and all 12 paths had 0.00 m sampled error at
log precision. Local screenshots and logs are in `build/mp16-evidence/237`.
The checker rejects the old invisible run when given its skin samples.

Logs 241–244 passed `--street-level --seconds 60 --drop 4` with the
opacity fix. Both extra Agents rendered at their destinations. Vehicle
19 had the same speed (29.606 m/s) on all four machines at frame 690.
Slot 2 regenerated on frame 761 and was visible again in the garage.
All 12 paths passed with 0.00 m peak sampled error. The three remaining
players released slot 4's controller, tracker and event bindings on
frame 1910 and matched through 2220. A successful run does not resolve
the intermittent water-entry divergence in 229–232.

### Docks water-entry regression

TU6 82640AB8 samples a pair of wave buffers updated independently of the
simulation. The guest test feeds different phases at the same coordinates
and reproduces different water heights. During MP16 fixed steps the open
ocean now uses the manager's base height, as in TU6's non-wave path.
This trades wave displacement in physics for a shared sea level. Visual
waves, local water volumes and the standard campaign keep their own paths.

Logs 245–248 passed 60 seconds with all 12 observation paths matching at
log precision. Vehicle 19 traveled at 28.418 m/s at frame 690 on all four.
The new check compares all 13 samples spanning frames 685–697 and rejects
any logged correction. Slot 2 regenerated at frame 761.

```powershell
$logs = 245..248 | ForEach-Object { "build/mp16-evidence/245/crackdown_$_.log" }
python tools/mp16-check-parity.py --street-level --water-entry --seconds 60 @logs
python tools/mp16-check-agents.py --presets @logs
```

Logs 249–252 repeated the route with all direct test sockets bound to
127.0.0.1. Previously a second network adapter could win one side of local
candidate selection and stall readiness. The host drove a police car around
the garage after regrouping. Each guest reported driving and exit with
0.00 m peak sampled error. Door 1 was closed on foot after the host
parked beside it. All four matched through frame 8970 (299 seconds).
With `--drop 4` the survivors released slot 4 at 9003 and matched through
9330. The water check also correctly rejected the old 229–232 run.

### Distinct preset retest

Logs 151–152 and 153–154 reproduced a visibility failure with Agents 1 and 2.
Both games created distinct character definitions. After the guest switched
to its own controller, TU6 released the first costume through the resource
manager. At frame 300 each game still had only its own Agent model loaded.
The remote body had flags 01 instead of 03. Input and position agreement
alone cannot detect this. Use `mp16-check-agents.py --presets` on a run with
distinct lobby choices and check both views in game.

Logs 157–158 confirmed that increasing the TU6 Ren_cCwTransCharacter pool
at construction from one slot to two kept both Agent 1 and Agent 2 loaded.
Both players saw both bodies. Both blocked friendly fire, enabled PvP on
tick 1,388 and reported the host's death. The first mismatch was at frame
2,610 during solo campaign regeneration. The host's simulated objects stopped
changing while the guest continued. Restoring position and health alone
did not restore world parity.

Logs 159–160 reproduced a one-frame blast delay after a synchronized
respawn. A grenade landed at the same point on both machines, but the
checksums disagreed at frame 2,820. Both host and guests now dispatch
the same queued point explosions after the same frame's checksum.

Logs 161–162 passed Stage A on isolated profiles a and c. Both games
blocked damage, enabled PvP on tick 690, observed the host die and sent
the native regeneration event on frame 945. MP16 regenerates a fallen
on-foot Agent after 90 applied frames at its original supply-point offset.
The host ran again. Both games applied the guest grenade on frame 1,386.
The guest drove car 3 about 19 m, hit a wall and exited. All 600 checksum
comparisons matched through frame 18,000. Both physical paths recorded
120 samples each with a peak error of 0.00 m at log precision.

### Four-player retest

Logs 163–166 ran four profiles in one room with Agents 1–4. Player 3 saw the
three other bodies and labels together. The physical checker passed all 12
paths with the preset check. All four fired. Closing player 4 removed that
body and label. All three survivors logged controller release and cleared
the tracker and event bindings at frame 4,544. Player 2 then ran farther
from the host. The map showed overlapping labels near the spawn point.

This run failed checksum parity on frame 30. The two profiles that played
the campaign video started at TU6 ticks 3,568 and 3,569. The other two
started at tick 147. Six vehicles differed by about 100 million each in
their checksum contributions between those groups. Smaller differences
also existed between players with identical starting clocks.

Logs 167–170 confirmed separate numbered pause-map badges. Logs 171–174
tested the MP16 movie skip and roster-wide object priority. Seats 1 and 2
agreed exactly. Seats 3 and 4 also agreed exactly despite their different
views. The returning profiles started at tick 147 and the fresh profiles
at 149. Six cars and the campaign Agent still differed across those groups.
Use separate unplayed profiles for this diagnostic.

### Four-player Stage B on fresh profiles

Logs 175–178 used b, d, e and f in a single room. All four began at TU6
tick 149 with distinct presets. Each ran, fired, drove and exited. Player 3
took the wheel from player 4. All three observers of every driver saw both
driver transitions. All 12 directed paths passed at 0.00 m peak sampled
error at log precision. PvP switched on at tick 10,249 and off at 10,989
on all four. All 375 comparisons through frame 11,250 matched. Closing
player 4 released that controller on every survivor at frame 11,317.
All three matched through frame 11,610.

```powershell
$logs = 175..178 | ForEach-Object { "build/logs/crackdown_$_.log" }
python tools/mp16-check-agents.py --presets --driving @logs
python tools/mp16-check-parity.py --seconds 375 --drop 4 @logs
```

### Targeting and consecutive departures

Logs 257–260 used a named run with a previously played seat. Its old
save remained unchanged and all four fresh campaigns started at TU6 tick
149. The 60-second comparison passed. Logs 261–264 also started together
after slot 2 loaded about 45 seconds late. Each game rejected slot 4's
lock on slot 1, allowed it with PvP on and cleared the held lock at tick
4391 when PvP switched off. Slot 3 then locked onto slot 2. Closing slot
2 at frame 6017 removed the candidate and lock by frame 6030.

Closing slot 4 next exposed a desync at 6420. Logs 265–268 reproduced
it at frame 2460. Slot 3 and two vehicles contributed different sums
despite matching Agent positions. The shared priority calculation had
fallen back to the two embedded trackers when two players remained,
even though slot 3 still used an external tracker. The hook now checks
which slots are occupied. Each roster change also logs the first
per-object comparison on the host and guests.

Logs 269–272 matched through frame 7380, including departures at 2241
and 3112 and a drive by slot 3. Both survivors then crashed on the
first split in the Door 1 tunnel. TU6 removed unloaded entities from
the two embedded trackers but left stale entries on disabled external
trackers. The unregister hook now removes each external membership
before TU6 clears the mask. The live checkers reject crashed runs.

Logs 273–275 and 277 repeated the drive with all four present. All
four cleared slot 3's lock on slot 2 at tick 875. The tracker split
succeeded. A district briefing then paused only the driver's world,
with nine vehicles missing at frame 6480. Skipping the video alone
still left a local screen open. During shared simulation MP16 lets
TU6 clear the dossier timer and request while suppressing the two
local screens. Normal campaign briefings are unchanged.

### Tunnel and driver recovery

Logs 290–293 matched through the scripted tunnel split and return.
Later a driver died in a wreck and Regenerate opened a local map.
That run failed. The shared 90-tick respawn timer now covers seated
agents and the local Regenerate button is filtered while waiting.

Logs 294–297 matched for 74 seconds through the wreck and respawn.
Slots 2 and 4 left at frames 2249 and 2722. Slots 1 and 3 continued
through frame 3330 with matching checksums. In logs 298–301 the tester
pressed Regenerate during the wait. The map stayed closed, all four
games recorded the wreck at 900 and respawn at 990, and checksums
matched through frame 3600. The driver could run again.

The fresh tunnel retest (302–305) passed all 12 directed agent checks.
Slot 3 dismissed the dossier at frame 729. All four games used one
tracker, split to two, then returned to one. The scripted road and
tracker checks passed through frame 1500 and agent and vehicle
checksums matched through 2100. This route moves the agent to sampled
positions. It does not certify continuous driving across districts.

### Six-player smoke test

Logs 179–184 hit the 128-frame queue limit while TU6 created five extra
Agents. Limiting the input producer to eight frames ahead kept the queue
bounded in logs 185–190. Both runs diverged on seat 4 at frame 30.
Until the last body spawns, seat 1 owns the campaign controller on every
machine. Using the future local seat too early excluded its body and camera
from shared updates.

Logs 191–196 passed after correcting that assignment. Six different Agents
started at TU6 tick 149, all 30 directed observation paths passed, and seats
5 and 6 moved. All six matched for 23 seconds through frame 690. All five
survivors released slot 6 at frame 704 and matched through frame 990.
This was one room on loopback with a single active streaming cluster. The
four-cluster live test used four players.

The game rotates older logs. Keep a copy of the session before launching
more instances. The local six-player evidence can be checked with

```powershell
$logs = 191..196 | ForEach-Object { "build/mp16-evidence/191/crackdown_$_.log" }
python tools/mp16-check-agents.py --presets @logs
python tools/mp16-check-parity.py --seconds 23 --drop 6 @logs
```

## Running the diagnostic on Windows

Build Release with TU6 installed. Start the in-memory service in its own terminal.

```powershell
.\tools\build.ps1 -Config Release
node server/crackdown/local/server.js --host 127.0.0.1 --port 18791 --db :memory:
```

From a second PowerShell 7 terminal in the repo, launch one isolated profile per window.

```powershell
$run = Get-Date -Format 'yyyyMMdd-HHmmss'
foreach ($name in 'a','b','c','d') {
    .\tools\mp16-instance.ps1 -Name $name -Port 18791 -Run $run
}
```

The run name keeps earlier campaign saves out of this test. Use the same
run name for every seat. Omitting it creates a new profile per invocation.
Reusing a name after play creates a fresh attempt under the seat's
`attempts` folder if the launcher finds a title profile or save container.
Existing saves stay untouched. The fresh attempt also has its own settings
and online identity. MP16 does not merge or import campaign progress.

Each game started by `mp16-instance.ps1` starts a hidden cleanup process
for that profile. It waits for the game and the rest of the batch to close.
`-PrepareOnly` leaves staged content in place. To check for leftovers
after a batch or recover from an interrupted watcher, close all game
windows, preview the disposable data, then run the second command.

```powershell
.\tools\mp16-clean.ps1
.\tools\mp16-clean.ps1 -Apply
```

This covers both retail and TU6, including earlier attempts. It keeps
saves, identities, settings, logs, replays and checkpoint tails. It clears
generated caches and removes copied TU6 and mode content only when the
files match the originals in `build/user_data`. Relaunch through
`mp16-instance.ps1` with the same mode flags to stage those files again.
The first load can take longer while the game rebuilds its caches.

Use **Start** on the local pad in each window. Host on the first window. Select
**Find rooms** and **Join** on each other window. Choose presets and select **Ready**
everywhere before entering the campaign so the spawn hook has the full roster.
The launch roster determines how many Agent render buffers TU6 allocates.
A shared preset uses one buffer. Each additional distinct preset costs
5,600,000 bytes in the tested campaign.
Leave the game on the Campaign tile in each main menu. Select **Start match**
once on the host. Each game confirms the campaign choice through the local
pad and acknowledges loading after its own minimap is visible for 15 consecutive frames. If the menu was on another tile, enter Solo Campaign manually.
Once everyone is in the game, the lobby starts input exchange. The local
game waits for all live starting positions and requests its remote agents
automatically. **Retry spawn** is available if the first request fails.

For either regression below, add the same switch to all four launcher
commands on loopback. Use distinct presets and a fresh run for each test.
Pass the four log paths to `python tools/mp16-check-parity.py`.

- With `-TunnelTest`, leave controls idle through frame 1500. Check
  with `--tunnel --seconds 50` for the Door 1 split, road height,
  dossier dismissal, tracker masks and regroup.
- With `-AutoRoom -DriverTest`, slot 3 requests entry at frame 360 and
  accelerates at 690. For manual `-DriverTest`, hide the panel on slot 3. After frame 300 press
  P to enter the nearby car before frame 900. Stay in the garage.
  Press Space during the three seconds after the wreck and confirm
  the map stays closed. Check with `--driver --seconds 40`.

F8 toggles the panel. Compare input hashes at equal ticks. The applied counter tracks
frames passed into the TU6 input providers. When the panel is hidden, WASD moves, J/L pans, P enters or exits a vehicle, E accelerates
or fires, and Q brakes. Space, Backspace, Enter and the arrow keys map to A, B, Start and
the D-pad. The panel also offers timed motion and a Map button. The keyboard fallback samples WASD and Space
when the game has no active provider. For a brief six-seat check, set the host capacity
before hosting and launch profiles e and f too.

Start all campaigns on foot at the same supply point, within 8 metres
horizontally and 1 metre vertically. Check the host's three added trackers
and each guest's four trackers, including its own selected agent. Each additional agent
beyond the first remote needs a private table with three entries. Check the
reported error for each remote agent in every window. It compares the physical
agent with the sender at the same applied frame count. Paired 128-frame
buffers handle late and early reports. The log records a sample roughly every 150 frames.
In each pair of driving and HP values, the simulated value comes first. Hide the panel with F8. The orange spawn
pad is the local player. The red health bar is the game's remote agent. The blue
nameplate shows the peer's reported position, with an approximate lens. These can
diverge. Check that each departed controller is released on every survivor.
Close the windows and stop Node with Ctrl+C.

With no Worker override the script sets the loopback service and MP16 environment variables on the child process.
It uses separate settings, identities and saves in `build/online-instances/mp16`.
Isolated profile names range from a through p. The seat slider supports 2 to 16.
Normal sessions retain the two-player default. No production service deployment is required.

## Mixed transport

Logs 197–200 used a local Worker and four real games on fresh campaign data.
Host log 198 routed slot 2 over relay and slots 3 and 4 over direct UDP.
All 12 physical paths passed. The relayed Agent ran to door 1. All four
matched through frame 2490. All survivors removed seat 2 on frame 2534
and matched through frame 2820. Check the archived run with

```powershell
$logs = 197..200 | ForEach-Object { "build/mp16-evidence/197/crackdown_$_.log" }
python tools/mp16-check-agents.py --presets @logs
python tools/mp16-check-parity.py --mixed-routes --seconds 83 --drop 2 @logs
```

Logs 253–256 repeated the docks run with slot 2 relayed. All 12 paths
passed. All four matched for 60 seconds including the water crossing
and respawn. After regrouping, slots 3 and 4 saw slot 2 run away from
the garage pad. All survivors released slot 2 at 1960 and matched through
2280. Screenshots are beside the archived logs.

```powershell
$logs = 253..256 | ForEach-Object { "build/mp16-evidence/253/crackdown_$_.log" }
python tools/mp16-check-parity.py --mixed-routes --street-level --water-entry --seconds 60 --drop 2 @logs
python tools/mp16-check-agents.py --presets @logs
```

The `--mixed-routes` check compares both ends of every connection at
gameplay startup. It requires a mix of direct and relay links and rejects
guest-to-guest links. It does not measure input latency or identify which
network carried a direct connection.

For Stage D use a dedicated deployment of the matching Worker. Replace
`-Port 18791` with `-Worker wss://your-test-worker.example/` on each PC.
Use `-RelayOnly` on one guest to exercise relay fallback. This suppresses
direct UDP for that process. Keep another guest on a separate network
without that switch. Verify both routes in the host log and measure latency
during play. WSS keeps STUN available on direct peers. The test does not
request UPnP mappings. A local relay run cannot verify NAT traversal.

## Evidence from local runs

| Scope | Observed result |
| --- | --- |
| Two-player movement parity (149–150) | Same preset, one room, both games started at TU6 tick 147 and added slot 2 on input frame 15. All 600 one-second comparisons matched through frame 18,000. The agent checker passed both ways with 0.00 m peak sampled error. Both ran and fired. Slot 2 jumped, threw a grenade, drove into a wall and exited. No death in this run. |
| Ordered launch (141–142) | Both started at TU6 tick 147. All 11 object checksums matched at frame 30. Both ran with 0.00 m sampled error. Host movement triggered a checksum disagreement at frame 540. Limiting the primary controller change to controller updates (143–144) still diverged. |
| Two-player supply regeneration (135–136) | Both games blocked pistol damage before tick 543, enabled PvP together and registered the death. The observer delivered the native character respawn event at frame 1,066. Slot 1 ran after regeneration at The Keep. Both paths passed through frame 1,800 with a maximum sampled error of 0.02 m. The world checksum still differed at frame 30. |
| Automatic four-player launch (119–122) | One host Start match launched four campaigns. Slots 2 and 4 showed the minimap about 108 s before 1 and 3. Input exchange waited for all four. Every game automatically registered three physical peers. All 12 paths passed through frame 1,950 with slot 2 moving. No Retry spawn clicks. |
| Four live campaigns after exit recovery (099–102) | All 12 physical paths passed `--models --min-frame 3300` at the default 0.5 m limit. Peak sampled error was 0.03 m. The three observers matched slot 2 entering, driving into the wall and exiting. After slot 4 closed, slots 1 and 2 both saw slot 3 move to (1909, -1806). This run did not reproduce the previous large collision discrepancy. The regression test covers the 2.65 m recovery case. |
| Four players with early reports buffered (095–098) | All 12 paths passed the model, continuity and distance checks through frame 900. After slot 2 drove into a garage wall, slots 3 and 4 measured 2.36 m of driver position error. The discrepancy reached 2.65 m on foot. This failed the distance check and motivated a bounded correction after exiting. |
| Four different presets with the costume fallback (091–094) | All 12 remote models loaded and were enabled. Slot 2 drove into the wall and exited. Peak sampled error was 0.07 m. The check failed on a 301-frame gap from slot 1 to slot 3 during startup. After slot 4 left, slots 1 and 2 saw slot 3 strafe to (1909, -1816). This run preceded buffering early reports. |
| Six live games with the same preset (085–090) | All 30 directed paths produced physical samples. Slot 6 ran about 16 m towards the host. Multiple bodies appeared together. After slot 6 closed, five kept advancing with four physical peers each. Peak sampled error was 0.05 m. Slot 4 missed samples from slot 2 between frames 536 and 1118 during startup, failing the 300-frame continuity limit. |
| Four different presets before the costume fallback (081–084) | The check passed 3,000 frames with 0.07 m peak sampled error. All three observers matched slot 2 entering, driving and exiting. Loading camera properties stopped the camera repairs. The different remote costumes remained unloaded. Forcing display before model readiness crashed an earlier host (080). |
| Four campaigns with three physical peers each (073–076) | Each game registered three separate cameras and trackers plus two private tables with three handlers each. All four ran, drove and exited. Player 4 watched player 2's car tip against a wall. Player 1 took over that car and collided with another car. All 12 paths agreed on sampled health and driver state. The collision produced 1.16 m peak sampled error and a persistent 0.60 m discrepancy on one observer. The run failed the 0.5 m target. Remote weapons and cars rendered, but some bodies were invisible. The camera guard repeatedly repaired invalid transforms. |
| Four campaigns in two physical pairs | Slots 1–2 and 3–4 started at four separate points around the Agency pad. Each player ran, entered a police car, accelerated and exited. Each paired receiver independently reported the same driving state. The garage run exceeded 27,000 frames in 15 minutes. Peak sampled position errors by receiving slot were 0.20, 0.02, 0.05 and 0.05 metres. After slot 4 left, both remaining observers saw slot 3 move from (1945, -1761) to (1949, -1763). The two pairs can still move the same car to different places. |
| Four game processes | All four joined and readied with distinct presets. A slot 2 W press changed the input history on all four. Three continued after one left. |
| Four solo campaigns with the TU6 input pump | All four initialized 78 actions, ran for 15 minutes and passed tick 27,000. Foot movement, the host entering a car, driving and getting out updated peer positions and driver status. Numbered markers appeared on the minimap and pause map. Closing three guests in sequence left the host running past tick 27,380. This verifies telemetry and input delivery only. |
| Six game processes | Six joined and readied. A slot 6 D press reached the host. Five continued after slot 6 closed. |
| Two game processes after wiring the TU6 input pump | Both initialized 78 actions and processed more than 2,200 frames. The guest returned to room search after the host closed. The title screen used the keyboard fallback. |
| Six solo campaigns with the TU6 input pump | Six initialized 78 actions. The host saw slot 6 move 16 m and displayed all five peer nameplates. After slot 6 exited, the other five continued, then three more departures left two active. Frame rate during this brief run was about 40 to 50 FPS per window on this machine. |
| Two physical agents per window | Both windows passed 18,000 applied frames. Observed walking and gunfire on the other screen. The host drove and exited a car. The guest saw the driver status, but the vehicle was absent at the reported location. This run used the earlier fixed offset for peers and failed world parity. |
| Headless engine | 1,800 ticks per case with two, four, six and sixteen peers. Cases cover loss, jitter, repairs, explicit departure, timeout and checksum divergence. A separate two-peer case checks sparse slots 1 and 16, eviction and stale input rejection. |
| Worker and native loopback | Host-only routes, UDP and relay tests, four and six clients, and dropout. The Worker also exercised 16 seats with simultaneous 30 Hz inputs and vehicle updates plus 10 Hz position traffic for 1,800 frames. |
| Extracted TU6 code | Six independent input providers, press and release, physics position setter, six tracker lifecycles sharing one sector and transitions between four and two leaders. Six member binds register events on distinct test maps and unbind out of order. The test stubs allocation, async queue submission, the shared listener and the physics call. |

The initial lobby checks covered keyboard events. The earlier telemetry-only four- and six-campaign runs
used position snapshots and preceded corrections to physical pad capture and the
fixed-step changes. The input hash measures pad history only. It cannot detect
differences between simulations.
Sixteen is validated in the Worker and headless engine only. In logs 131–132,
each game rejected three slot 2 pistol hits on slot 1. Both applied the host's
PvP change on tick 1,597, accepted three hits and recorded slot 1's death.
The damage hook resolves shooter IDs from either controllers or characters.
See the held-trigger tests above for auto-target filtering. Restoring HP alone left
the remote agent 4.22 m from the regenerated player through frame 7,353.
In logs 133–134 the event restored movement, but using the corpse's orientation
caused 10.80 m of drift. The updated pose packet (type 7) carries heading so
the receiver can construct an upright transform. Use the same build on all peers.
The recovery path currently requires a recent on-foot report within 12 m.
See the live tracker results above for the docks respawn and water-entry results.
Every ten ticks, the game groups loaded
agents within 180 metres of an existing leader and limits the number of leaders
to the host's streaming point setting. The scripted test covers teleporting.
Continuous cross-district driving remains unverified.

## Live integration and remaining work

- The input pump called by TU6 `82359B40` gates simulation. The presentation
  thread still advances the input stream independently. With a playable local agent,
  the title requests fixed timing and consumes one complete frame per update.
  Empty queues use the same suspend byte as the stock network branch. Launch acknowledgements wait for the gameplay HUD. The original run failed parity. Logs 161–162 passed the ten-minute check.
- The world packet includes a TU6 checksum and object count at matching applied
  frames. Disagreement triggers a class dump and HUD warning. The campaign
  path in logs 119–122 reported enabled=0, entries=0, counted=0. This is
  insufficient evidence even though the raw double changes. For the offline
  campaign MP16 now calls the stock per-object checksum routine on live
  player and shared vehicle interfaces. Logs 125–126 counted two characters
  and nine cars. Parity failed at frame 30 in that run. Logs 131–132 also diverged
  at frame 30. Equal pad hashes and small position errors cannot certify M3.
  In logs 145–146 only the moving agent diverged initially. TU6 includes
  camera distance and view direction (+7024 through +7032) in its character
  checksum. Updating every player camera, including those inactive for
  rendering, restored parity on the movement run (149–150).
  Enabling the global co-op registration flag on the campaign path caused
  an invalid dispatch in the stock walker, so this change was removed.
- The offline spawn sequence creates a member, controller and character per remote
  using the level factory. All games use the campaign character for seat 1
  and add the remaining seats in order around the original pad. Guests
  switch to their own camera and input slot while retaining +2732 on
  the original controller to keep host input active. Controller publication is deferred until tracker registration
  to avoid a null character in the resource priority function.
  The MP16 hook at `8216B000` raises the stock AI player count from two to
  sixteen before TU6 fills the dynamic vector. Exhaustion previously caused
  the third controller to dereference a null AI object at `82557248`.
  The separate character manager at `822C2570` initializes a player
  wrapper pool using +15640 and a pedestrian pool using +15644.
  MP16 increases player capacity to 16 while keeping 150 pedestrians.
  Pool size only indicates allocation capacity.
- The stock streaming manager has two 160-byte records starting at +288,
  immediately followed by its active list. Extra controllers use separate
  tracker storage, the TU6 constructor and bind routines, and a round-robin
  sector update. Verify transitions outside the starting area.
  When the free list is empty, the game creates a camera with the TU6
  constructor and inserts it in the manager's list before spawning the agent.
- Preserve the stock remote index for engine arrays. The third 12-byte event
  map would overlap unrelated data at +48. Extra controllers register keys
  3, 16 and 25 in per-member trees and clear them on unbind. The two-pass
  dispatch routine uses the private tree and a view of the shared handlers
  for members with saved data. Verify actual saved payload delivery separately.
  The offline path bypasses the Xbox session spawn event.
- Route controller input, camera, HUD, map, vehicles, damage, PvP and respawns through live
  player objects. The minimap and pause map currently use peer position snapshots.
- The four-player session in logs 073–076 passed 30,600 applied frames before
  slot 4 left. The two other observers then saw slot 2 strafe from (1928, -1760)
  to (1934, -1759). A departure releases the slot from input and streaming
  selection. This early version left a physical agent behind. Logs 175–178 verified
  physical cleanup on departure.
- For a stationary living agent on foot, the receiver can use the TU6 physics
  position setter to correct a discrepancy of 0.20 to 2 metres. It requires
  matched recent samples and at least nine frames of stable sender position.
  For 150 frames after both sides report driving, one correction may reach
  4 m if the height difference is under 0.5 m and both sides are back on foot.
  The checker still counts the original error.

## Shared vehicle physics and explosions

Slot 1 publishes up to 12 loaded chassis per input frame, prioritizing moving
cars and nearby traffic. Clients associate each host ID with one local TU6
vehicle by class and initial position (within 1.5 m). They apply transforms
through the Havok body setter, correct velocity, spin and health, and invoke
the native destruction path for a new wreck. No guest pointers cross the wire.
The host records explosion type and location from the explosion manager.
Peers suppress duplicate local detonations and replay numbered events through
their own TU6 manager. Packets repeat recent blasts and reject other senders,
stale sessions, invalid transforms and out-of-range events.

This covers shared loaded vehicles. It cannot create missing traffic, undo
a premature local wreck, or guarantee identical AI, debris, mission progress
or damage to every prop. Event repetition is bounded. Long network outages,
different streaming regions and high traffic density can still cause divergence.

For the four-game garage check, wait for three physical peers in each window. Drive one agent into a parked car. For a repeatable target, enter a
car in its Agency bay and use **Stage traffic** on the host. Wait two seconds
for stationary samples, accelerate into the obstacle, exit and move clear.
Alternatively **Test car impact** sets only the first car's initial velocity
on the host. Use **Test car explosion** to destroy the struck car. Throw a
grenade with G on a guest with the panel hidden. Allow six seconds after
the last blast before checking the logs.

```powershell
$logs = 107..110 | ForEach-Object { "build/logs/crackdown_$_.log" }
python tools/mp16-check-world.py $logs
```

Logs 107–110 recorded an impulse-driven collision, six chain-reaction
explosions, seven wrecks and one guest grenade. The struck car moved 1.61 m
on the host. Across matched motion samples both cars stayed within 0.013 m
of the host and within 0.008 m after the explosions. All three observers
replayed the grenade at the host coordinates one simulation frame later.

Logs 111–114 used player 2's throttle after the host placed a stationary
target. The driven car traveled 18.05 m and the target moved 11.42 m from
its staged position. Both fell from 170 to 163.57 health. The largest sampled
position difference during motion was 0.037 m. The host then triggered
destruction of the struck car. Both wrecks matched within 0.027 m in the
two-to-six-second window afterwards. All three peers replayed both vehicle
blasts and a subsequent grenade from player 2 one frame after the host.
The physical agent check passed all 12 paths through frame 3600.

## Repeatable checks

Run `python tools/mp16-check-parity.py --stage-a HOST_LOG GUEST_LOG` on a pair
from the same launch with per-second checksum logging. It requires matching
object counts and exact sums for 600 comparisons through frame 18,000.
Omit `--stage-a` and use `--seconds N` for short diagnostic runs.
For a guest eviction test, supply every log and add `--drop SLOT`
with a duration before the exit. The survivors must log controller release
on the same frame and another ten seconds of aligned checksums. Also check physical paths with
`mp16-check-agents.py --models`. Campaign checksums cover live agents
and shared chassis, excluding ambient NPCs.


```powershell
python tools/verify-address-map.py
.\tools\test.ps1 -Filter "guest_layout|guest_isolation|lockstep16|mp16_guest|join_guest"
.\tools\test.ps1 -Online
```

Pass every process log from the same run together. For example, if
the four files are numbered 041 through 044, run

```powershell
python tools/mp16-check-agents.py --models --driving --min-frame 27000 build/logs/crackdown_041.log build/logs/crackdown_042.log build/logs/crackdown_043.log build/logs/crackdown_044.log
```

The default sampled error limit is 0.5 m. Use `--max-error` to change it.
The script checks every directed agent path, distinct cameras and trackers,
private handler counts, health, driver state, sample continuity and distance.
Use `--models` to require loaded and enabled character flags and reject camera
repairs. Inspect the actual rendered bodies in the game too. Use `--driving`
only when every player has entered and exited a car.
It does not validate vehicle identity, combat outcomes or world checksums.

Use Node 24 for the Worker test harness. The address verifier expects the base and TU6 dumps
described in [the TU6 notes](../title-update-6.md).
