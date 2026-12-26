#include "source_switch.h"

#include "../core/utf8.h"

namespace sourceswitch {

    bool listed(const iptv::Profile &p) {
        if (p.type == iptv::SourceType::Stremio) {
            return p.isStremioSource();   // never a single add-on, never a helper add-on
        }
        return true;
    }

    std::vector<Entry> entries(const std::vector<iptv::Profile> &profiles, const std::string &activeId) {
        std::vector<Entry> out;
        for (const iptv::Profile &p: profiles) {
            if (!listed(p)) {
                continue;
            }
            Entry e;
            e.id = p.id;
            e.name = p.name;
            e.type = p.type;
            e.active = !activeId.empty() && p.id == activeId;
            e.stremio = p.isStremioSource();
            e.signedIn = p.stremioSignedIn();
            out.push_back(e);
        }
        return out;
    }

    int activeIndex(const std::vector<Entry> &list) {
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].active) {
                return (int) i;
            }
        }
        return 0;
    }

    std::string shortName(const std::string &name, size_t maxChars) {
        if (maxChars == 0) {
            return "";
        }
        const std::u32string text = utf8::decode(name);
        if (text.size() <= maxChars) {
            return name;
        }
        std::string out;
        size_t keep = maxChars > 1 ? maxChars - 1 : 0;
        while (keep > 0 && text[keep - 1] == ' ') {
            keep--;   // no space before the ellipsis
        }
        for (size_t i = 0; i < keep; i++) {
            out += utf8::encode(text[i]);
        }
        return out + "\xE2\x80\xA6";
    }

    Action choose(const std::vector<Entry> &list, const std::string &activeId, const std::string &id) {
        for (const Entry &e: list) {
            if (e.id == id) {
                return id == activeId ? Action::Stay : Action::Switch;
            }
        }
        return Action::Gone;
    }
}
