# Modern Era RTS

A modern-era 3D real-time strategy game on a custom C++20 / Vulkan engine, for Windows PC first.
The design doc covers the four nations, unit rosters, economy, unit AI and milestones.

This is **milestone 2: the Varkov Union slice**, a full playable match against the computer. It is
built on the M1 engine (deterministic fixed-point simulation, flow-field pathfinding, fog of war,
replays, Vulkan renderer).

The Varkov Union is the armour and artillery nation. Its army:

| Unit | Role | Main weapon |
| --- | --- | --- |
| Rifleman | Holds ground, kills infantry | Assault rifle, 45 m |
| AT Soldier | Infantry tank-killer | Anti-tank rocket, 55 m (must stop to fire) |
| IFV | Fast light armour | 30 mm autocannon, 70 m, plus a guided missile against vehicles |
| Battle Tank | Heavy armour | 125 mm gun, 80 m, plus a coaxial machine gun |
| Self-Propelled Gun | Long-range artillery | 152 mm howitzer, 60-400 m, splash damage, needs a spotter |

Damage depends on weapon type against armour: rifles cannot scratch a tank, rockets and tank guns
can, and artillery hurts everything in the blast. Units fire only at what their side can see.
All stats live in `engine/sim/src/units.cpp`.

### Playing a match

`rts_game` opens a start menu: pick the map (**Iron Valley**, **Harbor Point**, random hills or the **Fulda Gap** 4v4) and the computer
opponent (Easy, Normal, Hard, Brutal), or watch the computer play itself. `F10` brings the menu back.
From the command line: `rts_game --difficulty hard`, `--map harbor`, `--map random`, `--map fulda`, `--watch` (computer vs
computer), `--no-ai` (sandbox, nobody plays the other side), `--battle` (the old two-army battle).

**Iron Valley** (the test map): two bases on low plateaus in opposite corners, a winding river
between them with three fords, wooded flanks and two hills. It is point-symmetric, so both
starts are equal. Supply points sit near each base and at the three fords.

**Harbor Point** (the coastal map): the same two base corners, but the other two corners are open
sea, each with an island. A strip of harbour runs past each base, so each side can build a Dock
right next to home and sail out into its own sea. A river crosses the middle from one sea to the
other (a river mouth at each end); boats can sail up it as far as the fords, which is close enough
to shell the ford supply points. Point-symmetric like Iron Valley.

**Fulda Gap** (real-world terrain, 4v4): a 2.56 km square of central Germany around 50.67 N,
9.77 E, built from real elevation data (93 m of relief: rolling hills, valleys, wooded ridges).
Side A's four bases run down the west edge, side B's down the east edge, with a supply point in
front of each base and a 3x3 grid of them across the middle. In single player you and three
computer allies face four computer enemies. Allies share vision, never shoot each other, capture
points together, and a side wins once every enemy headquarters is gone.

Real-world maps are `.rtsmap` heightmaps in `assets/maps/`, made with
`tools/terrain/import_heightmap.py --lat LAT --lon LON` from public elevation tiles (see
`assets/maps/ATTRIBUTION.md`). Every player must have the same file: online, a different file is
caught by its hash before the match starts.

**The computer opponent** (`engine/sim/src/ai.cpp`) plays by the same rules: it sees only what its
units see (it does know where your HQ is), pays for everything and gives ordinary orders. It builds
a Barracks then a Vehicle Factory, keeps production going with a balanced army, defends its base,
sends infantry squads to capture supply points, builds a Dock and a few boats where there is a
coast by its base (they sail to the water nearest the supply points it doesn't hold), gathers attack waves (supply points first, then
your HQ), and on Normal and up aims its artillery at your biggest visible group.

| Difficulty | Thinks every | First attack | Soldier autonomy | Extra |
| --- | --- | --- | --- | --- |
| Easy | 3 s | ~4 min | Limited, slow reactions | one capture squad |
| Normal | 1.5 s | ~2.5 min | Full | artillery barrages |
| Hard | 0.75 s | ~1.5 min | Full, faster reactions | second Barracks, goes for the HQ sooner |
| Brutal | 0.5 s | ~1 min | Full, fastest | +50% income |

It runs inside the deterministic simulation, so replays reproduce it exactly. CI plays a full
Hard-vs-Hard match on Windows and Linux and checks both replays are byte-identical. Lua scripting
for the AI (from the design doc) is left for later; the C++ version is the reference.

### Playing online

Up to eight people can play over a home network or the internet, by IP address (Steam invites
come later in M4):

```
rts_game --host [--port 27450] [--map fulda] [--nation vantor] [--name Alex]   # you
rts_game --join 192.168.1.20[:27450] [--nation varkov] [--name Sam]           # your friends
```

