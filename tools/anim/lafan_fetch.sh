#!/bin/bash
# lafan_fetch.sh  - the LaFAN1 dataset (Ubisoft La Forge), UNMODIFIED, into assets/lafan (git-ignored)
#
# LaFAN1 is licensed CC BY-NC-ND 4.0: non-commercial use, attribution, NO DERIVATIVES. So the repository and a
# release never hold anything made from it - only the original lafan1.zip as Ubisoft publishes it, with its licence
# text. The retarget to our skeleton and the motion-matching cook happen on the player's own machine, at the game's
# first start (docs/animation/lafan.md). Without the zip the game uses the cooked database it ships (soldier.qanim).
#
# Downloads, from the dataset's GitHub repository at a pinned commit:
#   lafan1/lafan1.zip  (Git LFS object, 144 051 503 bytes, SHA-256 checked)  -> assets/lafan/lafan1.zip
#   license.txt                                                              -> assets/lafan/license.txt
# and writes assets/lafan/NOTICE.txt (the attribution line). Run from anywhere; run again to repair a bad download.
set -e
REPO=$(cd "$(dirname "$0")/../.." && pwd)
OUT="$REPO/assets/lafan"
COMMIT=94084601bacdf9cc3764b5c73daaeccae6035fac
SHA=ea918082b500a5d158e9d3aa39039df04cd42e25f5c02fe8f7e88e8e9365a977
SIZE=144051503
ZIP_URL="https://media.githubusercontent.com/media/ubisoft/ubisoft-laforge-animation-dataset/$COMMIT/lafan1/lafan1.zip"
LIC_URL="https://raw.githubusercontent.com/ubisoft/ubisoft-laforge-animation-dataset/$COMMIT/license.txt"
mkdir -p "$OUT"
have() { [ -f "$OUT/lafan1.zip" ] && [ "$(sha256sum "$OUT/lafan1.zip" | cut -c1-64)" = "$SHA" ]; }
if have; then echo "assets/lafan/lafan1.zip is there and checks out"
else
  echo "downloading LaFAN1 (144 MB) ..."
  curl -fL --retry 3 -o "$OUT/lafan1.zip.part" "$ZIP_URL"
  got=$(stat -c %s "$OUT/lafan1.zip.part")
  [ "$got" = "$SIZE" ] || { echo "wrong size: $got bytes (want $SIZE)"; rm -f "$OUT/lafan1.zip.part"; exit 1; }
  [ "$(sha256sum "$OUT/lafan1.zip.part" | cut -c1-64)" = "$SHA" ] || { echo "SHA-256 does not match"; rm -f "$OUT/lafan1.zip.part"; exit 1; }
  mv -f "$OUT/lafan1.zip.part" "$OUT/lafan1.zip"
fi
curl -fsL --retry 3 -o "$OUT/license.txt" "$LIC_URL"
cat > "$OUT/NOTICE.txt" <<'EOF'
LaFAN1 dataset (Ubisoft La Forge), CC BY-NC-ND 4.0, used unmodified; adapted locally at run time.
Source: https://github.com/ubisoft/ubisoft-laforge-animation-dataset (lafan1/lafan1.zip, the licence text: license.txt
beside this file). Harvey, Yurick, Nowrouzezahrai, Pal: "Robust Motion In-betweening", ACM Transactions on Graphics
39 (4), 2020. Vibe ships this zip exactly as published; the game retargets it to its own skeleton on the player's
machine (into its cache folder) and never distributes the result.
EOF
ls -la "$OUT"
