#!/usr/bin/env bash
# The film reels of the Validation (private, local test media) from make_scenes.sh's lossless scenes, each with the table
# of what every pair looks like with either motion engine (table.py), which the console's film steps look up.
#     make_reels.sh <film folder> <out> [reel]
set -euo pipefail
export LC_ALL=C
film="${1:?film folder}"; out="${2:?output folder}"; only="${3:-}"; here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$out/parts"
/usr/bin/grep -v '^#' "$here/reels.txt" | while read -r reel step rate scenes; do
  [[ -n "$only" && "$only" != "$reel" ]] && continue
  mix=""; [[ "$step" == 3 ]] && mix="tmix=frames=2:weights='1 1',"
  sources=$(( step == 3 ? 79 : 119 ))
  list="$out/parts/$reel.txt"; : > "$list"; : > "$out/$reel.scenes"; at=0
  for s in $scenes; do
    echo "file '$reel-$s.mkv'" >> "$list"
    echo "$s $at $sources" >> "$out/$reel.scenes"; at=$((at + sources))
  done
  printf '%s\n' $scenes | xargs -P 4 -I{} bash -c '[[ -s "$1" ]] || { ffmpeg -nostdin -v error -y -i "$2" -vf "$3" -fps_mode passthrough -frames:v "$4" -an -c:v ffv1 -level 3 "$1.part.mkv" && mv "$1.part.mkv" "$1"; }' _ \
    "$out/parts/$reel-{}.mkv" "$film/hdr60/{}.mkv" "${mix}select='not(mod(n\,$step))',setpts=N/($rate)/TB" "$sources"
  # like a good web release: High 4.1, 4 references, up to 20 Mbit/s
  ffmpeg -nostdin -v error -y -f concat -safe 0 -i "$list" -f lavfi -i "anoisesrc=color=brown:amplitude=0.02:r=48000" -map 0:v -map 1:a \
    -vf "setpts=N/($rate)/TB" -r "$rate" -frames:v "$at" -c:v libx264 -preset slow -profile:v high -level 4.1 -crf 17 -maxrate 20M -bufsize 40M \
    -pix_fmt yuv420p -g 48 -bf 3 -refs 4 -threads 8 -color_primaries bt709 -color_trc bt709 -colorspace bt709 -c:a aac -b:a 96k -shortest "$out/$reel-1080p.mkv"
  n=$(ffprobe -v error -count_packets -select_streams v:0 -show_entries stream=nb_read_packets -of csv=p=0 "$out/$reel-1080p.mkv")
  [[ "$n" == "$at" ]] || { echo "$reel: $n pictures, wanted $at" >&2; exit 1; }
  echo "ok $reel: $n pictures, $(stat -c %s "$out/$reel-1080p.mkv") bytes"
done
