# Third-party material

The MIT licence in `LICENSE` covers the source code and shaders written for this project.
Third-party material keeps its own licence; see "Credits" in README.md. In
particular:

- Motion capture data (assets/character/soldier.qanim): derived from the 100STYLE
  dataset by Ian Mason, Sebastian Starke and Taku Komura, CC BY 4.0. Every clip in
  the file carries its source take, frame range and licence.
- Motion capture data, also in assets/character/soldier.qanim (the clips named cmu_*): the
  CMU Graphics Lab Motion Capture Database, http://mocap.cs.cmu.edu. "The data used in this
  project was obtained from mocap.cs.cmu.edu. The database was created with funding from NSF
  EIA-0196217." Free to use and to include in products; not to be resold as data.
- Motion capture data, also in assets/character/soldier.qanim (the clips named loco_*): adapted from the
  Bandai-Namco-Research-Motiondataset (datasets 1 and 2) by Bandai Namco Research Inc.,
  https://github.com/BandaiNamcoResearchInc/Bandai-Namco-Research-Motiondataset, licensed under CC BY-NC 4.0
  (https://creativecommons.org/licenses/by-nc/4.0/). Changes: retargeted to the Vibe soldier's skeleton, resampled,
  joint ranges eased, foot contacts labelled, a standing start cut into a clip of its own, compressed. Non-commercial
  use only (Vibe is non-commercial). Every such clip carries its source file, frame range and licence.
- LaFAN1 dataset (Ubisoft La Forge), CC BY-NC-ND 4.0, used unmodified; adapted locally at run time.
  https://github.com/ubisoft/ubisoft-laforge-animation-dataset. NOT in the repository and not in soldier.qanim: a release
  ships assets/lafan/lafan1.zip exactly as published (with license.txt and NOTICE.txt), or the game downloads it; the
  game retargets it on the player's machine into its cache folder and never distributes the result (docs/animation/lafan.md,
  docs/credits.md). Never commit a cooked soldier_lafan_*.qanim.
- ozz-animation (skeleton and clip runtime, fetched at build time): Guillaume Blanc, MIT.
- NVIDIA MotionBricks weights (assets/mbricks, made by tools/anim/mbricks_weights.sh from huggingface.co/nvidia/MotionBricks;
  the player's own body's motion): NVIDIA Corporation, the NVIDIA Open Model Agreement - "Licensed by NVIDIA Corporation
  under the NVIDIA Open Model Agreement." (the text: third_party/motionbricks_cpp/NVIDIA_Open_Model_Agreement.txt, also in
  assets/mbricks). Run by motion-bricks.cpp (LocalAI, Apache-2.0) and GGML (MIT), fetched at build time.
- Action and death clips in assets/character/soldier.qanim (the clips not from 100STYLE or CMU):
  generated with Tencent HY-Motion 1.0 (text to motion) under the Tencent HY-Motion 1.0 Community
  License, which does not grant use in the EU, the UK and South Korea.
- Car engine sounds (assets/sounds/engines): rendered with engine-sim by Ange Yaghi, MIT.
- Sea wave function: after "Seascape" by Alexander Alekseev (TDM),
  CC BY-NC-SA 3.0 (non-commercial, share-alike).
- Character assets: MakeHuman / MPFB community assets (CC0, CC BY); the women's clothes and skin from the MakeHuman system assets (CC0).
- Textures, sky and models under assets/: the licences of their sources.
- NVIDIA DLSS / Streamline and AMD FidelityFX binaries shipped with releases:
  the licences of NVIDIA and AMD.
- bc7enc (tools/third_party/bc7enc, Richard Geldreich, Jr.): MIT or public domain - the BC7
  encoder of the release packer (tools/texpack), not linked into the game.
