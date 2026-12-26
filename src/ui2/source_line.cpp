#include <algorithm>
#include <cctype>

#include "source_line.h"
#include "../app/stream_texts.h"
#include "../core/utf8.h"
#include "../i18n/i18n.h"
#include "../player/tracks.h"

using i18n::tr;

namespace ui2 {

    namespace {
        const char *const DOT = " \xC2\xB7 ";   // as source_info.cpp joins its parts

        std::vector<std::string> split(const std::string &text, const std::string &by) {
            std::vector<std::string> out;
            size_t at = 0;
            while (at <= text.size()) {
                const size_t next = std::min(text.find(by, at), text.size());
                if (next > at) {
                    out.push_back(text.substr(at, next - at));
                }
                at = next + by.size();
            }
            return out;
        }

        std::string join(const std::vector<std::string> &parts) {
            std::string out;
            for (const auto &p: parts) {
                if (!p.empty()) {
                    out += (out.empty() ? "" : DOT) + p;
                }
            }
            return out;
        }

        const streamfacts::Check *checkOf(const sources::StreamOption &o, const streamchoice::Context &c) {
            if (c.checks == nullptr) {
                return nullptr;
            }
            auto it = c.checks->find(o.url);
            return it == c.checks->end() ? nullptr : &it->second;
        }

        // "1080p", "4K"
        bool isResolution(const std::string &t) {
            return t == "4K" || (t.size() >= 4 && t.back() == 'p' && std::all_of(t.begin(), t.end() - 1, [](unsigned char ch) {
                return std::isdigit(ch);
            }));
        }

        bool isHdr(const std::string &t) {
            return t == "Dolby Vision" || t == "HDR10+" || t == "HDR10" || t == "HLG" || t == "HDR (PQ)";   // i18n-exempt: format names
        }

        bool isFps(const std::string &t) { return t.size() > 4 && t.compare(t.size() - 4, 4, " fps") == 0; }   // i18n-exempt: a unit

        // emoji and what joins them: the fonts have none of them (they would be drawn as empty boxes)
        std::string withoutPictures(const std::string &text) {
            std::string out;
            bool people = false;   // after the seeders' picture: their number, which the state says in words
            for (char32_t cp: utf8::decode(text)) {
                if (people && ((cp >= '0' && cp <= '9') || cp == ' ')) {
                    continue;
                }
                if (people && !out.empty() && out.back() != ' ') {
                    out += ' ';
                }
                people = cp == 0x1F464 || cp == 0x1F465;
                if (cp >= 0x1F000 || cp == 0xFE0F || cp == 0x200D || cp == 0x20E3) {
                    cp = ' ';
                }
                if (cp != ' ' || (!out.empty() && out.back() != ' ')) {
                    out += utf8::encode(cp);
                }
            }
            while (!out.empty() && out.back() == ' ') out.pop_back();
            return out;
        }

        // the source's own text, a line at a time, without control characters and pictures
        std::vector<std::string> ownLines(const std::string &text) {
            std::vector<std::string> out;
            for (std::string line: split(text, "\n")) {
                for (char &ch: line) {
                    if ((unsigned char) ch < 0x20) ch = ' ';
                }
                line = withoutPictures(line);
                if (!line.empty()) {
                    out.push_back(line);
                }
            }
            return out;
        }

        // what a source without resolution and release says of itself: its name, then the rest
        void bareTexts(const sources::StreamOption &o, std::string &name, std::string &rest) {
            std::vector<std::string> lines;
            for (const std::string *t: {&o.filename, &o.description, &o.name}) {
                for (const std::string &l: ownLines(*t)) {
                    if (l != o.addon && std::find(lines.begin(), lines.end(), l) == lines.end()) {
                        lines.push_back(l);
                    }
                }
            }
            name = lines.empty() ? (o.addon.empty() ? tr("source.quality_unknown") : o.addon) : lines[0];
            rest = lines.size() > 1 ? join(std::vector<std::string>(lines.begin() + 1, lines.end())) : "";
        }

