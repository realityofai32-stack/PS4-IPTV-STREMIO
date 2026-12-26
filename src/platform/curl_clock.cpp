// libcurl's own clock (its lib/timeval.c), with the console's real time.
//
// PacBrew's libcurl.a was built with musl's headers, where CLOCK_MONOTONIC is 1. The PS4's kernel is FreeBSD's: there 1
// is CLOCK_VIRTUAL, the processor time of the whole app (clock.cpp tells the same story for std::chrono). So every
// limit libcurl keeps (connecting, a whole request, "nothing came for so long", trying the next address) ran at the
// speed of the app's work: about a fifth of real time in the menus (the console's log: 1.9-2.9 s in the first 10 s),
// but several times real time while a film was decoded and smoothed. On a slow line a connection was then given up before
// the system had even repeated a lost first packet, and add-ons "timed out" while a film played (UI8A's console logs).
//
// These three functions are all of libcurl's timeval.o. The linker takes them from here and leaves that file in the
// archive; were it ever taken as well, the link would fail (defined twice), so it cannot go wrong unseen.
#if defined(__PS4__) || defined(V7_CURL_CLOCK)

#include <cstdint>
#include <ctime>

#include "clock.h"

extern "C" {

// as libcurl 7.80.0 declares it (lib/timeval.h); timediff_t is curl_off_t, 64 bits
struct curltime {
    time_t tv_sec;
    int tv_usec;
};

struct curltime Curl_now(void) {
    // never 0: libcurl takes that for "not set"
    const auto us = (int64_t) (clockx::monotonic() * 1e6) + 1000 * INT64_C(1000000);
    struct curltime t;
    t.tv_sec = (time_t) (us / 1000000);
    t.tv_usec = (int) (us % 1000000);
    return t;
}

int64_t Curl_timediff_us(struct curltime newer, struct curltime older) {
    const int64_t s = (int64_t) newer.tv_sec - older.tv_sec;
    if (s >= INT64_MAX / 1000000) {
        return INT64_MAX;
    }
    if (s <= INT64_MIN / 1000000) {
        return INT64_MIN;
    }
    return s * 1000000 + newer.tv_usec - older.tv_usec;
}

int64_t Curl_timediff(struct curltime newer, struct curltime older) {
    const int64_t s = (int64_t) newer.tv_sec - older.tv_sec;
    if (s >= INT64_MAX / 1000) {
        return INT64_MAX;
    }
    if (s <= INT64_MIN / 1000) {
        return INT64_MIN;
    }
    return s * 1000 + (newer.tv_usec - older.tv_usec) / 1000;
}

}

#endif
