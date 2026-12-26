#include "film_stream.h"

#include <curl/curl.h>
#include <pthread.h>
#include <strings.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>

#include "film_layout.h"
#include "../platform/clock.h"
#include "../platform/log.h"

namespace filmstream {

    namespace {
        constexpr int64_t BLOCK = 32 * 1024;          // what is kept and looked up
        constexpr int64_t HEAD = 12 * 1024;           // the first request: one round trip, its connection free again for
                                                      // what a Matroska file's list names (an MP4: MOST_PIECE at once)
        constexpr int64_t PASSING = 128 * 1024;       // a piece before the reader goes on to another place
        constexpr int64_t LEAST_PIECE = 512 * 1024;   // side by side with others
        constexpr int64_t MOST_PIECE = 8 << 20;
        constexpr int64_t WINDOW = 16 << 20;          // at most ahead of the reader while it wants more than comes
        constexpr int64_t CALM_WINDOW = 4 << 20;      // while mpv holds enough: what is ahead is lost when the film is left
        constexpr double CALM = 3;                    // s since the reader last waited
        constexpr int64_t BEHIND = 2 << 20;           // kept behind the reader
        constexpr int64_t FRONT = 1 << 20;            // of the file's start: kept, and read for its layout
        constexpr double PIECE_SECONDS = 1.2;         // a piece takes about this long when several come side by side
        constexpr double QUIET = 5;                   // s without a byte in the middle of an answer: another connection
        constexpr double QUIET_FIRST = 10;            // s without the answer's first byte
        constexpr double ENOUGH = 6e6;                // bytes a second: more than any film needs, no more lanes
        constexpr double LOOK = 1.5;                  // s one more lane is looked at, then kept or not
        // UI9: a server that closes the connection after every answer (the download servers of a debrid service do; the
        // console's UI8A logs: 24 requests over 25 connections). Each request then costs a name, a TCP and a TLS
        // handshake and a slow beginning, about 0.6 s there: few and long pieces, each asked for in time
        constexpr double CLOSING_SECONDS = 5;         // a piece side by side with others
        constexpr double CLOSING_WANTED = 2;          // ... after the reader went to a new place: what comes beside its
        constexpr double CLOSING_SOON = 10;           // own piece is of use to it only when that is there (s after that)
        constexpr int64_t CLOSING_LEAST = 768 * 1024, CLOSING_PASSING = 512 * 1024, CLOSING_FRONT = 1 << 20;
        constexpr int64_t CLOSING_CALM = 8 << 20;     // ahead while mpv holds enough: pieces of half of it
        constexpr double CLOSING_LOOK = 3;            // s one more lane is looked at, from its first byte
        constexpr double LANE_PATIENCE = 6;           // s for a new lane's first byte
        // UI10: what a further lane may bring, in s of what comes now: on a line slower than the film, data far ahead
        // takes the line from what the reader waits for
        constexpr double CLOSING_AHEAD = 10;
        constexpr size_t STACK = 1024 * 1024;

        std::atomic<int> g_threads{0};

        const char *kindName(Kind k) {
            switch (k) {
                case Kind::Http:
                    return "HTTP";
                case Kind::Certificate:
                    return "certificate";
                case Kind::Tls:
                    return "TLS";
                default:
                    return "network";
            }
        }

        Kind kindOf(CURLcode rc) {
            switch (rc) {
                case CURLE_PEER_FAILED_VERIFICATION:
                case CURLE_SSL_CACERT_BADFILE:
                case CURLE_SSL_ISSUER_ERROR:
                    return Kind::Certificate;
                case CURLE_SSL_CONNECT_ERROR:
                case CURLE_SSL_CIPHER:
                case CURLE_USE_SSL_FAILED:
                    return Kind::Tls;
                default:
                    return Kind::Network;
            }
        }

        // an MP4 by its name (or its address'): its index mostly follows at once, all of it is read
        bool mp4Name(const std::string &name) {
            for (size_t i = 0; i + 4 <= name.size(); i++) {
                if (name[i] == '.' && (strncasecmp(name.c_str() + i, ".mp4", 4) == 0 || strncasecmp(name.c_str() + i, ".m4v", 4) == 0
                                       || strncasecmp(name.c_str() + i, ".mov", 4) == 0)
                    && (i + 4 == name.size() || !isalnum((unsigned char) name[i + 4]))) {
                    return true;
                }
            }
            return false;
        }

        // "host:port" of an address
        std::string hostOf(const std::string &url) {
            const size_t from = url.find("://");
            if (from == std::string::npos) {
                return "";
            }
            const std::string rest = url.substr(from + 3, url.find_first_of("/?#", from + 3) - from - 3);
            const size_t at = rest.rfind('@');
            return at == std::string::npos ? rest : rest.substr(at + 1);
        }

        // the servers known to close (their domain: "x7.example.com" says it for "x9.example.com"): the first request of
        // the next film from there is already a long one. For this run of the app only
        std::mutex g_closingLock;
        std::vector<std::string> g_closing;

        std::string domainOf(const std::string &url) {
            std::string h = hostOf(url);
            if (!h.empty() && h[0] == '[') {
                return h;
            }
            h = h.substr(0, h.find(':'));
            const size_t dot = h.rfind('.');
            if (dot == std::string::npos || dot == 0 || isdigit((unsigned char) h.back())) {
                return h;   // a name without a domain, or an IP address
            }
            const size_t before = h.rfind('.', dot - 1);
            return before == std::string::npos ? h : h.substr(before + 1);
        }

        bool knownToClose(const std::string &url) {
            std::lock_guard<std::mutex> l(g_closingLock);
            return std::find(g_closing.begin(), g_closing.end(), domainOf(url)) != g_closing.end();
        }

