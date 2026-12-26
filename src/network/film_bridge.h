// How the player reads a film through network/film_stream.h: an mpv protocol of the app's own, "v7net://<id>" (libmpv's
// stream_cb API, as the torrents' "v7t://" and the network shares' "v7smb://"). The address holds only a number, so
// nothing mpv logs can carry a link. Opening never waits: mpv's demuxer thread waits in the first read, where mpv's own
// cancellation (stop, another file, quit) reaches it.
#ifndef PS4IPTV_NETWORK_FILM_BRIDGE_H
#define PS4IPTV_NETWORK_FILM_BRIDGE_H

#include <memory>
#include <string>

#include "film_stream.h"

struct mpv_handle;

namespace filmstream {
    namespace bridge {

        constexpr const char *SCHEME = "v7net";

        // registers the protocol with this mpv instance (after mpv_initialize). false: libmpv refused it
        bool install(mpv_handle *handle);

        // the film's address for mpv, "v7net://3" (the four most recent ones are known)
        std::string address(const std::shared_ptr<Film> &film);

        // the id in "v7net://3"; -1 when it is not such an address
        int idOf(const std::string &address);
    }
}

#endif // PS4IPTV_NETWORK_FILM_BRIDGE_H
