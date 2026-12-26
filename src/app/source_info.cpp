#include <algorithm>
#include <cmath>
#include <cstdio>

#include "source_info.h"
#include "stream_texts.h"
#include "../i18n/i18n.h"
#include "../player/tracks.h"

using i18n::tr;

namespace {

    const char *const DOT = "  \xC2\xB7  ";
    const char *const TIGHT = " \xC2\xB7 ";   // as quality::summary() joins its parts

    std::string join(const std::vector<std::string> &parts, const char *dot = DOT) {
        std::string out;
        for (const auto &p: parts) {
            if (!p.empty()) {
                out += (out.empty() ? "" : dot) + p;
            }
        }
        return out;
    }

    // one decimal under 10, the menu language's decimal point and unit
    std::string number(double v, const char *unitKey) {
        char buf[48];
        snprintf(buf, sizeof(buf), v < 10 ? "%.1f" : "%.0f", v);
        std::string s = buf;
        const size_t dot = s.find('.');
        if (dot != std::string::npos) {
            s.replace(dot, 1, i18n::tr("format.decimal_point"));
        }
        return s + " " + i18n::tr(unitKey);
    }

    std::string sizeText(int64_t bytes) {
        double gb = (double) bytes / (1024.0 * 1024 * 1024);
        return gb >= 1 ? number(gb, "format.unit_gb") : number(std::ceil((double) bytes / (1024.0 * 1024)), "format.unit_mb");
    }

    bool native() { return quality::engine() == quality::Engine::Native; }   // the NATIVE path's player

    std::string heightText(int width, int height) {
        // a cinema picture (1920x800) is a 1080p one
        int lines = width > 0 ? std::max(height, (int) std::lround(width * 9.0 / 16)) : height;
        return lines > 2000 ? "4K" : std::to_string(lines >= 1070 && lines <= 1090 ? 1080 : lines) + "p";
    }

    std::string fpsText(double fps) {
        return fps >= 47 ? std::to_string((int) std::lround(fps)) + " fps" : "";   // i18n-exempt: a unit
    }

    // NEXT2 §6: every frame rate, for the details panel ("23.976 fps", "25 fps")
    std::string fpsFull(double fps) {
        if (fps <= 0) {
            return "";
        }
        char buf[32];
        if (std::fabs(fps - std::round(fps)) < 0.01) {
            snprintf(buf, sizeof(buf), "%d fps", (int) std::lround(fps));   // i18n-exempt: a unit
        } else {
            snprintf(buf, sizeof(buf), "%.3f", fps);
            std::string t = buf;
            while (!t.empty() && t.back() == '0') t.pop_back();
            const size_t dot = t.find('.');
            if (dot != std::string::npos) {
                t.replace(dot, 1, i18n::tr("format.decimal_point"));
            }
            snprintf(buf, sizeof(buf), "%s fps", t.c_str());   // i18n-exempt: a unit
        }
        return buf;
    }

    const char *codecOfHls(const std::string &codecs) {
        // i18n-exempt-begin: codec names
        return codecs.find("avc") != std::string::npos ? "H.264"
               : codecs.find("hvc1") != std::string::npos || codecs.find("hev1") != std::string::npos ? "HEVC"
               : codecs.find("av01") != std::string::npos ? "AV1" : "";
        // i18n-exempt-end
    }
}

namespace sourceinfo {

    std::string languageCode(const std::string &iso) {
        // i18n-exempt-begin: language codes, the same in every UI language
        static const struct {
            const char *iso;
            const char *code;
        } CODES[] = {{"tur", "TR"}, {"eng", "EN"}, {"deu", "DE"}, {"fra", "FR"}, {"spa", "ES"}, {"ita", "IT"},
                     {"rus", "RU"}, {"ara", "AR"}, {"por", "PT"}, {"pob", "PT-BR"}, {"nld", "NL"}, {"pol", "PL"},
                     {"jpn", "JA"}, {"kor", "KO"}, {"zho", "ZH"}, {"mul", "MULTI"}};
        // i18n-exempt-end
        std::string l = tracks::normalizeLanguage(iso);
        if (l.empty() && (iso == "mul" || iso == "MUL")) {
            l = "mul";   // multiple languages (ISO 639-2), not a language of its own: normalizeLanguage leaves it out
        }
        for (const auto &c: CODES) {
            if (l == c.iso) {
                return c.code;
            }
        }
        std::string up = l.empty() ? iso : l;
        for (auto &ch: up) {
            ch = (char) toupper((unsigned char) ch);
        }
        return up.substr(0, 5);
    }