Both open the **online lobby**. The host picks the map, the size (1v1 to 4v4) and how well the
computer plays; everyone sees the two sides, one row per army. Each player joins the side with
fewer people; click any COMPUTER row to play there instead, pick your nation, or WATCH. The host
presses START MATCH; every army nobody plays goes to the computer (so two friends can take on
three computers each on Fulda Gap, or play together against them). Over the internet, the
host's router must forward UDP port 27450 to the host's PC (Steam's relay will remove that step).
Orders take effect after a short delay (200 to 600 ms, chosen from the slowest ping), at the same
moment on every PC. Pausing and the F10 menu are off during online matches.

How it works (`engine/net`): lockstep, with the host relaying. Each player sends the host its
orders for a turn a little in the future; the host sends every player everyone's orders once it has
them all, and nobody simulates a turn before it arrives. Both PCs then run the same simulation and
compare checksums every second. If they ever disagree, the match stops and each player saves a
desync report (`desync-<tick>.rtsreplay` plus a text dump of every unit) to find the bug with.
Networking is Valve's GameNetworkingSockets (reliable, encrypted UDP).

Testing without a window: `rts_headless --skirmish --netplay 8 --net-lag 150 --net-loss 2` plays a
match between computer players that send their orders over real UDP, with fake lag and packet loss.
CI runs that, a 4v4 on Fulda Gap with all eight armies played over the network, and a full 1v1
network match whose replay must be byte-identical on Windows and Linux. `rts_headless --skirmish --host` and `--join ADDRESS` do the same across two processes or PCs.

### Bases and economy

Each side starts with a Headquarters, 800 Supply and a squad of six riflemen, two AT soldiers and
an IFV.

- **Supply** is the one resource. The HQ earns 3 per second; each **supply point** your infantry
  capture adds 2 per second. Stand soldiers next to a flag to capture it (more soldiers, faster;
  enemies present block it; an enemy point first turns neutral).
- **Buildings** go up near your base: Barracks (300, trains riflemen and AT soldiers) and Vehicle
  Factory (600, trains IFVs, tanks, self-propelled guns and anti-air), Helipad (500, trains
  helicopters), Airfield (900, trains jets) and Dock (500, trains boats; it has to stand on the
  shore, next to deep water). Buildings block movement and can be
  attacked; they start at 10 percent health and grow while under construction.
- **Nations:** pick yours and the enemy's in the start menu (or `--nation` / `--enemy`). The
  Varkov Union fields heavy armour, artillery and flak; the Vantor Alliance fields lighter, faster
  vehicles, missile teams, helicopters, jets and missile boats, and builds a Helipad and Airfield.
- **Transports:** select infantry and right click your Transport Helicopter to board (8 seats);
  with the helicopter selected, press T to set them down at the cursor. Passengers are lost if
  it is shot down.
- **Aircraft** fly over rivers, forests and buildings. Only anti-air weapons (Mobile AA, Flak
  Track, fighters, and IFV cannons against helicopters) can hit them in the air. Jets never hover:
  give them an attack order and they make strike runs, or a move order and they circle there.
  A Strike Jet carries 2 bombing runs and an Air Superiority Jet 3 missiles; then it flies back
  to its airfield and rearms for 20 seconds. Jets parked on the airfield can be hit by anything.
- **Boats** sail on deep water only (rivers between fords, lakes, the sea) and fight the shore:
  Patrol Boat (fast, cannon and light missiles), Missile Boat (long-range strikes on vehicles and
  buildings, needs someone to spot) and Gunboat (sturdy, 76 mm gun).
- **Production:** select a building and click a unit in the bottom panel (up to 5 queued). Right
  click the ground with a building selected to set its rally point. New units attack-move there.
- **Victory:** destroy the enemy Headquarters.

### Soldier AI

Soldiers decide for themselves, in the moment (`engine/sim/src/soldier_ai.cpp`). Each one tracks
suppression (shots landing close) and morale (wounds, near misses, friends dying), looks at the
enemies it can see, the friends around it and the cover nearby, and a few times per second picks
the best of: follow orders, dash to cover, fight from cover, go prone, retreat, or wait for backup.

- **Cover:** woods (70), scrub and rocks (45), shell craters (35) and burnt-out wrecks (60). Cover
  makes a soldier harder to hit and shields it from blasts; lying prone halves that again.
- **Unit Autonomy** (per player, `Z`): **Full** (default) allows everything; **Limited** allows cover
  and prone but never drops a move order unless pinned; **Off** means units only follow orders.
- **Stances** (per unit): Aggressive never retreats or waits; Hold Position never moves on its own.
- Coloured square next to a soldier's health bar: blue = in cover, yellow = pinned/prone,
  magenta = retreating, white = waiting for backup.
- The same code runs for the computer's soldiers; their autonomy and reaction speed come from the
  difficulty (`World::setSoldierProfile`).

## Building on Windows

You need:

- Visual Studio 2022 or newer, with the **Desktop development with C++** workload (it includes CMake and Ninja)
- [vcpkg](https://github.com/microsoft/vcpkg): `git clone https://github.com/microsoft/vcpkg C:\vcpkg`, then
  `C:\vcpkg\bootstrap-vcpkg.bat`, then set the environment variable `VCPKG_ROOT=C:\vcpkg`
- An up-to-date GPU driver with Vulkan 1.3 (any NVIDIA, AMD or Intel GPU from the last several years)
- Optional: the [Vulkan SDK](https://vulkan.lunarg.com/), only if you want validation layers (`--validation`)

Then either open the folder in Visual Studio (it reads `CMakePresets.json`; pick **Windows Release**), or
build from a *Developer PowerShell for VS*:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
.\build\windows-release\bin\rts_game.exe
```

The first configure builds every dependency through vcpkg and takes a while. After that, builds are quick.

On Linux, use the `linux-release` preset. It needs the X11 development packages listed in
`.github/workflows/ci.yml`.

## Controls

| Input | Action |
| --- | --- |
| Left drag / left click | Select units (Shift adds to the selection) |
| Right click | Move the selected units (they form up at the target); on an enemy: attack it |
| Ctrl + right click | Attack-move: move, but stop to fight anything on the way |
| Alt + right click | Artillery barrage on that spot (self-propelled guns only) |
| S | Stop |
| Z | Cycle Unit Autonomy: Full, Limited, Off (also clickable in the top bar) |
| G / H / N | Stance for the selected soldiers: Aggressive, Hold Position, Normal |
| T | Unload the selected transports at the cursor |
| B / V / K / J / Y | Place a Barracks / Vehicle Factory / Helipad / Airfield / Dock (left click to place, Shift to place more, right click to cancel) |
| Backspace | Cancel the last unit queued at the selected building (refunded) |
| Esc | Clear the selection |
| W A X D, arrow keys, screen edges | Pan |
| Mouse wheel | Zoom (limited: no close-ups) |
| Q / E, middle-drag | Rotate |
| R / F, middle-drag | Tilt between angled side view and top-down |
| P | Pause |
| F12 | Screenshot (`screenshot.ppm`) |
| M | Switch between 3D models and the old placeholder boxes |

## Command line

```
rts_game [--battle] [--airshow] [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE]
         [--no-vsync] [--validation] [--frames N --screenshot FILE.ppm]
         [--assets DIR] [--no-models] [--warmup TICKS] [--look X Z] [--zoom HEIGHT]

rts_headless [--ticks N] [--units N] [--seed S] [--record FILE]
rts_headless --skirmish [--difficulty D] [--map valley|harbor|random] [--ticks N] [--seed S] [--record FILE]
rts_headless --verify FILE
rts_headless --skirmish (--netplay N | --host [--players N] | --join ADDRESS) [--port P]
             [--net-lag MS] [--net-loss PCT] [--net-delay TURNS] [--no-bot]
```

- `--airshow` plays a small air battle: your jets and helicopters attack armour and anti-air.
- `--battle` plays the big two-army battle instead of a skirmish; `--units` sets its units per side
  (default 500, so 1,000 in total).
- `--demo` has both sides receive random orders (mostly attack-moves, so they fight).
- `--warmup` simulates that many ticks before the first frame; with no `--look`, the camera then
  starts over the latest fighting. Handy with `--frames` and `--screenshot`.
- Every match is recorded to `last.rtsreplay`. `rts_game --replay last.rtsreplay` plays it back, and
  `rts_headless --verify last.rtsreplay` re-simulates it and checks every tick's checksum.

## Art and models

Units are drawn from glTF binary files (`.glb`) in `assets/models/`. To try your own model, export it
from Blender following the checklist in the art style guide, save it over one of these files, and
rebuild (or just copy it next to the game into `assets/models/...`):

| Unit | File |
| --- | --- |
| Infantry | `assets/models/varkov/rifleman.glb` |
| Infantry fighting vehicle | `assets/models/varkov/ifv.glb` |
| Tank | `assets/models/varkov/mbt_heavy.glb` |

The current files are detailed stand-ins made by `tools/models/make_placeholder_models.py` (needs numpy). A missing
or broken file is reported in the log and that unit falls back to a box. See `assets/README.md`.

## Layout

```
engine/core      fixed-point math, deterministic RNG, hashing, logging
engine/sim       ECS world, map, flow fields, fog of war, commands, replays (no graphics)
engine/platform  SDL3 window and input
engine/net       multiplayer: lockstep sessions, message format, UDP and in-memory transports
engine/assets    glTF (.glb) model loading into plain CPU data (no graphics)
engine/render    Vulkan renderer, camera, GLSL shaders (PBR models, sun shadows, 4x MSAA, filmic tone mapping)
assets/          models and textures, copied next to the game on every build
tools/models     script that generates the placeholder unit models
game/            the prototype client: camera control, selection, orders
tools/headless   simulation runner for soak tests, benchmarks and replay checks
tests/           unit and determinism tests (doctest)
```

## Determinism rules for `engine/sim`

Lockstep multiplayer and replays only work if every machine computes exactly the same thing.

- Use `rts::Fixed` / `FVec2` only. No `float` or `double`, no `<cmath>`.
- Use the world's `Rng` only. No `std::rand` or `<random>` distributions.
- Never iterate an `unordered_map` / `unordered_set` in a way that affects results.
- Change state only through `Command`s, scheduled for a future tick.
- `World::lastChecksum()` hashes the state after every tick. The tests, the headless runner and CI
  (which compares a Windows replay against a Linux replay byte for byte) catch any drift.