        struct Known {
            quality::Advertised a;
            const streamfacts::Check *check = nullptr;
            std::vector<std::string> audio, subtitles;   // languages, from the best-trusted source only
            quality::Fit fit = quality::Fit::Good;
            bool clip = false;
        };

        Known know(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured) {
            Known k;
            k.a = streamtexts::parse(o.name, o.description, o.filename);
            k.check = checkOf(o, c);
            k.audio = measured != nullptr && !measured->audioLanguages.empty() ? measured->audioLanguages
                      : k.check != nullptr && !k.check->master.audioLanguages.empty() ? k.check->master.audioLanguages
                                                                                    : k.a.languages;
            if (measured != nullptr && !measured->subtitleLanguages.empty()) {
                k.subtitles = measured->subtitleLanguages;
            } else if (k.check != nullptr && !k.check->master.subtitleLanguages.empty()) {
                k.subtitles = k.check->master.subtitleLanguages;
            } else {
                k.subtitles = k.a.subtitleLanguages;
                for (const auto &s: o.subtitles) {
                    k.subtitles.push_back(s.lang);
                }
            }
            k.fit = measured != nullptr ? quality::Fit::Good : quality::ps4Fit(k.a, streamchoice::mbpsOf(o, c));
            k.clip = k.check != nullptr && k.check->state == streamfacts::Check::State::Available
                     && streamchoice::statusClipSize(*k.check);
            return k;
        }

        SourceState stateOf(const sources::StreamOption &o, const Known &k, bool &unusable) {
            using State = streamfacts::Check::State;
            const State answer = k.check != nullptr ? k.check->state : State::Unknown;
            unusable = answer == State::Gone || answer == State::Refused || k.clip || k.fit == quality::Fit::Unsupported;
            if (answer == State::Gone) return {tr("source.gone"), StateIcon::Alert, Tone::Bad};
            if (answer == State::Refused) return {tr("source.mark_refused"), StateIcon::Alert, Tone::Bad};
            if (k.clip) return {tr("source.mark_clip"), StateIcon::Alert, Tone::Bad};
            if (k.fit == quality::Fit::Unsupported) return {tr("source.mark_unsupported"), StateIcon::Alert, Tone::Bad};
            if (k.a.cache < 0) return {tr("source.mark_not_cached"), StateIcon::Download, Tone::Warning};
            if (o.isTorrent() && k.a.seeders == 0) return {tr("source.mark_no_seeders"), StateIcon::Peers, Tone::Warning};
            // the server's answer is an answer, not a promise that the stream plays: never the colour of success
            if (answer == State::Available) return {tr("source.available"), StateIcon::Check, Tone::Secondary};
            if (k.a.cache > 0) return {tr("source.row_cached"), StateIcon::Bolt, Tone::Secondary};
            if (o.isTorrent()) {
                return k.a.seeders > 0 ? SourceState{i18n::count("source.row_seeders", k.a.seeders), StateIcon::Peers, Tone::Secondary}
                                       : SourceState{tr("source.row_torrent"), StateIcon::Ask, Tone::Muted};
            }
            return {tr("source.delivery_direct"), StateIcon::Link, Tone::Muted};
        }

        std::string names(const std::vector<std::string> &languages) {
            std::vector<std::string> out;
            for (const auto &l: languages) {
                std::string n = tracks::languageName(l);
                if (n.empty()) {
                    n = sourceinfo::languageCode(l);   // "MULTI"
                }
                if (!n.empty() && std::find(out.begin(), out.end(), n) == out.end()) {
                    out.push_back(n);
                }
            }
            std::string s;
            for (const auto &n: out) {
                s += (s.empty() ? "" : ", ") + n;
            }
            return s;
        }
    }

