#include "buffer_policy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bufferpolicy {

    const char *kindName(Kind k) {
        switch (k) {
            case Kind::Live:
                return "live";
            case Kind::Torrent:
                return "torrent";
            case Kind::Local:
                return "local";
            default:
                return "vod";
        }
    }

    const char *causeName(Cause c) {
        switch (c) {
            case Cause::Starting:
                return "starting";
            case Cause::Seeking:
                return "seeking";
            case Cause::NetworkSlow:
                return "network slower than the video";
            case Cause::SourceStopped:
                return "source stopped sending";
            case Cause::PeersSlow:
                return "torrent peers slower than the video";
            case Cause::StorageSlow:
                return "storage slow";
            case Cause::Decoder:
                return "decoding behind (buffer full)";
            default:
                return "none";
        }
    }

    const char *causeKey(Cause c) {
        switch (c) {
            case Cause::Starting:
                return "buffer.cause.starting";
            case Cause::Seeking:
                return "buffer.cause.seeking";
            case Cause::NetworkSlow:
                return "buffer.cause.network";
            case Cause::SourceStopped:
                return "buffer.cause.stopped";
            case Cause::PeersSlow:
                return "buffer.cause.peers";
            case Cause::StorageSlow:
                return "buffer.cause.storage";
            case Cause::Decoder:
                return "buffer.cause.decoder";
            default:
                return "buffer.cause.none";
        }
    }

    double presetReadahead(Kind k, StabilityPreset p) {
        if (k == Kind::Local) {
            return LOCAL_READAHEAD;
        }
        return p == StabilityPreset::Fast ? 10 : p == StabilityPreset::MaxStability ? 60 : 30;
    }

    double presetWait(Kind k, StabilityPreset p) {
        if (k == Kind::Local) {
            return 1;
        }
        if (k == Kind::Torrent) {
            return TORRENT_WAIT;
        }
        return p == StabilityPreset::Fast ? 1 : p == StabilityPreset::MaxStability ? 8 : 3;
    }

    double openingWait(StabilityPreset p, double ratio) {
        const double base = presetWait(Kind::Vod, p);
        if (p == StabilityPreset::MaxStability) {
            return ratio >= 3 ? 2 : ratio >= 2 ? 3 : ratio >= 1.4 ? 5 : base;
        }
        return std::min(base, ratio >= 2 ? 1.0 : ratio >= 1.4 ? 2.0 : base);
    }

    long long presetMaxBytes(Kind k, StabilityPreset p) {
        if (k == Kind::Local) {
            return 32LL << 20;   // LOCAL_MAX_BYTES
        }
        if (k == Kind::Live) {
            return p == StabilityPreset::Fast ? 32LL << 20 : p == StabilityPreset::MaxStability ? 96LL << 20 : 64LL << 20;
        }
        return p == StabilityPreset::Fast ? 64LL << 20 : p == StabilityPreset::MaxStability ? 128LL << 20 : 96LL << 20;
    }

    namespace {
        std::string number(double v) {
            char b[32];
            std::snprintf(b, sizeof b, "%g", v);
            return b;
        }
    }

    stability::Options startOptions(Kind k, StabilityPreset p) {
        stability::Options o = k == Kind::Live ? stability::mpvOptions(p) : stability::vodOptions(p);
        for (auto &x: o) {
            if (k == Kind::Local && x.first == "demuxer-max-bytes") {
                x.second = LOCAL_MAX_BYTES;
            } else if (x.first == "cache-secs") {
                x.second = number(presetReadahead(k, p));
            } else if (k != Kind::Live && x.first == "cache-pause-wait") {
                x.second = number(presetWait(k, p));
            } else if (k == Kind::Local && x.first == "cache-pause-initial") {
                x.second = "no";   // nothing to wait for before the first picture
            }
        }
        return o;
    }

    void Adaptive::begin(Kind kind, StabilityPreset p, double now) {
        *this = Adaptive();
        k = kind;
        preset = p;
        openedAt = now;
        readaheadNow = presetReadahead(k, p);
        waitNow = presetWait(k, p);
        bytesNow = presetMaxBytes(k, p);
    }

    void Adaptive::seeked(double now) {
        seekAt = now;
        noDataSince = -1;
        endMovedAt = now;
    }

    Cause Adaptive::classify(const Sample &s) const {
        const bufferstate::CacheState &c = s.cache;
        if (!s.started || s.now - openedAt < 3) {
            return s.cachePaused || !s.started ? Cause::Starting : Cause::None;
        }
        if (s.now - seekAt < 3 && (s.cachePaused || c.underrun)) {
            return Cause::Seeking;
        }
        if (s.cachePaused || c.underrun) {
            if (k == Kind::Local) {
                return Cause::StorageSlow;
            }
            if (noDataSince >= 0 && s.now - noDataSince >= 2) {
                return Cause::SourceStopped;
            }
            return k == Kind::Torrent ? Cause::PeersSlow : Cause::NetworkSlow;
        }
        // a full enough buffer and pictures dropped: not the network
        const double ahead = c.cacheDuration;
        if (dropping && (ahead >= 2 || c.idle || c.eofCached)) {
            return Cause::Decoder;
        }
        return Cause::None;
    }

    Decision Adaptive::update(const Sample &s) {
        Decision d;
        d.readahead = readaheadNow;
        d.wait = waitNow;
        const bufferstate::CacheState &c = s.cache;
        const double base = presetReadahead(k, preset);
        const double baseWait = presetWait(k, preset);
        // Input: only while mpv is reading (not idle: a full cache says nothing about the source). mpv's raw-input-rate
        // is computed when a read completes: a read the source holds up keeps the last value (nethost, outage: 15 s of
        // a stale 8 Mbit/s). So "no data" is also the cache's end standing still while mpv wants more, and the rate
        // is not sampled then.
        const bool reading = c.known && !c.idle && !c.eof && !c.eofCached;
        if (!reading || (c.cacheEnd >= 0 && c.cacheEnd != endSeen)) {
            endSeen = c.cacheEnd;
            endMovedAt = s.now;   // moved, or not expected to move (a full cache, the end of the file)
        }
        const bool endStill = reading && c.cacheEnd >= 0 && s.now - endMovedAt >= 1;
        if (reading) {
            if (c.inputRate > 0 && !endStill) {
                const double bits = (double) c.inputRate * 8;
                input = input <= 0 ? bits : input * 0.8 + bits * 0.2;
                noDataSince = -1;
            } else if (noDataSince < 0) {
                noDataSince = endStill ? endMovedAt : s.now;
            }
        } else {
            noDataSince = -1;
        }
        // media: the buffered bytes over the buffered seconds (2 s at least), else mpv's video bitrate (+10 % sound)
        double m = 0;
        if (c.known && c.cacheDuration >= 2 && c.fwBytes > 0) {
            m = (double) c.fwBytes * 8 / c.cacheDuration;
        } else if (s.videoBitrate > 0) {
            m = s.videoBitrate * 1.1;
        }
        if (m > 0 && std::isfinite(m)) {
            media = media <= 0 ? m : media * 0.9 + m * 0.1;
        }
        // drops: 5 or more in a 2 s window
        if (dropsSeen < 0 || s.dropped < dropsSeen) {
            dropWindowAt = s.now;
            dropWindowStart = s.dropped;
        } else if (s.now - dropWindowAt >= 2) {
            dropping = s.dropped - dropWindowStart >= 5;
            dropWindowAt = s.now;
            dropWindowStart = s.dropped;
        }
        dropsSeen = s.dropped;

        current = classify(s);
        const bool adapt = k == Kind::Vod || k == Kind::Torrent;

        // a wait for data begins / ends
        if (s.cachePaused && !paused) {
            paused = true;
            pausedSince = s.now;
            if (s.started && current != Cause::Starting && current != Cause::Seeking) {
                waitCount++;
                lastCause = current;
                repeated = s.now - lastWaitAt < REPEAT_WINDOW ? repeated + 1 : 0;
                lastWaitAt = s.now;
                if (adapt) {
                    double want = baseWait;
                    const double r = ratio();
                    if (r > 0 && r < 1) {
                        want = std::max(want, TARGET_RUN * (1 - r));
                    }
                    // repeated waits with a source fast enough on average (bursts): a larger cushion. Not for a
                    // source that stopped: the outage's length decides, not the threshold (nethost outage2)
                    if (repeated > 0 && current != Cause::SourceStopped) {
                        want = std::max(want, baseWait * std::pow(2.0, repeated));
                    }
                    want = std::min(MAX_WAIT, std::round(want));
                    if (want != waitNow) {
                        waitNow = want;
                        d.waitChanged = true;
                    }
                    if (readaheadNow < EXTENDED_READAHEAD) {
                        readaheadNow = EXTENDED_READAHEAD;
                        d.readaheadChanged = true;
                    }
                }
            }
        } else if (!s.cachePaused && paused) {
            paused = false;
            if (s.started) {
                waitedTotal += s.now - pausedSince;
            }
        }
        if (adapt) {
            const double r = ratio();
            const bool calm = s.now - lastWaitAt >= CALM;
            // read-ahead: extended while the source is not clearly fast enough
            if (r > 0 && r < COMFORT && readaheadNow < EXTENDED_READAHEAD) {
                readaheadNow = EXTENDED_READAHEAD;
                d.readaheadChanged = true;
            } else if (r >= COMFORT * 1.25 && calm && readaheadNow != base) {   // hysteresis
                readaheadNow = base;
                d.readaheadChanged = true;
            }
            if (calm && waitNow != baseWait && !paused && !opens) {
                waitNow = baseWait;
                repeated = 0;
                d.waitChanged = true;
            }
        }
        // UI8A: the opening
        if (k == Kind::Vod && opens) {
            double want = waitNow;
            if (s.started && !s.cachePaused) {
                opens = false;      // it moves
                if (waitCount == 0) {
                    want = baseWait;
                }
            } else if (waitCount == 0) {
                const double film = std::max(media, s.averageBits);
                want = std::min(waitNow, openingWait(preset, film > 0 ? s.sourceBits / film : 0));
            }
            if (want != waitNow) {
                waitNow = want;
                d.waitChanged = true;
            }
        }
        // NEXT1-FIX1 §5: the memory the read-ahead may use (Vod only; see the header)
        if (k == Kind::Vod) {
            const long long base = presetMaxBytes(k, preset);
            long long want = base;
            if (readaheadNow >= EXTENDED_READAHEAD && media > 0) {
                const double need = media / 8 * EXTENDED_READAHEAD * 1.1;
                want = std::min(EXTENDED_MAX_BYTES, std::max(base, (long long) need));
                want = (want + (1 << 20) - 1) / (1 << 20) * (1 << 20);   // whole MiB
                want = std::min(want, EXTENDED_MAX_BYTES);
            }
            // while extended it only grows, by 8 MiB or more (the video's rate moves with every scene: a budget that
            // followed it down and up was set 30 times in 4 minutes on the PC); back to the preset's with the read-ahead
            if ((want == base && bytesNow != base) || want >= bytesNow + (8LL << 20)) {
                bytesNow = want;
                d.bytesChanged = true;
            }
        }
        d.readahead = readaheadNow;
        d.wait = waitNow;
        d.maxBytes = bytesNow;
        return d;
    }

    std::string Adaptive::summary() const {
        char b[200];
        std::snprintf(b, sizeof b, "%s: input %.1f Mbit/s, video %.1f Mbit/s, read-ahead %.0f s in %lld MiB, resume after "
                                   "%.0f s, %d waits (%.1f s), last cause: %s", kindName(k), input / 1e6, media / 1e6,
                      readaheadNow, bytesNow >> 20, waitNow, waitCount, waitedTotal, causeName(lastCause));
        return b;
    }
}
