# Vibe — build & run

**Start with `docs/ARCHITECTURE.md`**: the code map (which file does what, and which file to open for a given change). Keep it up to date when files are split or renamed.

## Build (build.ps1)

`build.ps1` sources `vcvars64.bat` itself, configures CMake (Ninja) on first
run, and builds — works from a vanilla PowerShell with no dev env set up:

```powershell
cd C:\Users\gillis\dev\quake-like
./build.ps1                       # dev build -> build\   (same as -Config Release; add -Test to run tests)
./build.ps1 -Ship                 # ship build -> build_ship\  (whole-program optimisation; for a release)
./build.ps1 -Config Debug         # debug build -> build_debug\
```

Which build for what (the same list is in `CMakePresets.json`; flags and reasons at the top of
`CMakeLists.txt`; measurements in `docs/ARCHITECTURE.md` "Build setup"):

| build | folder | for | what it is |
|---|---|---|---|
| **dev** (default) | `build\` | daily work, test pictures, `build/trshot/bld.sh` | `/O2 /Ob3 /arch:AVX2`, precompiled headers, no whole-program pass: a changed `.cpp` is compiled and linked in seconds |
| **ship** | `build_ship\` | a release (`tools/release/stage.sh` takes the exe from here when it exists) | dev + `/GL /LTCG`; the link takes minutes |
| ship + PGO | `build_ship\` | a release, when the last per cent matter | `tools/perf/pgo.sh`: instrumented build, three scripted scenes, optimised build |
| debug | `build_debug\` | stepping through code | no optimisation |
| **own folder** | `build_<name>\` | an agent's (or a second task's) own work: `./build.ps1 -Name <name>`, `bash build/trshot/bld.sh <name>` | the dev build without precompiled headers, every compile through the compiler cache: what any folder compiled before is a file copy |
| clang (opt-in) | `build_clang\` | `./build.ps1 -Clang`: clang-cl + lld-link | compiles the engine in 2/3 of the time; 3 of 474 unit tests fail in it, so not the default |
| unity (opt-in) | `build_unity\` | `./build.ps1 -Unity`: a build from nothing on a machine that only does that | the engine in batches of 8; one changed file rebuilds its batch |

Build speed in short (numbers, reasons and rules: `docs/ARCHITECTURE.md` "Build speed"):
- **Compiler cache**: `winget install Mozilla.sccache` once; CMake finds it. Compiled shaders have
  their own cache (`%LOCALAPPDATA%\vibe_build_cache`), shared by all build folders.
- **`bash tools/dev/bld.sh [<name>] [--tests]`** (tracked since 2026-12-04 with `run.sh`, `lan_pair.sh` and the agents'
  rules `AGENT_RULES.md`; `build/trshot/<same name>` forwards there) builds the game only; `--tests` builds and runs
  the unit tests; `--list` / `--clean <name>` show and delete build folders.
- **Hot reload**: `VIBE_HOT=1` in the environment - a saved shader is compiled and swapped in while
  the game runs (an error keeps the old one and shows on screen). The settings file is read again
  when it is saved from outside the game.
- **Dev build only**: the files in `VIBE_ENGINE_COLD` (`CMakeLists.txt`: set-up, menus, settings) are
  compiled without the optimiser. A file with per-frame work does not belong there.
- **Headers**: new state goes in a header of its own under `src/engine/vk_engine/state/`, not in
  `vk_engine.h`; `vk_engine.h` includes no subsystem's header that changes often (forward
  declarations). A long, slow-to-compile function is cut with `vibe::fn_part` (`engine/fn_part.h`).

Each build has its own folder: switching never deletes or rebuilds another one. `-Clean` wipes
that build's folder; `-Target a,b` builds only those targets. New shader files under `shaders/`
and new sources added to `CMakeLists.txt` are picked up on the next run.

Rules that keep the build fast (details in `docs/ARCHITECTURE.md` "Build setup"):
- `src/engine/pch.h` (the engine's precompiled header) holds only the standard library and glm.
  Never add one of the game's own headers to it, and nothing that brings `<windows.h>`.
- A change of compiler flags or CMake options rebuilds everything for everyone who shares the
  tree: try it in a build folder of your own first (`cmake -S . -B build_<name> ...`).
- The game needs a CPU with AVX2 + FMA (every CPU that sits next to a ray-tracing GPU);
  `src/cpu_check.cpp` says so in words on an older one.

If the final link fails with `LNK1104: cannot open file 'vibe.exe'`, a
previous instance is still running — kill it first:
`Get-Process vibe -ErrorAction SilentlyContinue | Stop-Process -Force`.

## Build (manual cmake)

From "Developer PowerShell for VS 2022" (env pre-loaded), or after sourcing
`vcvars64.bat` manually:

```powershell
cd C:\Users\gillis\dev\quake-like
cmake --preset dev               # or: ship, debug   (only needed on a fresh checkout or after adding files)
cmake --build build --target vibe
```

Build artifacts: `build\vibe.exe`, `build\shaders\*.spv` (auto-compiled
from `shaders/*.{vert,frag,tesc,tese,comp}` via CMake glob — new shader files
get picked up next `cmake -S . -B build`; a shader is rebuilt when a file it
really includes changes).

## Run

```powershell
cd C:\Users\gillis\dev\quake-like     # cwd MUST be project root or all textures load as gray placeholders
.\build\vibe.exe
```

Validation is OFF by default in Release builds (zero overhead). Only set
`VIBE_VK_VALIDATION=1` to enable Vulkan validation layers for debugging.

## CLI flags

- `--frames N` — run N frames then exit (-1 = forever, default)
- `--screenshot PATH` — capture one frame (PNG if PATH ends in .png, else PPM) and exit
- `--screenshot-after N` — wait N frames before the screenshot (default 5)
- `--log PATH` — log file path (default `vibe.log`)
- `--autodemo SECS` — synth walk+fire input for SECS, then exit

## Quick recipes

- Smoke test, exits cleanly after ~2 sec: `.\build\vibe.exe --frames 120`
- Take a screenshot: `.\build\vibe.exe --screenshot test.ppm --screenshot-after 60 --frames 90`
- Interactive normal launch: `.\build\vibe.exe`

## Gotchas

- `--screenshot PATH` alone runs **forever** until the frame is captured; it
  does not imply `--frames`. Pair with `--frames N` (N > screenshot-after) for a
  one-shot capture that exits.
- Screenshots are PPM (P6). Convert to PNG for viewing (no `magick`/`python` on
  this box — use a .NET `System.Drawing` snippet or any PPM viewer).
- Player pose (`player_pos_*`, `player_yaw`, `player_pitch`), sun angle, and all
  render toggles persist in `vibe_settings.cfg` (in the project root)
  and are **restored on launch** — they override the in-code spawn defaults.
  Edit that file (or delete it to reset) to control where you spawn for a test
  capture.
- Terrain has two renderers: mesh (CDLOD, drawn by `cube.frag`) and raymarched
  (`terrain_raymarch.frag`), toggled by `terrain_raymarch_enabled`. Inline-RT
  features wired into `cube.frag` (e.g. voxel-tower shadows on the ground) only
  show on the **mesh** terrain; the raymarch path has its own lighting.
