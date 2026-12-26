// The pictures Home showed last, so that the next start has them ready before Home is there: the loading screen asks for
// them while it signs in. A file of its own (ui2-home.txt, "source<TAB>kind<TAB>address" per line); nothing else reads
// it, and an older version ignores it. No app state: host-tested.

#ifndef PS4IPTV_UI2_HOME_LIST_H
#define PS4IPTV_UI2_HOME_LIST_H

#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace ui2 {

    class HomeList {
    public:
        // Stage: the open card, Card: a shut one, Wide / Small: the rows, Logo: a channel (images/image_loader.h)
        enum class Kind : char { Stage = 'o', Card = 'c', Wide = 'w', Small = 'p', Logo = 'l' };

        using Picture = std::pair<Kind, std::string>;

        static constexpr size_t SOURCES = 6, PICTURES = 48, ADDRESS = 1024;

        void set(const std::string &source, const std::vector<Picture> &pictures) {
            std::vector<Picture> kept;
            for (const Picture &p: pictures) {
                if (kept.size() < PICTURES && plain(p.second)) {
                    kept.push_back(p);
                }
            }
            if (!plain(source) || kept.empty() || (!lists.empty() && lists.back().first == source && lists.back().second == kept)) {
                return;
            }
            for (size_t i = 0; i < lists.size(); i++) {
                if (lists[i].first == source) {
                    lists.erase(lists.begin() + (long) i);
                    break;
                }
            }
            lists.emplace_back(source, std::move(kept));      // the one used last at the end
            while (lists.size() > SOURCES) {
                lists.pop_front();
            }
            changed = true;
        }

        const std::vector<Picture> &of(const std::string &source) const {
            static const std::vector<Picture> none;
            for (const auto &l: lists) {
                if (l.first == source) {
                    return l.second;
                }
            }
            return none;
        }

        std::string text() const {
            std::string out;
            for (const auto &l: lists) {
                for (const Picture &p: l.second) {
                    out += l.first + '\t' + (char) p.first + '\t' + p.second + '\n';
                }
            }
            return out;
        }

        void read(const std::string &text) {
            lists.clear();
            std::string source;
            std::vector<Picture> list;
            for (size_t a = 0; a < text.size();) {
                size_t b = text.find('\n', a);
                b = b == std::string::npos ? text.size() : b;
                const std::string line = text.substr(a, b - a);
                a = b + 1;
                const size_t t = line.find('\t');
                if (t == std::string::npos || t + 3 >= line.size() || line[t + 2] != '\t'
                    || std::string("ocwpl").find(line[t + 1]) == std::string::npos) {
                    continue;
                }
                if (line.substr(0, t) != source) {
                    set(source, list);
                    source = line.substr(0, t);
                    list.clear();
                }
                list.emplace_back((Kind) line[t + 1], line.substr(t + 3));
            }
            set(source, list);
            changed = false;
        }

        bool dirty() const { return changed; }

        void saved() { changed = false; }

    private:
        static bool plain(const std::string &s) {
            return !s.empty() && s.size() <= ADDRESS && s.find_first_of("\t\r\n") == std::string::npos;
        }

        std::deque<std::pair<std::string, std::vector<Picture>>> lists;
        bool changed = false;
    };
}

#endif // PS4IPTV_UI2_HOME_LIST_H
