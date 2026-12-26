#include "film_layout.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace filmlayout {

    namespace {
        constexpr uint64_t EBML = 0x1A45DFA3, SEGMENT = 0x18538067, SEEKHEAD = 0x114D9B74, SEEK = 0x4DBB,
                SEEK_ID = 0x53AB, SEEK_POSITION = 0x53AC, CLUSTER = 0x1F43B675, CUES = 0x1C53BB6B;

        struct Reader {
            const std::string &b;
            size_t at = 0;

            // an EBML number: an id keeps its length marker, a size does not. false: not there (yet) or not one
            bool number(uint64_t &v, bool id) {
                if (at >= b.size()) {
                    return false;
                }
                const auto first = (unsigned char) b[at];
                int n = 1;
                for (unsigned mask = 0x80; n <= 8 && !(first & mask); mask >>= 1) {
                    n++;
                }
                if (n > (id ? 4 : 8) || at + (size_t) n > b.size()) {
                    return false;
                }
                v = id ? first : first & ((1u << (8 - n)) - 1);
                for (int i = 1; i < n; i++) {
                    v = v << 8 | (unsigned char) b[at + (size_t) i];
                }
                at += (size_t) n;
                return true;
            }

            uint64_t plain(size_t n) const {
                uint64_t v = 0;
                for (size_t i = 0; i < n && at + i < b.size(); i++) {
                    v = v << 8 | (unsigned char) b[at + i];
                }
                return v;
            }
        };

        Layout matroska(const std::string &head, int64_t fileSize) {
            Layout l;
            Reader r{head};
            uint64_t id = 0, size = 0;
            if (!r.number(id, true) || id != EBML || !r.number(size, false) || size > head.size()) {
                return l;
            }
            r.at += (size_t) size;
            if (!r.number(id, true) || id != SEGMENT || !r.number(size, false)) {
                return l;
            }
            const auto segment = (int64_t) r.at;
            int64_t first = -1;     // the earliest late element
            bool other = false, listed = false;
            struct Entry {
                uint64_t id;
                int64_t at;
            };
            Entry entries[32];
            int count = 0;
            while (true) {
                const size_t here = r.at;
                if (!r.number(id, true)) {
                    return l;   // the head ends before the first cluster: ask again with more (or never known)
                }
                if (id == CLUSTER) {
                    for (int i = 0; i < count; i++) {
                        if (entries[i].at > (int64_t) here && entries[i].at < fileSize) {
                            first = first < 0 ? entries[i].at : std::min(first, entries[i].at);
                            other |= entries[i].id != CUES;
                        }
                    }
                    break;
                }
                if (!r.number(size, false) || size > (uint64_t) fileSize) {
                    return l;
                }
                const size_t end = r.at + (size_t) size;
                if (id == SEEKHEAD && end <= head.size()) {
                    listed = true;
                    while (r.at < end && r.number(id, true) && r.number(size, false) && size <= end - r.at) {
                        const size_t stop = r.at + (size_t) size;
                        Entry e{0, -1};
                        while (id == SEEK && r.at < stop) {
                            uint64_t inner = 0, n = 0;
                            if (!r.number(inner, true) || !r.number(n, false) || n > stop - r.at) {
                                break;
                            }
                            if (inner == SEEK_ID && n <= 4) {
                                e.id = r.plain((size_t) n);
                            } else if (inner == SEEK_POSITION && n <= 8) {
                                const uint64_t v = r.plain((size_t) n);
                                e.at = v < (uint64_t) fileSize ? segment + (int64_t) v : -1;
                            }
                            r.at += (size_t) n;
                        }
                        if (e.id != 0 && e.at >= 0 && count < 32) {
                            entries[count++] = e;
                        }
                        r.at = stop;
                    }
                    // a file whose first cluster lies further than the head (attached fonts): the list alone tells
                    bool beyond = false;
                    for (int i = 0; i < count; i++) {
                        beyond |= entries[i].at > fileSize / 2 && fileSize - entries[i].at <= LATE_MOST;
                    }
                    if (beyond) {
                        for (int i = 0; i < count; i++) {
                            if (entries[i].at > fileSize / 2) {
                                first = first < 0 ? entries[i].at : std::min(first, entries[i].at);
                                other |= entries[i].id != CUES;
                            }
                        }
                        break;
                    }
                }
                r.at = end;
            }
            l.known = true;
            if (listed && first >= 0 && fileSize - first <= LATE_MOST) {
                l.late = first;
                l.onlyIndex = !other;
            }
            return l;
        }

        Layout mp4(const std::string &head, int64_t fileSize) {
            Layout l;
            Reader r{head};
            while (r.at + 16 <= head.size()) {
                uint64_t size = r.plain(4);
                const std::string type = head.substr(r.at + 4, 4);
                if (size == 1) {
                    Reader large{head, r.at + 8};
                    size = large.plain(8);
                }
                if (type == "moov" || size == 0) {
                    l.known = true;   // in front (or the last box): read on from here
                    if (size >= 8 && size <= (uint64_t) LATE_MOST && (int64_t) (r.at + size) <= fileSize) {
                        l.front = (int64_t) (r.at + size);
                    }
                    return l;
                }
                if (size < 8 || size > (uint64_t) fileSize) {
                    return l;
                }
                if (type == "mdat") {
                    const auto end = (int64_t) r.at + (int64_t) size;
                    l.known = true;
                    if (end < fileSize && fileSize - end <= LATE_MOST) {
                        l.late = end;
                    }
                    return l;
                }
                r.at += (size_t) size;
            }
            return l;
        }
    }

    Layout read(const std::string &head, int64_t fileSize) {
        if (head.size() >= 4 && !head.compare(0, 4, "\x1A\x45\xDF\xA3")) {
            return matroska(head, fileSize);
        }
        if (head.size() >= 12 && !head.compare(4, 4, "ftyp")) {
            return mp4(head, fileSize);
        }
        Layout l;
        l.known = head.size() >= 12;   // MPEG-TS, AVI and others: read from the front
        return l;
    }

    bool playlist(const std::string &head, const std::string &contentType) {
        std::string t = contentType;
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return (char) tolower(c); });
        if (t.find("mpegurl") != std::string::npos || t.find("dash+xml") != std::string::npos) {
            return true;
        }
        const size_t from = head.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        return head.compare(from, 7, "#EXTM3U") == 0 || head.compare(from, 5, "<?xml") == 0 || head.compare(from, 4, "<MPD") == 0;
    }
}
