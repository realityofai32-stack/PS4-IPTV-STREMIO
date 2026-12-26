// network/film_stream.h against film_server.py: every byte is the film's own, whatever the server does; what cannot be
// read says so in time. film_it <http://127.0.0.1:port> (run-film-tests.sh: plain, ASan + UBSan, TSan)
#include <algorithm>
#include <sstream>
#include <curl/curl.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "network/film_stream.h"

using filmstream::Film;
using filmstream::Kind;
using filmstream::State;

static std::string base;
static std::atomic<int> failures{0};
static constexpr int64_t SIZE = 64 * 1024 * 1024 + 777;

#define CHECK(x) do { if (!(x)) { failures++; printf("  FAILED %s:%d %s\n", __func__, __LINE__, #x); } } while (0)

static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static bool right(const char *b, int64_t at, int64_t n) {
    for (int64_t i = 0; i < n; i++) {
        const int64_t k = (at + i) % 65536;
        if ((unsigned char) b[i] != (unsigned char) ((k * 31 + (k >> 8) * 7) & 255)) {
            return false;
        }
    }
    return true;
}

static std::shared_ptr<Film> open(const char *path, bool resumes = false, double patience = 6) {
    filmstream::Ask a;
    a.url = base + path;
    a.userAgent = "V7-test";
    a.headers = {"X-Test: 1"};
    a.resumes = resumes;
    a.patience = patience;
    return Film::start(a);
}

// reads [from, from + n) in a player's pieces; false: failed or wrong
static bool readAll(Film &f, int64_t from, int64_t n, int64_t piece = 131072) {
    std::vector<char> b((size_t) piece);
    f.seek(from);
    int64_t done = 0;
    while (done < n) {
        const int64_t got = f.read(from + done, b.data(), std::min(piece, n - done), nullptr);
        if (got <= 0 || !right(b.data(), from + done, got)) {
            printf("  read at %lld: %lld\n", (long long) (from + done), (long long) got);
            return false;
        }
        done += got;
    }
    return true;
}

static void whole(const char *path) {
    auto f = open(path);
    CHECK(f->size(nullptr) == SIZE);
    CHECK(readAll(*f, 0, SIZE));
    char c;
    CHECK(f->read(SIZE, &c, 1, nullptr) == 0);
    f->close();
    CHECK(f->read(0, &c, 1, nullptr) == -1);
}

static void jumps(const char *path, unsigned seed, int count) {
    auto f = open(path, seed & 1);
    std::mt19937 r(seed);
    CHECK(readAll(*f, 0, 200000));
    CHECK(readAll(*f, SIZE - 50000, 50000));
    for (int i = 0; i < count; i++) {
        const int64_t at = (int64_t) (r() % (unsigned) (SIZE - 400000));
        CHECK(readAll(*f, at, 1 + r() % 390000, 1 + r() % 300000));
    }
    f->close();
}

static void unsuitable() {
    for (const char *p: {"/noranges", "/hls"}) {
        auto f = open(p);
        const double t = now();
        CHECK(f->size(nullptr) == -1);
        CHECK(f->state() == State::Unsuitable && now() - t < 2);
        char c;
        CHECK(f->read(0, &c, 1, nullptr) == -1);
        f->close();
    }
}

static void refused() {
    for (const char *p: {"/404", "/403"}) {
        auto f = open(p);
        CHECK(f->size(nullptr) == -1);
        const auto t = f->trouble();
        CHECK(t.kind == Kind::Http && t.final && t.status == (p[3] == '4' ? 404 : 403));
        CHECK(t.text.compare(0, 10, "HTTP error") == 0);
        CHECK(f->trouble().kind == Kind::None);
        f->close();
    }
}

static void gone() {   // what came is still played, then the reason
    auto f = open("/gone");
    CHECK(f->size(nullptr) == -1 || f->read(0, std::vector<char>(1000).data(), 1000, nullptr) > 0);
    std::vector<char> b(131072);
    int64_t at = 0, got;
    while ((got = f->read(at, b.data(), (int64_t) b.size(), nullptr)) > 0) {
        CHECK(right(b.data(), at, got));
        at += got;
    }
    CHECK(got == -1);
    const auto t = f->trouble();
    CHECK(t.final && t.kind == Kind::Http && t.status == 404);
    f->close();
}

static void dead() {
    auto f = open("/dead", false, 3);
    double t = now();
    CHECK(f->size(nullptr) == -1 && now() - t > 2 && now() - t < 6);
    CHECK(f->trouble().final);
    f->close();
    auto g = open("/dead", false, 20);   // closing and canceling never wait
    std::atomic<bool> cancel{false};
    std::thread stop([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        cancel = true;
    });
    t = now();
    CHECK(g->size(&cancel) == -1 && now() - t < 0.6);
    stop.join();
    t = now();
    g->close();
    g.reset();
    CHECK(now() - t < 0.1);
}

static void refusedPort() {
    filmstream::Ask a;
    a.url = "http://127.0.0.1:9/x";
    a.patience = 3;
    auto f = Film::start(a);
    const double t = now();
    CHECK(f->size(nullptr) == -1 && now() - t < 8);
    CHECK(f->trouble().kind == Kind::Network);
    f->close();
}

