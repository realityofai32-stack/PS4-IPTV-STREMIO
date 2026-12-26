#!/usr/bin/env bash
# The film scenes of scenes.txt as 1920x1080 8-bit SDR at 59.94 pictures/s (private, local test media).
#     make_scenes.sh <film folder> [name pattern]
#   film/hdr60/<name>.mkv    lossless: the real pictures
#   film/clips/<name>-30.yuv sharp: every second picture is a source (30 pictures/s)
#   film/clips/<name>-20.yuv as a film camera sees it: every picture is the mean of two (a half open shutter at 20
#                            pictures/s), every third is a source; harder than a 24 pictures/s film
set -euo pipefail
export LC_ALL=C
film="${1:?film folder}"; pattern="${2:-.}"; here="$(cd "$(dirname "$0")" && pwd)"
export film; mkdir -p "$film/hdr60" "$film/clips"
one() {
  set -euo pipefail
  read -r name src at len _ <<< "$1"
  case "$src" in
    chimera) url=https://s3.amazonaws.com/download.opencontent.netflix.com/Chimera/Chimera_DCI4k5994p_HDR_P3PQ.mp4 ;;
    meridian) url="$film/dl/Meridian_UHD4k5994_HDR_P3PQ.mp4" ;;
    *) url="$film/dl/$src" ;;
  esac
  # P3 PQ to BT.709 SDR; the frame cropped to 16:9 first
  sdr="crop=w='min(iw,ih*16/9)':h=ih,scale=1920:1080:flags=lanczos,setparams=color_primaries=smpte432:color_trc=smpte2084:colorspace=bt709:range=tv,zscale=t=linear:npl=203,format=gbrpf32le,zscale=p=709,tonemap=hable:desat=0:peak=8,zscale=p=709:t=709:m=709:r=tv,format=yuv420p,setsar=1"
  if [[ ! -s "$film/hdr60/$name.mkv" ]]; then
    ffmpeg -nostdin -v error -y -ss "$at" -i "$url" -t "$len" -map 0:v:0 -vf "$sdr" -an -c:v ffv1 -level 3 "$film/hdr60/$name.part.mkv"
    mv "$film/hdr60/$name.part.mkv" "$film/hdr60/$name.mkv"
  fi
  ffmpeg -nostdin -v error -y -i "$film/hdr60/$name.mkv" -ss 1 -frames:v 61 -f rawvideo -pix_fmt yuv420p "$film/clips/$name-30.yuv"
  ffmpeg -nostdin -v error -y -i "$film/hdr60/$name.mkv" -vf "tmix=frames=2:weights='1 1'" -ss 1 -frames:v 73 -f rawvideo -pix_fmt yuv420p "$film/clips/$name-20.yuv"
  echo "ok $name $(stat -c %s "$film/hdr60/$name.mkv")"
}
export -f one
/usr/bin/grep -v '^#' "$here/scenes.txt" | /usr/bin/grep -E "$pattern" | tr -d "'" | xargs -P "${JOBS:-4}" -d '\n' -I{} bash -c 'one "{}"'
