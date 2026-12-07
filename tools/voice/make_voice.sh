#!/bin/bash
# RECORDED LINES -> THE GAME'S VOICE FILES (2026-12-07, agent "voice"; docs/ARCHITECTURE.md "Voices").
#   bash tools/voice/make_voice.sh <who> <raw dir> [<emotions.txt>]
#   e.g. bash tools/voice/make_voice.sh nadia C:/Users/gillis/dev/voice_raw/nadia tools/voice/nadia_emotions.txt
# <raw dir>/<node>.mp3 (or .wav): one recording a dialogue node (the file's name = the node's id).
# Writes assets/voice/<who>/<node>.ogg - mono 48 kHz Vorbis, silence trimmed (30 ms kept before, 80 ms after),
# loudness -18 LUFS (true peak -1.5 dB) - and assets/voice/<who>/<node>.face, the face's curve baked from it by the
# audio-to-face network (tools/voice/bake_face.py; the network, its models and its Python live OUTSIDE the repo:
# A2F=C:/Users/gillis/dev/a2f - models/v3.0 from huggingface.co/nvidia/Audio2Face-3D-v3.0, env = a uv venv with
# numpy scipy onnxruntime soundfile; CPU is enough: ~5 s a line).
set -e
cd "$(dirname "$0")/../.."
who=$1; raw=$2; emo=${3:-/dev/null}
A2F=${A2F:-C:/Users/gillis/dev/a2f}
out=assets/voice/$who
tmp=${TMP:-/tmp}/voice_$who
mkdir -p $out $tmp/16k $tmp/face
for f in "$raw"/*.mp3 "$raw"/*.wav; do
  [ -f "$f" ] || continue
  n=$(basename "${f%.*}")
  ffmpeg -v error -y -i "$f" -ac 1 -af "silenceremove=start_periods=1:start_threshold=-50dB:start_silence=0.03,areverse,silenceremove=start_periods=1:start_threshold=-50dB:start_silence=0.08,areverse,loudnorm=I=-18:TP=-1.5:LRA=11,aresample=48000" -ar 48000 $tmp/$n.wav
  ffmpeg -v error -y -i $tmp/$n.wav -c:a libvorbis -q:a 5 $out/$n.ogg
  ffmpeg -v error -y -i $tmp/$n.wav -ar 16000 -ac 1 -c:a pcm_f32le $tmp/16k/$n.wav
done
"$A2F/env/Scripts/python.exe" -I tools/voice/bake_face.py "$A2F/models/v3.0" $tmp/face "$emo" $tmp/16k/*.wav
cp $tmp/face/*.face $out/
echo "voice files in $out"
