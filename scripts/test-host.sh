#!/usr/bin/env bash
# Builds and runs the host-side unit tests natively on Linux with g++ (-Wall -Wextra -Werror): the
# Linux counterpart of scripts/run-host-tests.ps1 (MSVC /W4 /WX). Same sources, same test binaries:
#   - app_tests:    production app (core, Xtream, M3U, Stalker, storage, input, keyboard, images, playback, HTTPS,
#                   local media, downloads, i18n, ...)
#   - host_tests:   playback test app (redaction, test_streams.txt parsing)
#   - config_check: playback test app config checker
# Usage: scripts/test-host.sh [--no-run]   (HOST_TEST_JOBS=n: at most n compilers at a time, default: all cores)
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# HOST_TEST_VARIANT / HOST_TEST_FLAGS: a separate build with extra flags (scripts/test-host-sanitize.sh)
out="${V7_TEST_OUT:-$repo/build/host-tests-linux${HOST_TEST_VARIANT:+-$HOST_TEST_VARIANT}}"
mkdir -p "$out"

cxx="${CXX:-g++}"
# -O2: the performance tests (search index, sorting, parsing at real catalog scale) measure optimized code
flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers -pthread
       # stb_image.h / stb_image_write.h: the copies the PS4 build compiles into libcross2d (1.0.0: stb_image.h from
       # third_party/stb, found before libcross2d's own)
       -I "$repo/third_party/stb" -I "$repo/external/pplay-reference/libcross2d/include"
       # NG28: libwebp's decoder (third_party/libwebp, BSD-3-Clause)
       -I "$repo/third_party/libwebp")
# the experimental Smart Audio Matching code paths (CMake V7_SMART_AUDIO, OFF in every package but the private
# engineering one) are compiled and checked here: the host tests cover the superset
flags+=(-DV7_SMART_AUDIO=1)
# next cycle §8: mpv's client.h (the PS4 sysroot's, pure C declarations) for the readers of mpv's nodes
# (player/buffer_state.cpp): only its mpv/ folder, never the sysroot's libc headers
mkdir -p "$out/mpv-include"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/mpv" "$out/mpv-include/mpv"
flags+=(-I "$out/mpv-include")
# NATIVE6: zlib, as the PS4 build links it (CMake: z) - the Stremio account's watched episodes (iptv/stremio_watched.cpp)
# and the Matroska subtitle scan's zlib path: the zlib.h / zconf.h of the same sysroot, the system's libz.so.1
mkdir -p "$out/zlib-include"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/zlib.h" "$out/zlib-include/zlib.h"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/zconf.h" "$out/zlib-include/zconf.h"
flags+=(-I "$out/zlib-include")
libz="$(ls /usr/lib/x86_64-linux-gnu/libz.so.1 /usr/lib64/libz.so.1 /usr/lib/libz.so.1 2>/dev/null | head -1 || true)"
[[ -n "$libz" ]] || { echo "libz.so.1 not found (zlib is needed by the host tests)" >&2; exit 1; }
# shellcheck disable=SC2206
flags+=(${HOST_TEST_FLAGS:-})

