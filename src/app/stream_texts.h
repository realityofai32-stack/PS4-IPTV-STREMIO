// What a stream's texts say (quality::parse), read once: one page asks for the same streams three to four times (their
// order, the marks, the bitrates, the lines), and again whenever something on it changes. The workers that read an
// add-on's answer ask first, so a list of hundreds costs the drawing thread look-ups only. The same results, always.
// Without V7's interface it is quality::parse itself.

#ifndef PS4IPTV_APP_STREAM_TEXTS_H
#define PS4IPTV_APP_STREAM_TEXTS_H

#include "../iptv/stream_quality.h"

#include <mutex>
#include <unordered_map>
#include <utility>

namespace streamtexts {

    constexpr size_t KEPT = 4096;    // texts (more than streamchoice::MAX_OPTIONS); then all are forgotten

    inline quality::Advertised parse(const std::string &name, const std::string &description, const std::string &filename) {
        static std::mutex lock;
        static std::unordered_map<std::string, quality::Advertised> before;
        std::string key;
        key.reserve(name.size() + description.size() + filename.size() + 16);
        key += std::to_string(name.size()) + ":" + std::to_string(description.size()) + ":";
        key += name;
        key += description;
        key += filename;
        {
            std::lock_guard<std::mutex> held(lock);
            auto it = before.find(key);
            if (it != before.end()) {
                return it->second;
            }
        }
        quality::Advertised a = quality::parse(name, description, filename);
        std::lock_guard<std::mutex> held(lock);
        if (before.size() >= KEPT) {
            before.clear();
        }
        before.emplace(std::move(key), a);
        return a;
    }
}

#endif // PS4IPTV_APP_STREAM_TEXTS_H
