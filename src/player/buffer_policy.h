// Next cycle §8.2 / §8.4: buffering by source type, adapted to what is measured while a video plays, and the cause of
// each wait for data.
//
// Kinds (one policy each, never one aggressive policy for all):
//   Live      the stability presets as they are (player/stability.h): latency behind the live edge matters, and the
//             recovery state machine reconnects. Measured and explained, not adapted here.
//   Vod       a film or episode over HTTP(S) (Xtream, Stalker, add-on links, Jellyfin / Emby): the preset's start, then
//             adapted (below).
//   Torrent   the swarm's stream through the local bridge: as Vod; it starts with TORRENT_WAIT s in hand (NG28).
//   Local     the console's storage (Local Media, downloads): no network. A short read-ahead (LOCAL_READAHEAD s, at
//             most LOCAL_MAX_BYTES) leaves memory to the rest; a wait here is the storage's (USB, exFAT).
//
// Adapting (Vod, Torrent), from mpv's own figures (buffer_state.h), every stats sample (about 4 a second):
//   input   the source's rate (raw-input-rate) while mpv is reading (the cache is not full: then the rate says what
//           the source can give; with a full cache the source is at least fast enough and nothing is learnt)
//   media   the video's rate: the bytes ahead / the seconds ahead (exact for what is buffered), or mpv's
//           video-bitrate before enough is buffered
//   ratio   input / media
//   - Read-ahead: the preset's seconds while the source is clearly fast enough (ratio >= COMFORT); while it is not,
//     or after a wait for data, EXTENDED_READAHEAD s. More is read ahead only when it protects playback.
//   - NEXT1-FIX1 §5: the memory for it (demuxer-max-bytes). The preset's 96 MiB (Balanced) holds 120 s only up to
//     6.7 Mbit/s: a 16.6 Mbit/s film stopped at 55 s ahead (tests/next1fix1/preload.cpp, the console's mpv on the PC),
//     and a 60 s outage then made a 17.7 s wait that 192 MiB did not have. While the read-ahead is extended (a film
//     over HTTP: Vod), the budget follows the video's rate: EXTENDED_READAHEAD s of it +10 %, at least the preset's,
//     at most EXTENDED_MAX_BYTES; back to the preset's with the read-ahead. The console's heap had 2560 MB from the
//     system and at most 514 MB in use in the NEXT1 Full run (4K steps): 256 MiB more fits. Not for Torrent (the
//     engine keeps every piece on the console's storage: memory would hold them twice), Live (latency) or Local.
//     mpv's cache-on-disk was measured too and is not used: mpv 0.34.1 never reuses the file's space (demux/cache.c,
//     append-only), so a film grows it by its whole size (a 2 h 16.6 Mbit/s film: ~15 GB on the console's disk).
//   - Resume threshold (cache-pause-wait): at each wait for data, the seconds to hold before playing on. A source
//     slower than the video (ratio < 1) empties the buffer at (1 - ratio) s a second: holding TARGET_RUN * (1 - ratio)
//     s gives about TARGET_RUN s of playback before the next wait (bounded by MAX_WAIT). Repeated waits with a fast
//     enough source (bursts, interruptions) double it. Back to the preset after CALM s without a wait.
//   - The opening (UI8A): the preset holds 3 s (Balanced) or 8 s (Maximum stability) before the first picture moves.
//     Where the source is clearly faster than the film, that much is not needed: the buffer grows while it plays
//     (openingWait). The preset's value is back as soon as it plays, for any wait after that. Films over HTTP only.
// Causes of a wait (and of a picture problem with a full buffer): see Cause. Only rates and seconds are kept: no
// address, name or account (privacy-safe diagnostics). Host-testable: nothing here calls mpv.

#ifndef PS4IPTV_PLAYER_BUFFER_POLICY_H
#define PS4IPTV_PLAYER_BUFFER_POLICY_H

#include <string>

#include "buffer_state.h"
#include "stability.h"

namespace bufferpolicy {

    enum class Kind {
        Live,
        Vod,
        Torrent,
        Local
    };

    const char *kindName(Kind k);

    constexpr double LOCAL_READAHEAD = 20;      // s
    constexpr const char *LOCAL_MAX_BYTES = "32MiB";
    constexpr double TORRENT_WAIT = 8;          // s (NG28: the swarm's bursts)
    constexpr double EXTENDED_READAHEAD = 120;  // s, within demuxer-max-bytes
    constexpr double COMFORT = 2.0;             // input / media at which the preset's read-ahead is enough
    constexpr double TARGET_RUN = 60;           // s of playback wanted after a wait
    constexpr double MAX_WAIT = 30;             // s
    constexpr double CALM = 300;                // s without a wait: back to the preset
    constexpr double REPEAT_WINDOW = 120;       // s: waits closer than this are "repeated"
    constexpr long long EXTENDED_MAX_BYTES = 256LL << 20;   // NEXT1-FIX1 §5: the most read ahead (Vod, extended)

