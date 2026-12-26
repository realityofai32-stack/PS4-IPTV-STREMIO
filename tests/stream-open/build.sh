#!/usr/bin/env bash
# Builds open_bench with the console's mpv 0.34.1 core (tests/v7-ng3/check_mpv.sh's host build) over the console's
# network stack (tests/https/build-host-tls-stack.sh: FFmpeg 5.0 + Mbed TLS 2.16.6).
# open_bench: FFmpeg opens the address (V7 until UI7A); open_bench_v7: V7's own reader (network/film_stream.h) over
# curl 7.80.0 + Mbed TLS 2.16.6, the console's versions.
#   build.sh <out dir>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
base="${V7_MPV_NET:-$repo/build/v7-next-work/mpv-net}"
out="$1"
mkdir -p "$out"
"$repo/tests/https/build-host-tls-stack.sh" > /dev/null
t="$repo/build/host-tls"
m="$repo/build/media-it/mpv-0.34.1"
ass="$repo/build/host-ass"
lib() { echo "$t/ffmpeg/lib/lib$1.a"; }
libs=(-Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)"
      -Wl,--end-group "$t/mbedtls/lib/libmbedtls.a" "$t/mbedtls/lib/libmbedx509.a" "$t/mbedtls/lib/libmbedcrypto.a"
      "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl)
g++ -std=c++17 -O1 -g -Wall -Wextra -pthread -I"$m" -o "$out/open_bench" "$repo/tests/stream-open/open_bench.cpp" \
    "$base"/obj/*.o "${libs[@]}"
curl="$repo/build/host-tls/curl"
if [[ ! -f "$curl/lib/libcurl.a" ]]; then
    a="$repo/toolchain/downloads/curl-7.80.0.tar.xz"
    [[ -f "$a" ]] || curl -fsSL -o "$a" https://curl.se/download/curl-7.80.0.tar.xz
    echo "a132bd93188b938771135ac7c1f3ac1d3ce507c1fcbef8c471397639214ae2ab  $a" | sha256sum -c --quiet -
    tar xJf "$a" -C "$t/src"
    (cd "$t/src/curl-7.80.0" && CPPFLAGS="-I$t/mbedtls/include" LDFLAGS="-L$t/mbedtls/lib" CFLAGS="-O2 -g -w" ./configure \
        --prefix="$curl" --disable-shared --enable-static --with-mbedtls="$t/mbedtls" --without-ca-bundle --without-ca-path \
        --without-zlib --without-brotli --without-zstd --without-libpsl --without-libidn2 --without-nghttp2 --disable-ldap \
        --disable-manual --without-librtmp --without-libssh2 > "$t/curl-configure.log" 2>&1 \
        && make -j4 -C lib > "$t/curl-make.log" 2>&1 && make -C lib install > /dev/null 2>&1 \
        && make -C include install > /dev/null 2>&1) || { tail -20 "$t/curl-configure.log" "$t/curl-make.log"; exit 1; }
fi
mkdir -p "$out/inc"
ln -sfn "$m/libmpv" "$out/inc/mpv"
s="$repo/src"
v7=("$s/network/film_stream.cpp" "$s/network/film_bridge.cpp" "$s/network/film_layout.cpp" "$s/platform/log.cpp"
    "$s/platform/clock.cpp" "$s/platform/redact.cpp" "$s/platform/fs.cpp" "$s"/i18n/i18n.cpp "$s"/i18n/strings_??.cpp)
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -DV7_STREAM -I"$m" -I"$s" -I"$out/inc" -I"$curl/include" -o "$out/open_bench_v7" \
    "$repo/tests/stream-open/open_bench.cpp" "${v7[@]}" "$base"/obj/*.o "$curl/lib/libcurl.a" "${libs[@]}"
echo "$out/open_bench $out/open_bench_v7"