    std::string trustText(streamfacts::Trust trust) {
        switch (trust) {
            case streamfacts::Trust::Measured:
                return tr("source.trust_measured");
            case streamfacts::Trust::Checked:
                return tr("source.trust_checked");
            case streamfacts::Trust::Claimed:
                return tr("source.trust_claimed");
            default:
                return "";
        }
    }

    // Mbit/s from which a stream's bitrate is worth a warning: about twice a 1080p Blu-ray's average, the range of
    // 4K remuxes (UHD Blu-ray 50 - 100)
    constexpr double HIGH_MBPS = 40;

    std::vector<Badge> badges(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order,
                              const streamchoice::Context *context) {
        auto mbps = [context](const sources::StreamOption &o) { return context != nullptr ? streamchoice::mbpsOf(o, *context) : 0; };
        std::vector<Badge> out(order.size(), Badge::None);
        if (options.size() < 2 || order.empty()) {
            return out;
        }
        // 1.1.0 (owner): the marks are the console's suggestion only. They come from the console's ranking without the
        // viewer's languages (those apply when the film plays), and they mark rows wherever the list has them: the
        // list itself keeps the account's order (streamchoice::order)
        streamchoice::Context console;
        if (context != nullptr) {
            console = *context;
        }
        console.audioLanguage.clear();
        console.subtitleLanguage.clear();
        console.titleSubtitles = nullptr;
        const std::vector<size_t> ranked = streamchoice::rank(options, console);
        size_t recommendedAt = options.size(), best4kAt = options.size();
        bool recommended4k = false;
        if (!ranked.empty() && ranked[0] < options.size()) {
            const sources::StreamOption &o = options[ranked[0]];
            const quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
            const quality::Fit fit = quality::ps4Fit(a, mbps(o));
            if (a.height > 0 && (fit == quality::Fit::Good || fit == quality::Fit::Demanding)) {
                recommendedAt = ranked[0];
                recommended4k = a.height >= 2160;   // (the native path) it is the best 4K stream itself
            }
        }
        for (size_t i: ranked) {
            if (recommended4k || i >= options.size() || i == recommendedAt) {
                continue;
            }
            const sources::StreamOption &o = options[i];
            const quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
            if (a.height >= 2160 && quality::ps4Fit(a, mbps(o)) != quality::Fit::Unsupported) {
                best4kAt = i;
                break;
            }
        }
        for (size_t r = 0; r < order.size(); r++) {
            out[r] = order[r] == recommendedAt ? Badge::Recommended : order[r] == best4kAt ? Badge::Best4K : Badge::None;
        }
        return out;
    }

    std::string badgeText(Badge badge) {
        switch (badge) {
            case Badge::Recommended:
                return tr("source.recommended");
            case Badge::Best4K:
                return tr("source.best_4k");
            default:
                return "";
        }
    }

