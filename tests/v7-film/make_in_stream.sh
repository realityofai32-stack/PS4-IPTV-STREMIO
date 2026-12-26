#!/usr/bin/env bash
# Film as television and many web sources send it (UI7): make_reels.sh's film24 reel in streams of 25, 29.97 and 50
# pictures a second, the missing ones filled with repeated pictures (FFmpeg's fps filter), then encoded: no two of them are
# the same bytes any more. The console's film-in-* steps check that the player finds the film in them (enhance/repeats.h).
#     make_in_stream.sh <folder with film24-1080p.mkv> <out>
set -euo pipefail
export LC_ALL=C
in="${1:?reel folder}/film24-1080p.mkv"; out="${2:?output folder}"; mkdir -p "$out"
one() {
  ffmpeg -nostdin -v error -y -i "$1" -t 34 -vf "fps=$3" -map 0:v -map 0:a -c:v libx264 -preset slow -profile:v high -level "$4" -crf 19 \
    -maxrate 12M -bufsize 24M -pix_fmt yuv420p -g 100 -bf 3 -refs 4 -threads 4 -color_primaries bt709 -color_trc bt709 -colorspace bt709 -c:a copy "$2/film24in$5-1080p.mkv"
  echo "ok film24in$5: $(ffprobe -v error -select_streams v:0 -show_entries stream=avg_frame_rate -of csv=p=0 "$2/film24in$5-1080p.mkv"), $(stat -c %s "$2/film24in$5-1080p.mkv") bytes"
}
one "$in" "$out" 25 4.1 25 & one "$in" "$out" 30000/1001 4.1 30 & one "$in" "$out" 50 4.2 50 & wait
