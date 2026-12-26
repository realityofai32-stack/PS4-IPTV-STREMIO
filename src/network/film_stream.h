// A film over HTTP(S), read for the player by the app itself (libcurl) instead of FFmpeg.
//
// Why: FFmpeg 5.0 asks for "everything from here on" and has to throw the connection away at every seek. Opening a
// Matroska film seeks to its end and back, resuming it twice more: 4 to 6 connections, one after the other, each with
// its name lookup, TCP and TLS handshake: about four round trips before the first byte. On the owner's console that was
// 5 to 11 s of every opening (UI6A / UI7A logs). FFmpeg took the same way out in 2026 (http: initial_request_size,
// request_size); this file does it for the FFmpeg the console has, and more:
//   - the file is asked for in pieces with an end, so a connection is free again after each and stays open
//   - what stands behind the pictures (film_layout.h) is asked for as soon as the first bytes tell where it is
//   - the way through the link's redirects is gone once
//   - while the player wants more than one connection brings, others help (up to Ask::connections), and one that no
//     longer delivers is replaced after some seconds instead of holding everything up
//
// Only for files with a known length on servers that answer ranges. Everything else (playlists, live streams, servers
// without ranges) is unsuitable(): the player then opens the address with FFmpeg as before.
//
// One thread per film does all the network work; read() is called by mpv's demuxer thread. The memory is bounded: a
// window ahead of the reader (mpv's own demuxer cache holds the minutes ahead), the file's start and its late part.
#ifndef PS4IPTV_NETWORK_FILM_STREAM_H
#define PS4IPTV_NETWORK_FILM_STREAM_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace filmstream {

    struct Ask {
        std::string url;
        std::string name;           // the file's name when the source says it (never sent or logged)
        std::string userAgent;
        std::vector<std::string> headers;   // "Name: value"
        std::string caBundle;
        bool resumes = false;       // the player goes to a place inside of the film right after the start
        int connections = 3;        // at most, at once
        double patience = 15;       // s without a byte although asked again: it failed
        int receiveBuffer = 0;      // SO_RCVBUF of its sockets (0: the system's)
    };

    enum class State { Opening, Ready, Unsuitable, Failed, Closed };

    enum class Kind { None, Http, Certificate, Tls, Network };

    // why nothing (more) comes
    struct Trouble {
        Kind kind = Kind::None;
        long status = 0;        // Http
        std::string text;       // for the log: never an address
        bool final = false;     // it does not try again
    };

    // what it took (the log's lines, the Validation): seconds since start()
    struct Figures {
        double nameAt = 0, connectAt = 0, tlsAt = 0, firstByteAt = 0;   // of the first request, its redirects included
        double readyAt = 0, lateAt = 0;     // the size known; the late part there
        int redirects = 0;
        int connects = 0;                   // connections made
        int requests = 0;
        int retries = 0, replaced = 0;      // asked again after a failure / because nothing came any more
        int most = 0;                       // transfers at once
        int lanes = 1;                      // side by side, at most
        int64_t bytes = 0, unused = 0;      // received / received and never read
        int64_t rateNow = 0;                // bytes a second, now
        int64_t bestRate = 0;               // the same, over the best second
        double waited = 0;                  // the reader's waits for data, together
        int64_t size = 0;
        bool late = false;                  // something stood behind the pictures
        bool closes = false;                // the server ends the connection after every answer
        std::string line() const;
    };

    class Film {
    public:
        virtual ~Film() = default;

        // the thread begins at once
        static std::shared_ptr<Film> start(const Ask &ask);

        // the file's length; waits until it is known. -1: unsuitable, failed or canceled
        virtual int64_t size(const std::atomic<bool> *cancel) = 0;

        // up to n bytes at pos: the count, 0 at the end, -1: failed, closed or canceled
        virtual int64_t read(int64_t pos, char *buf, int64_t n, const std::atomic<bool> *cancel) = 0;

        // the reader goes on at pos (asked for before it reads there)
        virtual void seek(int64_t pos) = 0;

        // returns at once; everybody waiting is let go
        virtual void close() = 0;

        virtual State state() const = 0;

        // the news since the last call (Kind::None: none)
        virtual Trouble trouble() = 0;

        virtual Figures figures() const = 0;
    };

    // waits (at most `seconds`) until no film's thread runs any more: before libcurl is shut down
    void waitForAll(double seconds);
}

#endif // PS4IPTV_NETWORK_FILM_STREAM_H
