// What the source list says about one stream (host-testable). Each text says where it comes from, and nothing is
// invented: a missing value is left out, and a stream that says nothing shows "Quality unknown".
//   title   the picture: resolution, codec, HDR, frame rate, bitrate. From the best-trusted source only (measured
//           while playing here, else the server's playlist, else what the source claims): they are never mixed. A
//           bitrate worked out from size / runtime is marked "≈".
//   detail  what only the source can say before it plays: audio, languages, subtitles, size, release type, add-on
//   status  the server's answer (when it was asked), then how well this console can be expected to play it

#ifndef PS4IPTV_APP_SOURCE_INFO_H
#define PS4IPTV_APP_SOURCE_INFO_H

#include <string>
#include <vector>

#include "language_evidence.h"
#include "stream_choice.h"

namespace sourceinfo {

    struct Info {
        std::string title;
        std::string detail;
        std::string status;
        streamfacts::Trust trust = streamfacts::Trust::Unknown;   // of the title
        bool problem = false;                                     // gone, refused, or not playable here
    };

    Info describe(const sources::StreamOption &option, const streamchoice::Context &context,
                  const quality::Verified *measured, bool withAddon);

    // "Measured here" / "Checked with the server" / "Stated by the source" / ""
    std::string trustText(streamfacts::Trust trust);

    // 1.0.0: what the source lists mark (never a promise that a stream plays, and nothing is hidden or blocked)
    //   Recommended  the console ranking's first (streamchoice::rank without the viewer's languages: this console's fit,
    //                resolution, bitrate, what played and failed lately), when it states a resolution and the console
    //                can be expected to play it (quality::Fit Good or Demanding)
    //   Best4K       when the recommended one is no 4K stream: the first 4K stream (2160 lines or more) of that ranking
    //                that this build can decode (not Fit::Unsupported): for a viewer who wants 4K anyway
    // Only when there is more than one stream. One entry per position of `order` (1.1.0: the marks never move a row).
    enum class Badge { None, Recommended, Best4K };
    // context: for the bitrates (nullptr: only what the streams state)
    std::vector<Badge> badges(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order,
                              const streamchoice::Context *context = nullptr);

    // "Recommended for PS4" / "Best 4K option" / ""
    std::string badgeText(Badge badge);

    // a short display code of a language: "tur" -> "TR", "eng" -> "EN", "mul" -> "MULTI"
    std::string languageCode(const std::string &iso);

    // ---------------------------------------------------------------- NEXT2 §6: the redesigned source sheet
    // A row says only short facts, each kept whole: the sheet leaves out the parts that do not fit (the last first),
    // it never cuts one. Everything known is in the details panel of the focused row, every field with where it comes
    // from; a field nothing states says so ("Not stated"), it is never filled in.

    // where a value comes from (the panel's tag)
    enum class Level {
        Measured,    // the player measured it when this stream played here
        Checked,     // the server's answer or its HLS playlist
        Stated,      // the source's own words (name, description, file name, the add-on's fields)
        Estimated,   // worked out from stated values (a bitrate from size and runtime, how this console copes)
        Unknown      // nothing says it
    };

    // "Measured" / "Checked" / "Stated" / "Estimated" / "" (short tags)

    struct Row {
        std::string picture;               // resolution · codec · HDR kind, or "Quality unknown"
        std::vector<std::string> parts;    // by importance: size, audio languages, delivery, add-on (short, each whole)
        std::string mark;                  // the right side: a problem's short word, else the badge ("" none)
        bool problem = false;              // gone, refused, a status clip, not cached, no seeders, not playable here
        bool recommended = false;          // the mark is the Recommended badge
    };

    struct Field {
        std::string label;
        std::string value;                 // "" = unknown (the panel shows `unknown`)
        std::string unknown;               // what an unknown value says ("Not stated", "Not checked")
        Level level = Level::Unknown;
        bool warning = false;
    };

    struct Details {
        std::vector<Field> fields;         // a fixed order; every field present
        std::string release;               // the release / file name as the source wrote it ("" = none)
    };

    // the viewer's languages and what is known about them in this stream (app/language_evidence.h)
    struct Evidence {
        std::string audioLanguage, subtitleLanguage;   // normalized; "" = no preference (the field is left out)
        langevidence::Audio audio = langevidence::Audio::Unknown;
        langevidence::Subtitles subtitles = langevidence::Subtitles::Unknown;
    };

    Row rowOf(const sources::StreamOption &option, const streamchoice::Context &context, const quality::Verified *measured,
              bool withAddon, Badge badge);

    Details detailsOf(const sources::StreamOption &option, const streamchoice::Context &context,
                      const quality::Verified *measured, const Evidence &evidence);
}

#endif // PS4IPTV_APP_SOURCE_INFO_H