    LanguageLine languageLine(const std::vector<std::string> &languages, const std::string &own) {
        std::vector<std::string> codes;
        for (const auto &l: languages) {
            const std::string c = sourceinfo::languageCode(l);
            if (!c.empty() && std::find(codes.begin(), codes.end(), c) == codes.end()) {
                codes.push_back(c);
            }
        }
        LanguageLine out;
        const std::string mine = own.empty() ? "" : sourceinfo::languageCode(own);
        auto at = std::find(codes.begin(), codes.end(), mine);
        if (!mine.empty() && at != codes.end()) {
            out.own = mine;
            codes.erase(at);
        }
        const size_t shown = out.own.empty() ? 0 : 1;
        if (shown + codes.size() <= 2) {
            for (const auto &c: codes) {
                out.rest += (out.rest.empty() ? "" : " ") + c;
            }
        } else {
            out.rest = shown ? "+" + std::to_string(codes.size()) : codes[0] + " +" + std::to_string(codes.size() - 1);
        }
        return out;
    }

    std::string addonMark(const std::string &name) {
        for (char32_t cp: utf8::decode(name)) {
            if (cp < 0x80 ? std::isalnum((int) cp) != 0 : cp >= 0xC0 && cp != 0xFFFD && !(cp >= 0x2000 && cp < 0x2C00) && cp < 0x1F000) {
                return utf8::encode(cp < 0x80 ? (char32_t) std::toupper((int) cp) : cp);
            }
        }
        return "?";
    }

    SourceLine sourceLine(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured,
                          sourceinfo::Badge badge, bool playing, bool lastUsed) {
        const Known k = know(o, c, measured);
        const sourceinfo::Details d = sourceinfo::detailsOf(o, c, measured, {});
        const std::vector<std::string> brief = split(sourceinfo::rowOf(o, c, measured, false, badge).picture, DOT);
        SourceLine s;
        if (!brief.empty() && isResolution(brief[0])) {
            s.resolution = brief[0];
        }
        std::vector<std::string> format;
        for (const auto &f: d.fields) {
            if (f.label == tr("source.f.picture")) {
                const std::vector<std::string> parts = split(f.value, DOT);
                for (size_t i = 0; i < parts.size(); i++) {
                    const bool pixels = i == 0 && (isResolution(parts[i]) || parts[i].find("\xC3\x97") != std::string::npos);
                    if (!pixels && !isFps(parts[i])) {
                        format.push_back(parts[i] == "Dolby Vision" ? "DV" : parts[i]);   // i18n-exempt: format names
                    }
                }
            } else if (f.label == tr("source.f.size")) {
                s.size = f.value;
            } else if (f.label == tr("source.f.audio")) {
                s.audio = f.value;
            }
        }
        s.format = join(format);
        s.release = k.a.lowQuality ? tr("source.low_quality") : k.a.source;
        s.audioLanguages = languageLine(k.audio, tracks::normalizeLanguage(c.audioLanguage));
        s.subtitleLanguages = languageLine(k.subtitles, tracks::normalizeLanguage(c.subtitleLanguage));
        s.state = stateOf(o, k, s.unusable);
        s.bare = s.resolution.empty() && s.release.empty() && s.format.empty();
        if (s.bare) {
            bareTexts(o, s.name, s.note);
            if (s.note.empty()) {
                s.note = tr("source.quality_unknown");
            }
        }
        s.tag = playing ? Tag::Playing : lastUsed ? Tag::LastUsed
                : s.unusable ? Tag::None   // a stream found wrong is never suggested
                : badge == sourceinfo::Badge::Recommended ? Tag::Recommended
                : badge == sourceinfo::Badge::Best4K ? Tag::Best4K : Tag::None;
        return s;
    }

