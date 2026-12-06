#!/bin/bash
# The trailer's cut: the clips of tools/video/capture.sh (build/trshot/video/clips/<name>.mp4) cut to the beat of
# the music (build/trshot/video/music.mp3) by the list tools/video/cut.txt -> docs/video/trailer.mp4, the README's
# teaser docs/video/teaser.webp and its poster docs/video/poster.png.   bash tools/video/edit.sh
# cut.txt: <clip> <from s> <length s> [rev] [x<speed>] [flash] [bright]   (one line a shot, in order; # comments)
#   rev: played backwards (after the speed); x<speed>: faster / slower; flash: a white flash into this shot (a drop); bright: a lifted night shot
#   "title <length>": the end card (the wordmark and the GitHub address).
cd /c/Users/gillis/dev/quake-like || exit 1
export PATH="$PATH:$LOCALAPPDATA/Microsoft/WinGet/Links"
W=build/trshot/video; S=$W/seg; mkdir -p $S docs/video
rm -f $S/*.mp4 $S/list.txt
i=0; t=0
enc="-c:v libx264 -preset medium -crf 14 -pix_fmt yuv420p -r 60 -an"
grep -v '^#' ${CUT:-tools/video/cut.txt} | while read clip from len a b c; do
  [ -z "$clip" ] && continue
  [ "$clip" = title ] && len=$from
  i=$((i + 1)); out=$S/$(printf %03d $i).mp4
  frames=$(awk -v l=$len 'BEGIN{printf "%d", l * 60 + 0.5}')
  if [ "$clip" = title ]; then
    ffmpeg -nostdin -hide_banner -loglevel error -y -f lavfi -i "color=c=0x07080b:s=1920x1080:r=60:d=$len" -i assets/loader/splash_logo.png \
      -filter_complex "[1:v]scale=1400:-1,format=rgba[l];[0:v][l]overlay=(W-w)/2:(H-h)/2-90,drawtext=fontfile='C\:/Windows/Fonts/bahnschrift.ttf':text='github.com/holoduke/vibe':fontcolor=0xe8e8ee:fontsize=46:x=(w-text_w)/2:y=h*0.80,fade=t=in:st=0:d=0.6" \
      -frames:v $frames $enc $out
  else
    sp=1; rev=""; fl=""
    br=""
    for o in $a $b $c; do case "$o" in rev) rev=",reverse" ;; x*) sp=${o#x} ;; flash) fl=1 ;; bright) br=",eq=gamma=1.7:brightness=0.02:saturation=1.15" ;; esac; done
    srclen=$(awk -v l=$len -v s=$sp 'BEGIN{printf "%.4f", l * s + 0.1}')
    vf="setpts=(PTS-STARTPTS)/$sp,fps=60$rev$br"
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
total=$(grep -v "^#" ${CUT:-tools/video/cut.txt} | awk 'NF { s += ($1 == "title" ? $2 : $3) } END { printf "%.3f", s }')
ffmpeg -nostdin -hide_banner -loglevel error -y -f concat -safe 0 -i $S/list.txt -i $W/music.mp3 \
  -filter_complex "[0:v]fade=t=in:st=0:d=0.8,fade=t=out:st=$(awk -v t=$total 'BEGIN{print t-1.2}'):d=1.2[v];[1:a]afade=t=out:st=$(awk -v t=$total 'BEGIN{print t-2.5}'):d=2.5[a]" \
  -map "[v]" -map "[a]" -t $total -c:v libx264 -preset slow -crf 22 -maxrate 6500k -bufsize 13M -pix_fmt yuv420p -profile:v high -r 60 \
  -c:a aac -b:a 192k -movflags +faststart ${OUT:-docs/video/trailer.mp4}
ls -la ${OUT:-docs/video/trailer.mp4}
[ -n "$OUT" ] && exit 0
# the README's teaser: five moments of the trailer (castle, bridge, race, plane, lift-off), 10.5 s, 800 px, 15 fps, animated WebP
T=docs/video/trailer.mp4; parts=""; n=0
for w in "10.4 2" "18.4 2" "38.4 2" "54.4 2" "101.0 2.5"; do set -- $w
  parts="$parts[0:v]trim=start=$1:duration=$2,setpts=PTS-STARTPTS,fps=15,scale=800:-2:flags=lanczos[p$n];"; n=$((n + 1)); done
ffmpeg -nostdin -hide_banner -loglevel error -y -i $T -filter_complex "${parts}[p0][p1][p2][p3][p4]concat=n=5:v=1:a=0[v]" -map "[v]" \
  -c:v libwebp_anim -quality 62 -compression_level 6 -loop 0 -an docs/video/teaser.webp
# the poster: the dusk lift-off with the wordmark over it
ffmpeg -nostdin -hide_banner -loglevel error -y -ss 102.6 -i $T -i assets/loader/splash_logo.png -filter_complex \
  "[0:v]scale=1920:1080[b];[1:v]scale=900:-1[l];[b][l]overlay=(W-w)/2:H-h-70" \
  -frames:v 1 docs/video/poster.png
ls -la docs/video/