build() {
    local name="$1"; shift
    local obj="$out/obj-$name"
    mkdir -p "$obj"
    local objs=() pids=() src o
    # compile in parallel, one object per source (incremental: unchanged sources are not rebuilt)
    for src in "$@"; do
        o="$obj/$(echo "${src#$repo/}" | tr '/' '_').o"
        objs+=("$o")
        if [[ ! -f "$o" || "$src" -nt "$o" || -n "$(find "$repo/src" "$repo/tests" -name '*.h' -newer "$o" -print -quit)" ]]; then
            local extra=()
            # third-party stb_image (MSVC: #pragma warning(push, 0) in stb_impl.cpp)
            # shellcheck disable=SC2206
            [[ "$src" == */stb_impl.cpp ]] && extra=(-w ${HOST_TEST_STB_FLAGS:-})
            if [[ "$src" == *.c ]]; then
                # NG28: third-party C (libwebp's decoder), compiled as upstream builds it (warnings off, as stb's)
                # shellcheck disable=SC2086
                "${CC:-gcc}" -std=c11 -O2 -w -pthread -DWEBP_USE_THREAD -I "$repo/third_party/libwebp" \
                    ${HOST_TEST_FLAGS:-} -c "$src" -o "$o" &
            else
                "$cxx" "${flags[@]}" "${extra[@]}" -I "$repo/src" -c "$src" -o "$o" &
            fi
            pids+=($!)
            if (( ${#pids[@]} >= ${HOST_TEST_JOBS:-$(nproc)} )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
        fi
    done
    local failed=0
    for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
    (( failed == 0 )) || { echo "$name: compile failed" >&2; exit 1; }
    "$cxx" "${flags[@]}" -o "$out/$name" "${objs[@]}" "$libz"
}

s="$repo/src"
h="$repo/tests/host"
build app_tests \
    "$h/test_main.cpp" "$h/test_core.cpp" "$h/test_iptv.cpp" "$h/test_storage.cpp" "$h/test_jobs.cpp" \
    "$h/test_live.cpp" "$h/test_text.cpp" "$h/test_input.cpp" "$h/test_images.cpp" "$h/test_playback.cpp" \
    "$h/test_vod.cpp" "$h/test_tracks.cpp" "$h/test_search.cpp" "$h/test_progress.cpp" "$h/test_catalog.cpp" \
    "$h/test_downloads.cpp" "$h/test_i18n.cpp" "$h/test_display.cpp" "$h/test_m3u.cpp" "$h/test_theme.cpp" \
    "$h/test_layout.cpp" "$h/test_image_fit.cpp" "$h/test_clock.cpp" "$h/test_autonext.cpp" \
    "$h/test_https.cpp" "$h/test_keyboard.cpp" "$h/test_stalker.cpp" "$h/test_localmedia.cpp" \
    "$h/test_subtitles.cpp" "$h/test_http_policy.cpp" "$h/test_hints.cpp" "$h/test_continue.cpp" "$h/test_playback_progress.cpp" \
    "$h/test_ux_pass.cpp" "$h/test_ahead.cpp" "$h/test_favorite_titles.cpp" "$h/test_link_desk.cpp" "$h/test_grid_binding.cpp" "$h/test_home_rails.cpp" \
    "$h/test_enhance.cpp" "$h/test_session.cpp" "$h/test_repeats.cpp" "$h/test_console_journal.cpp" "$h/test_request_failure.cpp" "$h/test_startup.cpp" "$h/test_epg.cpp" "$h/test_live_nav.cpp" "$h/test_xmltv.cpp" "$h/test_user_playlists.cpp" "$h/test_mediabrowser.cpp" "$h/test_stremio.cpp" "$h/test_user_groups.cpp" "$h/test_brand.cpp" "$h/test_data_recovery.cpp" "$h/test_data_v100.cpp" "$h/test_native.cpp" "$s/native/first_start.cpp" "$h/test_privacy.cpp" "$h/test_external_subtitles.cpp" "$h/test_mkv_subscan.cpp" "$h/test_subtitle_check.cpp" "$h/test_edition.cpp" "$h/test_subtitle_layers.cpp" "$h/test_stream_quality.cpp" "$h/test_addons.cpp" "$h/test_hwdec.cpp" "$h/test_discovery.cpp" "$h/test_sources.cpp" "$h/test_validation_report.cpp" "$h/test_diag_retention.cpp" "$h/test_crash_guard.cpp" "$h/test_report_store.cpp" "$h/test_capture.cpp" "$h/test_colour_plan.cpp" "$h/test_colour_map.cpp" "$h/test_mpv_messages.cpp" "$h/test_ng21.cpp" "$h/test_torrent.cpp" "$h/test_ng27.cpp" "$h/test_stremio_account.cpp" "$h/test_stremio_catalog_order.cpp" "$h/test_stremio_watched.cpp" "$h/test_ng28fix1.cpp" "$h/test_gpu_gate.cpp" "$h/test_system_ui.cpp" "$h/test_adult_categories.cpp" "$h/test_source_filter.cpp" "$h/test_buffering.cpp" "$h/test_smb.cpp" "$h/test_startup_report.cpp" "$h/test_audio_walk.cpp" "$h/test_tp_limiter.cpp" "$h/test_next4.cpp" "$h/test_audio_lifecycle.cpp" "$h/test_tp_output.cpp" "$h/test_ui2.cpp" "$h/test_ground.cpp" "$h/test_tones.cpp" "$s/ui2/ground.cpp" "$h/test_connection.cpp" "$h/test_film_table.cpp" "$h/test_film_stream.cpp" "$s/network/film_layout.cpp" "$s/player/bench/film_table.cpp" \
    "$h/stb_impl.cpp" \
    "$s/core/utf8.cpp" "$s/core/json.cpp" "$s/core/url.cpp" "$s/iptv/xtream.cpp" "$s/iptv/catalog.cpp" \
    "$s/iptv/m3u.cpp" \
    "$s/iptv/search_index.cpp" "$s/app/vod_progress.cpp" "$s/app/playback_progress.cpp" "$s/app/series_plan.cpp" \
    "$s/storage/library_store.cpp" "$s/storage/catalog_cache.cpp" \
    "$s/platform/fs.cpp" "$s/platform/redact.cpp" "$s/platform/log.cpp" "$s/network/jobs.cpp" \
    "$s/storage/profile_store.cpp" "$s/storage/smb_store.cpp" "$s/smb/smb_share.cpp" "$s/storage/settings_store.cpp" "$s/ui/keyboard_model.cpp" \
    "$s/platform/input_logic.cpp" "$s/ui/scroll_math.cpp" "$s/ui/image_fit.cpp" "$s/platform/clock.cpp" \
    "$s/player/stability.cpp" "$s/player/buffer_state.cpp" "$s/player/buffer_policy.cpp" \
    "$s/images/image_key.cpp" "$s/images/disk_cache.cpp" "$s/images/image_decode.cpp" \
    "$s/images/image_scheduler.cpp" "$s/images/image_pipeline.cpp" "$s/core/format.cpp" \
    "$s/player/tracks.cpp" "$s/player/audio_fx.cpp" "$s/player/subtitle_style.cpp" "$s/player/display.cpp" "$s/i18n/i18n.cpp" "$s/i18n/strings_en.cpp" \
    "$s/i18n/strings_tr.cpp" "$s/i18n/strings_es.cpp" "$s/i18n/strings_fr.cpp" "$s/i18n/strings_de.cpp" "$s/i18n/strings_pt.cpp" "$s/i18n/strings_ru.cpp" "$s/downloads/download_model.cpp" "$s/downloads/season_plan.cpp" "$s/downloads/selection.cpp" "$s/downloads/part_file.cpp" \
    "$s/downloads/download_manager.cpp" "$s/app/offline.cpp" "$s/app/auto_next.cpp" \
    "$s/player/protocols.cpp" "$s/platform/keyboard_logic.cpp" "$s/core/hash.cpp" "$s/iptv/stalker.cpp" \
    "$s/media/local_media.cpp" "$s/player/subtitle_font.cpp" "$s/player/subtitle_font_cache.cpp" "$s/player/mpv_log_filter.cpp" "$s/network/http_policy.cpp" \
    "$s/platform/input_actions.cpp" "$s/app/source_info.cpp" "$s/ui2/source_line.cpp" "$s/ui2/raster.cpp" "$s/ui2/receive_buffer.cpp" "$s/app/source_filter.cpp" "$s/app/source_switch.cpp" "$s/ui/choice_model.cpp" "$s/app/home_cards.cpp" \
    "$s/platform/startup_state.cpp" "$s/platform/system_info.cpp" "$s/platform/platform_caps.cpp" "$s/iptv/epg.cpp" "$s/app/live_nav.cpp" \
    "$s/iptv/xmltv.cpp" "$s/media/user_playlists.cpp" "$s/iptv/mediabrowser.cpp" "$s/iptv/stremio.cpp" "$s/iptv/stream_facts.cpp" "$s/app/user_groups.cpp" "$s/ui/brand_art.cpp" \
    "$s/player/subtitle_text.cpp" "$s/player/subtitle_files.cpp" "$s/player/external_subtitles.cpp" "$s/media/mkv_subscan.cpp" "$s/player/subtitle_check.cpp" "$s/app/edition.cpp" "$s/player/subtitle_layers.cpp" "$s/iptv/stream_quality.cpp" \
    "$s/torrent/magnet.cpp" "$s/torrent/file_pick.cpp" "$s/torrent/stream_plan.cpp" "$s/torrent/cache.cpp" \
    "$s/iptv/stremio_api.cpp" "$s/iptv/stremio_watched.cpp" "$s/app/stremio_hub.cpp" "$s/iptv/stremio_catalog_order.cpp" "$s/ui/qr_code.cpp" "$repo/third_party/qrcodegen/qrcodegen.cpp" \
    "$s/iptv/archive_org.cpp" "$s/iptv/episode_query.cpp" "$s/app/stream_choice.cpp" "$s/app/stremio_sync_policy.cpp" "$s/platform/audio_probe.cpp" "$s/player/tp_output.cpp" "$s/app/language_evidence.cpp" "$s/storage/stream_prefs.cpp" \
    "$s/player/enhance/image.cpp" "$s/player/enhance/restoration.cpp" "$s/player/enhance/motion.cpp" "$s/player/enhance/selection.cpp" "$s/player/enhance/pipeline.cpp" "$s/player/enhance/session.cpp" "$s/player/enhance/repeats.cpp" "$s/player/enhance/capture.cpp" "$s/player/enhance/task_pool.cpp" "$s/platform/thread_tuning.cpp" "$s/platform/thread_id.cpp" "$s/platform/termination.cpp" "$s/platform/diag_retention.cpp" "$s/app/crash_guard.cpp" \
    "$s/app/discovery.cpp" "$s/player/hwdec/hwdec_core.cpp" "$s/player/hwdec/depth.cpp" "$s/app/console_test.cpp" "$s/app/validation_report.cpp" "$s/app/startup_report.cpp" "$s/app/report_store.cpp" "$s/platform/durable_file.cpp" "$s/player/hwdec/broker.cpp" "$s/player/hwdec/ffmpeg_bridge.cpp" \
    "$s/player/colour/colour_gpu.cpp" "$s/player/colour/colour_bridge.cpp" "$s/player/gpu/device_ps4.cpp" "$s/player/gpu/gpu_gate.cpp" \
    "$repo"/third_party/libwebp/src/*/*.c

t="$repo/tests/playback-test"
build host_tests "$t/host-tests/host_tests.cpp" "$t/src/redact.cpp" "$t/src/stream_config.cpp"
build config_check "$t/host-tests/config_check.cpp" "$t/src/redact.cpp" "$t/src/stream_config.cpp"
# Smart Audio Matching core (src/sync, portable, no app dependency): its own binary. 1.1.0: private until its patent
# review (.gitignore): the published source has no src/sync, and the release packages never compile it
sync_core=0
if [[ -f "$s/sync/audio_match.cpp" && -f "$h/test_sync.cpp" ]]; then
    sync_core=1
    build sync_tests "$h/test_main.cpp" "$h/test_sync.cpp" "$h/test_sync_validation.cpp" "$s/sync/fft.cpp" "$s/sync/resample.cpp" \
        "$s/sync/audio_features.cpp" "$s/sync/audio_align.cpp" "$s/sync/audio_claims.cpp" "$s/sync/route_plan.cpp" \
        "$s/sync/sync_cache.cpp" "$s/sync/audio_match.cpp" "$s/sync/audio_probe.cpp" "$s/sync/validation.cpp"
fi

[[ "${1:-}" == "--no-run" ]] && exit 0

samples="$repo/build/xtream-samples"   # optional, from scripts/fetch-xtream-samples.py
if [[ -d "$samples" ]]; then export PS4IPTV_SAMPLES="$samples"; else unset PS4IPTV_SAMPLES; fi
icons="$repo/build/icon-samples"       # optional: real provider logos (never committed)
if [[ -d "$icons" ]]; then export PS4IPTV_ICON_SAMPLES="$icons"; else unset PS4IPTV_ICON_SAMPLES; fi
export PS4IPTV_SOURCE_DIR="$s"         # localization checks scan the sources
export PS4IPTV_TEST_TMP="$out/tmp"
mkdir -p "$PS4IPTV_TEST_TMP"

rc=0
"$out/app_tests" || rc=1
"$out/host_tests" || rc=1
if (( sync_core )); then "$out/sync_tests" || rc=1; fi
if (( rc != 0 )); then echo "host tests failed" >&2; fi
# the tests' scratch (hundreds of MB): kept after a failure for inspection, otherwise removed (docs/STORAGE-POLICY.md
# §8); PS4IPTV_KEEP_TEST_TMP=1 keeps it
if (( rc == 0 )) && [[ "${PS4IPTV_KEEP_TEST_TMP:-0}" != 1 && "$PS4IPTV_TEST_TMP" == "$out/tmp" ]]; then
    rm -rf -- "$PS4IPTV_TEST_TMP"
fi
exit $rc