        void rememberClosing(const std::string &url, bool closing) {
            const std::string d = domainOf(url);
            std::lock_guard<std::mutex> l(g_closingLock);
            auto it = std::find(g_closing.begin(), g_closing.end(), d);
            if (closing && it == g_closing.end() && !d.empty()) {
                if (g_closing.size() >= 16) {
                    g_closing.erase(g_closing.begin());
                }
                g_closing.push_back(d);
            } else if (!closing && it != g_closing.end()) {
                g_closing.erase(it);
            }
        }

        class Impl;

        struct Transfer {
            Impl *film = nullptr;
            CURL *easy = nullptr;
            curl_slist *headers = nullptr;
            int64_t from = 0, pos = 0, end = 0;
            double started = 0, last = 0, firstByte = -1;
            // of the answer being read (set anew by every status line: redirects)
            long status = 0;
            int64_t rangeFrom = -1, rangeEnd = 0, rangeTotal = 0;
            std::string type;
            bool closing = false;               // the answer says its connection ends with it
            bool judged = false, taken = false, asDirect = false, full = false, reused = false, cut = false;

            double rate(double now) const {
                return firstByte >= 0 && now - firstByte > 0.2 ? (double) (pos - from) / (now - firstByte) : 0;
            }
        };

        struct Block {
            std::unique_ptr<char[]> data;
            int32_t filled = 0, used = 0;
        };

        class Impl : public Film, public std::enable_shared_from_this<Impl> {
        public:
            explicit Impl(const Ask &a) : ask(a), began(clockx::monotonic()) {
                lastGood = lastWaited = jumpedAt = began;
                most = std::max(1, ask.connections);
                expectClosing = knownToClose(ask.url);
            }

            bool launch() {
                auto *self = new std::shared_ptr<Impl>(shared_from_this());
                pthread_t t;
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setstacksize(&attr, STACK);
                g_threads++;
                const int rc = pthread_create(&t, &attr, &Impl::threadMain, self);
                pthread_attr_destroy(&attr);
                if (rc != 0) {
                    g_threads--;
                    delete self;
                    LOG_E("net", "film: no thread (%d)", rc);
                    st = State::Unsuitable;
                } else {
                    pthread_detach(t);
                }
                return rc == 0;
            }

            int64_t size(const std::atomic<bool> *cancel) override {
                std::unique_lock<std::mutex> l(m);
                while (st == State::Opening && !stopped(cancel)) {
                    changed.wait_for(l, std::chrono::milliseconds(20));
                }
                return st == State::Ready || (st == State::Failed && total > 0) ? total : -1;
            }

            void seek(int64_t pos) override {
                std::lock_guard<std::mutex> l(m);
                if (pos != want) {
                    want = pos;
                    wake();
                }
            }

            int64_t read(int64_t pos, char *buf, int64_t n, const std::atomic<bool> *cancel) override {
                std::unique_lock<std::mutex> l(m);
                double since = -1;
                asked = n;
                while (true) {
                    if (stopped(cancel) || st == State::Unsuitable || n < 0 || pos < 0) {
                        break;
                    }
                    if (total > 0 && pos >= total) {
                        return 0;
                    }
                    int64_t got = 0;
                    while (got < n && total > 0) {
                        auto it = blocks.find((pos + got) / BLOCK);
                        const auto off = (int32_t) ((pos + got) % BLOCK);
                        if (it == blocks.end() || it->second.filled <= off) {
                            break;
                        }
                        const auto part = (int32_t) std::min<int64_t>(n - got, it->second.filled - off);
                        memcpy(buf + got, it->second.data.get() + off, (size_t) part);
                        it->second.used = std::max(it->second.used, off + part);
                        got += part;
                    }
                    const int64_t next = pos + got;
                    if (next != want) {
                        // a new place, or enough read to ask for more
                        const bool tell = next / (BLOCK * 4) != want / (BLOCK * 4) || got == 0;
                        want = next;
                        if (tell) {
                            wake();
                        }
                    }
                    if (got > 0) {
                        if (since >= 0) {
                            waitedFor(since);
                        }
                        return got;
                    }
                    if (st == State::Failed) {
                        break;
                    }
                    if (since < 0) {
                        since = clockx::monotonic();
                        waiting = true;
                    }
                    changed.wait_for(l, std::chrono::milliseconds(20));
                }
                if (since >= 0) {
                    waitedFor(since);
                }
                return -1;
            }

            void close() override {
                quit.store(true);
                std::lock_guard<std::mutex> l(m);
                changed.notify_all();
                wake();
            }

            State state() const override {
                std::lock_guard<std::mutex> l(m);
                return quit.load() ? State::Closed : st;
            }

            Trouble trouble() override {
                std::lock_guard<std::mutex> l(m);
                Trouble t = news;
                news = Trouble();
                return t;
            }

            Figures figures() const override {
                std::lock_guard<std::mutex> l(m);
                Figures f = fig;
                if (!lately.empty()) {
                    const double span = clockx::monotonic() - lately.front().first;
                    f.rateNow = (int64_t) ((double) latelyBytes / std::max(0.4, std::min(1.0, span)));
                }
                f.size = total;
                return f;
            }

        private:
            const Ask ask;
            const double began;
            mutable std::mutex m;
            std::condition_variable changed;    // for the readers
            std::atomic<bool> quit{false};

            // under the mutex
            State st = State::Opening;
            int64_t total = 0, want = 0, asked = 0;   // where the reader is, how much it wants there
            bool waiting = false;               // a reader waits now
            double lastWaited = 0;
            double waitedLately = 0;            // its waits since the last look
            std::unordered_map<int64_t, Block> blocks;
            Trouble news;
            Figures fig;
            CURLM *multi = nullptr;

