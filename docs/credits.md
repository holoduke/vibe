# Credits: data and work that is not ours

The code's third-party libraries and their licences are in `THIRD_PARTY.md` (repository root). This page names the
data the game's people move with. A release carries the same lines in `CREDITS.txt` (written by
`tools/release/stage.sh`).

## Motion capture

- **LaFAN1 dataset (Ubisoft La Forge), CC BY-NC-ND 4.0, used unmodified; adapted locally at run time.**
  https://github.com/ubisoft/ubisoft-laforge-animation-dataset - Harvey, Yurick, Nowrouzezahrai, Pal, "Robust Motion
  In-betweening", ACM Transactions on Graphics 39 (4), 2020. The base of walking, running, sprinting, turning, starts,
  stops, jumps and aimed walking (2026-12-11). Neither the repository nor a release holds anything made from it: a
  release ships `assets/lafan/lafan1.zip` exactly as published with its licence text (`license.txt`) and `NOTICE.txt`,
  and the game fits it to its own skeleton on the player's machine (`cache/anim`). How: `docs/animation/lafan.md`.
- **Bandai-Namco-Research-Motiondataset** (datasets 1 and 2, Bandai Namco Research Inc.), CC BY-NC 4.0 -
  https://github.com/BandaiNamcoResearchInc/Bandai-Namco-Research-Motiondataset. The clean locomotion backbone
  (2026-12-12): plain walks, walking turns, runs and back-walks, retargeted to the soldier and shipped in
  `assets/character/soldier.qanim` as the clips `loco_*` (non-commercial use; the changes: `docs/animation/locomotion_data.md`).
- **100STYLE** (Ian Mason, Sebastian Starke, Taku Komura), CC BY 4.0 - https://www.ianxmason.com/100style/. Crouching,
  sidesteps, back-pedals, starts, stops and turns on the spot (the plain "Neutral" and "StartStop" takes are part of the
  clean backbone), and the walking / standing base when LaFAN1 is not there.
- **CMU Graphics Lab Motion Capture Database**, http://mocap.cs.cmu.edu - "The data used in this project was obtained
  from mocap.cs.cmu.edu. The database was created with funding from NSF EIA-0196217." Runs and everyday actions.
- Generated motion (text to motion, run locally): see `THIRD_PARTY.md` and `docs/animation/actions.md`.
