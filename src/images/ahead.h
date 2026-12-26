// Which pictures are fetched before anybody looks at them (host-testable, main thread only).
//
// The pages give one ordered list: what will probably be seen next comes first. The pictures go to the disk cache only,
// so nothing on screen loses its place in memory; a page that needs one then has it in a moment instead of asking the
// network. How many at once, how long the line rests between two and how far down the list it goes follow what the last
// pictures really took on this connection, whoever asked for them:
//
//            a usual poster takes    at once   rest after one        posters   landscape pictures
//   Fast     under 0.25 s            2         -                     240       32
//   Good     under 0.6 s             2         half its own time     120       12
//   Fair     under 1.5 s             1         its own time          40        4
//   Slow     longer                  -
//   Unknown  (first three)           1         its own time          12        0
//
// UI7: a fifth of UI6A's amounts, and nothing on a slow connection. The console log of a real evening had 855 pictures
// planned after every visit to a page; what is really looked at next is the first shelves and the first rows.
//
// A failed request holds everything back for 15 s, then twice as long each time (at most 5 min). ImageLoader decides when
// there is room at all: never while a stream is open, never beside pictures the page on screen waits for or a list or
// title somebody asked for.

#ifndef PS4IPTV_IMAGES_AHEAD_H
#define PS4IPTV_IMAGES_AHEAD_H

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_set>
#include <vector>

namespace images {

    class Ahead {
    public:
        struct Item {
            std::string url;        // normalized
            bool large = false;     // a landscape picture (hundreds of KB), not a poster
        };

        enum class Speed { Unknown, Slow, Fair, Good, Fast };

        struct Pace {
            int together = 1;
            double rest = 0;        // x the picture's own time
            size_t posters = 0, landscapes = 0;
        };

        enum class End { There, Stored, Unusable, Network, Cancelled };

        static constexpr int64_t MOST_BYTES = 40ll * 1024 * 1024;   // in one run of the app
        static constexpr double HOLD_FIRST = 15, HOLD_MOST = 300;
        static constexpr size_t SAMPLES = 9, KNOWN_AFTER = 3;
        static constexpr double STAY = 1.25;    // so far over a limit before the class changes

        static Pace paceOf(Speed s) {
            switch (s) {
                case Speed::Fast: return {2, 0, 240, 32};
                case Speed::Good: return {2, 0.5, 120, 12};
                case Speed::Fair: return {1, 1, 40, 4};
                case Speed::Slow: return {0, 0, 0, 0};
                default: return {1, 1, 12, 0};
            }
        }

        // what a picture of 60 KB would have taken: the wait for the answer counts like 40 KB
        static double usual(size_t bytes, double seconds) { return seconds * 100.0 / ((double) bytes / 1024.0 + 40.0); }

        void plan(std::vector<Item> items) {
            list = std::move(items);
            at = posters = landscapes = 0;
        }

        // a picture came over the network, for a page or ahead
        void took(size_t bytes, double seconds) {
            if (bytes == 0 || seconds <= 0) {
                return;
            }
            samples.push_back(usual(bytes, seconds));
            while (samples.size() > SAMPLES) {
                samples.pop_front();
            }
            judge();
        }

        Speed speed() const { return known; }

        // gentle: something else uses the connection (a download): as on an ordinary connection at most
        void setGentle(bool g) { gentle = g; }

        // Settings > Internet speed: what is assumed until pictures were measured, and the best class it goes by
        void setLimits(Speed first, Speed most) {
            assumed = first;
            best = most;
        }

        // the class it goes by: measured (or assumed until then), at most the best allowed
        Speed used() const { return std::min(known == Speed::Unknown ? assumed : known, best); }

        Pace pace() const { return paceOf(gentle ? std::min(used(), Speed::Fair) : used()); }

        // the next picture to fetch; false: nothing now. room: how many may run beside those that do
        bool next(double now, int room, Item &out) {
            const Pace p = pace();
            if (room <= 0 || running >= p.together || now < restUntil || bytes >= MOST_BYTES) {
                return false;
            }
            while (at < list.size()) {
                const Item &i = list[at];
                const size_t gone = i.large ? landscapes : posters, most = i.large ? p.landscapes : p.posters;
                if (gone >= most) {
                    // a faster connection may come back to it: stop at the first poster too many, pass landscapes by
                    if (!i.large) {
                        return false;
                    }
                    at++;
                    continue;
                }
                (i.large ? landscapes : posters)++;
                at++;
                if (i.url.empty() || had.count(i.url) != 0) {
                    continue;
                }
                had.insert(i.url);
                out = i;
                running++;
                return true;
            }
            return false;
        }

        void ended(const Item &item, End how, size_t size, double seconds, double now) {
            running = std::max(0, running - 1);
            if (how == End::Stored) {
                bytes += (int64_t) size;
                holds = 0;
                restUntil = now + seconds * pace().rest;
            } else if (how == End::Network) {
                had.erase(item.url);
                restUntil = now + std::min(HOLD_MOST, HOLD_FIRST * (double) (1 << std::min(holds, 5)));
                holds++;
                back(item);
            } else if (how == End::Cancelled) {
                had.erase(item.url);
                back(item);
            }
        }

        // the disk cache was emptied: everything may be fetched again
        void forget() {
            had.clear();
            at = posters = landscapes = 0;
        }

        int inFlight() const { return running; }

        int64_t fetched() const { return bytes; }

        size_t size() const { return list.size(); }

        size_t position() const { return at; }

    private:
        // the median of the last pictures; between two classes it stays with the one it was in (UI3A's console log changed
        // several times a second where a connection sat at a limit)
        void judge() {
            if (samples.size() < KNOWN_AFTER) {
                return;
            }
            std::vector<double> s(samples.begin(), samples.end());
            std::nth_element(s.begin(), s.begin() + (long) (s.size() / 2), s.end());
            const double m = s[s.size() / 2];
            const auto classOf = [](double v) {
                return v < 0.25 ? Speed::Fast : v < 0.6 ? Speed::Good : v < 1.5 ? Speed::Fair : Speed::Slow;
            };
            const Speed plain = classOf(m);
            if (known == Speed::Unknown) {
                known = plain;
            } else if (plain > known) {
                known = std::max(known, classOf(m * STAY));     // clearly faster
            } else if (plain < known) {
                known = std::min(known, classOf(m / STAY));     // clearly slower
            }
        }

        // it is the next one again
        void back(const Item &item) {
            list.insert(list.begin() + (long) std::min(at, list.size()), item);
            size_t &n = item.large ? landscapes : posters;
            n = n > 0 ? n - 1 : 0;
        }

        std::vector<Item> list;
        size_t at = 0, posters = 0, landscapes = 0;
        std::unordered_set<std::string> had;    // asked for in this run
        std::deque<double> samples;
        Speed known = Speed::Unknown, assumed = Speed::Unknown, best = Speed::Fast;
        int running = 0, holds = 0;
        double restUntil = 0;
        int64_t bytes = 0;
        bool gentle = false;
    };
}

#endif // PS4IPTV_IMAGES_AHEAD_H
