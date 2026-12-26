// open_bench through the app's own film reader (network/film_stream.h)
#include <curl/curl.h>
#include <mpv/client.h>
#include "network/film_bridge.h"
#include "network/film_stream.h"

static std::shared_ptr<filmstream::Film> benchFilm;

static std::string benchStream(mpv_handle *m, const std::string &url, const std::string &ca, bool resumes) {
    curl_global_init(CURL_GLOBAL_ALL);
    filmstream::Ask a;
    a.url = url;
    a.userAgent = "V7-test";
    a.caBundle = ca;
    a.resumes = resumes;
    if (getenv("BENCH_CONNECTIONS")) {
        a.connections = atoi(getenv("BENCH_CONNECTIONS"));
    }
    filmstream::bridge::install(m);
    benchFilm = filmstream::Film::start(a);
    return filmstream::bridge::address(benchFilm);
}

static void benchStreamEnd() {
    benchFilm->close();
    filmstream::waitForAll(3);
    const auto f = benchFilm->figures();
    printf("    %s\n", f.line().c_str());
}
