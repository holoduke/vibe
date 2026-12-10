# Rules for every agent working in this tree (read fully before touching anything)

The game is "Vibe" (C++ / Vulkan 1.3), repo `C:\Users\gillis\dev\quake-like`, branch `main`.
**Start with `docs/ARCHITECTURE.md`** (the code map: grep it for your subject, do not read it all).
The owner never reads code: they describe wishes, you deliver something that visibly works.
This file and the scripts it names (`bld.sh`, `run.sh`, `lan_pair.sh`) are tracked in `tools/dev/`
since 2026-12-04; `build/trshot/<same name>` forwards to them, so older recipes still work.
`build/trshot/` itself stays the untracked WORK folder: locks, your cfgs, pictures and logs.
The `VIBE_*` hooks are listed in `docs/HOOKS.md` (`perl tools/dev/hooks.pl` writes it again).

## The tree is SHARED - several agents and another session edit it at the same time
- Stage ONLY your own files, by path. Before `git add <shared file>` run `git diff --numstat -- <file>` and
  look at the hunks: if somebody else's lines are in it, stage only yours
  (`git show HEAD:<f> > $TEMP/idx_<you>/x`, re-apply your edit to that copy, `git hash-object -w` +
  `git update-index --cacheinfo 100644,<hash>,<f>`). `docs/ARCHITECTURE.md` is always staged that way.
- NEVER `git checkout <file>`, `git restore`, `git stash`, `git reset --hard`, `git add -A/.`. To undo, reverse-edit your own text.
- Never commit `*.cfg` settings files. Never commit files of others.
- Commit as soon as something builds and looks right:
  `git -c user.name=Gillis -c user.email=gillis.haasnoot@gmail.com commit -m "..."` then `git push`
  (if push is rejected: `git pull --rebase` is NOT allowed with a dirty shared tree - use `git fetch` +
  `git push` again after a moment; another agent pushed; if still rejected report it).
  End commit messages with: `Co-Authored-By: Claude Fable 5.2 <noreply@anthropic.com>`
- No names of other games or commercial products in code, docs, commits ("the reference game").
- If the build breaks in a file you did not touch: wait 1-2 minutes and retry (somebody is mid-edit).
  A trivial break (missing include, a member named `near`/`far` = Windows macros) may be fixed by you.

## ONE game copy, ONE build (the owner's rule - several copies make the whole machine crawl)
- Start the game ONLY through `bash tools/dev/run.sh` (it queues on `build/trshot/.runlock`: one test
  copy at a time for all agents together). Never start `vibe.exe` yourself, never in the background,
  never two at once. An own script that must start the exe (e.g. a host+client pair) has to hold the
  same lock itself: `mkdir build/trshot/.runlock` to take it (wait and retry while it exists),
  `rmdir` when done, and wait while `build/trshot/.buildlock` exists.