    std::vector<SourceFact> sourceFacts(const sources::StreamOption &o, const streamchoice::Context &c,
                                        const quality::Verified *measured) {
        const Known k = know(o, c, measured);
        sourceinfo::Evidence ev;
        ev.audioLanguage = tracks::normalizeLanguage(c.audioLanguage);
        ev.subtitleLanguage = tracks::normalizeLanguage(c.subtitleLanguage);
        const streamchoice::LanguageFacts lf = streamchoice::languageFacts(o, k.a, c);
        ev.audio = lf.audio;
        ev.subtitles = lf.subtitles;
        const sourceinfo::Details d = sourceinfo::detailsOf(o, c, measured, ev);
        auto field = [&d](const std::string &label) -> const sourceinfo::Field * {
            for (const auto &f: d.fields) {
                if (f.label == label && !f.value.empty()) {
                    return &f;
                }
            }
            return nullptr;
        };
        std::vector<SourceFact> out;
        auto add = [&out](const std::string &label, const std::string &value, Tone tone = Tone::Primary) {
            if (!value.empty()) {
                out.push_back({label, value, tone, false});
            }
        };
        auto same = [&](const char *key) {
            if (const sourceinfo::Field *f = field(tr(key))) {
                add(f->label, f->value, f->warning ? Tone::Warning : Tone::Primary);
            }
        };
        const std::string cached = std::string(DOT) + tr(k.a.cache > 0 ? "source.row_cached" : "source.mark_not_cached");
        if (const sourceinfo::Field *f = field(tr("source.f.server"))) {
            add(f->label, f->value, f->warning ? Tone::Bad : Tone::Primary);
        }
        if (k.a.cache != 0) {
            add(tr("ui2.f.cache"), tr(k.a.cache > 0 ? "ui2.cache_yes" : "source.not_cached"),
                k.a.cache > 0 ? Tone::Primary : Tone::Warning);
        }
        if (const sourceinfo::Field *f = field(tr("source.f.delivery"))) {
            std::string v = f->value;
            if (k.a.cache != 0 && v.size() > cached.size() && v.compare(v.size() - cached.size(), cached.size(), cached) == 0) {
                v.resize(v.size() - cached.size());   // the cache has its own line above
            }
            add(f->label, v, o.isTorrent() && k.a.seeders == 0 ? Tone::Warning : Tone::Primary);
        }
        std::vector<std::string> picture, hdr;
        if (const sourceinfo::Field *f = field(tr("source.f.picture"))) {
            for (const auto &p: split(f->value, DOT)) {
                (isHdr(p) ? hdr : picture).push_back(p);
            }
        }
        const std::string release = k.a.lowQuality ? tr("source.low_quality") : k.a.source;
        if (!release.empty()) {
            picture.insert(picture.begin() + (picture.empty() ? 0 : 1), release);
        }
        add(tr("source.f.picture"), picture.empty() ? tr("source.quality_unknown") : join(picture),
            picture.empty() ? Tone::Secondary : k.a.lowQuality ? Tone::Warning : Tone::Primary);
        add("HDR", join(hdr));   // i18n-exempt: a format name
        same("source.f.audio");
        add(tr("source.f.languages"), names(k.audio));
        if (lf.audio == langevidence::Audio::Inferred && !ev.audioLanguage.empty()) {
            const std::string label = tr("source.f.my_audio", {sourceinfo::languageCode(ev.audioLanguage)});
            if (const sourceinfo::Field *f = field(label)) add(label, f->value, Tone::Secondary);
        }
        add(tr("source.f.subtitles"), names(k.subtitles));
        if ((lf.subtitles == langevidence::Subtitles::ReleaseMatch || lf.subtitles == langevidence::Subtitles::TitleOnly)
            && !ev.subtitleLanguage.empty()) {   // subtitle add-ons' offers: not in the stream's own list
            const std::string label = tr("source.f.my_subtitles", {sourceinfo::languageCode(ev.subtitleLanguage)});
            if (const sourceinfo::Field *f = field(label)) add(label, f->value, Tone::Secondary);
        }
        same("source.f.size");
        same("source.f.bitrate");
        same("source.f.console");
        same("source.f.provider");
        std::string name, rest;
        bareTexts(o, name, rest);
        const bool bare = k.a.height <= 0 && k.a.source.empty() && !k.a.lowQuality;
        if (!d.release.empty()) {
            out.push_back({tr(bare ? "ui2.f.name" : "source.f.release"), withoutPictures(d.release), Tone::Primary, true});
        }
        if (bare && !rest.empty()) {
            add(tr("ui2.f.description"), rest, Tone::Secondary);
        }
        return out;
    }
}
