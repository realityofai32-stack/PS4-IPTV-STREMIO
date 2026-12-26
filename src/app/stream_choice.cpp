#include <algorithm>
#include <unordered_map>

#include "stream_choice.h"
#include "stream_texts.h"
#include "../torrent/magnet.h"
#include "../iptv/stream_quality.h"

namespace streamchoice {

    std::string keyOf(const sources::StreamOption &o) {
        return quality::streamKey(o.name, o.description, o.filename);
    }

    std::string pickKey(const sources::StreamOption &o) {
        return o.addonId + "\x1F" + keyOf(o);
    }

    Remembered remember(const sources::StreamOption &o, bool manual, int64_t now) {
        Remembered r;
        r.addon = o.addonId;
        r.key = keyOf(o);
        r.bingeGroup = o.bingeGroup;
        r.torrent = o.isTorrent() ? torrent::torrentKey(o.torrent) : "";
        r.manual = manual;
        r.at = now;
        return r;
    }

    std::vector<size_t> keepBalanced(const std::vector<sources::StreamOption> &options, size_t cap) {
        std::vector<size_t> kept;
        if (options.size() <= cap) {
            for (size_t i = 0; i < options.size(); i++) kept.push_back(i);
            return kept;
        }
        enum { FHD, UHD, HD, SD, UNKNOWN, CLASSES };          // a round takes them in this order
        static const size_t SHARE[CLASSES] = {3, 2, 2, 1, 1};
        std::vector<size_t> byClass[CLASSES];
        for (size_t i = 0; i < options.size(); i++) {
            const int h = streamtexts::parse(options[i].name, options[i].description, options[i].filename).height;
            byClass[h >= 1440 ? UHD : h >= 1000 ? FHD : h >= 700 ? HD : h > 0 ? SD : UNKNOWN].push_back(i);
        }
        size_t next[CLASSES] = {};
        while (kept.size() < cap) {
            const size_t before = kept.size();
            for (int c = 0; c < CLASSES; c++) {
                for (size_t k = 0; k < SHARE[c] && next[c] < byClass[c].size() && kept.size() < cap; k++) {
                    kept.push_back(byClass[c][next[c]++]);
                }
            }
            if (kept.size() == before) {
                break;
            }
        }
        std::sort(kept.begin(), kept.end());
        return kept;
    }

    MergeCounts merge(std::vector<sources::StreamOption> &all, const std::vector<sources::StreamOption> &found) {
        MergeCounts n;
        // NEXT4 §8: an address index (the lists are now hundreds long: a linear search per stream was quadratic).
        // 1.1.0 (owner: the account's layout, as Stremio lists it): only one add-on's own repeat of an address is
        // merged; another add-on's stream with the same address keeps its own row under that add-on
        std::unordered_map<std::string, std::vector<size_t>> at;
        at.reserve(all.size() + found.size());
        for (size_t i = 0; i < all.size(); i++) {
            at[all[i].url].push_back(i);
        }
        auto join = [](sources::StreamOption &into, const sources::StreamOption &from) {
            // NG27: the same torrent file listed again: its trackers and peers count too
            for (const auto &t: from.torrent.trackers) {
                torrent::addTracker(into.torrent, t);
            }
            for (const auto &p: from.torrent.peers) {
                if (into.torrent.peers.size() < torrent::MAX_PEERS
                    && std::find(into.torrent.peers.begin(), into.torrent.peers.end(), p) == into.torrent.peers.end()) {
                    into.torrent.peers.push_back(p);
                }
            }
        };
        for (const auto &o: found) {
            std::vector<size_t> &same = at[o.url];
            size_t own = all.size();
            for (size_t i: same) {
                if (all[i].addonId == o.addonId) {
                    own = i;
                }
            }
            if (own < all.size()) {
                n.duplicates++;   // the add-on listed the address twice
                join(all[own], o);
                continue;
            }
            sources::StreamOption copy = o;
            for (size_t i: same) {   // another add-on's row for the same torrent: both know every tracker and peer
                join(all[i], o);
                join(copy, all[i]);
            }
            n.shared += same.empty() ? 0 : 1;
            same.push_back(all.size());
            all.push_back(std::move(copy));
            n.added++;
        }
        if (all.size() > MAX_OPTIONS) {   // 1.0.0: a share of each resolution, not the first ones
            n.dropped = all.size() - MAX_OPTIONS;
            std::vector<sources::StreamOption> kept;
            kept.reserve(MAX_OPTIONS);
            for (size_t i: keepBalanced(all, MAX_OPTIONS)) {
                kept.push_back(std::move(all[i]));
            }
            all = std::move(kept);
        }
        return n;
    }