static void frugal() {   // the start of a film: few connections, no request too many
    auto f = open("/link");
    CHECK(readAll(*f, 0, 1 << 20));
    const auto g = f->figures();
    CHECK(g.redirects == 1 && g.connects <= 2 && g.requests <= 4);
    f->close();
}

// a server that ends the connection after every answer: few and long pieces, found out at the first answer; the next
// film from there begins with a long one. One that does not say so is found out too
static void closing() {
    {
        auto f = open("/closing");
        CHECK(readAll(*f, 0, SIZE));
        const auto g = f->figures();
        CHECK(g.closes && g.connects == g.requests && g.requests <= 20);   // 64 MiB: 8 MiB each, and the first
        printf("  closing: %d request(s), %d connection(s), %d lane(s)\n", g.requests, g.connects, g.lanes);
        f->close();
    }
    {
        auto f = open("/closing");
        CHECK(readAll(*f, 0, 4 << 20));
        CHECK(f->figures().requests <= 2);   // no short first one any more
        f->close();
    }
    auto f = open("/hushed");
    CHECK(readAll(*f, 0, 40 << 20));
    CHECK(f->figures().closes);
    f->close();
}

static void limited() {   // 1 MB/s a connection, a new one for every piece: three bring about three times as much
    auto f = open("/limited");
    const double t = now();
    CHECK(readAll(*f, 0, 40 << 20));
    const auto g = f->figures();
    const double took = now() - t;
    printf("  limited: %.1f s, %d request(s), %d lane(s)\n", took, g.requests, g.lanes);
    CHECK(g.lanes == 3 && took < 30 && g.requests <= 24);
    f->close();
}

static void window() {   // a reader that stops: the memory stays bounded
    auto f = open("/ok");
    CHECK(readAll(*f, 0, 300000));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    CHECK(f->figures().bytes <= (17 << 20));
    CHECK(readAll(*f, 300000, 20 << 20));
    // a player with enough in hand reads a little now and then: little is taken ahead of it
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    f->close();
    auto g = open("/ok");
    CHECK(readAll(*g, 0, 100000));
    for (int i = 0; i < 40; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        CHECK(readAll(*g, 100000 + i * 800000, 800000));
    }
    CHECK(g->figures().bytes - (100000 + 40 * 800000) <= (5 << 20));
    g->close();
}

static std::string fetched(const std::string &path) {
    std::string body;
    CURL *c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, (base + path).c_str());
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *d, size_t, size_t n, void *to) -> size_t {
        ((std::string *) to)->append(d, n);
        return n;
    });
    curl_easy_perform(c);
    curl_easy_cleanup(c);
    return body;
}

// a line slower than the film and a server that closes: what a further connection asks for stands near the reader (it
// was 8 MiB ahead: 27 s of this line, taken from what the reader waited for)
static void thin() {
    auto f = open("/thin", true);
    CHECK(readAll(*f, 0, 100000));
    constexpr int64_t AT = 20 << 20;
    CHECK(readAll(*f, AT, 2 << 20));
    int64_t furthest = 0;
    std::stringstream starts(fetched("/starts/thin"));
    for (std::string one; std::getline(starts, one, ',');) {
        furthest = std::max<int64_t>(furthest, atoll(one.c_str()));
    }
    printf("  thin: furthest request %.1f MiB after the place, %d lane(s)\n", (double) (furthest - AT) / (1 << 20), f->figures().lanes);
    CHECK(furthest >= AT && furthest <= AT + (5 << 20));
    f->close();
}

int main(int argc, char **argv) {
    base = argc > 1 ? argv[1] : "";
    curl_global_init(CURL_GLOBAL_ALL);
    const std::vector<std::pair<const char *, std::function<void()>>> tests = {
            {"whole", [] { whole("/ok"); }}, {"link", [] { whole("/link"); }}, {"drop", [] { whole("/drop"); }},
            {"busy", [] { whole("/busy"); }}, {"expire", [] { jumps("/expire", 5, 12); }},
            {"strict", [] { jumps("/strict", 4, 6); }}, {"stall", [] { jumps("/stall", 2, 5); }},
            {"jumps", [] { jumps("/ok", 1, 40); }}, {"jumps slow", [] { jumps("/slow", 3, 15); }},
            {"open end", [] { whole("/open"); }}, {"open jumps", [] { jumps("/open", 7, 15); }},
            {"unsuitable", unsuitable}, {"refused", refused}, {"gone", gone}, {"dead", dead},
            {"no server", refusedPort}, {"frugal", frugal}, {"window", window},
            {"closing", closing}, {"limited", limited}, {"thin", thin}, {"closing jumps", [] { jumps("/slowclosing", 9, 15); }},
            {"closing resume", [] { jumps("/closing", 11, 20); }}};
    std::vector<std::thread> all;
    for (const auto &t: tests) {
        all.emplace_back([&t]() {
            const double from = now();
            t.second();
            printf("%-12s %.1f s\n", t.first, now() - from);
            fflush(stdout);
        });
    }
    for (auto &t: all) {
        t.join();
    }
    filmstream::waitForAll(3);
    printf("%s (%d failed checks)\n", failures ? "FAILED" : "film stream: all passed", failures.load());
    return failures ? 1 : 0;
}
