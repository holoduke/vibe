#!/bin/bash
# The trailer's cut: the clips of tools/video/capture.sh (build/trshot/video/clips/<name>.mp4) cut to the beat of
# the music (build/trshot/video/music.mp3) by the list tools/video/cut.txt -> docs/video/trailer.mp4, the README's
# teaser docs/video/teaser.webp and its poster docs/video/poster.png.   bash tools/video/edit.sh
# cut.txt: <clip> <from s> <length s> [flash] [bright]   (one line a shot, in order; # comments)
#   flash: a white flash into this shot (a drop); bright: a lifted night shot
#   "title <length>": the end card (the wordmark and the GitHub address). "music <s>": the music starts <s> seconds into its file.
#   "teaser <s> <s> ...": where the README's teaser takes its 2 s pieces from; "poster <s>": the poster's frame.
# EVERY SHOT PLAYS AT THE SPEED IT WAS RECORDED (the owner, 2026-12-06: "can we have normal speeds") - there is no faster,
#   slower or backwards option any more; only the camera of a capture may fly fast (tools/video/capture.sh).
# Also: build/trshot/video/trailer_readme.mp4, the small copy for the README's player (720p30, two passes, under 10 MB).
cd "$(dirname "$0")/../.." || exit 1
export PATH="$PATH:$LOCALAPPDATA/Microsoft/WinGet/Links"
W=build/trshot/video; S=$W/seg; mkdir -p $S docs/video
rm -f $S/*.mp4 $S/list.txt
i=0; t=0
enc="-c:v libx264 -preset medium -crf 14 -pix_fmt yuv420p -r 60 -an"
moff=$(grep -v '^#' ${CUT:-tools/video/cut.txt} | awk '$1 == "music" { print $2 }'); moff=${moff:-0}
grep -v '^#' ${CUT:-tools/video/cut.txt} | grep -vE '^(music|teaser|poster) ' | while read clip from len a b c; do
  [ -z "$clip" ] && continue
  [ "$clip" = title ] && len=$from
  i=$((i + 1)); out=$S/$(printf %03d $i).mp4
  frames=$(awk -v l=$len 'BEGIN{printf "%d", l * 60 + 0.5}')
  if [ "$clip" = title ]; then
    ffmpeg -nostdin -hide_banner -loglevel error -y -f lavfi -i "color=c=0x07080b:s=1920x1080:r=60:d=$len" -i assets/loader/splash_logo.png \
      -filter_complex "[1:v]scale=1400:-1,format=rgba[l];[0:v][l]overlay=(W-w)/2:(H-h)/2-90,drawtext=fontfile='C\:/Windows/Fonts/bahnschrift.ttf':text='github.com/holoduke/vibe':fontcolor=0xe8e8ee:fontsize=46:x=(w-text_w)/2:y=h*0.80,fade=t=in:st=0:d=0.6" \
      -frames:v $frames $enc $out
  else
    fl=""; br=""
    for o in $a $b $c; do case "$o" in flash) fl=1 ;; bright) br=",eq=gamma=1.7:brightness=0.02:saturation=1.15" ;; *) echo "UNKNOWN OPTION $o ($clip)" ;; esac; done
    srclen=$(awk -v l=$len 'BEGIN{printf "%.4f", l + 0.1}')
    vf="setpts=PTS-STARTPTS,fps=60$br"
    [ -n "$fl" ] && vf="$vf,fade=t=in:st=0:d=0.35:color=white"
    ffmpeg -nostdin -hide_banner -loglevel error -y -ss $from -t $srclen -i $W/clips/$clip.mp4 -vf "$vf" -frames:v $frames $enc $out
  fi
  got=$(ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames -of csv=p=0 $out)
  [ "$got" != "$frames" ] && echo "WARNING $clip: $got frames of $frames"
  echo "file '$(basename $out)'" >> $S/list.txt
  t=$(awk -v t=$t -v l=$len 'BEGIN{printf "%.3f", t + l}')
  echo "$(printf %3d $i) $clip  ends at $t s"
done
# one picture stream, the music under it (faded out at the end), 1080p60 H.264 for GitHub
total=$(grep -v "^#" ${CUT:-tools/video/cut.txt} | grep -vE "^(music|teaser|poster) " | awk 'NF { s += ($1 == "title" ? $2 : $3) } END { printf "%.3f", s }')
ffmpeg -nostdin -hide_banner -loglevel error -y -f concat -safe 0 -i $S/list.txt -ss $moff -i $W/music.mp3 \
  -filter_complex "[0:v]fade=t=in:st=0:d=0.8,fade=t=out:st=$(awk -v t=$total 'BEGIN{print t-1.2}'):d=1.2[v];[1:a]afade=t=in:st=0:d=0.25,afade=t=out:st=$(awk -v t=$total 'BEGIN{print t-2.5}'):d=2.5[a]" \
  -map "[v]" -map "[a]" -t $total -c:v libx264 -preset slow -crf 22 -maxrate 6500k -bufsize 13M -pix_fmt yuv420p -profile:v high -r 60 \
  -c:a aac -b:a 192k -movflags +faststart ${OUT:-docs/video/trailer.mp4}
ls -la ${OUT:-docs/video/trailer.mp4}
[ -n "$OUT" ] && exit 0
# the README's teaser: 2 s pieces of the trailer (cut.txt "teaser <s> ..."), 800 px, 15 fps, animated WebP
T=docs/video/trailer.mp4; parts=""; ins=""; n=0
for w in $(grep '^teaser ' ${CUT:-tools/video/cut.txt} | cut -d' ' -f2-); do
  parts="$parts[0:v]trim=start=$w:duration=2,setpts=PTS-STARTPTS,fps=15,scale=800:-2:flags=lanczos[p$n];"; ins="$ins[p$n]"; n=$((n + 1)); done
ffmpeg -nostdin -hide_banner -loglevel error -y -i $T -filter_complex "${parts}${ins}concat=n=$n:v=1:a=0[v]" -map "[v]" \
  -c:v libwebp_anim -quality ${TEASER_Q:-60} -compression_level 6 -loop 0 -an docs/video/teaser.webp
# the poster: a frame of the trailer (cut.txt "poster <s>") with the wordmark over it
pt=$(grep '^poster ' ${CUT:-tools/video/cut.txt} | awk '{ print $2 }')
[ -n "$pt" ] && ffmpeg -nostdin -hide_banner -loglevel error -y -ss $pt -i $T -i assets/loader/splash_logo.png -filter_complex \
  "[0:v]scale=1920:1080[b];[1:v]scale=900:-1[l];[b][l]overlay=(W-w)/2:H-h-70" \
  -frames:v 1 -update 1 docs/video/poster.png
# the small copy for the README's player: 720p30, two passes, the video's bit rate from the length so the file stays under 10 MB
vb=$(awk -v t=$total 'BEGIN { printf "%d", 9.5 * 8192 / t - 96 - 12 }')
ffmpeg -nostdin -hide_banner -loglevel error -y -i $T -vf scale=1280:720:flags=lanczos,fps=30 -c:v libx264 -preset slow -b:v ${vb}k -pass 1 -passlogfile $W/p2 -an -f null -
ffmpeg -nostdin -hide_banner -loglevel error -y -i $T -vf scale=1280:720:flags=lanczos,fps=30 -c:v libx264 -preset slow -b:v ${vb}k -pass 2 -passlogfile $W/p2 \
  -pix_fmt yuv420p -c:a aac -b:a 96k -movflags +faststart $W/trailer_readme.mp4
ls -la docs/video/ $W/trailer_readme.mp4