    // the options at the open (all of them: nothing leaks from the previous video)
    stability::Options startOptions(Kind k, StabilityPreset preset);

    // the preset's own values
    double presetReadahead(Kind k, StabilityPreset preset);

    double presetWait(Kind k, StabilityPreset preset);

    // UI8A: the seconds to hold before the first picture moves, when the source gives `ratio` times the film's rate
    double openingWait(StabilityPreset preset, double ratio);

    // NEXT1-FIX1 §5: the preset's read-ahead memory (demuxer-max-bytes) in bytes
    long long presetMaxBytes(Kind k, StabilityPreset preset);

    enum class Cause {
        None,
        Starting,        // the first pictures of an open
        Seeking,         // just after a seek (mpv reads from the new place)
        NetworkSlow,     // data arrives, slower than the video needs (the connection or the server's rate)
        SourceStopped,   // no data at all for a while: the connection or the server stopped sending
        PeersSlow,       // torrent: the swarm delivers slower than the video needs
        StorageSlow,     // a local file: the storage did not keep up
        Decoder          // the buffer is full but pictures are dropped or late: decoding / processing, not the network
    };

    const char *causeName(Cause c);      // for logs ("network slow", ...)

    const char *causeKey(Cause c);       // i18n key ("buffer.cause.network", ...)

    struct Sample {
        double now = 0;
        double position = 0;
        bool started = false;        // a first picture of this open
        bool cachePaused = false;    // mpv paused-for-cache
        bufferstate::CacheState cache;
        double videoBitrate = 0;     // bits / s (mpv video-bitrate), 0: not known
        long long dropped = 0;       // mpv frame-drop-count (cumulative)
        long long decoderDrops = 0;  // mpv decoder-frame-drop-count (cumulative)
        double sourceBits = 0;       // UI8A: bits / s from the source now, where the app reads it itself (0: not known)
        double averageBits = 0;      // UI8A: the file's size over its length (0: not known)
    };

    struct Decision {
        bool readaheadChanged = false, waitChanged = false, bytesChanged = false;
        double readahead = 0;        // cache-secs
        double wait = 0;             // cache-pause-wait
        long long maxBytes = 0;      // NEXT1-FIX1 §5: demuxer-max-bytes
    };

    class Adaptive {
    public:
        void begin(Kind k, StabilityPreset preset, double now);

        void seeked(double now);

        Decision update(const Sample &s);

        // UI8A: the first pictures have not moved yet (update() is wanted more often)
        bool opening() const { return opens && k == Kind::Vod; }

        Kind kind() const { return k; }

        Cause cause() const { return current; }           // now (None while playing well)

        Cause lastWaitCause() const { return lastCause; }

        int waits() const { return waitCount; }

        double waitedSeconds() const { return waitedTotal; }

        double inputBits() const { return input; }        // bits / s, 0: not measured

        double mediaBits() const { return media; }        // bits / s, 0: not known

        double ratio() const { return input > 0 && media > 0 ? input / media : 0; }

        double readahead() const { return readaheadNow; }

        double wait() const { return waitNow; }

        long long maxBytes() const { return bytesNow; }

        // one line for the log and the information panel (rates, seconds, cause; nothing identifying)
        std::string summary() const;

    private:
        Cause classify(const Sample &s) const;

        Kind k = Kind::Vod;
        StabilityPreset preset = StabilityPreset::Balanced;
        double openedAt = 0, seekAt = -1e9;
        double input = 0, media = 0;
        double readaheadNow = 0, waitNow = 0;
        long long bytesNow = 0;
        bool opens = true;
        bool paused = false;
        double pausedSince = 0, lastWaitAt = -1e9, noDataSince = -1;
        double endSeen = -1, endMovedAt = 0;   // the cache's end (cache-end) and when it last moved
        int waitCount = 0, repeated = 0;
        double waitedTotal = 0;
        Cause current = Cause::None, lastCause = Cause::None;
        long long dropsSeen = -1;
        double dropWindowAt = 0;
        long long dropWindowStart = 0;
        bool dropping = false;
    };
}

#endif // PS4IPTV_PLAYER_BUFFER_POLICY_H
