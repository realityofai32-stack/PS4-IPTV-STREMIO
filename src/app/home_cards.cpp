#include "home_cards.h"
#include "../core/format.h"
#include "../i18n/i18n.h"

namespace homecards {

    std::string episodeLine(const HistoryEntry &h) {
        std::string code = fmt::episodeCode(h.season, h.episode);
        return code + " \xC2\xB7 " + (h.name.empty() ? i18n::tr("episode.number", {std::to_string(h.episode)}) : h.name);
    }

    bool isUpNext(const HistoryEntry &h) {
        return h.type == iptv::ContentType::Series && h.upNext && !progress::inProgress(h);
    }
}