- Build ONLY through `bash tools/dev/bld.sh` (the shared `build\` queues on `.buildlock`; your own
  folder, `bld.sh <name>`, has its own lock and no queue). Still ONE game copy at a time: run.sh's lock.
- Waiting in the queue is normal. Use few, well-chosen runs; a run you do not need is everybody's time.
- A test run's window is on the owner's desktop and HE MAY CLOSE IT (its X): the run then ends early with a clean
  shutdown and `[window] CLOSED FROM OUTSIDE` in its log - nothing killed your script (2026-12-10: two runs "killed
  from outside" were this). Do not start it again at once; keep runs short, or pass `VIBE_TEST_HIDE=1` (no window).
  A script of yours may only ever end the game copy IT started (its own pid), never `vibe.exe` by name.

## Build, run, look
- `cd /c/Users/gillis/dev/quake-like` first in EVERY Bash call (cwd drifts).
- Build (docs/ARCHITECTURE.md "Build speed"):
  - `bash tools/dev/bld.sh <name>` - YOUR OWN build folder `build_<name>\` (your agent's short name).
    Use this for your work: no queue behind other builds, nobody's build closes your test run, and what
    any folder compiled before comes out of the compiler cache (a new folder is built in about a
    minute). Run it with `bash tools/dev/run.sh <shot> <frames> BUILD=<name>`.
  - `bash tools/dev/bld.sh` - the shared `build\` (what the owner plays). It closes the game copy
    that runs from `build\`. Build it when your work is to be seen there, not for every try.
  - `--tests=<tags>` builds the tests and runs only those categories (before a commit of your
    subject); `--tests` builds AND runs ALL unit tests (shared build, release, shared code). Without it only the game is
    built (the tests are built anyway when a file under `tests/` changed). `--list` shows the build
    folders and their size, `--clean <name>` deletes one (delete yours when your job is done).
  - It prints "linked now" or "nothing to link"; errors are listed above "BUILD FAILED".
- ONLY `vibe.exe` in its build folder (`build\vibe.exe`, `build_<name>\vibe.exe`). No renamed copies.
- A shader edit WITHOUT a restart: `VIBE_HOT=1` among run.sh's extras (or in the environment of a game
  you play): a saved shader is compiled and swapped in while the game runs; one that does not compile
  keeps the old one and says why on screen and in the log (`[hot]`). The settings file is read again
  when it is saved from outside the game - a value edited in your cfg shows in the running game.
- Keep compiles short: a new piece of state goes in its OWN header (`vk_engine/state/<x>.h`, a struct
  the engine holds by pointer), not in `vk_engine.h` (129 files rebuild for a line there); a function
  past ~300 lines that is slow to compile is cut in parts with `vibe::fn_part` (`engine/fn_part.h`).
- A picture: make a cfg from `build/trshot/jam2.cfg` (sed the `player_pos_x/y/z`, `player_yaw`,
  `player_pitch` lines into `build/trshot/<name>.cfg`), then
  `bash tools/dev/run.sh <name> <frames> [VAR=val ...]` -> `build/trshot/<name>.png` + `<name>.log`.
  1280x720. yaw/pitch in radians, forward = (sin yaw, ., -cos yaw). 2500 frames normally.
  AFTER A TERRAIN SHADER EDIT (`terrain_raymarch.frag`, any `terrain_rm_*.glsl` or an include of
  theirs): make one or two THROW-AWAY runs first and only then the run whose picture you look at.
  The driver compiles the changed pipelines in the background for a minute and a half or more and
  the game draws without them meanwhile - 9500 frames no longer covers that compile, so a first
  picture can show ground that is missing or wrong.
  (docs/ARCHITECTURE.md "First start: shaders compile while you play").
  `VIBE_SHOT_NO_HUD=1` hides the HUD. Prefix your cfg/shot names with your agent's short name.
  Look at your pictures from CLOSE BY too (ground relief and many defects only show within 10-20 m).
- Unit tests BY CATEGORY (owner, 2026-12-04: "don't run all tests and benchmarks with every change"):
  while you work on one subject run only its categories before a commit:
  `bash tools/dev/bld.sh <name> --tests=smoke` or `--tests=car_damage,crash` (Catch2 tags; `anim` = the
  animation suite; `./build/tests/vibe_tests.exe --list-tags` lists them). The full suite takes about
  a minute and is run by the coordinator at the shared build and before a release - not by you per
  change, unless you changed something shared (engine core, vehicle space, net, a header many use).
  Give new tests a tag of their subject.
  (2026-12-06, the owner again: "make sure we don't have a billion unit tests to finish for every test".)
  Run ONE category - the one of the code you changed - not a list of neighbours. Plain `--tests` is the
  quick run (20 s: it skips the simulations named in `tools/dev/slow_tests.txt`); `--tests=all` is for a
  release only. A new test that takes over a second goes into that list. A failure in a category that
  is not yours (somebody's unfinished work) is reported, not chased.
- Pictures and timings only of YOUR subject: no sweeps over other areas (roads, other places) to
  "check nothing broke" - one picture of your own subject proves it. Benchmarks/timing runs once at
  the end of a round, not after every edit.
- Don't over-test: build, a few pictures that prove it, hand over. No autodemo runs.
- Perl only through Bash, scripts written with the Write tool to your scratch dir (heredocs with
  apostrophes/braces break); in perl text for C++ never write a literal backslash-n char constant: use chr(92)."n".
  No python except Blender scripts. `sleep` is blocked: `ping -n N 127.0.0.1 > /dev/null`.
- Blender: `"/c/Program Files/Blender Foundation/Blender 5.3/blender.exe" -b --python <script>`.
  Models are made by scripts under `tools/<area>/make_*.py` writing `.mesh` files under `assets/<area>/`
  (look at an existing one, e.g. `tools/signal/make_gate.py`, `tools/gasstation/make_gasstation.py`).

## How things are built here (the owner's standing wishes)
- Root cause first; a modern approach; rules written into `docs/ARCHITECTURE.md` (a dated bullet
  for what you add); unit tests for logic; performance measured, not guessed.
- World objects are streamed: generated near the player, freed out of sight. Never build the whole world at start-up.
- Vehicles never pass through each other or through people ("no ghosting, ever").
- New asset folders must be named in your report (a release has a file list).
- Anything laid on the ground uses the ground AS DRAWN FROM CLOSE BY (full raymarch octaves +
  `raymarch_ground_relief`), see the 2026-12-02 bullets in ARCHITECTURE.md.
- A collider never waits for a model: a place's boxes are given from start-up whether its model is on the card or not; a new hand-made place is a PLACE PACKAGE (engine/place_package.h, files by `res::` names) unless it needs behaviour in code (ARCHITECTURE.md "The engine round", 2026-12-07).
- A place added or changed in `assets/world/home.places`: run `--tests=places` before the commit; a NEW place goes into
  `in_shoreside()` of `tests/test_world_places.cpp` (its box + reach), and when home's entries no longer fit the shader's list raise
  `kGpuStamps`/`kGpuShapes` AND the `stamp_*` arrays in `shaders/scene_ubo.glsl` - never loosen a guard (ARCHITECTURE.md, 2026-12-06).
- Test hooks are env vars `VIBE_*`: a comment on the line that reads it says what it does, then
  `perl tools/dev/hooks.pl` (the table `docs/HOOKS.md`; a unit test fails while a hook is missing from it).

## Your report (the last thing you write)
Short: what the owner will see, per item; what you verified and how (name the pictures); what you did
NOT verify or finish; commits; new asset folders; hooks. Be honest - "mostly works" must say what does not.
