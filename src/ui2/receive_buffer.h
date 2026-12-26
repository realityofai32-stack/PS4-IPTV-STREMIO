// The receive buffer of a film's or channel's connection. One TCP connection brings at most window / round-trip
// time, and the window is bounded by this buffer: 64 KB over 90 ms are 5.8 Mbit/s, whatever the line could do. The
// downloads have asked for a larger one since NEXT4 (downloads/curl_transport.cpp); the player never did: every stream
// of the owner's UI2C log came with 5-6 Mbit/s, from every server.
//
// The largest size the system accepts is found once, on a socket of its own that never connects; FFmpeg gets it as its
// tcp option "recv_buffer_size" (libavformat/tcp.c sets it before connect; a refusal there is a warning, the stream
// opens as before). Nothing else about the stream changes.

#ifndef PS4IPTV_UI2_RECEIVE_BUFFER_H
#define PS4IPTV_UI2_RECEIVE_BUFFER_H


#include <string>

namespace receivebuffer {

    constexpr int WANTED = 2 << 20, LEAST = 128 << 10;

    struct Size {
        int system = 0;     // the system's own, bytes (0: could not be read)
        int used = 0;       // what a connection gets when it asks for `asked`
        int asked = 0;      // 0: nothing larger was accepted: nothing is asked for
    };

    // main thread; found and logged the first time
    const Size &size();

    // mpv's per-file option for a network address ("" = none): goes with loadfile (Playback::OpenOptions)
    std::string option(const std::string &address);

    std::string option(const std::string &address, const Size &size);   // host-tested
}

#endif // PS4IPTV_UI2_RECEIVE_BUFFER_H
