// Where a title's cover comes from when its own server gives none (host-testable; every call from any thread).
//
// 2026-12-26: an add-on's catalogs name covers on a server the viewer's connection cannot reach. Every such cover held
// one of the three places pictures load in for the whole connection timeout (12 s), again and again: the covers of
// other servers waited behind them, and most of the page stayed empty. So:
//   Hosts      a server that does not answer while others do is left alone for a while: its pictures fail at once
//   Standins   an IMDb title's cover has a second address: the poster Stremio itself shows for it, which V7 uses already
//              where an add-on names none (iptv/stremio.cpp, posterOf)
// The add-on's own cover always comes first and is asked for again later.
#ifndef PS4IPTV_IMAGES_PICTURE_HOSTS_H
#define PS4IPTV_IMAGES_PICTURE_HOSTS_H

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

#include "image_key.h"

namespace images {

    class Hosts {
    public:
        static constexpr int SILENT = 2;            // requests without any answer, one after the other
        static constexpr double NEAR = 30;          // s: another server answered this close to it: the connection works
        static constexpr double HOLD_FIRST = 20, HOLD_MOST = 600, PROBE = 15;     // s

        static std::string of(const std::string &url) {
            const size_t at = url.find("://");
            const size_t from = at == std::string::npos ? 0 : at + 3;
            return url.substr(from, url.find_first_of("/?#", from) - from);
        }

        // it is not asked now. After its rest one request goes through; the others wait for what becomes of it
        bool down(const std::string &url, double now) {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = hosts.find(of(url));
            if (it == hosts.end() || it->second.silent < SILENT || !it->second.others) {
                return false;
            }
            if (now < it->second.until) {
                return true;
            }
            it->second.until = now + PROBE;
            it->second.probing = true;
            return false;
        }

        // it answered in this run and not failed since
        bool good(const std::string &url) const {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = hosts.find(of(url));
            return it != hosts.end() && it->second.answered && it->second.silent == 0;
        }

        void answered(const std::string &url, double now) {
            const std::string name = of(url);
            std::lock_guard<std::mutex> lock(mutex);
            Host &h = hosts[name];
            h = Host();
            h.answered = true;
            h.at = now;
            for (auto &o: hosts) {
                if (o.second.silent > 0 && !o.second.others && now - o.second.at < NEAR) {
                    o.second.others = true;
                    o.second.until = now + o.second.hold;
                }
            }
        }

        // no answer at all: no name, no connection, no secure connection. true: from now on it is left alone
        bool silent(const std::string &url, double now) {
            const std::string name = of(url);
            std::lock_guard<std::mutex> lock(mutex);
            Host &h = hosts[name];
            const bool was = h.silent >= SILENT && h.others;
            const bool probe = h.probing;       // not one that was on its way when the server was given up
            h.probing = false;
            h.silent++;
            h.at = now;
            for (const auto &o: hosts) {
                h.others |= o.first != name && o.second.answered && now - o.second.at < NEAR;
            }
            if (h.silent < SILENT || !h.others || (was && !probe)) {
                return false;
            }
            if (was) {
                h.hold = std::min(HOLD_MOST, h.hold * 3);
            }
            h.until = now + h.hold;
            return !was;
        }

        // the viewer asks for everything again
        void forget() {
            std::lock_guard<std::mutex> lock(mutex);
            hosts.clear();
        }

    private:
        struct Host {
            int silent = 0;
            bool answered = false, probing = false;
            bool others = false;        // the connection works, it is this server
            double at = 0, until = 0, hold = HOLD_FIRST;
        };

        mutable std::mutex mutex;
        std::unordered_map<std::string, Host> hosts;
    };

    class Standins {
    public:
        static constexpr size_t MOST = 60000;

        // `address` is the cover of the title `id`. Nothing is kept for an id that is not IMDb's or a cover that is
        // Stremio's own already
        void note(const std::string &address, const std::string &id) {
            if (address.empty() || id.size() < 7 || id.size() > 11 || id.compare(0, 2, "tt") != 0
                || id.find_first_not_of("0123456789", 2) != std::string::npos
                || address.find("//images.metahub.space/poster/") != std::string::npos) {
                return;
            }
            const std::string url = normalizeUrl(address);
            if (url.empty()) {
                return;
            }
            const uint64_t digits = std::stoull(id.substr(2));
            std::lock_guard<std::mutex> lock(mutex);
            if (titles.size() < MOST || titles.count(fnv1a64(url)) != 0) {
                titles[fnv1a64(url)] = digits * 16 + (id.size() - 2);
            }
        }

        // "" = none. large: for a poster shown larger than a grid's
        std::string of(const std::string &normalizedUrl, bool large) const {
            uint64_t v = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                auto it = titles.find(fnv1a64(normalizedUrl));
                if (it == titles.end()) {
                    return "";
                }
                v = it->second;
            }
            char id[24];
            snprintf(id, sizeof(id), "tt%0*llu", (int) (v % 16), (unsigned long long) (v / 16));
            return std::string("https://images.metahub.space/poster/") + (large ? "medium/" : "small/") + id + "/img";
        }

    private:
        mutable std::mutex mutex;
        std::unordered_map<uint64_t, uint64_t> titles;      // the address's hash -> the id's digits and how many
    };

    // the app's one of each
    inline Hosts &hosts() {
        static auto *h = new Hosts;
        return *h;
    }

    inline Standins &standins() {
        static auto *s = new Standins;
        return *s;
    }
}

#endif // PS4IPTV_IMAGES_PICTURE_HOSTS_H
