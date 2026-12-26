// What of a film file stands behind its pictures although a player reads it before the first one: a Matroska file's
// Cues and Tags (mkvmerge writes them after the last cluster), an MP4 file's moov box. Read from the file's first bytes,
// so that network/film_stream.h can ask for it at once. No state, no network: host-testable.
#ifndef PS4IPTV_NETWORK_FILM_LAYOUT_H
#define PS4IPTV_NETWORK_FILM_LAYOUT_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace filmlayout {

    struct Layout {
        bool known = false;       // enough was there to say it (also: "nothing stands behind the pictures")
        int64_t late = -1;        // where the late part begins (it goes to the file's end); -1: none
        int64_t front = 0;        // MP4 with its moov in front: where that ends (0: not said): a player reads all of it
        bool onlyIndex = false;   // Matroska: only the Cues are late: a player needs them for a seek, not for the start
    };

    // `head`: the file's first bytes. known = false: more bytes may tell
    Layout read(const std::string &head, int64_t fileSize);

    // the first bytes or the answer's type are a playlist's (HLS / DASH): FFmpeg has to open the address itself
    bool playlist(const std::string &head, const std::string &contentType);

    constexpr int64_t LATE_MOST = 32LL << 20;   // a late part larger than this is not one (a file cut short)
}

#endif // PS4IPTV_NETWORK_FILM_LAYOUT_H
