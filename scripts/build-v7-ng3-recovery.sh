#!/usr/bin/env bash
# Build and verify both recovery packages in a new directory. The FFmpeg prefix
# comes from build-ffmpeg-tls.sh --hwdec --work-dir=...
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tc="$repo/toolchain"
[[ $# == 2 || $# == 3 ]] || { echo "usage: $0 <new output directory> <isolated FFmpeg prefix> [NG4|NG5|NG6|NG7|NG8|NG9|NG10|NG11|NG12|NG13|NG13FIX1|NG13FIX2|NG13FIX3|NG14FIX3|NG15|NG16|NG16FIX1|NG17|NG17FIX1|NG17FIX2|NG17FIX3|NG17FIX4|NG18|NG18FIX1|NG18FIX2|NG18FIX3|NG18FIX4|NG18FIX5|NG19|NG19FIX1|NG20|NG20FIX1|NG20FIX2|NG21|NG22|NG23|NG24|NG25|NG26|NG26FIX1|NG26FIX2|NG27|NG27FIX1|NG28|NG28FIX1|NG28FIX1A|NG28FIX1B|NG28FIX1S|NG28FIX1R|NG28FIX1K|NG28FIX1K2|NG28FIX1K3|NEXT1|NEXT1FIX1|NEXT2|NEXT3|NEXT4|NATIVE3|NATIVE4|NATIVE5|NATIVE5FIX1|NATIVE5FIX2|NATIVE5FIX3|NATIVE5FIX4|NATIVE5FIX5|NATIVE5FIX6|NATIVE6|UI2A|UI2B|UI2C|UI2D|UI3A|UI4A|UI5A|UI6A|UI7A|UI8A|UI9A|UI10A|UI3B]" >&2; exit 2; }
generation="${3:-NG3F}"
case "$generation" in
    NG3F) player_version=0.5.3 ;;
    NG4) player_version=0.5.4 ;;
    NG5) player_version=0.5.5 ;;
    NG6) player_version=0.5.6 ;;   # the player only: its console test has the GPU stages
    NG7) player_version=0.5.7 ;;   # the player only: the Validation engine
    NG8) player_version=0.5.8 ;;   # the player only: overlapped motion pictures, FFmpeg's fMP4 HLS seek fixes
    NG9) player_version=0.5.9 ;;   # the player only: the motion search on the GPU and its measurement
    NG10) player_version=0.6.2 ;;  # the player only: the GPU motion search in 16 dispatches (above Codex's 0.6.0, 0.6.1)
    NG11) player_version=0.6.3 ;;  # the player only: frames the GPU uses in place (needs the NG11 FFmpeg prefix)
    NG12) player_version=0.6.4 ;;  # the player only: even step-down rhythm, refresh found sooner (NG11's FFmpeg prefix)
    NG13) player_version=0.6.5 ;;  # the player only: live sports ladder warm-up and settle (NG11's FFmpeg prefix)
    NG13FIX1) player_version=0.6.7 ;;  # the player only: NG13 + the frame pool's direct memory budget (above NG14's 0.6.6)
    NG13FIX2) player_version=0.6.8 ;;
    NG13FIX3) player_version=0.6.9 ;;  # the player only: FIX2 + log lines written by the log's own thread
    NG14FIX3) player_version=0.7.0 ;;  # the player only: FIX3 + NG14's reconstruction, its three changes as switches
    NG15) player_version=0.7.1 ;;      # the player only: FIX3's engine as one fixed configuration, build-scoped diagnostics
    NG16) player_version=0.7.2 ;;      # the player only: NG15's engine unchanged, the V7 interface (design-references/)
    NG16FIX1) player_version=0.7.3 ;;  # the player only: NG16 + evidence-based crash guards, UI refinements, subtitle style
    NG17) player_version=0.7.4 ;;      # the player only: NG16-FIX1 + motion rules (no false cuts, robust block trust)
    NG17FIX1) player_version=0.7.5 ;;  # the player only: NG17 + GPU work waits its turn (no processor fallback when busy)
    NG17FIX2) player_version=0.7.6 ;;  # the player only: FIX1 + no light kept as one scene, the GPU's checks before the video
    NG17FIX3) player_version=0.7.7 ;;  # the player only: FIX2's engine + durable report export, sessions, menu-close guard, capture
    NG17FIX4) player_version=0.7.8 ;;  # the player only: FIX3 + the thin-line rule (motion render) and its PC hashes, Quick without the before steps
    NG18) player_version=0.7.9 ;;      # the player only: FIX4's interpolation frozen + GPU Picture Restoration, the fMP4 HLS resume fix (NG18 FFmpeg prefix)
    NG18FIX1) player_version=0.8.0 ;;  # the player only: NG18 + restoration in one submission, clean footage left alone, texture gates, colour blotch stage (NG18's FFmpeg prefix)
    NG18FIX2) player_version=0.8.1 ;;  # the player only: FIX1 + restoration's own GPU turn and slices, captures with both off, light captures, subtitle charset repair (NG18's FFmpeg prefix)
    NG18FIX3) player_version=0.8.2 ;;  # the player only: FIX2 + streamed USB report copy (no 64 MB limit), frame captures in their own ZIP, logs-only export, USB export test, FTP index (NG18's FFmpeg prefix)
    NG18FIX4) player_version=0.8.3 ;;  # the player only: FIX3 + drawing admitted on the GPU's own clock with a place kept for restoration, light pairs held to the camera's movement (motion) (NG18's FFmpeg prefix)
    NG18FIX5) player_version=0.8.4 ;;  # the player only: FIX4 + small moving objects (ball) and live pitch lines kept whole (motion), captures with the made pictures' own sources (NG18's FFmpeg prefix)
    NG19) player_version=0.8.5 ;;
    NG19FIX1) player_version=0.8.6 ;;  # NG19 + the console findings: queued mpv calls, AV1 by codec, 1080i per field, decoder floor, validation report and criteria      # the player only: FIX5's engine + subtitles (picture subtitles as layers: own libmpv, built here) and media compatibility (NG19 FFmpeg prefix)
    NG20) player_version=0.8.7 ;;      # the player only: NG19-FIX1 + colour plan (HDR10 / HLG / wide gamut drawn), mpv's messages delivered (libmpv with mpv's own msg.c), first 403 retried quickly (NG19 FFmpeg prefix)
    NG20FIX1) player_version=0.8.8 ;;  # the player only: NG20 + colours mapped as mpv would draw them on the graphics processor (v7colour: NG20-FIX1 FFmpeg prefix), mpv's errors queued, not waited for (NG20's libmpv)
    NG20FIX2) player_version=0.8.9 ;;  # the player only: NG20-FIX1 + a renderer miss of a picture from before the colour plan no longer taken for the plan's (NG20-FIX1's FFmpeg prefix and NG20's libmpv)
    NG21) player_version=0.9.0 ;;      # the player only: NG20-FIX2 + sound (surround mixed down without clipping, dialogue enhancement, night mode, audio delay) and source choice (cache marks, console-measured fit, status clips) (NG20-FIX1's FFmpeg prefix and NG20's libmpv)
    NG22) player_version=0.9.1 ;;      # the player only: NG21 + subtitles (lines with no time on screen, Windows code pages: libmpv NG22 with sd_ass.c rebuilt; a track kept ready and hidden instead of a refresh seek), TrueHD meter cost, colour plan before the clock, thin lines in light pairs (motion), the obsidian theme and v0.5.0's hero buttons (NG20-FIX1's FFmpeg prefix)
    NG23) player_version=0.9.2 ;;      # the player only: NG22 + subtitles after a seek served from mpv's cache when the file does not mark them keyframe, and a language change without a refresh seek (libmpv NG23 with demux.c rebuilt), the colour steps' held picture timed as shown (NG20-FIX1's FFmpeg prefix)
    NG25) player_version=0.9.4 ;;      # the player only: NG24 + the subtitle check after playback (Matroska subtitle placement found, rescued to files), subtitles from a USB drive, Lite / Premium editions (this checkpoint: Premium's features under IPTV00002) (NG23's libmpv, NG20-FIX1's FFmpeg prefix)
    NG27FIX1) player_version=0.9.9 ;;  # the player only: NG27 + the Stremio account (sign-in by phone QR / e-mail, add-ons, library, favorites and progress synced; one Stremio source, catalog-only add-ons such as Cinemeta accepted), torrent engine fixes (DHT for trackerless links, start and jumps: the background download waits for the player) (NG26-FIX1's FFmpeg prefix, NG23's libmpv)
    NG28) player_version=0.9.9 ;;      # the player only: NG27-FIX1 + WebP posters (libwebp 1.6.0), Stremio catalogs page by page with refresh, image retries / cancels, 4K halved on the graphics processor (v7colour fit: NG28's FFmpeg prefix) so smoothing works there, torrent start / reconnect fixes; 00.99 again: the highest below Lite 1.0.0's 01.00 (NG23's libmpv)
    NG28FIX1A) player_version=0.9.9 ;;  # candidate A on the restored NG28-FIX1: + the subtitle fonts folder served to libass from memory (play-sub-sami: no folder read on mpv's core thread per track); nothing else (NG28-FIX1's FFmpeg prefix and libraries, NG23's libmpv)
    NG28FIX1K3) player_version=0.9.9 ;;  # the 1.0.0 final build: NG28FIX1K2 + source lists that keep every resolution and mark the recommended and best 4K stream (app/stream_choice.h keepBalanced, app/source_info.h badges)
    NG28FIX1K2) player_version=0.9.9 ;;  # the final 4K candidate on NG28FIX1K: SDL's sound thread at V7's priority (src/platform/audio_watch.h), halved 4K pictures kept on the graphics processor, its conversion tried again after processing, media time against real time (log, Stream information, Validation)
    NG28FIX1K) player_version=0.9.9 ;;  # the 4K candidate on the 1.0.0 engineering build (NG28FIX1R): + two upstream speed-ups of FFmpeg's software HEVC decoder (bit-exact; build-ffmpeg-tls.sh --hevc-speed), + mpv's decoder frame dropping for a halved 4K picture without processing, + Validation's 4K scope
    NG28FIX1R) player_version=0.9.9 ;;  # V7 Player 1.0.0 engineering build on NG28-FIX1: + subtitle fonts folder from memory, + the processing watchdog judged only while pictures arrive, + FFmpeg / FreeType / FriBidi / libass security fixes (same versions), + stb_image v2.34 for posters (third_party/stb)
    NG28FIX1S) player_version=0.9.9 ;;  # security candidate: A built against FFmpeg 5.0 + 3 upstream CVE fixes (build/v7-ng28fix1-sec: only g729_parser.o, vp3.o, nutdec.o differ)
    NG28FIX1B) player_version=0.9.9 ;;  # candidate B: A + NG28-FIX2's adaptive film deadline (3.0 periods, 1.5 under overload: OverloadGuard) for a console measurement only
    NG28FIX1) player_version=0.9.9 ;;  # the player only: NG28 + films' smoothed pictures due on time (a late one replaced by the nearer source picture instead of a stall: the 4K drops), drops told apart after a wait, Home's source selector; 00.99 again: the highest below Lite 1.0.0's 01.00 (NG28's FFmpeg prefix, NG23's libmpv)
    NG27) player_version=0.9.8 ;;      # the player only: NG26-FIX2 + Stremio maturity and V7's own BitTorrent engine (libtorrent 2.0.16: torrent streams over v7t://, torrent downloads), the subtitle font's file fallback (NG26-FIX1's FFmpeg prefix, NG23's libmpv)
    NG26FIX2) player_version=0.9.7 ;;  # the player only: NG26-FIX1 + the subtitle font served to libass from memory, the 50 FPS / 60 FPS targets (Match Screen gone), Validation's current verdict apart from the historical comparisons, 50 FPS and subtitle steps (NG26-FIX1's FFmpeg prefix, NG23's libmpv)
    NG26FIX1) player_version=0.9.6 ;;  # the player only: NG26 unchanged + FFmpeg's HTTPS host check for IP-literal hosts (FFmpeg 57a2e704; NG26-FIX1's FFmpeg prefix, NG23's libmpv)
    NG26) player_version=0.9.5 ;;      # the player only: NG25 + the compact playback info, settings and player menus simplified, the clock, the subtitle preview drawn by libass as playback draws it (subtitle_render), consumer builds without engineering screens (NG23's libmpv, NG20-FIX1's FFmpeg prefix)
    NG24) player_version=0.9.3 ;;      # the player only: NG23 + an exact seek after an audio track change while a network film plays (A/V desync and drops on the console), the subtitle drawing and heap probe (link wraps), font choices no longer reported as missing glyphs (NG23's libmpv, NG20-FIX1's FFmpeg prefix)
    NATIVE5FIX5) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5-FIX4 + NATIVE5's drawing in its own GPU program (NATIVE4's drawing back to its 48 registers), the capture steps' held Selection reset per step, the GPU's busy share and a loop-filter decoding measurement
    NATIVE5FIX6) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5-FIX5 + the drawing first on the GPU (search and restoration wait while pictures send their slices), the last of 3's measurement and the restore-60 A/B with NATIVE5-FIX5's order, SIGPIPE ignored (a write to a closed connection killed the app), the user's retry of hardware decoding from the settings
    UI2A) player_version=0.9.9 ;;          # PRIVATE engineering only: 1.1.1 + the new interface (V7_UI2: src/ui2): page header, side menu, source picker, the interface measurement; the old one can be chosen in Settings > Advanced; engines, libmpv and FFmpeg as 1.1.1
    UI2B) player_version=0.9.9 ;;          # PRIVATE engineering only: UI2A + every other page of the new interface (home, Discover, films, series, details, Live TV, favourites, search, downloads, local media, settings, sources, both players, the opening page); engines, libmpv and FFmpeg as 1.1.1
    UI2C) player_version=0.9.9 ;;          # PRIVATE engineering only: UI2B + soft-edged shapes, one axis for every mark, movements between and inside the pages, the favourites' channel panel, a source's texts read once by the workers, a reconnect that waits for the stream chosen; engines, libmpv and FFmpeg as 1.1.1
    UI2D) player_version=0.9.9 ;;          # PRIVATE engineering only: UI2C + the owner's 17 points (landscape pictures only, the title face, categories and orders beside the posters, the player's panels, patience and the receive buffer)
    UI3A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI2D as the only interface (no old look, no switch), Home's pictures ready at the start and the next pages' fetched at the connection's pace, shutters whole under Motion smoothing
    UI3B) player_version=0.9.9 ;;          # PRIVATE engineering only: UI3A + the shutter rule's cost cut (same vectors), the first live picture restored, pictures not made on purpose told from missed ones, lists that give way to playback, the source list built in parts, the next episode's picture on its card
    UI4A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI3B + eight themes with a page to look around in, the next episode's card beside an upright cover, the next made picture begun while the graphics processor draws (same pictures)
    UI5A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI4A + twelve themes with their own light, Validation on real film scenes with a table of every made picture, Selection up to 1080p30, the internet speed setting
    UI6A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI5A + a film's queue of half a second, twelve themes each with its own scene, title face, frame and mark, their colours changed within them
    UI7A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI6A + a film inside a faster stream found and smoothed, ten themes anew with living light, the stream alone on the connection
    UI8A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI7A + films over HTTP(S) read by the app itself (network/film_stream), a resume at its key picture, less in hand before a fast start, sources asked for once
    UI9A) player_version=0.9.9 ;;          # PRIVATE engineering only: UI8A + long pieces from servers that close after every answer, libcurl on the console's real clock with limits for slow lines, Selection gives way while the queue still holds something
    UI10A) player_version=0.9.9 ;;         # PRIVATE engineering only: UI9A + a video at its own rate keeps its rhythm on the screen (native/steady.h), a film's start is queued, a closing server on a slow line is asked near the reader first
    NATIVE6) player_version=0.9.9 ;;       # PRIVATE engineering only: NATIVE5-FIX6 without the drawing first + restore-60's room and frame pool, nothing above 1080p processed, hardware decoding's three-strike rule, the graphics processor's automatic check by parts, Settings simplified, the Stremio account's watched episodes and safe sync
    NATIVE5FIX4) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5-FIX3 + the film gate (NATIVE4's engine in the grace after a start or a seek; Selection only for a source it keeps up with and a queue with room, early back to NATIVE4, no swinging, no probes), 4K Original by default (setting Motion smoothing for 4K), 4K's give-way on mpv's drops and slow playback for the rest of the video, decoder+vo frame dropping on the native path, the NATIVE4-only / FIX3 A/B steps, the real film in software-4k; NATIVE5's libmpv
    NATIVE5FIX3) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5-FIX2 + the per-pair deadline choice from a tail-aware Selection time budget with timed probes (no lock-in), smoothing that gives way on sources larger than 1080p when even NATIVE4's engine misses, the top navigation's icons and source chip highlighted as its tabs, the web 4K film and Dolby Atmos (JOC) validation steps; NATIVE5's libmpv
    NATIVE5FIX2) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5-FIX1 + the Selection engine's choice memory in the GPU's own memory (Garlic, as NG10's search) with the half pixel planes built once per picture and a landing-cell index for the candidates (select.cl, bit-exact), the processor's sources shared between pairs, one source of picture keys, pressure and step down without the warm-up, a pair handed to NATIVE4 at its deadline, offline capture steps (each made picture waited for), the console report's Selection share and stages, no 400-character cut; NATIVE5's libmpv
    NATIVE5FIX1) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE5 + the Selection engine's GPU work cut (pruned gather and shared loads in select.cl, FINE5 painted 4x2 pixels at a time in paint.cl: both bit-exact), the choice in the first slice's submission with each program timed on the GPU's clock, the CPU analysis split over the helpers, the motion engine stepping down to NATIVE4's under load and back when calm, the motion-real Validation steps; NATIVE5's libmpv
    NATIVE5) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE4 + automatic HDR (no setting) with one colour path (the compositor; the processing gets the decoder's colours reduced to 8 bits only), P3 / DCI primaries, Dolby Vision recognised (demux-native5.patch; nothing decoded), Picture Restoration Off / Auto / Always, the Selection motion engine (GPU choice select.cl), start after the GPU checks, presenter catch-up; libmpv mode NATIVE5
    NATIVE4) player_version=0.9.9 ;;   # PRIVATE engineering only: NATIVE3 + pictures shown by their own thread, the --hevc-v7 FFmpeg, hue-kept tone mapping, bicubic enlarging, automatic HDR10, source ranking by what this path was measured to play
    NATIVE3) player_version=0.9.9 ;;   # PRIVATE engineering only: NEXT4 + V7_NATIVE (src/native: V7's own picture on the graphics processor and the video output instead of SDL's window, Piglet and mpv's OpenGL renderer; own title VNPL00001 in the category "gd", own data folder; 4K drawn as decoded, EXPERIMENTAL HDR10 output off by default; libmpv mode NATIVE)
    NEXT4) player_version=0.9.9 ;;     # PRIVATE engineering only: NEXT3 + NEXT4 (Stremio sources without the 60 cap and account / add-on sync on start, focus, title and by hand; reports never deleted automatically; EXPERIMENTAL true-peak stage at the sound output, off by default)
    NEXT3) player_version=0.9.9 ;;     # PRIVATE engineering only: NEXT2 + NEXT3 (L1 / R1 reach the saved-source chip, the one-order source sheet with the quality selector, Validation A/B steps for play-restore-60 / film / DCI, export wording); never released
    NEXT2) player_version=0.9.9 ;;     # PRIVATE engineering only: NEXT1FIX1 + NEXT2 (L1 / R1 navigation everywhere, the source sheet redesign, the 4K start wait, Validation buffering, platform capabilities, Smart Audio test fixes); never released
    NEXT1FIX1) player_version=0.9.9 ;; # PRIVATE engineering only: NEXT1 + the owner's console findings (navigation, personal source order, episode Download, preloading budget, Smart Audio dub fixes, DCI processor fit); never released
    NEXT1) player_version=0.9.9 ;;     # PRIVATE engineering only: 1.0.0 (NG28FIX1K3) + EXPERIMENTAL Smart Audio Matching (V7_SMART_AUDIO) and its automated Validation (d-pad left; media folder validation-media-audio), SYNC1-FIX1's Local Media resume; 1.0.0's FFmpeg prefix; never released
    *) echo "unknown checkpoint generation: $generation" >&2; exit 2 ;;
