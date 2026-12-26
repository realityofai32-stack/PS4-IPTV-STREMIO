// What Home's Continue watching says about an entry besides its title (host-testable).

#ifndef PS4IPTV_APP_HOME_CARDS_H
#define PS4IPTV_APP_HOME_CARDS_H

#include <string>

#include "../storage/library_store.h"

namespace homecards {

    // "S01E03 · Title" (an untitled episode: "Episode 3")
    std::string episodeLine(const HistoryEntry &h);

    // a series' Continue Watching entry that points at its next episode (not started yet)
    bool isUpNext(const HistoryEntry &h);
}

#endif // PS4IPTV_APP_HOME_CARDS_H