            // the network thread's own
            std::vector<Transfer *> running;
            CURLSH *share = nullptr;
            std::string direct;                 // where the redirects led ("": not known, or no longer good)
            double renewedAt = -1e9;
            filmlayout::Layout layout;
            int64_t looked = 0;                 // of the front, when it was last read for the layout
            // Lanes: transfers side by side. One brings everything in order, and shares a slow line with nobody; the next
            // piece is asked for a moment before the one on its way ends, so nothing is lost in between. More lanes only
            // where the reader waits and they bring more (judgeLanes): servers that give a connection little
            int lanes = 1, most = 3;
            bool strict = false;                // the server takes no second connection
            bool closes = false;                // it ends the connection after every answer (seen in this film)
            bool expectClosing = false;         // it, or the one its link led to, did for an earlier film
            double jumpedAt = 0;                // the reader went to a place nothing was on its way for
            int unkept = 0;                     // answers in a row whose connection was gone though they did not say so
            double opening = 0.8;               // s from a request on a new connection to its first byte
            bool afresh = false;                // close its idle connections
            int refusals = 0;                   // while it finds that out
            int idle = 0;                       // connections that wait for a next request
            double answer = 0.3;                // s from a request on such a connection to its first byte
            bool anyFamily = false;
            int failures = 0;
            double retryAt = 0, lastGood = 0;
            std::deque<std::pair<double, int64_t>> lately;   // bytes by time, the last second
            int64_t latelyBytes = 0;
            double lookAt = -1, rateBefore = 0, noMoreUntil = 0, pause = 30;
            double measuredAt = 0;              // since when bytesThen counts: the rate over a whole look
            int64_t bytesThen = 0;
            bool trying = false, lanesCame = false;
            double waitCounted = 0;
            int64_t ahead = WINDOW;
            int64_t passed = PASSING;           // the next piece before the reader goes on to another place

            bool stopped(const std::atomic<bool> *cancel) const {
                return quit.load() || (cancel != nullptr && cancel->load());
            }

            void wake() {
                changed.notify_all();
                if (multi != nullptr) {
                    curl_multi_wakeup(multi);   // where libcurl has it; otherwise the thread looks every 10 ms
                }
            }

            void waitedFor(double since) {
                const double d = clockx::monotonic() - since;
                waiting = false;
                lastWaited = since + d;
                fig.waited += d;
            }

            static void *threadMain(void *p) {
                {
                    std::unique_ptr<std::shared_ptr<Impl>> self((std::shared_ptr<Impl> *) p);
                    (*self)->run();
                }
                g_threads--;
                return nullptr;
            }

            // ------------------------------------------------------------ what is there and what is on its way
            int64_t blockEnd(int64_t b) const { return std::min(total, (b + 1) * BLOCK); }

            bool complete(int64_t b) const {
                auto it = blocks.find(b);
                return it != blocks.end() && b * BLOCK + it->second.filled >= blockEnd(b);
            }

            Transfer *claimant(int64_t b) const {
                for (Transfer *t: running) {
                    if (b >= t->pos / BLOCK && b * BLOCK < t->end) {
                        return t;
                    }
                }
                return nullptr;
            }

            // the first byte in [from, to) that is neither there nor on its way; -1: none
            int64_t hole(int64_t from, int64_t to) const {
                for (int64_t b = from / BLOCK; b * BLOCK < to; b++) {
                    if (!complete(b) && claimant(b) == nullptr) {
                        auto it = blocks.find(b);
                        return b * BLOCK + (it != blocks.end() ? it->second.filled : 0);
                    }
                }
                return -1;
            }

            double rate() const { return (double) latelyBytes; }

            double closingSeconds() const {
                return clockx::monotonic() - jumpedAt < CLOSING_SOON ? CLOSING_WANTED : CLOSING_SECONDS;
            }

            int64_t pieceSize() const {
                if (lanes == 1) {
                    return std::min(MOST_PIECE, ahead / 2);
                }
                if (closes) {
                    return std::min(MOST_PIECE, std::max(CLOSING_LEAST, (int64_t) (rate() / lanes * closingSeconds())));
                }
                const auto p = (int64_t) (rate() / lanes * PIECE_SECONDS);
                return std::min(MOST_PIECE / 2, std::max(LEAST_PIECE, p));
            }

            // the transfer's end is so near that the next request belongs on its way now
            bool ending(const Transfer *t, double now) const {
                const double r = t->rate(now);
                const double lead = idle > 0 ? answer * 1.2 : closes ? std::min(3.0, opening * 1.2) : std::min(1.5, answer * 4);
                return r > 0 && (double) (t->end - t->pos) / r < lead;
            }

            // its connection is free sooner than a new one would be ready
            bool nearlyFree(const Transfer *t, double now) const {
                if (closes) {
                    return false;   // it never is
                }
                const double r = t->rate(now);
                const auto left = (double) (t->end - t->pos);
                return t->firstByte >= 0 && (r > 0 ? left / r < answer * 2.5 : left <= (double) PASSING);
            }