esac
# the native path's generations (V7_NATIVE): NATIVE3, NATIVE4, NATIVE5, NATIVE5-FIX1 and NATIVE5-FIX2
native=0
[[ "$generation" == NATIVE[345] || "$generation" == NATIVE5FIX1 || "$generation" == NATIVE5FIX2 || "$generation" == NATIVE5FIX3 || "$generation" == NATIVE5FIX4 || "$generation" == NATIVE5FIX5 || "$generation" == NATIVE5FIX6 || "$generation" == NATIVE6 || "$generation" == UI2A || "$generation" == UI2B || "$generation" == UI2C || "$generation" == UI2D || "$generation" == UI3A || "$generation" == UI4A || "$generation" == UI5A || "$generation" == UI6A || "$generation" == UI7A || "$generation" == UI8A || "$generation" == UI9A || "$generation" == UI10A || "$generation" == UI3B ]] && native=1
out="$(realpath -m "$1")"
ff="$(realpath "$2")"
mkdir "$out"
mpv_args=()
if [[ "$generation" == NG19 || "$generation" == NG19FIX1 || "$generation" == NG20 || "$generation" == NG20FIX1 || "$generation" == NG20FIX2 || "$generation" == NG21 || "$generation" == NG22 || "$generation" == NG23 || "$generation" == NG24 || "$generation" == NG25 || "$generation" == NG26 || "$generation" == NG26FIX1 || "$generation" == NG26FIX2 || "$generation" == NG27 || "$generation" == NG27FIX1 || "$generation" == NG28 || "$generation" == NG28FIX1 || "$generation" == NG28FIX1A || "$generation" == NG28FIX1B || "$generation" == NG28FIX1S || "$generation" == NG28FIX1R || "$generation" == NG28FIX1K || "$generation" == NG28FIX1K2 || "$generation" == NG28FIX1K3 || "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]]; then
    # PacBrew's libmpv with only sub/sd_lavc.c rebuilt (scripts/mpv-ps4/sd_lavc-layers.patch); NG20: and common/msg.c
    # (mpv's own: messages reach the client). Every other member is checked byte for byte against PacBrew's by the script
    mpv_mode=NG19
    [[ "$generation" == NG20 || "$generation" == NG20FIX1 || "$generation" == NG20FIX2 || "$generation" == NG21 ]] && mpv_mode=NG20
    # NG22: and sub/sd_ass.c (scripts/mpv-ps4/sd_ass-v7.patch: reading time for lines with no duration, code pages)
    [[ "$generation" == NG22 ]] && mpv_mode=NG22
    # NG23: and demux/demux.c (scripts/mpv-ps4/demux-v7.patch: subtitle packets keyframes, text tracks kept read)
    [[ "$generation" == NG23 ]] && mpv_mode=NG23
    # NG24: NG23's libmpv unchanged
    [[ "$generation" == NG24 || "$generation" == NG25 || "$generation" == NG26 || "$generation" == NG26FIX1 || "$generation" == NG26FIX2 || "$generation" == NG27 || "$generation" == NG27FIX1 || "$generation" == NG28 || "$generation" == NG28FIX1 || "$generation" == NG28FIX1A || "$generation" == NG28FIX1B || "$generation" == NG28FIX1S || "$generation" == NG28FIX1R || "$generation" == NG28FIX1K || "$generation" == NG28FIX1K2 || "$generation" == NG28FIX1K3 ]] && mpv_mode=NG23
    # NEXT1 (P6 §11.1): NG23's libmpv + Windows-1255 / 1256 / 1257 for embedded text tracks (sd_ass-next1.patch)
    [[ "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]] && mpv_mode=NEXT1
    [[ "$native" == 1 ]] && mpv_mode=NATIVE   # NEXT1's + the v7native render API (vo_libmpv-native.patch)
    [[ "$generation" == NATIVE5 || "$generation" == NATIVE5FIX1 || "$generation" == NATIVE5FIX2 || "$generation" == NATIVE5FIX3 || "$generation" == NATIVE5FIX4 || "$generation" == NATIVE5FIX5 || "$generation" == NATIVE5FIX6 || "$generation" == NATIVE6 || "$generation" == UI2A || "$generation" == UI2B || "$generation" == UI2C || "$generation" == UI2D || "$generation" == UI3A || "$generation" == UI4A || "$generation" == UI5A || "$generation" == UI6A || "$generation" == UI7A || "$generation" == UI8A || "$generation" == UI9A || "$generation" == UI10A || "$generation" == UI3B ]] && mpv_mode=NATIVE5     # NATIVE's + Dolby Vision recognised in demux.c (demux-native5.patch)
    bash "$repo/scripts/mpv-ps4/build-libmpv-v7.sh" "$out/libmpv" "$mpv_mode" > "$out/libmpv.log" 2>&1 || { tail -20 "$out/libmpv.log"; exit 1; }
    mpv_args=(-DPS4IPTV_MPV_LIBRARY="$out/libmpv/libmpv.a")
fi
if [[ "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]]; then
    # EXPERIMENTAL Smart Audio Matching, private engineering package only (patent review pending: REPORT-R1 section 8)
    mpv_args+=(-DV7_SMART_AUDIO=ON)
fi
pkg_name=IV0001-IPTV00002_00-IPTV000020002000.pkg
if [[ "$native" == 1 ]]; then
    mpv_args+=(-DV7_NATIVE=ON)
    pkg_name=IV0001-VNPL00001_00-VNPL000010002000.pkg
fi
export SOURCE_DATE_EPOCH="$(date -u +%s)"
export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
# PkgTool unpacks itself: into its own folder of this build (a stale copy in /var/tmp made packaging fail)
mkdir "$out/dotnet"
export DOTNET_BUNDLE_EXTRACT_BASE_DIR="$out/dotnet"
audit="$repo/tests/v7-ng3-recovery"

python3 -I "$audit/build_inputs.py" "$ff" "$generation" > "$out/build-inputs.json"
printf '%s\n' "$SOURCE_DATE_EPOCH" > "$out/build-epoch.txt"
id="$generation-$(cat "$out/build-epoch.txt" "$out/build-inputs.json" | sha256sum | cut -c1-12)"
printf '%s\n' "$id" > "$out/CHECKPOINT-ID.txt"

"$tc/cmake/bin/cmake" -G Ninja -S "$repo" -B "$out/player" \
    -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DPS4IPTV_HWDEC=ON -DPS4IPTV_HWDEC_VALIDATED=ON -DPS4IPTV_CONSOLE_TEST=ON -DPS4IPTV_TEXT_TEST_AT_START=OFF \
    -DPS4IPTV_CHECKPOINT="$id" -DPS4IPTV_CHECKPOINT_VERSION="$player_version" -DPS4IPTV_FFMPEG_PREFIX="$ff" "${mpv_args[@]}" > "$out/player.log" 2>&1
"$tc/cmake/bin/cmake" --build "$out/player" --parallel "${V7_BUILD_JOBS:-4}" >> "$out/player.log" 2>&1
# 1.0.0 (NG28FIX1R): the security-fixed subtitle libraries are linked, never the sysroot's copies (linker map)
if [[ "$generation" == NG28FIX1R || "$generation" == NG28FIX1K || "$generation" == NG28FIX1K2 || "$generation" == NG28FIX1K3 || "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]]; then
    for lib in libass.a libfreetype.a libfribidi.a; do
        grep -q "toolchain/media-libs-ps4/prefix/lib/$lib(" "$out/player/ps4iptv.map" || { echo "$lib: the patched copy is not linked" >&2; exit 1; }
        ! grep -q "openorbis/usr/lib/$lib(" "$out/player/ps4iptv.map" || { echo "$lib: the sysroot's copy is linked" >&2; exit 1; }
    done
fi
[[ "$generation" =~ ^NG([6-9]|1[0-3]|13FIX[1-3]|14FIX3|15|16|16FIX1|17|17FIX[1234]|18|18FIX[1-5]|19|19FIX1|20|20FIX1|20FIX2|21|22|23|24|25|26|26FIX1|26FIX2|27|27FIX1|28|28FIX1|28FIX1A|28FIX1B|28FIX1S|28FIX1R|28FIX1K|28FIX1K2|28FIX1K3)$ || "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]] || bash "$repo/scripts/build-gpu-lab.sh" "$out/gpu" "$id" > "$out/gpu.log" 2>&1
python3 -I "$audit/build_inputs.py" "$ff" "$generation" > "$out/build-inputs-after.json"
cmp "$out/build-inputs.json" "$out/build-inputs-after.json"

mkdir "$out/packages"
player="$out/packages/V7-PLAYER-$id.pkg"
gpu="$out/packages/V7-GPU-LAB-$id.pkg"
cp "$out/player/$pkg_name" "$player"
python3 -I "$audit/verify_package.py" player "$id" "$out/player" "$player" "$out/verify-player"
if ! [[ "$generation" =~ ^NG([6-9]|1[0-3]|13FIX[1-3]|14FIX3|15|16|16FIX1|17|17FIX[1234]|18|18FIX[1-5]|19|19FIX1|20|20FIX1|20FIX2|21|22|23|24|25|26|26FIX1|26FIX2|27|27FIX1|28|28FIX1|28FIX1A|28FIX1B|28FIX1S|28FIX1R|28FIX1K|28FIX1K2|28FIX1K3)$ || "$generation" == NEXT1 || "$generation" == NEXT1FIX1 || "$generation" == NEXT2 || "$generation" == NEXT3 || "$generation" == NEXT4 || "$native" == 1 ]]; then
    cp "$out/gpu/IV0001-VGPU00001_00-VGPU000010100000.pkg" "$gpu"
    python3 -I "$audit/verify_package.py" gpu "$id" "$out/gpu" "$gpu" "$out/verify-gpu"
fi
(cd "$out/packages" && sha256sum ./*.pkg > SHA256SUMS.txt)
printf 'Verified checkpoint %s in %s/packages\n' "$id" "$out"
