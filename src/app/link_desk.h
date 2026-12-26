// Where a download gets its address when the source is an add-on's direct link (host-testable).
//
// An add-on's link can carry a key and expires, so it is never written to the disk: the download remembers which stream
// was picked (hashes of what the add-on says about it), and asks for its address when a transfer starts. The address of
// the stream just picked is used for the first transfer. Later ones (after a pause, a playback, a restart of the app, a
// link that was refused) ask the add-ons again: the worker thread waits here, the main thread asks.
#ifndef PS4IPTV_APP_LINK_DESK_H
#define PS4IPTV_APP_LINK_DESK_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "../downloads/download_manager.h"
#include "../platform/clock.h"
#include "source_types.h"
#include "stream_choice.h"

namespace linkdesk {

    inline std::string hashOf(const std::string &text) {     // FNV-1a 64
        uint64_t h = 14695981039346656037ULL;
        for (const char c: text) {
            h = (h ^ (unsigned char) c) * 1099511628211ULL;
        }
        char out[20];
        snprintf(out, sizeof(out), "%016llx", (unsigned long long) h);
        return out;
    }

    // the stream as the download remembers it: "<everything it says>:<its file>", hashes. A list says the same of a
    // stream each time but for what moves (seeders, a cache mark), so the file (its add-on, name and size) counts too
    inline std::string markOf(const sources::StreamOption &o) {
        const std::string all = hashOf(streamchoice::pickKey(o));
        return all + ":" + (o.filename.empty() ? "" : hashOf(o.addonId + "\x1F" + o.filename + "\x1F" + std::to_string(o.videoSize)));
    }

    // 2 the very stream, 1 the same file, 0 another one
    inline int match(const std::string &mark, const sources::StreamOption &o) {
        const std::string other = markOf(o);
        const size_t a = mark.find(':'), b = other.find(':');
        if (a == std::string::npos) {
            return 0;
        }
        return mark.compare(0, a, other, 0, b) == 0 ? 2 : a + 1 < mark.size() && mark.substr(a + 1) == other.substr(b + 1) ? 1 : 0;
    }

    // a file that can be saved as it is: an http(s) address that is not a playlist of pieces
    inline bool savable(const sources::StreamOption &o) {
        if (o.isTorrent() || (o.url.compare(0, 7, "http://") != 0 && o.url.compare(0, 8, "https://") != 0)) {
            return false;
        }
        std::string path = o.url.substr(0, o.url.find_first_of("?#"));
        for (char &c: path) {
            c = c >= 'A' && c <= 'Z' ? (char) (c + 32) : c;
        }
        for (const char *end: {".m3u8", ".m3u", ".mpd", ".ism", "/manifest"}) {
            const std::string e = end;
            if (path.size() >= e.size() && path.compare(path.size() - e.size(), e.size(), e) == 0) {
                return false;
            }
        }
        return true;
    }

    // the end of a link's file name can be anything: only a video's own is kept as the download's extension
    inline bool isVideoExtension(const std::string &ext) {
        for (const char *e: {"mkv", "mp4", "m4v", "avi", "ts", "m2ts", "mov", "webm", "wmv", "mpg", "mpeg", "flv"}) {
            if (ext == e) {
                return true;
            }
        }
        return false;
    }

    inline dl::Link linkOf(const sources::StreamOption &o) {
        dl::Link l;
        l.ok = true;
        l.url = o.url;
        l.userAgent = o.userAgent;
        for (const auto &h: o.headers) {
            l.headers.push_back(h.first + ": " + h.second);
        }
        return l;
    }

    class Desk {
    public:
        static constexpr double WAIT = 90;      // s: the slowest add-on is given up sooner (StremioService)

        // main thread: the address of the stream just picked (`mark`) for the download `key`: a download of that title that
        // is there already keeps its own stream, and never gets this one's address
        void keep(const std::string &key, const std::string &mark, dl::Link link) {
            std::lock_guard<std::mutex> lock(m);
            picked[key + "|" + mark] = std::move(link);
        }

        // worker thread: the address to download from now; waits for the main thread's answer
        dl::Link resolve(const dl::Item &item, const std::shared_ptr<std::atomic<bool>> &cancel, double wait = WAIT) {
            std::unique_lock<std::mutex> lock(m);
            auto at = picked.find(item.key + "|" + item.link);
            if (at != picked.end()) {
                dl::Link l = std::move(at->second);
                picked.erase(at);
                return l;
            }
            asked = item;
            open = true;
            taken = answered = false;
            const double end = clockx::monotonic() + wait;      // never steady_clock: processor time on the PS4
            while (!answered && !(cancel && cancel->load()) && clockx::monotonic() < end) {
                lock.unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                lock.lock();
            }
            open = false;
            return answered ? std::move(given) : dl::Link();
        }

        // main thread: a question nobody works on yet
        bool take(dl::Item &out) {
            std::lock_guard<std::mutex> lock(m);
            if (!open || taken) {
                return false;
            }
            taken = true;
            out = asked;
            return true;
        }

        // main thread: the question is still open (a pause withdraws it)
        bool waiting(const std::string &key) const {
            std::lock_guard<std::mutex> lock(m);
            return open && !answered && asked.key == key;
        }

        void answer(const std::string &key, dl::Link link) {
            std::lock_guard<std::mutex> lock(m);
            if (open && !answered && asked.key == key) {
                given = std::move(link);
                answered = true;
            }
        }

    private:
        mutable std::mutex m;
        std::map<std::string, dl::Link> picked;
        dl::Item asked;
        dl::Link given;
        bool open = false, taken = false, answered = false;
    };
}

#endif // PS4IPTV_APP_LINK_DESK_H