            // ------------------------------------------------------------ requests
            void begin(int64_t from, int64_t to, double now) {
                auto *t = new Transfer();
                t->film = this;
                t->from = t->pos = from;
                t->end = to;
                t->started = t->last = now;
                CURL *c = t->easy = curl_easy_init();
                if (c == nullptr) {
                    delete t;
                    retryAt = now + 1;
                    return;
                }
                t->asDirect = !direct.empty();
                char range[64];
                snprintf(range, sizeof range, "%lld-%lld", (long long) from, (long long) to - 1);
                curl_easy_setopt(c, CURLOPT_URL, (t->asDirect ? direct : ask.url).c_str());
                curl_easy_setopt(c, CURLOPT_RANGE, range);
                curl_easy_setopt(c, CURLOPT_PRIVATE, (char *) t);
                curl_easy_setopt(c, CURLOPT_SHARE, share);
                curl_easy_setopt(c, CURLOPT_COOKIEFILE, "");   // the redirects' cookies, in memory (as FFmpeg)
                curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
                curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
                curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
                curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
                curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
                curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
                curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 12000L);   // real time since UI9 (curl_clock.cpp)
                curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 64L * 1024);
                curl_easy_setopt(c, CURLOPT_USERAGENT, ask.userAgent.c_str());
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
                if (!ask.caBundle.empty()) {
                    curl_easy_setopt(c, CURLOPT_CAINFO, ask.caBundle.c_str());
                }
#ifdef __PS4__
                // one question to the name server instead of two; the other family only when this one has no answer
                curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long) (anyFamily ? CURL_IPRESOLVE_WHATEVER : CURL_IPRESOLVE_V4));
