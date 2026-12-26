#!/usr/bin/env bash
# The app's film reader (src/network/film_stream.cpp) against a misbehaving local server, with the console's libcurl
# 7.80.0 + Mbed TLS (build/host-tls, made by build.sh): plain, ASan + UBSan and TSan side by side. libcurl runs on the app's clock
# as on the console (platform/curl_clock.cpp; the linker says so if it did not).
#   run-film-tests.sh <out dir>
set -euo pipefail
export LC_ALL=C
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
out="$(mkdir -p "${1:?out dir}" && cd "$1" && pwd)"
t="$repo/build/host-tls"; s="$repo/src"
[[ -f "$t/curl/lib/libcurl.a" ]] || { echo "run build.sh first" >&2; exit 1; }
src=("$here/film_it.cpp" "$s/platform/curl_clock.cpp" "$s/network/film_stream.cpp" "$s/network/film_layout.cpp" "$s/platform/log.cpp"
     "$s/platform/clock.cpp" "$s/platform/redact.cpp" "$s/platform/fs.cpp" "$s"/i18n/i18n.cpp "$s"/i18n/strings_??.cpp)
f=(-std=c++17 -DV7_CURL_CLOCK -O1 -g -Wall -Wextra -Werror -pthread -I"$s" -I"$t/curl/include")
l=("$t/curl/lib/libcurl.a" -L"$t/mbedtls/lib" -lmbedtls -lmbedx509 -lmbedcrypto)
g++ "${f[@]}" -o "$out/film_it" "${src[@]}" "${l[@]}" & a=$!
g++ "${f[@]}" -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$out/film_it_asan" "${src[@]}" "${l[@]}" & b=$!
g++ "${f[@]}" -fsanitize=thread -o "$out/film_it_tsan" "${src[@]}" "${l[@]}" & c=$!
wait $a; wait $b; wait $c
rc=0; pids=()
for k in film_it film_it_asan film_it_tsan; do
    (
        rm -f "$out/$k.port"
        python3 -I "$here/film_server.py" "$out/$k.port" 2> "$out/$k.server" & srv=$!
        for _ in $(seq 50); do [[ -s "$out/$k.port" ]] && break; sleep 0.1; done
        r=0; timeout 100 setarch -R "$out/$k" "http://127.0.0.1:$(cat "$out/$k.port")" > "$out/$k.txt" 2>&1 || r=$?
        kill $srv; exit $r
    ) & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p" || rc=1; done
for k in film_it film_it_asan film_it_tsan; do echo "== $k"; /usr/bin/grep -v " I/net\|\[net\]" "$out/$k.txt" | tail -40; done
exit $rc
