// How long the console's mpv 0.34.1 + FFmpeg 5.0 + Mbed TLS 2.16.6 (host builds) take from "open" to a playing film, on
// far_host.py's long way. No picture is drawn (vo / ao null).
//   open_bench <url> <label> [start=<s>] [run=<s>] [ca=<file>] [mpv option=value ...]
// One line: seconds to the tracks (preload hook), to FILE_LOADED, to the first picture (playback-restart), to playing
// (the position moves), what the film stands at then, and the waits for data in the rest of the run.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "libmpv/client.h"
#ifdef V7_STREAM
#include "open_bench_stream.h"
#endif

int main(int argc, char **argv) {
    if (argc < 3) {
        return 2;
    }
    std::map<std::string, std::string> opts = {
        {"cache", "yes"}, {"cache-secs", "30"}, {"demuxer-max-bytes", "96MiB"}, {"demuxer-max-back-bytes", "18MiB"},
        {"cache-pause", "yes"}, {"cache-pause-initial", "yes"}, {"cache-pause-wait", "3"}, {"network-timeout", "15"},
        {"stream-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_on_network_error=1,reconnect_delay_max=4"},
        {"vd-queue-enable", "yes"}, {"vd-queue-max-samples", "12"}, {"vd-queue-max-bytes", "320MiB"},
        {"vd-queue-max-secs", "0.6"}, {"vd-lavc-threads", "4"}, {"hwdec", "no"}, {"vo", "null"}, {"ao", "null"},
        {"video-sync", "audio"}, {"terminal", "no"}, {"user-agent", "V7-test"}, {"tls-verify", "yes"}};
    double run = 20;
    std::string start, url = argv[1];
    for (int i = 3; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        const std::string k(argv[i], eq - argv[i]), v = eq + 1;
        if (k == "run") {
            run = atof(v.c_str());
        } else if (k == "start") {
            opts["start"] = v;
        } else if (k == "ca") {
            opts["tls-ca-file"] = v;
        } else {
            opts[k] = v;
        }
    }
    mpv_handle *m = mpv_create();
    for (const auto &o: opts) {
        if (mpv_set_option_string(m, o.first.c_str(), o.second.c_str()) < 0) {
            fprintf(stderr, "option refused: %s=%s\n", o.first.c_str(), o.second.c_str());
            return 1;
        }
    }
    if (mpv_initialize(m) < 0) {
        return 1;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (getenv("BENCH_LOG")) {
        mpv_request_log_messages(m, getenv("BENCH_LOG"));
    }
#ifdef V7_STREAM
    url = benchStream(m, url, opts["tls-ca-file"], opts.count("start") > 0);
#endif
    mpv_hook_add(m, 1, "on_preloaded", 0);
    auto since = [&t0]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    const char *cmd[] = {"loadfile", url.c_str(), nullptr};
    mpv_command(m, cmd);
    double tracks = -1, loaded = -1, first = -1, playing = -1, at0 = -1, waitAt = -1, waited = 0;
    int waits = 0;
    const char *end = "";
    while (since() < 60 && (playing < 0 || since() - playing < run)) {
        mpv_event *e = mpv_wait_event(m, 0.02);
        if (e->event_id == MPV_EVENT_HOOK) {
            tracks = since();
            mpv_hook_continue(m, ((mpv_event_hook *) e->data)->id);
        } else if (e->event_id == MPV_EVENT_FILE_LOADED) {
            loaded = since();
        } else if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && first < 0) {
            first = since();
            mpv_get_property(m, "time-pos", MPV_FORMAT_DOUBLE, &at0);
        } else if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto *l = (mpv_event_log_message *) e->data;
            fprintf(stderr, "%7.3f %s %s", since(), l->prefix, l->text);
        } else if (e->event_id == MPV_EVENT_END_FILE) {
            end = " ENDED";
            break;
        }
        int paused = 0;
        double pos = -1;
        mpv_get_property(m, "paused-for-cache", MPV_FORMAT_FLAG, &paused);
        if (first >= 0 && playing < 0 && !paused && mpv_get_property(m, "time-pos", MPV_FORMAT_DOUBLE, &pos) >= 0
            && pos > at0 + 0.02) {
            playing = since();
        }
        if (playing >= 0 && paused && waitAt < 0) {
            waitAt = since();
            waits++;
        } else if (!paused && waitAt >= 0) {
            waited += since() - waitAt;
            waitAt = -1;
        }
    }
    if (waitAt >= 0) {
        waited += since() - waitAt;
    }
    double ahead = 0;
    mpv_get_property(m, "demuxer-cache-duration", MPV_FORMAT_DOUBLE, &ahead);
    printf("%-34s tracks %5.2f  loaded %5.2f  first %5.2f  playing %5.2f s  from %6.2f  waits %d (%.1f s)  ahead %.1f s%s\n",
           argv[2], tracks, loaded, first, playing, at0, waits, waited, ahead, end);
    mpv_terminate_destroy(m);
#ifdef V7_STREAM
    benchStreamEnd();
#endif
    return playing < 0;
}