    Info describe(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured,
                  bool withAddon) {
        Info info;
        const quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
        const streamfacts::Check *check = nullptr;
        if (c.checks != nullptr) {
            auto it = c.checks->find(o.url);
            check = it == c.checks->end() ? nullptr : &it->second;
        }
        const int variant = check != nullptr && check->hls ? streamfacts::bestVariant(check->master, 0) : -1;

        // ---- the picture, from one kind of source only
        std::vector<std::string> title;
        bool h264 = false;
        quality::Fit fit = quality::ps4Fit(a, streamchoice::mbpsOf(o, c));
        if (measured != nullptr) {
            info.trust = streamfacts::Trust::Measured;
            quality::Verified picture = *measured;
            picture.audioCodec.clear();
            title.push_back(quality::summary(picture));
            h264 = quality::codecLabel(measured->videoCodec) == "H.264" && measured->bitDepth <= 8
                   && measured->width <= 1920 && measured->height <= 1088;
            fit = quality::Fit::Good;   // it played here
        } else if (variant >= 0) {
            const streamfacts::HlsVariant &v = check->master.variants[(size_t) variant];
            info.trust = streamfacts::Trust::Checked;
            if (v.height > 0) {
                title.push_back(heightText(v.width, v.height));
            }
            title.push_back(codecOfHls(v.codecs));
            title.push_back(fpsText(v.fps));
            title.push_back(number((double) (v.average > 0 ? v.average : v.bandwidth) / 1e6, "format.unit_mbps"));
            h264 = streamfacts::variantFit(v) == 2;
            fit = quality::Fit::Good;
        } else {
            quality::Advertised picture;
            picture.height = a.height;
            picture.videoCodec = a.videoCodec;
            picture.bitDepth = a.bitDepth;
            picture.hdr = a.hdr;
            picture.hdr10plus = a.hdr10plus;
            picture.dolbyVision = a.dolbyVision;
            picture.hlg = a.hlg;
            title.push_back(quality::summary(picture));
            title.push_back(fpsText(a.fps));
            double mbps = streamchoice::mbpsOf(o, c);
            if (mbps > 0) {
                // worked out from the size and the runtime, or named by the source itself
                bool computed = c.runtimeSeconds >= 60 && (o.videoSize > 0 || a.sizeBytes > 0
                                                            || (check != nullptr && check->size > 0));
                title.push_back((computed ? "\xE2\x89\x88 " : "") + number(mbps, "format.unit_mbps"));
            }
            h264 = a.videoCodec == "H.264" && a.bitDepth < 10 && a.height <= 1080;
        }
        info.title = join(title, TIGHT);
        if (info.title.empty()) {
            info.title = tr("source.quality_unknown");
            info.trust = streamfacts::Trust::Unknown;
        } else if (info.trust == streamfacts::Trust::Unknown) {
            info.trust = streamfacts::Trust::Claimed;
        }

        // ---- what only the source can say before it plays
        std::vector<std::string> detail;
        if (withAddon) {
            detail.push_back(o.addon);
        }
        std::string audio;
        for (const auto &l: a.languages) {
            audio += (audio.empty() ? "" : "/") + languageCode(l);
        }
        if (!audio.empty()) {
            detail.push_back(tr(a.dubbed ? "source.dub" : "source.audio", {audio}));
        }
        std::vector<std::string> subs;
        auto addSub = [&subs](const std::string &l) {
            std::string code = languageCode(l);
            if (!code.empty() && std::find(subs.begin(), subs.end(), code) == subs.end() && subs.size() < 4) {
                subs.push_back(code);
            }
        };
        for (const auto &l: a.subtitleLanguages) {
            addSub(l);
        }
        for (const auto &s: o.subtitles) {
            addSub(s.lang);
        }
        if (check != nullptr) {
            for (const auto &l: check->master.subtitleLanguages) {
                addSub(l);
            }
        }
        if (!subs.empty()) {
            std::string list;
            for (const auto &s: subs) {
                list += (list.empty() ? "" : ", ") + s;
            }
            detail.push_back(tr("source.subs", {list}));
        }
        quality::Advertised sound;
        sound.audioCodec = a.audioCodec;
        sound.audioChannels = a.audioChannels;
        sound.atmos = a.atmos;
        detail.push_back(quality::summary(sound));
        const int64_t size = o.videoSize > 0 ? o.videoSize : a.sizeBytes;
        if (check == nullptr || check->size <= 0) {
            detail.push_back(size > 0 ? sizeText(size) : "");
        }
        detail.push_back(a.lowQuality ? tr("source.low_quality") : a.source);
        info.detail = join(detail);
        if (info.detail.empty()) {
            std::string line = o.description.empty() ? o.name : o.description;
            info.detail = line.substr(0, line.find('\n'));   // its own words (the list shortens them)
        }

        // ---- the server's answer and this console
        std::vector<std::string> status;
        if (check != nullptr) {
            switch (check->state) {
                case streamfacts::Check::State::Available:
                    if (streamchoice::statusClipSize(*check)) {
                        status.push_back(tr("source.status_clip_size", {sizeText(check->size)}));   // NG21
                        info.problem = true;
                        break;
                    }
                    status.push_back(tr("source.available")
                                     + (check->size > 0 ? " (" + sizeText(check->size) + ")" : ""));
                    break;
                case streamfacts::Check::State::Refused:
                    status.push_back(tr("source.refused"));
                    info.problem = true;
                    break;
                case streamfacts::Check::State::Gone:
                    status.push_back(tr("source.gone"));
                    info.problem = true;
                    break;
                default:
                    break;
            }
        }
        // NG27: a torrent: played peer to peer (its seeders as the add-on states them; few or none: a problem)
        if (o.isTorrent()) {
            if (a.seeders >= 0) {
                status.push_back(i18n::count("source.torrent_seeders", a.seeders));
                info.problem |= a.seeders == 0;
            } else {
                status.push_back(tr("source.torrent"));
            }
        }
        // NG21: a debrid add-on's cache mark
        if (a.cache > 0) {
            status.push_back(tr("source.cached"));
        } else if (a.cache < 0) {
            status.push_back(tr("source.not_cached"));
            info.problem = true;
        }
        switch (fit) {
            case quality::Fit::Uncertain:
                status.push_back(tr(native() ? "quality.near_limit" : "quality.uncertain"));
                break;
            case quality::Fit::Unlikely:
                // NG21: Dolby Vision without an HDR10 base is not too heavy: its colours cannot be shown
                status.push_back(tr(quality::dolbyVisionOnly(a) && (a.height < 2160 || native()) ? "quality.dv_only"
                                                                                           : "quality.unlikely"));
                break;
            case quality::Fit::Unsupported:
                status.push_back(tr("quality.unsupported"));
                info.problem = true;
                break;
            default:
                status.push_back(h264 ? tr("quality.hardware") : "");
                break;
        }
        // 1.0.0: a stream this heavy needs a fast, steady connection (a warning: it stays playable)
        if (streamchoice::mbpsOf(o, c) >= HIGH_MBPS) {
            status.push_back(tr("source.high_bitrate"));
        }
        info.status = join(status);
        return info;
    }

