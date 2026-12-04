# Modern Era RTS

A modern-era 3D real-time strategy game on a custom C++20 / Vulkan engine, for Windows PC first.
The design doc covers the four nations, unit rosters, economy, unit AI and milestones.

This is **milestone 1: the engine prototype**. It has a deterministic fixed-point simulation, flow-field
pathfinding, fog of war, replays, and a Vulkan renderer that draws terrain, water and 1,000 instanced
placeholder units. You can select units and give move orders.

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
| Right click | Move the selected units (they form up at the target) |
| S | Stop |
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
rts_game [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE]
         [--no-vsync] [--validation] [--frames N --screenshot FILE.ppm]
         [--assets DIR] [--no-models]

rts_headless [--ticks N] [--units N] [--seed S] [--record FILE]
rts_headless --verify FILE
```

- `--units` sets units per side (default 500, so 1,000 in total).
- `--demo` has both sides receive random orders.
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