    void Reliability::failed(const std::string &addonId) {
        int &n = failures[addonId];
        n = std::min(n + 1, 3);
    }

    void Reliability::played(const std::string &addonId) {
        auto it = failures.find(addonId);
        if (it != failures.end() && --it->second <= 0) {
            failures.erase(it);
        }
    }

    double Reliability::penalty(const std::string &addonId) const {
        auto it = failures.find(addonId);
        return it == failures.end() ? 0 : it->second * 1.5;
    }

    void Reliability::stalled(double mbps, double now) {
        if (mbps >= 0.3 && (limitMbps(now) <= 0 || mbps < limit)) {
            limit = mbps;
            limitAt = now;
        }
    }

    double Reliability::limitMbps(double now) const {
        return limit > 0 && now - limitAt <= NETWORK_MEMORY ? limit : 0;
    }

    bool Relinks::allow(bool linkLost, double playedSeconds) {
        if (!linkLost || playedSeconds < RELINK_AFTER || used >= MAX_RELINKS) {
            return false;
        }
        used++;
        return true;
    }

    namespace {
        const streamfacts::Check *checkFor(const sources::StreamOption &o, const Context &c) {
            if (c.checks == nullptr) {
                return nullptr;
            }
            auto it = c.checks->find(o.url);
            return it == c.checks->end() ? nullptr : &it->second;
        }
    }

    double mbpsOf(const sources::StreamOption &o, const Context &c) {
        const streamfacts::Check *check = checkFor(o, c);
        if (check != nullptr && check->hls) {
            int best = streamfacts::bestVariant(check->master, 0);
            if (best >= 0) {
                const streamfacts::HlsVariant &v = check->master.variants[(size_t) best];
                return (double) (v.average > 0 ? v.average : v.bandwidth) / 1e6;
            }
        }
        return quality::estimateMbps(streamtexts::parse(o.name, o.description, o.filename),
                                     check != nullptr && check->size > 0 ? check->size : o.videoSize, c.runtimeSeconds);
    }

    double torrentPenalty(const sources::StreamOption &o, const quality::Advertised &a) {
        if (!o.isTorrent()) {
            return 0;
        }
        // a direct link of the same quality first: a torrent needs peers and takes longer to start
        double p = 6;
        if (a.seeders < 0) {
            p += 4;
        } else if (a.seeders == 0) {
            p += 30;   // nobody has the whole file (as stated; often stale): just above a debrid link that is not
                       // cached (-40: that one only plays the service's "downloading" clip)
        } else if (a.seeders < 5) {
            p += 15;
        } else if (a.seeders < 20) {
            p += 3;
        }
        return p;
    }

    LanguageFacts languageFacts(const sources::StreamOption &o, const quality::Advertised &a, const Context &c) {
        LanguageFacts f;
        const streamfacts::Check *check = checkFor(o, c);
        const bool hls = check != nullptr && check->hls;
        const quality::Verified *m = c.measured ? c.measured(o) : nullptr;
        f.audio = langevidence::audio(a, c.audioLanguage, hls ? &check->master.audioLanguages : nullptr,
                                      m != nullptr ? &m->audioLanguages : nullptr);
        f.subtitles = langevidence::subtitles(o, a, c.subtitleLanguage, hls ? &check->master.subtitleLanguages : nullptr,
                                              m != nullptr ? &m->subtitleLanguages : nullptr, c.titleSubtitles);
        f.dubbed = a.dubbed;
        f.points = langevidence::points(f.audio, f.dubbed, f.subtitles, !c.subtitleLanguage.empty(), c.subtitlesAlways);
        return f;
    }

    namespace {
        bool sameStream(const sources::StreamOption &o, const Remembered &r) {
            return !r.key.empty() && o.addonId == r.addon && keyOf(o) == r.key;
        }
    }

    // 1.1.0 (owner): the lists keep the account's layout - the add-ons in the account's order, each add-on's streams in
    // the order it sent them (the merged list is built that way: StremioService::streams). The viewer's languages, the
    // console's fit and what failed never move or hide a stream here; they only mark one (sourceinfo::badges).
    std::vector<size_t> order(const std::vector<sources::StreamOption> &options, const Context &) {
        std::vector<size_t> out(options.size());
        for (size_t i = 0; i < options.size(); i++) {
            out[i] = i;
        }
        return out;
    }