    // ---------------------------------------------------------------- NEXT2 §6: rows and the details panel

    namespace {
        const streamfacts::Check *checkOf(const sources::StreamOption &o, const streamchoice::Context &c) {
            if (c.checks == nullptr) {
                return nullptr;
            }
            auto it = c.checks->find(o.url);
            return it == c.checks->end() ? nullptr : &it->second;
        }

        // the HDR kind in one word ("" = none stated)
        std::string hdrWord(const quality::Advertised &a) {
            // i18n-exempt-begin: format names
            return a.dolbyVision && !a.hdr && !a.hlg ? "DV" : a.hdr10plus ? "HDR10+" : a.hdr ? "HDR10" : a.hlg ? "HLG" : "";
            // i18n-exempt-end
        }

        // the picture as one kind of source says it: the short form for a row, the full one for the panel
        struct Picture {
            std::string brief, full;
            Level level = Level::Unknown;
        };

        Picture pictureOf(const sources::StreamOption &o, const quality::Advertised &a, const streamfacts::Check *check,
                          const quality::Verified *measured) {
            Picture p;
            std::vector<std::string> brief, full;
            const int variant = check != nullptr && check->hls ? streamfacts::bestVariant(check->master, 0) : -1;
            if (measured != nullptr && measured->height > 0) {
                p.level = Level::Measured;
                const std::string res = heightText(measured->width, measured->height);
                const std::string codec = quality::codecLabel(measured->videoCodec);
                // i18n-exempt-begin: format names
                const std::string hdr = measured->transfer == "pq" ? "HDR (PQ)" : measured->transfer == "hlg" ? "HLG" : "";
                brief = {res, codec, hdr};
                full = {std::to_string(measured->width) + "\xC3\x97" + std::to_string(measured->height), codec,
                        measured->bitDepth > 0 ? std::to_string(measured->bitDepth) + "-bit" : "", hdr};
                // i18n-exempt-end
            } else if (variant >= 0) {
                const streamfacts::HlsVariant &v = check->master.variants[(size_t) variant];
                p.level = Level::Checked;
                const std::string res = v.height > 0 ? heightText(v.width, v.height) : "";
                // i18n-exempt-begin: format names
                const std::string hdr = v.range == "PQ" ? "HDR (PQ)" : v.range == "HLG" ? "HLG" : "";
                // i18n-exempt-end
                brief = {res, codecOfHls(v.codecs), hdr};
                full = {v.width > 0 && v.height > 0 ? std::to_string(v.width) + "\xC3\x97" + std::to_string(v.height) : res,
                        codecOfHls(v.codecs), hdr, fpsFull(v.fps)};
            } else {
                const std::string res = a.height > 0 ? (a.height >= 2160 ? "4K" : std::to_string(a.height) + "p") : "";
                brief = {res, a.videoCodec, hdrWord(a)};
                std::vector<std::string> kinds;
                // i18n-exempt-begin: format names
                if (a.dolbyVision) kinds.push_back("Dolby Vision");
                if (a.hdr10plus) kinds.push_back("HDR10+");
                else if (a.hdr) kinds.push_back("HDR10");
                if (a.hlg) kinds.push_back("HLG");
                full = {res, a.videoCodec, a.bitDepth > 0 ? std::to_string(a.bitDepth) + "-bit" : ""};
                // i18n-exempt-end
                full.insert(full.end(), kinds.begin(), kinds.end());
                full.push_back(fpsFull(a.fps));
                p.level = join(full).empty() ? Level::Unknown : Level::Stated;
            }
            (void) o;
            p.brief = join(brief, TIGHT);
            p.full = join(full, TIGHT);
            return p;
        }

