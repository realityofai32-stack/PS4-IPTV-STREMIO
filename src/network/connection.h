// Settings > Playback > Internet speed: what V7 does by itself on a connection of this kind (host-testable, no state).
// What the viewer asks for is always done; this is about what is fetched before anybody asked, how large, and how much
// of a film is held before it plays on.
//
//            lists and pictures ahead        pictures at once   near rows   size     films              lists renewed
//   Auto     as measured (images/ahead.h)    3                  yes         full     Balanced           as always
//   Fast     as measured, from the start     3                  yes         full     Balanced           as always
//   Medium   at most like a Fair one         3                  yes         full     Balanced           as always
//   Slow     none                            2                  no          small    Maximum stability  a quarter as often
#ifndef PS4IPTV_NETWORK_CONNECTION_H
#define PS4IPTV_NETWORK_CONNECTION_H

#include <string>

#include "../images/ahead.h"
#include "../player/stability.h"

namespace connection {

    enum class Choice { Auto, Fast, Medium, Slow };

    constexpr int CHOICES = 4;

    struct Rules {
        bool ahead = true;                  // anything fetched before it is asked for
        images::Ahead::Speed first = images::Ahead::Speed::Unknown;     // until measured
        images::Ahead::Speed most = images::Ahead::Speed::Fast;
        int pictures = 3;                   // at once, of those the page shows
        bool nearRows = true;               // the rows just outside of the screen, once scrolling rests
        bool small = false;                 // pictures in a smaller size where their host has one
        StabilityPreset films = StabilityPreset::Balanced;
        int listsAge = 1;                   // x the age at which a saved list is renewed by itself
    };

    inline Rules rulesOf(Choice c) {
        Rules r;
        if (c == Choice::Fast) {
            r.first = images::Ahead::Speed::Good;
        } else if (c == Choice::Medium) {
            r.most = images::Ahead::Speed::Fair;
        } else if (c == Choice::Slow) {
            r.ahead = r.nearRows = false;
            r.most = images::Ahead::Speed::Slow;
            r.pictures = 2;
            r.small = true;
            r.films = StabilityPreset::MaxStability;
            r.listsAge = 4;
        }
        return r;
    }

    // i18n-exempt-begin: settings.json values
    inline const char *key(Choice c) {
        return c == Choice::Fast ? "fast" : c == Choice::Medium ? "medium" : c == Choice::Slow ? "slow" : "auto";
    }

    // unknown values: Auto
    inline Choice fromKey(const std::string &k) {
        for (int i = 0; i < CHOICES; i++) {
            if (k == key((Choice) i)) {
                return (Choice) i;
            }
        }
        return Choice::Auto;
    }

    // The same poster in the smallest size that still fills a grid's cell (214 x 321), where its host has it in several;
    // any other address as it is
    inline std::string smallPoster(const std::string &address) {
        static const std::string HOST = "image.tmdb.org/t/p/";
        const size_t at = address.find(HOST);
        const size_t from = at == std::string::npos ? at : at + HOST.size();
        const size_t end = from == std::string::npos ? from : address.find('/', from);
        if (end == std::string::npos) {
            return address;
        }
        const std::string now = address.substr(from, end - from);
        const bool larger = now == "original" || now.compare(0, 4, "w500") == 0 || now.compare(0, 4, "w600") == 0
                            || now.compare(0, 4, "w780") == 0;
        return larger ? address.substr(0, from) + "w342" + address.substr(end) : address;
    }
    // i18n-exempt-end
}

#endif // PS4IPTV_NETWORK_CONNECTION_H