#endif
                const bool elsewhere = t->asDirect && hostOf(direct) != hostOf(ask.url);
                for (const auto &h: ask.headers) {
                    // as libcurl at a redirect to another host: what identifies the viewer stays with the first
                    if (!elsewhere || (strncasecmp(h.c_str(), "authorization:", 14) != 0
                                       && strncasecmp(h.c_str(), "cookie:", 7) != 0)) {
                        t->headers = curl_slist_append(t->headers, h.c_str());
                    }
                }
                if (t->headers != nullptr) {
                    curl_easy_setopt(c, CURLOPT_HTTPHEADER, t->headers);
                }
                curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, &Impl::onHeader);
                curl_easy_setopt(c, CURLOPT_HEADERDATA, t);
                curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Impl::onBody);
                curl_easy_setopt(c, CURLOPT_WRITEDATA, t);
                curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, &Impl::onSocket);
                curl_easy_setopt(c, CURLOPT_SOCKOPTDATA, this);
                curl_multi_add_handle(multi, c);
                t->reused = idle > 0;
                idle = std::max(0, idle - 1);
                running.push_back(t);
                fig.requests++;
                fig.most = std::max(fig.most, (int) running.size());
            }

            void end(Transfer *t) {
                long connects = 0;
                curl_easy_getinfo(t->easy, CURLINFO_NUM_CONNECTS, &connects);
                fig.connects += (int) connects;
                if (t->full && !t->cut && !t->closing) {
                    // it did not say so: a connection thought to be free was not
                    unkept = connects == 0 ? 0 : unkept + (t->reused && t->asDirect ? 1 : 0);
                    if (unkept >= 2) {
                        nowCloses(t);
                    } else if (connects == 0 && closes) {
                        closes = fig.closes = false;   // some of its machines keep them
                    }
                }
                curl_multi_remove_handle(multi, t->easy);
                curl_easy_cleanup(t->easy);
                curl_slist_free_all(t->headers);
                running.erase(std::find(running.begin(), running.end(), t));
                delete t;
            }

            // the server is one that ends the connection after every answer
            void nowCloses(const Transfer *t) {
                if (closes) {
                    return;
                }
                closes = fig.closes = true;
                unkept = 0;
                idle = 0;
                passed = std::max(passed, CLOSING_PASSING);
                rememberClosing(ask.url, true);
                rememberClosing(t->asDirect || !direct.empty() ? direct : ask.url, true);
            }

            static int onSocket(void *user, curl_socket_t fd, curlsocktype purpose) {
                const int wanted = ((Impl *) user)->ask.receiveBuffer;
                if (purpose == CURLSOCKTYPE_IPCXN && wanted > 0) {
                    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *) &wanted, sizeof(wanted));
                }
                return CURL_SOCKOPT_OK;
            }

            static size_t onHeader(char *data, size_t size, size_t count, void *user) {
                auto *t = (Transfer *) user;
                std::string line(data, size * count);
                t->last = clockx::monotonic();
                if (line.compare(0, 5, "HTTP/") == 0) {
                    const size_t sp = line.find(' ');
                    t->status = sp == std::string::npos ? 0 : strtol(line.c_str() + sp, nullptr, 10);
                    t->rangeFrom = -1;
                    t->rangeTotal = 0;
                    t->type.clear();
                    t->closing = line.compare(0, 8, "HTTP/1.0") == 0;
                    return size * count;
                }
                const size_t colon = line.find(':');
                if (colon == std::string::npos) {
                    return size * count;
                }
                std::string name = line.substr(0, colon);
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char) tolower(c); });
                if (name == "content-range") {
                    long long a = -1, b = -1, all = 0;
                    if (sscanf(line.c_str() + colon + 1, " %*[a-zA-Z] %lld-%lld/%lld", &a, &b, &all) == 3) {
                        t->rangeFrom = a;
                        t->rangeEnd = b + 1;
                        t->rangeTotal = all;
                    }
                } else if (name == "connection") {
                    std::string v = line.substr(colon + 1);
                    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return (char) tolower(c); });
                    t->closing = v.find("close") != std::string::npos
                                 || (t->closing && v.find("keep-alive") == std::string::npos);
                } else if (name == "content-type") {
                    t->type = line.substr(colon + 1);
                }
                return size * count;
            }

            static size_t onBody(char *data, size_t size, size_t count, void *user) {
                auto *t = (Transfer *) user;
                return t->film->take(*t, data, (int64_t) (size * count)) ? size * count : 0;
            }

            // a piece of an answer's body. false: this transfer ends here
            bool take(Transfer &t, const char *data, int64_t n) {
                const double now = clockx::monotonic();
                std::lock_guard<std::mutex> l(m);
                t.last = now;
                if (quit.load()) {
                    return false;
                }
                if (!t.judged) {
                    t.judged = true;
                    if (t.status == 206 && t.rangeFrom == t.from && t.rangeTotal > 0
                        && (total == 0 || total == t.rangeTotal)) {
                        t.taken = true;
                        if (t.rangeEnd > t.end && t.rangeEnd <= t.rangeTotal) {
                            // it gives more than was asked for (to the file's end): a long piece of it is taken
                            t.end = std::min(t.rangeEnd, std::max(t.end, t.from + (ask.resumes && t.from < FRONT ? PASSING * 2 : MOST_PIECE)));
                            t.cut = true;
                        }
                    } else if (st == State::Opening && t.status >= 200 && t.status < 300) {
                        unsuitable("the server does not answer ranges");
                        return false;
                    }
                    if (t.taken && st == State::Opening) {
                        if (filmlayout::playlist(std::string(data, (size_t) std::min<int64_t>(n, 64)), t.type)) {
                            unsuitable("a playlist");
                            return false;
                        }
                        opened(t, now);
                    }
                    if (t.taken && t.closing) {
                        nowCloses(&t);
                    }
                }
                if (!t.taken) {
                    return t.status >= 300;   // an error's page: read over, its connection stays good
                }
                if (t.firstByte < 0) {
                    t.firstByte = now;
                    if (t.reused) {
                        answer = std::max(0.02, answer * 0.5 + (now - t.started) * 0.5);
                    } else if (t.asDirect) {
                        opening = std::max(0.05, opening * 0.5 + (now - t.started) * 0.5);
                    }
                }
                lastGood = now;
                failures = refusals = 0;
                fig.bytes += n;
                latelyBytes += n;
                lately.emplace_back(now, n);
                while (n > 0 && t.pos < t.end) {
                    const int64_t b = t.pos / BLOCK;
                    const auto off = (int32_t) (t.pos % BLOCK);
                    Block &k = blocks[b];
                    if (!k.data) {
                        k.data.reset(new char[BLOCK]);
                    }
                    const auto part = (int32_t) std::min<int64_t>(std::min<int64_t>(n, BLOCK - off), t.end - t.pos);
                    if (off <= k.filled) {   // always: a transfer begins where a block's data ends
                        memcpy(k.data.get() + off, data, (size_t) part);
                        k.filled = std::max(k.filled, off + part);
                    }
                    t.pos += part;
                    data += part;
                    n -= part;
                }
                t.full = t.pos >= t.end;
                changed.notify_all();
                return !(t.full && t.cut);
            }

            void opened(Transfer &t, double now) {
                total = t.rangeTotal;
                t.end = std::min(t.end, total);
                st = State::Ready;
                char *url = nullptr;
                if (curl_easy_getinfo(t.easy, CURLINFO_EFFECTIVE_URL, &url) == CURLE_OK && url != nullptr) {
                    direct = url;
                }
                double v = 0;
                long hops = 0;
                curl_easy_getinfo(t.easy, CURLINFO_NAMELOOKUP_TIME, &v), fig.nameAt = v;
                curl_easy_getinfo(t.easy, CURLINFO_CONNECT_TIME, &v), fig.connectAt = v;
                curl_easy_getinfo(t.easy, CURLINFO_APPCONNECT_TIME, &v), fig.tlsAt = v;
                double sent = 0;
                curl_easy_getinfo(t.easy, CURLINFO_STARTTRANSFER_TIME, &v), fig.firstByteAt = v;
                curl_easy_getinfo(t.easy, CURLINFO_PRETRANSFER_TIME, &sent);
                answer = std::min(1.5, std::max(0.02, v - sent));
                curl_easy_getinfo(t.easy, CURLINFO_REDIRECT_COUNT, &hops), fig.redirects = (int) hops;
                fig.readyAt = now - began;
            }

            void unsuitable(const char *why) {
                st = State::Unsuitable;
                LOG_I("net", "film: opened by FFmpeg instead (%s)", why);
                changed.notify_all();
            }

            void failed(const Trouble &t) {
                news = t;
                news.final = true;
                st = State::Failed;
                LOG_W("net", "film: given up (%s%s: %s) after %d request(s), %.1f s without a byte", kindName(t.kind),
                      t.status > 0 ? (" " + std::to_string(t.status)).c_str() : "", t.text.c_str(), fig.requests,
                      clockx::monotonic() - lastGood);
                changed.notify_all();
            }

            // ------------------------------------------------------------ the thread
            // a finished transfer
            void finished(Transfer *t, CURLcode rc, double now) {
                if (st == State::Unsuitable || t->full) {
                    idle += t->full && rc == CURLE_OK && !t->closing && !closes ? 1 : 0;
                    end(t);
                    return;
                }
                Trouble w;
                w.status = t->status;
                const bool answered = rc == CURLE_OK || (t->judged && !t->taken);
                if (answered && !t->taken) {
                    w.kind = Kind::Http;
                    char text[48];
                    snprintf(text, sizeof text, "HTTP error %ld", t->status);
                    w.text = text;
                } else {
                    w.kind = kindOf(rc);
                    w.status = 0;
                    w.text = rc == CURLE_OK ? "the answer ended early" : curl_easy_strerror(rc);
                }
                const bool some = t->pos > t->from, wasDirect = t->asDirect;
                bool others = false;
                for (Transfer *o: running) {
                    others |= o != t && o->taken;
                }
                if (rc == CURLE_COULDNT_RESOLVE_HOST) {
                    anyFamily = true;
                }
                end(t);
                fig.retries++;
                if (!some && others && w.kind != Kind::Certificate) {
                    // one connection more than the server gives: with fewer from now on
                    most = lanes = std::max(1, (int) running.size() - 1);
                    trying = false;
                    if (running.size() == 1) {
                        alone();
                    }
                    LOG_I("net", "film: %s beside another connection: %d at once from now on", w.text.c_str(),
                          (int) running.size());
                    return;
                }
                if (w.kind == Kind::Certificate) {
                    failed(w);
                    return;
                }
                const bool refused = w.kind == Kind::Http && w.status >= 400 && w.status < 500 && w.status != 408
                                     && w.status != 425 && w.status != 429;
                // it answered before: it may still count a connection that has just gone (a seek), or give only one
                const bool perhaps = refused && total > 0 && w.status != 401 && w.status != 404 && w.status != 410;
                if (perhaps && ++refusals != 2 && refusals <= 5) {
                    alone();
                    retryAt = now + 0.25 * refusals;
                    return;
                }
                if (refused || (w.kind == Kind::Http && w.status < 400)) {
                    if (wasDirect && direct != ask.url && now - renewedAt > 20) {
                        renewedAt = now;      // the address the link led to is no longer good: the link again
                        direct.clear();
                        LOG_I("net", "film: %s: the link is asked again", w.text.c_str());
                        return;
                    }
                    failed(w);
                    return;
                }
                failures = some ? 0 : failures + 1;
                static const double PAUSES[] = {0, 0, 0.5, 1, 2, 4};
                retryAt = now + PAUSES[std::min(failures, 5)];
                if (failures >= 2 && news.kind == Kind::None) {
                    news = w;
                }
                if (failures == 3 && wasDirect && direct != ask.url && now - renewedAt > 20) {
                    renewedAt = now;
                    direct.clear();       // its server may be gone: the link may lead to another
                }
                if (now - lastGood > ask.patience) {
                    failed(w);
                }
            }

            // one connection at a time from now on. Idle ones count for the server too: they go with the multi handle
            // that keeps them, as soon as nothing runs on it (run)
            void alone() {
                strict = afresh = true;
                lanes = most = 1;
            }

            CURLM *newMulti() const {
                CURLM *c = curl_multi_init();
                if (strict) {
                    curl_multi_setopt(c, CURLMOPT_MAXCONNECTS, 1L);
                    curl_multi_setopt(c, CURLMOPT_MAX_TOTAL_CONNECTIONS, 1L);
                }
                return c;
            }

            void quietOnes(double now) {
                for (size_t i = 0; i < running.size();) {
                    Transfer *t = running[i];
                    const double most_ = t->firstByte >= 0 ? QUIET : st == State::Opening ? ask.patience : QUIET_FIRST;
                    if (now - t->last <= most_) {
                        i++;
                        continue;
                    }
                    LOG_I("net", "film: nothing came for %.0f s: another connection", now - t->last);
                    end(t);
                    fig.replaced++;
                    if (now - lastGood > ask.patience) {
                        Trouble w;
                        w.kind = Kind::Network;
                        w.text = "no data";
                        failed(w);
                        return;
                    }
                    if (now - lastGood > 2 * QUIET && news.kind == Kind::None) {
                        news.kind = Kind::Network;
                        news.text = "no data";
                    }
                }
            }

            // where the reader is, seen from the transfers: those of no use any more end, but not when their connection
            // is free again in a moment
            void makeWay(int64_t at, int64_t until, double now) {
                for (size_t i = 0; i < running.size();) {
                    Transfer *t = running[i];
                    const bool late = layout.late >= 0 && t->from >= layout.late;
                    if (late || (t->pos < until && t->end > at) || nearlyFree(t, now)) {
                        i++;
                    } else {
                        end(t);
                    }
                }
            }

            bool everyoneBrings() const {
                return std::all_of(running.begin(), running.end(), [](const Transfer *t) { return t->firstByte >= 0; });
            }

            // one more lane when the reader waits; kept if it brings more
            void judgeLanes(double now) {
                const double look = closes && trying ? CLOSING_LOOK : LOOK;
                if (lookAt < 0 || st != State::Ready || (ask.resumes && want < front())) {
                    lookAt = now + look;
                    waitedLately = 0;
                    measuredAt = now;
                    bytesThen = fig.bytes;
                    return;
                }
                if (waiting && now - waitCounted > 0) {
                    waitedLately += now - waitCounted;
                }
                waitCounted = now;
                if (trying && closes && !lanesCame) {
                    // it is looked at from the moment every lane brings something: a handshake is not a slow lane
                    int coming = 0;
                    for (const Transfer *t: running) {
                        coming += t->firstByte >= 0 ? 1 : 0;
                    }
                    if (coming >= lanes) {
                        lanesCame = true;
                        measuredAt = now;
                        bytesThen = fig.bytes;
                        lookAt = now + look;
                    }
                }
                if (now < lookAt) {
                    return;
                }
                const double waited = waitedLately, span = now - measuredAt;
                // the last second tells it where a lane begins at once; where each piece begins anew, a whole look
                const double brought = closes && span > 0.2 ? (double) (fig.bytes - bytesThen) / span : rate();
                waitedLately = 0;
                measuredAt = now;
                bytesThen = fig.bytes;
                lookAt = now + LOOK;
                if (trying) {
                    trying = false;
                    if (brought < rateBefore * 1.15) {
                        lanes = std::max(1, lanes - 1);
                        noMoreUntil = now + pause;
                        pause = std::min(600.0, pause * 2);
                    }
                } else if (closes && !everyoneBrings()) {
                    // UI10: nothing to judge or to share yet. A lane begun now stood behind the whole of a piece not
                    // even answered: 8 MiB ahead of the reader (1.5 Mbit/s: a resumed film 8 s later than with FFmpeg)
                    lookAt = now + 0.1;
                } else if (waited > look * 0.3 && lanes < most && !strict && now > noMoreUntil && brought < ENOUGH) {
                    rateBefore = std::max(brought, rate());   // (a line that only just got going looks slow)
                    lanes++;
                    trying = true;
                    lanesCame = false;
                    lookAt = now + (closes ? LANE_PATIENCE : LOOK + std::min(1.5, answer * 4));
                    // the others get something the reader needs soon: a long piece on its way is shared
                    for (Transfer *t: running) {
                        const int64_t share = closes ? std::max(CLOSING_LEAST, (int64_t) (t->rate(now) * closingSeconds()))
                                                     : std::max(LEAST_PIECE, (int64_t) (t->rate(now) * PIECE_SECONDS));
                        const int64_t stop = (t->pos + share) / BLOCK * BLOCK;
                        if (t->taken && stop < t->end && t->from < layoutLate()) {
                            t->end = stop;
                            t->cut = true;
                        }
                    }
                }
                fig.lanes = std::max(fig.lanes, lanes);
            }

            // the part of the file's start that is kept, and that a player goes through on its way to another place
            int64_t front() const { return std::max(FRONT, layout.front); }

            int64_t layoutLate() const { return layout.late >= 0 ? layout.late : total; }

            // room for another request: a lane is free or about to be
            bool room(double now) const {
                int busy = 0;
                for (const Transfer *t: running) {
                    busy += ending(t, now) ? 0 : 1;
                }
                return strict ? running.empty() : busy < lanes && (int) running.size() <= lanes;
            }

            void plan(double now) {
                if (st == State::Opening) {
                    if (running.empty() && now >= retryAt) {
                        // where the connection is not free again afterwards, it goes on with what the reader needs next
                        begin(0, mp4Name(ask.name.empty() ? ask.url : ask.name) ? MOST_PIECE
                                 : !(closes || expectClosing) ? HEAD : ask.resumes ? CLOSING_FRONT : MOST_PIECE, now);
                    }
                    return;
                }
                if (st != State::Ready) {
                    while (!running.empty()) {
                        end(running.back());
                    }
                    return;
                }
                readLayout();
                const int64_t at = std::min(want, total);
                ahead = waiting || now - lastWaited < CALM ? WINDOW : closes ? CLOSING_CALM : CALM_WINDOW;
                const int64_t until = std::min(total, at + ahead);
                const bool behind = layout.late >= 0 && (!layout.onlyIndex || ask.resumes);
                const bool passing = ask.resumes && at < front();
                // the reader's own place first
                int64_t gap = at < total ? hole(at, at + 1) : -1;
                if (gap < 0 && at < total && !complete(at / BLOCK)) {
                    // on its way, but as the end of a long piece: from here at once
                    Transfer *t = claimant(at / BLOCK);
                    const double far = t != nullptr ? (double) (at - t->pos) : 0;
                    if (far > (double) PASSING && far > t->rate(now) * 0.7) {
                        end(t);
                        gap = hole(at, at + 1);
                    }
                }
                if (gap >= 0) {
                    jumpedAt = now;
                    makeWay(at, until, now);
                }
                if (now < retryAt) {
                    return;
                }
                if (gap >= 0) {
                    if (idle == 0) {
                        for (const Transfer *t: running) {
                            if (nearlyFree(t, now)) {
                                return;
                            }
                        }
                    }
                    while (!running.empty() && (strict || (int) running.size() > lanes)) {   // the one furthest ahead
                        end(*std::max_element(running.begin(), running.end(), [](Transfer *a, Transfer *b) {
                            return a->pos < b->pos;
                        }));
                    }
                    place(gap, until, passing, now);
                }
                if (behind && fig.lateAt <= 0 && allThere(layout.late)) {
                    fig.lateAt = now - began;
                }
                if (behind && !strict && (closes || expectClosing) && (int) running.size() <= lanes) {
                    // no connection becomes free for it: beside what the reader has, not after it
                    const int64_t next = hole(layout.late, total);
                    if (next >= 0) {
                        begin(next, std::min(total, (next / BLOCK) * BLOCK + MOST_PIECE), now);
                    }
                }
                while (room(now)) {
                    int64_t next = behind ? hole(layout.late, total) : -1;
                    if (next >= 0) {
                        begin(next, std::min(total, (next / BLOCK) * BLOCK + MOST_PIECE), now);
                        continue;
                    }
                    // on the way to another place only what the reader asks for
                    next = passing ? -1 : hole(at, until);
                    // enough ahead: wait until a whole piece is worth asking for
                    if (next < 0 || (next - at > ahead / 2 && until - next < std::min(pieceSize(), ahead / 2)
                                    && until < total)) {
                        break;
                    }
                    if (closes && next - at > std::max(2 * CLOSING_LEAST, (int64_t) ((double) rate() * CLOSING_AHEAD))
                        && std::any_of(running.begin(), running.end(), [&](const Transfer *t) {
                               return t->pos < next && !ending(t, now);
                           })) {
                        break;   // UI10: too far ahead to be of use beside what is on its way
                    }
                    place(next, until, false, now);
                }
                forget(at, until);
            }

            bool allThere(int64_t from) const {
                for (int64_t b = from / BLOCK; b * BLOCK < total; b++) {
                    if (!complete(b)) {
                        return false;
                    }
                }
                return true;
            }

            void place(int64_t from, int64_t until, bool passing, double now) {
                // before it goes on to another place: what it asks for; all of an index; twice as much each time after
                const int64_t size = !passing ? pieceSize()
                                              : std::max(std::max(passed, asked + BLOCK), layout.front - from);
                if (passing) {
                    passed = std::min(MOST_PIECE, passed * 2);
                }
                int64_t to = (std::min(std::max(until, from + PASSING), from + size) / BLOCK) * BLOCK;
                to = until >= total && total - from <= size ? total : std::min(to, total);
                for (int64_t b = from / BLOCK + 1; b * BLOCK < to; b++) {
                    if (complete(b) || claimant(b) != nullptr) {
                        to = b * BLOCK;
                        break;
                    }
                }
                begin(from, to, now);
            }

            void readLayout() {
                if (layout.known || looked >= FRONT) {
                    return;
                }
                int64_t there = 0;
                for (int64_t b = 0; there < FRONT; b++) {
                    auto it = blocks.find(b);
                    if (it == blocks.end()) {
                        break;
                    }
                    there += it->second.filled;
                    if (it->second.filled < BLOCK) {
                        break;
                    }
                }
                if (there < 1024 || there == looked) {
                    return;
                }
                looked = there;
                std::string head;
                head.reserve((size_t) there);
                for (int64_t b = 0; (int64_t) head.size() < there; b++) {
                    head.append(blocks[b].data.get(), (size_t) blocks[b].filled);
                }
                layout = filmlayout::read(head, total);
                fig.late = layout.late >= 0;
            }

            void forget(int64_t at, int64_t until) {
                const auto keep = (size_t) ((WINDOW + BEHIND + front()) / BLOCK + 64);
                if (blocks.size() <= keep) {
                    return;
                }
                for (auto it = blocks.begin(); it != blocks.end();) {
                    const int64_t from = it->first * BLOCK;
                    const bool kept = from < front() || (layout.late >= 0 && from + BLOCK > layout.late)
                                      || (from + BLOCK > at - BEHIND && from < until + MOST_PIECE) || claimant(it->first);
                    if (kept) {
                        ++it;
                    } else {
                        fig.unused += it->second.filled - it->second.used;
                        it = blocks.erase(it);
                    }
                }
            }

            void run() {
                CURLM *own = newMulti();
                share = curl_share_init();
                curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
                curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
                curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
                {
                    std::lock_guard<std::mutex> l(m);
                    multi = own;
                }
                while (!quit.load()) {
                    bool nothing;
                    {
                        std::lock_guard<std::mutex> l(m);
                        const double now = clockx::monotonic();
                        while (!lately.empty() && now - lately.front().first > 1) {
                            latelyBytes -= lately.front().second;
                            lately.pop_front();
                        }
                        fig.bestRate = std::max(fig.bestRate, latelyBytes);
                        if (afresh && running.empty()) {
                            afresh = false;
                            idle = 0;
                            curl_multi_cleanup(own);
                            multi = own = newMulti();
                        }
                        quietOnes(now);
                        judgeLanes(now);
                        plan(now);
                        nothing = running.empty();
                        if (st == State::Unsuitable || st == State::Failed) {
                            break;
                        }
                    }
                    int still = 0;
                    curl_multi_perform(own, &still);
                    int left = 0;
                    while (CURLMsg *msg = curl_multi_info_read(own, &left)) {
                        if (msg->msg != CURLMSG_DONE) {
                            continue;
                        }
                        const CURLcode rc = msg->data.result;
                        char *t = nullptr;
                        curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &t);
                        std::lock_guard<std::mutex> l(m);
                        finished((Transfer *) t, rc, clockx::monotonic());
                    }
                    if (nothing) {
                        std::unique_lock<std::mutex> l(m);
                        if (!quit.load() && hasNothingToDo()) {
                            changed.wait_for(l, std::chrono::milliseconds(20));
                        }
                    } else {
                        curl_multi_poll(own, nullptr, 0, 10, nullptr);
                    }
                }
                {
                    std::lock_guard<std::mutex> l(m);
                    while (!running.empty()) {
                        end(running.back());
                    }
                    multi = nullptr;
                }
                curl_multi_cleanup(own);
                curl_share_cleanup(share);
                // what arrived stays readable for a reader still there (a film given up); a closed one is empty
                std::lock_guard<std::mutex> l(m);
                for (const auto &b: blocks) {
                    fig.unused += b.second.filled - b.second.used;
                }
                LOG_I("net", "film: %s", fig.line().c_str());
                if (quit.load()) {
                    blocks.clear();
                }
                changed.notify_all();
            }

            bool hasNothingToDo() const {
                return running.empty() && (st != State::Ready || want >= total || complete(want / BLOCK)
                                           || clockx::monotonic() < retryAt);
            }
        };
    }

    std::string Figures::line() const {
        char b[460];
        snprintf(b, sizeof b, "first byte after %.2f s (name %.2f, connected %.2f, secure %.2f; %d redirect(s)), ready %.2f, "
                              "%s; %d request(s) over %d connection(s)%s, at most %d at once (%d lane(s)), %d again, %d replaced; "
                              "%.1f MiB received (%.1f never read), best second %.1f Mbit/s; the reader waited %.1f s",
                 firstByteAt, nameAt, connectAt, tlsAt, redirects, readyAt,
                 !late ? "nothing behind the pictures" : lateAt > 0 ? ("its end there after " + std::to_string(lateAt).substr(0, 4) + " s").c_str()
                                                                    : "its end not needed",
                 requests, connects, closes ? " (the server closes them)" : "", most, lanes, retries, replaced, (double) bytes / 1048576.0, (double) unused / 1048576.0,
                 (double) bestRate * 8 / 1e6, waited);
        return b;
    }

    std::shared_ptr<Film> Film::start(const Ask &ask) {
        auto f = std::make_shared<Impl>(ask);
        f->launch();
        return f;
    }

    void waitForAll(double seconds) {
        const double until = clockx::monotonic() + seconds;
        std::mutex m;
        std::condition_variable cv;
        std::unique_lock<std::mutex> l(m);
        while (g_threads.load() > 0 && clockx::monotonic() < until) {
            cv.wait_for(l, std::chrono::milliseconds(20));
        }
    }
}
