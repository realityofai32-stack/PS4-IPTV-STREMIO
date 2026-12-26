// Times of the interface measurement (host-testable): kept one by one, so the percentiles are exact (nearest rank).

#ifndef PS4IPTV_UI2_FRAME_STATS_H
#define PS4IPTV_UI2_FRAME_STATS_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace ui2 {

    // the time the main thread has spent handing pictures over (native/native_renderer.cpp): its waits for the screen
    inline double &presentSeconds() {
        static double s = 0;
        return s;
    }

    class Times {
    public:
        void add(double ms) { v.push_back(ms); }

        size_t count() const { return v.size(); }

        double average() const {
            double sum = 0;
            for (double x: v) sum += x;
            return v.empty() ? 0 : sum / (double) v.size();
        }

        // p 0..1: the smallest value that at least p of all values do not exceed
        double percentile(double p) const {
            if (v.empty()) return 0;
            std::vector<double> s = v;
            std::sort(s.begin(), s.end());
            const auto rank = (long) std::ceil(p * (double) s.size());
            return s[(size_t) std::min((long) s.size() - 1, std::max(0L, rank - 1))];
        }

        double worst() const { return v.empty() ? 0 : *std::max_element(v.begin(), v.end()); }

        // how many are above `ms`
        size_t above(double ms) const { return (size_t) std::count_if(v.begin(), v.end(), [ms](double x) { return x > ms; }); }

        void clear() { v.clear(); }

    private:
        std::vector<double> v;
    };
}

#endif // PS4IPTV_UI2_FRAME_STATS_H
