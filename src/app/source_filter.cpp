#include "source_filter.h"
#include "stream_texts.h"

#include <algorithm>

#include "../player/tracks.h"

namespace sourcefilter {

    SubtitleEvidence subtitleEvidence(const sources::StreamOption &option, const quality::Advertised &advertised,
                                      const std::string &language, const streamfacts::Check *check,
                                      const std::vector<std::string> *measuredSubtitleLanguages,
                                      const TitleSubtitles *titleSubtitles) {
        return langevidence::subtitles(option, advertised, language,
                                       check != nullptr && check->hls ? &check->master.subtitleLanguages : nullptr,
                                       measuredSubtitleLanguages, titleSubtitles);
    }

    Facts factsOf(const sources::StreamOption &option, const streamchoice::Context &context) {
        const quality::Advertised a = streamtexts::parse(option.name, option.description, option.filename);
        const streamfacts::Check *check = nullptr;
        if (context.checks != nullptr) {
            auto it = context.checks->find(option.url);
            check = it == context.checks->end() ? nullptr : &it->second;
        }
        Facts f;
        f.height = a.height;
        if (check != nullptr && check->hls) {
            for (const auto &v: check->master.variants) {
                // the playlist's best picture (checked); a letterboxed 3840 x 1600 is a 4K picture all the same
                f.height = std::max(f.height, std::max(v.height, v.width > 0 ? v.width * 9 / 16 : 0));
            }
        }
        f.size = check != nullptr && check->size > 0 ? check->size : a.sizeBytes > 0 ? a.sizeBytes : option.videoSize;
        f.mbps = streamchoice::mbpsOf(option, context);
        f.torrent = option.isTorrent();
        f.seeders = f.torrent ? a.seeders : -1;
        f.fit = quality::ps4Fit(a, f.mbps);
        f.fitStated = a.height > 0 || !a.videoCodec.empty() || a.bitDepth > 0 || a.hdr || a.dolbyVision || a.hlg;
        const streamchoice::LanguageFacts l = streamchoice::languageFacts(option, a, context);
        f.audio = l.audio;
        f.audioMatch = l.audio == AudioEvidence::Advertised || l.audio == AudioEvidence::Confirmed;
        f.subtitles = l.subtitles;
        return f;
    }

    Quality qualityOf(int height) {
        if (height <= 0) {
            return Quality::All;   // unknown: in no class (only All shows it)
        }
        return height >= 2160 ? Quality::Uhd : height >= 1000 ? Quality::FullHd : height <= 720 ? Quality::HdOrLower
               : Quality::All;   // 721-999 lines (rare, odd crops): All only, never put in a class it is not
    }

    bool matches(Quality quality, const Facts &f) {
        return quality == Quality::All || qualityOf(f.height) == quality;
    }

    std::vector<size_t> view(const std::vector<Facts> &facts, Quality quality) {
        std::vector<size_t> out;
        for (size_t i = 0; i < facts.size(); i++) {
            if (matches(quality, facts[i])) {
                out.push_back(i);
            }
        }
        return out;
    }

    std::vector<size_t> counts(const std::vector<Facts> &facts) {
        std::vector<size_t> n((size_t) Quality::COUNT, 0);
        for (const Facts &f: facts) {
            n[(size_t) Quality::All]++;
            const Quality q = qualityOf(f.height);
            if (q != Quality::All) {
                n[(size_t) q]++;
            }
        }
        return n;
    }

    Quality step(Quality quality, int dir) {
        const int to = std::min(std::max((int) quality + (dir < 0 ? -1 : 1), 0), (int) Quality::COUNT - 1);
        return (Quality) to;
    }

    const char *qualityKey(Quality quality) {
        switch (quality) {
            case Quality::Uhd: return "source.quality.uhd";
            case Quality::FullHd: return "source.quality.fullhd";
            case Quality::HdOrLower: return "source.quality.hd";
            default: return "source.quality.all";
        }
    }
}