        std::string codes(const std::vector<std::string> &languages, size_t limit) {
            std::vector<std::string> out;
            for (const auto &l: languages) {
                const std::string c = languageCode(l);
                if (!c.empty() && std::find(out.begin(), out.end(), c) == out.end() && out.size() < limit) {
                    out.push_back(c);
                }
            }
            std::string s;
            for (const auto &c: out) {
                s += (s.empty() ? "" : ", ") + c;
            }
            return s;
        }

        // a problem in one or two words for the row's right side ("" = none)
        std::string problemWord(const sources::StreamOption &o, const quality::Advertised &a,
                                const streamfacts::Check *check, quality::Fit fit) {
            if (check != nullptr) {
                if (check->state == streamfacts::Check::State::Gone) return tr("source.mark_gone");
                if (check->state == streamfacts::Check::State::Refused) return tr("source.mark_refused");
                if (check->state == streamfacts::Check::State::Available && streamchoice::statusClipSize(*check)) {
                    return tr("source.mark_clip");
                }
            }
            if (fit == quality::Fit::Unsupported) return tr("source.mark_unsupported");
            if (a.cache < 0) return tr("source.mark_not_cached");
            if (o.isTorrent() && a.seeders == 0) return tr("source.mark_no_seeders");
            return "";
        }

        std::string releaseText(const sources::StreamOption &o) {
            std::string t = !o.filename.empty() ? o.filename : !o.description.empty() ? o.description : o.name;
            t = t.substr(0, t.find('\n'));
            std::string out;
            for (char ch: t) {
                out += (unsigned char) ch < 0x20 ? ' ' : ch;   // the source's own words, without control characters
            }
            return out.substr(0, 240);
        }
    }

    Row rowOf(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured,
              bool withAddon, Badge badge) {
        Row r;
        const quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
        const streamfacts::Check *check = checkOf(o, c);
        const Picture pic = pictureOf(o, a, check, measured);
        r.picture = pic.brief.empty() ? tr("source.quality_unknown") : pic.brief;
        const int64_t size = check != nullptr && check->size > 0 ? check->size : o.videoSize > 0 ? o.videoSize : a.sizeBytes;
        if (size > 0) {
            r.parts.push_back(sizeText(size));
        }
        if (a.lowQuality) {
            r.parts.push_back(tr("source.low_quality"));   // a cinema recording: worth knowing before anything else
        }
        const std::string audio = codes(a.languages, 3);
        if (!audio.empty()) {
            r.parts.push_back(tr(a.dubbed ? "source.dub" : "source.audio", {audio}));
        }
        if (o.isTorrent()) {
            r.parts.push_back(a.seeders >= 0 ? i18n::count("source.row_seeders", a.seeders) : tr("source.row_torrent"));
        } else if (a.cache > 0) {
            r.parts.push_back(tr("source.row_cached"));
        }
        if (withAddon && !o.addon.empty()) {
            r.parts.push_back(o.addon);
        }
        const quality::Fit fit = measured != nullptr ? quality::Fit::Good : quality::ps4Fit(a, streamchoice::mbpsOf(o, c));
        r.mark = problemWord(o, a, check, fit);
        r.problem = !r.mark.empty();
        if (!r.problem && badge != Badge::None) {
            r.mark = badgeText(badge);
            r.recommended = badge == Badge::Recommended;
        }
        return r;
    }

