#!/usr/bin/env bash
# 1.0.1: the console check (src/player/gpu/console_check.*) with NG6's simulated graphics processor (drawing, restoration)
# and NG9's (drawing, motion search): ASan + UBSan, plain. (Development branch: its source lists, NATIVE5 Selection.)
# Nothing here is a result of any PS4's graphics processor.   check_console_check.sh <output folder>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="${1:?output folder}"; mkdir -p "$out"
FLAGS="-std=c++17 -g -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-function -Itests/gpu-lab -pthread"
SOURCES="src/player/enhance/motion.cpp src/player/enhance/selection.cpp src/player/enhance/image.cpp src/platform/clock.cpp src/i18n/i18n.cpp
    src/i18n/strings_en.cpp src/i18n/strings_tr.cpp src/i18n/strings_es.cpp src/i18n/strings_fr.cpp
    src/i18n/strings_de.cpp src/i18n/strings_pt.cpp src/i18n/strings_ru.cpp src/core/utf8.cpp src/core/format.cpp src/platform/log.cpp
    src/platform/redact.cpp src/platform/fs.cpp src/platform/thread_tuning.cpp src/platform/thread_id.cpp
    src/platform/termination.cpp"
PAINTER="src/player/gpu/painter.cpp src/player/gpu/painter_motion.cpp src/player/gpu/painter_restore.cpp
    src/player/gpu/painter_select.cpp src/player/gpu/motion_plan.cpp src/player/gpu/frame_pool.cpp src/player/enhance/pipeline.cpp
    src/player/enhance/restoration.cpp src/player/enhance/task_pool.cpp src/player/bench/gpu_bench.cpp
    src/player/enhance/session.cpp src/player/enhance/repeats.cpp src/player/enhance/capture.cpp src/core/hash.cpp
    src/player/gpu/warm_up.cpp src/player/gpu/console_check.cpp src/player/gpu/gpu_gate.cpp"
CL='-DHOST_CL_FILE="../../src/player/gpu/paint.cl"'
ASAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
g++ $FLAGS $ASAN "$CL" tests/v7-hotfix-101/test_console_check.cpp $PAINTER $SOURCES -o "$out/test_console_check"
"$out/test_console_check"
g++ $FLAGS "$CL" tests/v7-hotfix-101/test_console_check.cpp $PAINTER $SOURCES -o "$out/test_console_check_plain"
"$out/test_console_check_plain"
g++ $FLAGS $ASAN "$CL" tests/v7-hotfix-101/test_console_check_motion.cpp $PAINTER $SOURCES -o "$out/test_console_check_motion"
"$out/test_console_check_motion"
g++ $FLAGS "$CL" tests/v7-hotfix-101/test_console_check_motion.cpp $PAINTER $SOURCES -o "$out/test_console_check_motion_plain"
"$out/test_console_check_motion_plain"