    size_t continuing(const std::vector<sources::StreamOption> &options, const Remembered *item, const Remembered *series) {
        if (item != nullptr) {
            for (size_t i = 0; i < options.size(); i++) {
                if (sameStream(options[i], *item)) {
                    return i;
                }
            }
        }
        if (series != nullptr && !series->bingeGroup.empty()) {
            for (size_t i = 0; i < options.size(); i++) {
                if (options[i].addonId == series->addon && options[i].bingeGroup == series->bingeGroup) {
                    return i;   // the series' release: its first stream in the add-on's own order
                }
            }
        }
        if (series != nullptr && !series->torrent.empty()) {
            for (size_t i = 0; i < options.size(); i++) {
                if (options[i].isTorrent() && torrent::torrentKey(options[i].torrent) == series->torrent) {
                    return i;   // the same season pack
                }
            }
        }
        return options.size();
    }

    size_t wanted(const std::vector<sources::StreamOption> &options, const std::string &current, const std::string &picked,
                  const Remembered *item, const Remembered *series) {
        for (const std::string *key: {&current, &picked}) {
            for (size_t i = 0; i < options.size() && !key->empty(); i++) {
                if (pickKey(options[i]) == *key) {
                    return i;
                }
            }
        }
        const std::string &chosen = current.empty() ? picked : current;
        if (!chosen.empty() && (item == nullptr || item->addon + "\x1F" + item->key != chosen)) {
            return options.size();
        }
        return continuing(options, item, series);
    }

    bool remembersAny(const Remembered *item, const Remembered *series) {
        return item != nullptr || (series != nullptr && (!series->bingeGroup.empty() || !series->torrent.empty()));
    }

    std::vector<size_t> rank(const std::vector<sources::StreamOption> &options, const Context &c) {
        std::vector<quality::Advertised> advertised;
        quality::RankOptions r;
        r.audioLanguage = c.audioLanguage;
        r.subtitleLanguage = c.subtitleLanguage;
        r.preference = c.preference;
        r.limitMbps = c.reliability != nullptr ? c.reliability->limitMbps(c.now) : 0;
        r.languagePointsGiven = true;   // NEXT1-FIX1 §3: how sure each language is
        for (const auto &o: options) {
            advertised.push_back(streamtexts::parse(o.name, o.description, o.filename));
            r.languagePoints.push_back(languageFacts(o, advertised.back(), c).points);
            std::vector<std::string> langs;
            for (const auto &s: o.subtitles) {
                langs.push_back(s.lang);
            }
            r.attached.push_back(std::move(langs));
            r.mbps.push_back(mbpsOf(o, c));
            double penalty = c.reliability != nullptr ? c.reliability->penalty(o.addonId) : 0;
            penalty += torrentPenalty(o, advertised.back());
            if (o.countryLimited) {
                penalty += 4;   // NG27: the add-on says only some countries may open it (this one may not be one)
            }
            const streamfacts::Check *check = checkFor(o, c);
            if (check != nullptr && (check->state == streamfacts::Check::State::Gone
                                     || check->state == streamfacts::Check::State::Refused || statusClipSize(*check))) {
                penalty += 300;   // below everything that may play (NG21: an add-on's status clip as well)
            }
            r.penalties.push_back(penalty);
        }
        return quality::rank(advertised, r);
    }

    std::set<size_t> triedOptions(const std::vector<sources::StreamOption> &options,
                                  const std::set<std::string> &urls, const std::set<std::string> &keys) {
        std::map<std::string, int> count;
        for (const auto &o: options) {
            count[pickKey(o)]++;
        }
        std::set<size_t> out;
        for (size_t i = 0; i < options.size(); i++) {
            std::string key = pickKey(options[i]);
            if (urls.count(options[i].url) > 0 || (keys.count(key) > 0 && count[key] == 1)) {
                out.insert(i);
            }
        }
        return out;
    }

    bool statusClipSize(const streamfacts::Check &check) {
        return check.state == streamfacts::Check::State::Available && !check.hls && check.size > 0
               && check.size < STATUS_CLIP_BYTES;
    }

    bool statusClipLength(double durationSeconds, double runtimeSeconds) {
        if (durationSeconds <= 0) {
            return false;   // not known yet (or a live stream)
        }
        // an unknown runtime: only clearly short ones (a title's own runtime makes the longer limit safe)
        return runtimeSeconds <= 0 ? durationSeconds < STATUS_CLIP_SECONDS / 2
                                   : runtimeSeconds >= 600 && durationSeconds < STATUS_CLIP_SECONDS;
    }
}
