// Addresses of landscape pictures (a film's / series' backdrop), learned when a title's details are read, so that Home's
// wide cards can show them without asking the source again. A file of its own (ui2-art.txt, "profile<TAB>key<TAB>address"
// per line, newest last): watch history, favorites and every other saved record stay as they are, and an older version
// simply ignores it. "-" as the address: the details named no picture. No app state: host-tested.

#ifndef PS4IPTV_UI2_ART_BOOK_H
#define PS4IPTV_UI2_ART_BOOK_H

#include <algorithm>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>

namespace ui2 {

    // The landscape picture Stremio itself shows for an IMDb title (Cinemeta's; the posters come from there as well, see
    // iptv/stremio.cpp posterOf): known before any detail is asked for. "" for any other id. small: 480 x 270 instead of
    // 1920 x 1080 (about 20 KB instead of 500)
    inline std::string imdbPicture(const std::string &id, bool small) {
        if (id.size() < 7 || id.size() > 12 || id.compare(0, 2, "tt") != 0 || id.find_first_not_of("0123456789", 2) != std::string::npos) {
            return "";
        }
        return std::string("https://images.metahub.space/background/") + (small ? "small/" : "medium/") + id + "/img";
    }

    // The same picture in the size a page needs, where its host has it in several: a TMDB original is larger than what V7
    // decodes (images::art::BACKDROP_MAX_SOURCE)
    inline std::string sizedPicture(const std::string &address, bool small) {
        static const char *const HOST = "image.tmdb.org/t/p/";
        const size_t at = address.find(HOST), size = at == std::string::npos ? at : at + std::char_traits<char>::length(HOST);
        const size_t end = size == std::string::npos ? size : address.find('/', size);
        if (end == std::string::npos) {
            return address;
        }
        const std::string now = address.substr(size, end - size);
        const bool large = now == "original" || now.compare(0, 5, "w1920") == 0 || now == "w1280";
        return large ? address.substr(0, size) + (small ? "w780" : "w1280") + address.substr(end) : address;
    }

    class ArtBook {
    public:
        static constexpr size_t MAX = 720;
        static constexpr size_t MAX_ADDRESS = 1024;

        static std::string movie(const std::string &id) { return "m" + id; }

        static std::string series(const std::string &id) { return "s" + id; }

        // false: nothing is known of the title. true: `address` is its picture, "" when it has none
        bool find(const std::string &profile, const std::string &key, std::string &address) const {
            auto it = index.find(profile + '\t' + key);
            if (it == index.end()) {
                return false;
            }
            address = it->second->second;
            return true;
        }

        void note(const std::string &profile, const std::string &key, const std::string &address) {
            const std::string k = profile + '\t' + key;
            if (profile.empty() || key.size() < 2 || address.size() > MAX_ADDRESS || !plain(k, 1) || !plain(address, 0)) {
                return;
            }
            auto it = index.find(k);
            if (it != index.end()) {
                if (it->second->second == address) {
                    return;
                }
                rows.erase(it->second);
                index.erase(it);
            }
            rows.emplace_back(k, address);
            index[k] = std::prev(rows.end());
            while (rows.size() > MAX) {
                index.erase(rows.front().first);
                rows.pop_front();
            }
            changed = true;
        }

        std::string text() const {
            std::string out;
            for (const auto &r: rows) {
                out += r.first + '\t' + (r.second.empty() ? "-" : r.second) + '\n';
            }
            return out;
        }

        void read(const std::string &text) {
            rows.clear();
            index.clear();
            for (size_t a = 0; a < text.size();) {
                size_t b = text.find('\n', a);
                b = b == std::string::npos ? text.size() : b;
                const std::string line = text.substr(a, b - a);
                const size_t p = line.find('\t'), q = p == std::string::npos ? p : line.find('\t', p + 1);
                if (q != std::string::npos) {
                    const std::string address = line.substr(q + 1);
                    note(line.substr(0, p), line.substr(p + 1, q - p - 1), address == "-" ? "" : address);
                }
                a = b + 1;
            }
            changed = false;
        }

        bool dirty() const { return changed; }

        void saved() { changed = false; }

        size_t size() const { return rows.size(); }

    private:
        static bool plain(const std::string &s, long tabs) {
            return std::count(s.begin(), s.end(), '\t') == tabs && s.find('\n') == std::string::npos
                   && s.find('\r') == std::string::npos;
        }

        std::list<std::pair<std::string, std::string>> rows;
        std::unordered_map<std::string, std::list<std::pair<std::string, std::string>>::iterator> index;
        bool changed = false;
    };
}

#endif // PS4IPTV_UI2_ART_BOOK_H
