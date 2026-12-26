// Which of a title's streams plays (host-testable, no platform calls). Several add-ons answer for one title
// (stremio-core's model: every add-on of the collection that answers `stream` for the type and id); their streams
// are merged in the account's layout and the choice remembers what played.
//
// 1.1.0 (owner): the viewer picks. A title starts without asking only from what it continues from (continuing():
//   1. the stream that played last for this title: same add-on, same name / description / file name, the same file,
//      so a resume position stays valid; 2. an episode: the add-on and binge group of the stream the series played
//      last, like Stremio's "binge group"; 3. the series' season pack). Otherwise, or when that stream is gone or
//      cannot be opened, the player opens the source sheet. The lists keep the account's order (order()); the
//      console's ranking (rank(): fit, resolution, bitrate, what failed lately) only marks rows (sourceinfo::badges).
//   Reliability     what went wrong lately (this app run only): an add-on whose streams failed, a network that could not
//                   keep up with a bitrate. Both only lower a stream in the console's ranking (the marks).
//   Relinks         a link refused or gone while it played (it expired): the add-ons are asked again for a fresh one,
//                   at the same position
//
// Nothing here stores or logs an address.

#ifndef PS4IPTV_APP_STREAM_CHOICE_H
#define PS4IPTV_APP_STREAM_CHOICE_H

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <functional>

#include "language_evidence.h"
#include "source_types.h"
#include "../iptv/stream_quality.h"

namespace streamchoice {

    // streams kept for a title, all add-ons together. NEXT4 §8: was 60, which cut every real answer (the owner saw
    // "60 sources" for every title; Torrentio alone answers up to ~500). Now only a memory bound: 12 add-ons x
    // StremioService::MAX_STREAM_OPTIONS can exceed it, keepBalanced then decides (and the log says so).
    constexpr size_t MAX_OPTIONS = 3000;

    // what is remembered about a stream that played (never its address)
    struct Remembered {
        std::string addon;        // the add-on's manifest id
        std::string key;          // quality::streamKey(name, description, filename)
        std::string bingeGroup;   // "" = none
        std::string torrent;      // NG27: a torrent's info-hash (lower-case hex; "" = not a torrent): a season pack's
                                  // next episode comes from the same torrent
        bool manual = false;      // picked by hand (Options > Source, the details page's Sources)
        int64_t at = 0;           // unix time
    };

    // the key a stream is remembered by
    std::string keyOf(const sources::StreamOption &o);

    // the key a hand-picked stream is known by in the player (VodItem::pickedStream): its add-on and keyOf()
    std::string pickKey(const sources::StreamOption &o);

    Remembered remember(const sources::StreamOption &o, bool manual, int64_t now);

    // adds `found` (one add-on's answer, in its order) to `all`, after the add-ons before it (1.1.0: the account's
    // layout). An add-on's own repeat of an address is merged; another add-on's stream with an address already
    // listed keeps its own row (its torrent's trackers / peers joined both ways). Over MAX_OPTIONS together,
    // keepBalanced chooses which stay (a memory bound, in the list's own order)
    struct MergeCounts {
        size_t added = 0;        // rows added
        size_t duplicates = 0;   // an address the same add-on already listed (merged)
        size_t shared = 0;       // 1.1.0: an address another add-on also lists (kept as this add-on's own row)
        size_t dropped = 0;      // over MAX_OPTIONS (keepBalanced): 0 in every answer seen so far
    };

    MergeCounts merge(std::vector<sources::StreamOption> &all, const std::vector<sources::StreamOption> &found);

    // 1.0.0: the streams kept when there are more than `cap` (indices into `options`, in their order). An add-on
    // lists its best picture first: Torrentio answered John Wick 3 (2026-12-12) with 482 streams, the first 83 of
    // them 4K, so the first 60 left only 4K, which this console plays least well, and no 1080p. Each resolution keeps
    // a share instead, in the add-on's own order within it: per round 3 of 1080p, 2 of 4K (1440p and above), 2 of
    // 720p, 1 below 720p and 1 that says none; a resolution with fewer leaves its room to the others.
    std::vector<size_t> keepBalanced(const std::vector<sources::StreamOption> &options, size_t cap);

    constexpr double NETWORK_MEMORY = 1800;      // seconds a stalled network's limit is kept
    constexpr int MAX_RELINKS = 4;               // fresh links per item
    constexpr double RELINK_AFTER = 5;           // seconds of playback before a lost link counts as expired

    class Reliability {

    public:

        void failed(const std::string &addonId);

        void played(const std::string &addonId);   // takes one failure back

        double penalty(const std::string &addonId) const;

        // playback stalled while data arrived at `mbps`: streams above it are ranked lower for a while. Slower than
        // any film (< 0.3) says nothing about the network and is ignored.
        void stalled(double mbps, double now);

        // Mbit/s (0 = nothing known)
        double limitMbps(double now) const;

    private:

        std::map<std::string, int> failures;
        double limit = 0;
        double limitAt = 0;
    };