    Details detailsOf(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured,
                      const Evidence &e) {
        Details d;
        const quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
        const streamfacts::Check *check = checkOf(o, c);
        const std::string notStated = tr("source.not_stated");
        auto field = [&](const char *labelKey, const std::string &value, Level level, bool warning = false,
                         const std::string &unknown = std::string()) {
            Field f;
            f.label = tr(labelKey);
            f.value = value;
            f.level = value.empty() ? Level::Unknown : level;
            f.warning = warning && !value.empty();
            f.unknown = unknown.empty() ? notStated : unknown;
            d.fields.push_back(f);
        };

        // the picture: one kind of source only (never mixed)
        const Picture pic = pictureOf(o, a, check, measured);
        field("source.f.picture", pic.full, pic.level);

        // the bitrate: the server's playlist, the source's own figure, or worked out from size and runtime
        const int variant = check != nullptr && check->hls ? streamfacts::bestVariant(check->master, 0) : -1;
        const double mbps = streamchoice::mbpsOf(o, c);
        if (variant >= 0) {
            const streamfacts::HlsVariant &v = check->master.variants[(size_t) variant];
            field("source.f.bitrate", number((double) (v.average > 0 ? v.average : v.bandwidth) / 1e6, "format.unit_mbps"),
                  Level::Checked);
        } else if (mbps > 0) {
            const bool computed = c.runtimeSeconds >= 60 && (o.videoSize > 0 || a.sizeBytes > 0
                                                              || (check != nullptr && check->size > 0));
            field("source.f.bitrate", (computed ? "\xE2\x89\x88 " : "") + number(mbps, "format.unit_mbps"),
                  computed ? Level::Estimated : Level::Stated, mbps >= HIGH_MBPS);
        } else {
            field("source.f.bitrate", "", Level::Unknown);
        }

        // the size: the server's answer first
        if (check != nullptr && check->size > 0) {
            field("source.f.size", sizeText(check->size), Level::Checked);
        } else {
            const int64_t size = o.videoSize > 0 ? o.videoSize : a.sizeBytes;
            field("source.f.size", size > 0 ? sizeText(size) : "", Level::Stated);
        }

        // the sound
        if (measured != nullptr && !measured->audioCodec.empty()) {
            quality::Verified sound;
            sound.audioCodec = measured->audioCodec;
            sound.audioChannels = measured->audioChannels;
            field("source.f.audio", quality::summary(sound), Level::Measured);
        } else {
            quality::Advertised sound;
            sound.audioCodec = a.audioCodec;
            sound.audioChannels = a.audioChannels;
            sound.atmos = a.atmos;
            field("source.f.audio", quality::summary(sound), Level::Stated);
        }

        // the audio languages: the player's tracks, the server's playlist, or the source's words
        if (measured != nullptr && !measured->audioLanguages.empty()) {
            field("source.f.languages", codes(measured->audioLanguages, 8), Level::Measured);
        } else if (check != nullptr && !check->master.audioLanguages.empty()) {
            field("source.f.languages", codes(check->master.audioLanguages, 8), Level::Checked);
        } else {
            const std::string stated = codes(a.languages, 8);
            field("source.f.languages", stated.empty() ? "" : (a.dubbed ? tr("source.dub", {stated}) : stated), Level::Stated);
        }
        if (!e.audioLanguage.empty()) {
            const std::string code = languageCode(e.audioLanguage);
            switch (e.audio) {
                case langevidence::Audio::Confirmed:
                    field("source.f.my_audio", tr("source.ev.audio_confirmed"), measured != nullptr ? Level::Measured
                                                                                                    : Level::Checked);
                    break;
                case langevidence::Audio::Advertised:
                    field("source.f.my_audio", tr("source.ev.audio_stated"), Level::Stated);
                    break;
                case langevidence::Audio::Inferred:
                    field("source.f.my_audio", tr("source.ev.audio_inferred"), Level::Estimated);
                    break;
                default:
                    field("source.f.my_audio", "", Level::Unknown);
                    break;
            }
            d.fields.back().label = tr("source.f.my_audio", {code});
        }

        // the subtitles: listed languages, then what is known in the viewer's language
        std::vector<std::string> subs = a.subtitleLanguages;
        for (const auto &s: o.subtitles) {
            subs.push_back(s.lang);
        }
        if (measured != nullptr && !measured->subtitleLanguages.empty()) {
            field("source.f.subtitles", codes(measured->subtitleLanguages, 8), Level::Measured);
        } else if (check != nullptr && !check->master.subtitleLanguages.empty()) {
            field("source.f.subtitles", codes(check->master.subtitleLanguages, 8), Level::Checked);
        } else {
            field("source.f.subtitles", codes(subs, 8), Level::Stated);
        }
        if (!e.subtitleLanguage.empty()) {
            const std::string code = languageCode(e.subtitleLanguage);
            switch (e.subtitles) {
                case langevidence::Subtitles::Confirmed:
                    field("source.f.my_subtitles", tr("source.ev.subs_confirmed"), measured != nullptr ? Level::Measured
                                                                                                       : Level::Checked);
                    break;
                case langevidence::Subtitles::ReleaseMatch:
                    field("source.f.my_subtitles", tr("source.ev.subs_release"), Level::Stated);
                    break;
                case langevidence::Subtitles::Advertised:
                    field("source.f.my_subtitles", tr("source.ev.subs_stated"), Level::Stated);
                    break;
                case langevidence::Subtitles::TitleOnly:
                    field("source.f.my_subtitles", tr("source.ev.subs_title"), Level::Estimated);
                    break;
                default:
                    field("source.f.my_subtitles", "", Level::Unknown);
                    break;
            }
            d.fields.back().label = tr("source.f.my_subtitles", {code});
        }

        // how it is delivered: peer to peer (its seeders as the add-on states them), an adaptive stream, a link
        if (o.isTorrent()) {
            const std::string peers = a.seeders >= 0 ? i18n::count("source.row_seeders", a.seeders) : "";
            field("source.f.delivery", join({tr("source.torrent"), peers}, TIGHT), Level::Stated, a.seeders == 0);
        } else if (check != nullptr && check->hls) {
            field("source.f.delivery", tr("source.delivery_hls"), Level::Checked);
        } else {
            field("source.f.delivery", tr("source.delivery_direct"), Level::Stated);
        }
        if (a.cache != 0) {
            Field &f = d.fields.back();
            f.value += TIGHT + tr(a.cache > 0 ? "source.row_cached" : "source.mark_not_cached");
            f.warning |= a.cache < 0;
        }

        // the server's answer (asked only for the first streams, while the sheet is open)
        std::string server;
        bool serverProblem = false;
        if (check != nullptr) {
            switch (check->state) {
                case streamfacts::Check::State::Available:
                    if (streamchoice::statusClipSize(*check)) {
                        server = tr("source.status_clip_size", {sizeText(check->size)});
                        serverProblem = true;
                    } else {
                        server = tr("source.available") + (check->size > 0 ? " (" + sizeText(check->size) + ")" : "");
                    }
                    break;
                case streamfacts::Check::State::Refused:
                    server = tr("source.refused");
                    serverProblem = true;
                    break;
                case streamfacts::Check::State::Gone:
                    server = tr("source.gone");
                    serverProblem = true;
                    break;
                default:
                    break;
            }
        }
        field("source.f.server", server, Level::Checked, serverProblem, tr("source.not_checked"));

        field("source.f.provider", o.addon, Level::Stated);
        field("source.f.release_type", a.lowQuality ? tr("source.low_quality") : a.source, Level::Stated, a.lowQuality);

        // this console: it played here, or what the stated values let expect
        std::string console;
        bool consoleWarning = false;
        Level consoleLevel = Level::Estimated;
        if (measured != nullptr) {
            console = tr("source.console_played");
            consoleLevel = Level::Measured;
        } else {
            switch (quality::ps4Fit(a, mbps)) {
                case quality::Fit::Good:
                    console = a.height > 0 || !a.videoCodec.empty()
                              ? tr(a.videoCodec == "H.264" && a.bitDepth < 10 && a.height <= 1080 ? "quality.hardware"
                                                                                                 : "source.console_good")
                              : "";
                    break;
                case quality::Fit::Demanding:
                    console = tr(native() ? "source.console_good" : "source.console_software");
                    break;
                case quality::Fit::Uncertain:
                    console = tr(native() ? "quality.near_limit" : "quality.uncertain");
                    consoleWarning = true;
                    break;
                case quality::Fit::Unlikely:
                    console = tr(quality::dolbyVisionOnly(a) && (a.height < 2160 || native()) ? "quality.dv_only" : "quality.unlikely");
                    consoleWarning = true;
                    break;
                case quality::Fit::Unsupported:
                    console = tr("quality.unsupported");
                    consoleWarning = true;
                    break;
            }
            if (!console.empty() && mbps >= HIGH_MBPS) {
                console += TIGHT + tr("source.high_bitrate");
                consoleWarning = true;
            }
        }
        field("source.f.console", console, consoleLevel, consoleWarning, tr("source.console_unknown"));
        d.release = releaseText(o);
        return d;
    }
}
