// UI8A: the add-ons' stream answers of the last minutes, so that a title's sources are asked for once: by its details
// page (or a little ahead: the card that rests under the focus, the next episode near the end), and are there when
// Play is pressed. On the owner's console that question was 3 to 5 s of every opening.
//
// Only what an add-on answered, as it answered: the order, the merging and the remembered stream work on it as before.
// Kept for KEPT s in memory, never stored; an answer without a playable stream, an error or a failure is not kept. An
// open after a failure or a reconnect asks again (`fresh`): addresses can expire. Two that want the same answer at the
// same time share one request. The workers use it; host-tested.
#ifndef PS4IPTV_APP_STREAM_ANSWERS_H
#define PS4IPTV_APP_STREAM_ANSWERS_H

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>

class StreamAnswers {
public:
    static constexpr double KEPT = 600;                 // s
    static constexpr size_t MOST_BYTES = 8u << 20;      // together
    static constexpr double WAIT = 16;                  // s at most for another worker's request (its own limit is 15)

    // the answer to `address`: kept, on its way, or fetched now. fetch: false = not to be kept (its result is the
    // caller's business). canceled: this caller no longer wants it. true: `body` is a kept answer
    bool find(const std::string &address, bool fresh, const std::function<double()> &clock,
              const std::function<bool()> &canceled, std::string &body) {
        std::unique_lock<std::mutex> l(m);
        const double until = clock() + WAIT;
        while (true) {
            Entry &e = entries[address];
            if (!e.asking) {
                if (!fresh && !e.body.empty() && clock() - e.at < KEPT) {
                    body = e.body;
                    return true;
                }
                e.asking = true;    // this caller asks: done() must follow
                e.body.clear();
                return false;
            }
            if (canceled() || clock() >= until) {
                return false;       // asks for itself; done() by either is right
            }
            fresh = false;          // the one on its way is as new as it gets
            changed.wait_for(l, std::chrono::milliseconds(30));
        }
    }

    // after find() said false: what came ("" = nothing to keep)
    void done(const std::string &address, const std::string &body, double now) {
        std::lock_guard<std::mutex> l(m);
        Entry &e = entries[address];
        e.asking = false;
        e.body = body.size() <= MOST_BYTES / 2 ? body : "";
        e.at = now;
        size_t all = 0;
        for (auto it = entries.begin(); it != entries.end();) {
            if (!it->second.asking && (it->second.body.empty() || now - it->second.at >= KEPT)) {
                it = entries.erase(it);
            } else {
                all += it->second.body.size();
                ++it;
            }
        }
        while (all > MOST_BYTES) {
            auto oldest = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it) {
                if (!it->second.asking && (oldest == entries.end() || it->second.at < oldest->second.at)) {
                    oldest = it;
                }
            }
            if (oldest == entries.end()) {
                break;
            }
            all -= oldest->second.body.size();
            entries.erase(oldest);
        }
        changed.notify_all();
    }

    size_t size() {
        std::lock_guard<std::mutex> l(m);
        return entries.size();
    }

private:
    struct Entry {
        std::string body;
        double at = 0;
        bool asking = false;
    };

    std::mutex m;
    std::condition_variable changed;
    std::map<std::string, Entry> entries;
};

// which title to ask for ahead: one that stays under the focus for REST s, each once in AGAIN s
class AheadOfPlay {
public:
    static constexpr double REST = 1.2, AGAIN = StreamAnswers::KEPT - 60;

    // every frame, with what is under the focus ("" = nothing to ask for). true: ask now
    bool rest(const std::string &id, double now) {
        if (id != current) {
            current = id;
            since = now;
            return false;
        }
        if (id.empty() || now - since < REST) {
            return false;
        }
        auto it = asked.find(id);
        if (it != asked.end() && now - it->second < AGAIN) {
            return false;
        }
        if (asked.size() > 200) {
            asked.clear();
        }
        asked[id] = now;
        return true;
    }

private:
    std::string current;
    double since = 0;
    std::map<std::string, double> asked;
};

#endif // PS4IPTV_APP_STREAM_ANSWERS_H