    class Relinks {

    public:

        void reset() { used = 0; }

        // linkLost: HTTP 401 / 403 / 404 / 410; playedSeconds: since this link was opened. true = ask for a fresh one.
        bool allow(bool linkLost, double playedSeconds);

    private:

        int used = 0;
    };

    // what the order depends on besides the streams themselves
    struct Context {
        std::string audioLanguage;
        std::string subtitleLanguage;
        double runtimeSeconds = 0;                     // of the title (0 = unknown): bitrate = size / runtime
        quality::Preference preference = quality::Preference::Balanced;
        const Reliability *reliability = nullptr;
        double now = 0;
        // what servers answered (by option address): a stream that is gone or refused goes last
        const std::map<std::string, streamfacts::Check> *checks = nullptr;
        // NEXT1-FIX1 §3: the viewer's audio / subtitle languages count with how sure each is (langevidence::points).
        // NEXT3 §12: always (the sheet's "Best for this console" order is gone: one automatic order)
        bool subtitlesAlways = false;   // the subtitle mode shows them even with audio in the viewer's language
        const langevidence::TitleSubtitles *titleSubtitles = nullptr;   // subtitle add-ons' answer (nullptr: not asked)
        // what the player measured when a stream played here (nullptr: it did not); empty: never asked
        std::function<const quality::Verified *(const sources::StreamOption &)> measured;
    };

    // NEXT1-FIX1 §3: what is known about one stream in the viewer's languages
    struct LanguageFacts {
        langevidence::Audio audio = langevidence::Audio::Unknown;
        langevidence::Subtitles subtitles = langevidence::Subtitles::Unknown;
        bool dubbed = false;
        double points = 0;   // what the languages add to the automatic order
    };

    LanguageFacts languageFacts(const sources::StreamOption &option, const quality::Advertised &advertised,
                                const Context &context);

    // a stream's estimated average bitrate in Mbit/s (a checked size first, then the claimed one; 0 = unknown)
    double mbpsOf(const sources::StreamOption &option, const Context &context);

    // NG27: how much lower a torrent ranks than a direct link saying the same (0 for a direct link): a torrent needs
    // peers and takes longer to start; few seeders (as its add-on states them) lower it more
    double torrentPenalty(const sources::StreamOption &o, const quality::Advertised &a);

    // 1.1.0: the order every list shows and plays from: the account's add-on order, each add-on's streams as it sent
    // them (identity over the merged list). Languages and the console's fit never change it.
    std::vector<size_t> order(const std::vector<sources::StreamOption> &options, const Context &context);

    // the console's ranking (quality::rank over what each says, with its subtitle files' languages when the context
    // has them): only for the marks (sourceinfo::badges: "Recommended for PS4", "Best 4K option") and the details
    // page's summary; never the order of a list
    std::vector<size_t> rank(const std::vector<sources::StreamOption> &options, const Context &context);

    // 1.1.0: the stream this title continues from (the one that played for it; for an episode, the series' release or
    // season pack); options.size() when none of them is among the options. Nothing automatic: no stream remembered
    // means the viewer picks one (the player opens the source sheet).
    size_t continuing(const std::vector<sources::StreamOption> &options, const Remembered *item, const Remembered *series);

    // The stream that starts without asking. `current` (the one playing before a reconnect) and `picked` (by hand), as
    // pickKey() writes them, come first; what the title is remembered by only counts when neither was chosen for this
    // playback, or when it is that very stream (it played: its release may go on in the series). A stream the viewer
    // turned away from never comes back because its add-on answers sooner (console, UI2B: 76 was picked, 5 played).
    size_t wanted(const std::vector<sources::StreamOption> &options, const std::string &current, const std::string &picked,
                  const Remembered *item, const Remembered *series);

    // something is remembered that continuing() could find
    bool remembersAny(const Remembered *item, const Remembered *series);

    // the options already tried: by address, and by what they say about themselves (a fresh link of the same stream
    // has another address) when only one option says that
    std::set<size_t> triedOptions(const std::vector<sources::StreamOption> &options,
                                  const std::set<std::string> &urls, const std::set<std::string> &keys);

    // NG21: an add-on's status clip instead of the film. Debrid add-ons answer a stream they cannot deliver yet (not
    // cached, a failed download, a refused account) with a short video of their own ("downloading", "failed access":
    // Torrentio's static/videos, Comet's status_videos), and that clip plays without an error.
    //   by its size: what the server answered is under STATUS_CLIP_BYTES (no film or episode is that small)
    //   by its length once open: under STATUS_CLIP_SECONDS while the title runs 10 minutes or more; half of it when
    //   the title's runtime is not known
    constexpr int64_t STATUS_CLIP_BYTES = 20LL * 1024 * 1024;
    constexpr double STATUS_CLIP_SECONDS = 90;
    bool statusClipSize(const streamfacts::Check &check);
    bool statusClipLength(double durationSeconds, double runtimeSeconds);
}

#endif // PS4IPTV_APP_STREAM_CHOICE_H
