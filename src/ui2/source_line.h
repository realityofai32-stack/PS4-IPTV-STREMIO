// What the source picker writes about one stream (host-testable): the same facts as sourceinfo::rowOf / detailsOf, in the
// new layout's columns. Nothing is invented: what nothing says is left out.
//
// Four different things are kept apart (owner, 2026-12-22) and none of them promises that a stream plays:
//   Server     what its server answered when it was asked (the first streams only)
//   Cache      what the add-on says about a debrid service's cache
//   Delivery   a torrent (with the seeders the add-on states), an adaptive stream or a direct link
//   Console    whether it played here before, or what its stated format lets expect

#ifndef PS4IPTV_UI2_SOURCE_LINE_H
#define PS4IPTV_UI2_SOURCE_LINE_H

#include <string>
#include <vector>

#include "../app/source_info.h"

namespace ui2 {

    enum class StateIcon { None, Alert, Download, Peers, Check, Bolt, Ask, Link };
    enum class Tone { Muted, Secondary, Primary, Warning, Bad };

    struct SourceState {
        std::string text;
        StateIcon icon = StateIcon::None;
        Tone tone = Tone::Muted;
    };

    // languages as short codes: the viewer's own first and apart; more than two: one, and how many more
    struct LanguageLine {
        std::string own;    // "TR" ("" = not among them)
        std::string rest;   // "EN", "+3"
        bool empty() const { return own.empty() && rest.empty(); }
    };

    enum class Tag { None, Playing, LastUsed, Recommended, Best4K };

    struct SourceLine {
        bool bare = false;          // the source states neither resolution nor release: its own words are the row
        std::string name, note;     // bare only
        std::string resolution;     // "4K", "1080p", "" = not stated
        std::string release;        // "WEB-DL"
        std::string format;         // "HEVC · 10-bit · HDR10"
        std::string audio;          // "DD+ 5.1 Atmos"
        LanguageLine audioLanguages, subtitleLanguages;
        std::string size;
        SourceState state;
        bool unusable = false;      // gone, refused, a status clip or a format without a decoder (it stays selectable)
        Tag tag = Tag::None;
    };

    struct SourceFact {
        std::string label, value;
        Tone tone = Tone::Primary;
        bool longName = false;      // a file name: may break after . _ -
    };

    // marks: this row plays now / played last for the title, or the console's suggestion
    SourceLine sourceLine(const sources::StreamOption &option, const streamchoice::Context &context,
                          const quality::Verified *measured, sourceinfo::Badge badge, bool playing, bool lastUsed);

    // the details beside the list, the deciding ones first, the file's name last; only what is known
    std::vector<SourceFact> sourceFacts(const sources::StreamOption &option, const streamchoice::Context &context,
                                        const quality::Verified *measured);

    LanguageLine languageLine(const std::vector<std::string> &languages, const std::string &own);

    // an add-on's mark: the first letter or digit of its name ("?" without one)
    std::string addonMark(const std::string &name);
}

#endif // PS4IPTV_UI2_SOURCE_LINE_H
