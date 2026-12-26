// UI8A: what a film file's first bytes tell (network/film_layout.h), the add-ons' answers kept for a while
// (app/stream_answers.h), the wait before the first picture (player/buffer_policy.h). The reader itself:
// tests/stream-open/run-film-tests.sh
#include <atomic>
#include <thread>
#include <vector>

#include "check.h"
#include "../../src/app/stream_answers.h"
#include "../../src/network/film_layout.h"
#include "../../src/player/buffer_policy.h"

namespace {
    std::string big(uint64_t v, int n) {
        std::string s;
        for (int i = n - 1; i >= 0; i--) {
            s += (char) (v >> (8 * i));
        }
        return s;
    }

    std::string element(uint64_t id, int idBytes, const std::string &body) {
        return big(id, idBytes) + (char) 0x01 + big(body.size(), 7) + body;   // an 8-byte size
    }

    std::string seek(uint64_t id, uint64_t at) {
        return element(0x4DBB, 2, element(0x53AB, 2, big(id, 4)) + element(0x53AC, 2, big(at, 8)));
    }

    // EBML header, Segment, SeekHead, Info, the first cluster
    std::string mkv(const std::string &seeks, bool cluster = true, size_t info = 100) {
        const std::string head = element(0x1A45DFA3, 4, std::string(20, 'x'));
        std::string body = element(0x114D9B74, 4, seeks) + element(0x1549A966, 4, std::string(info, 'i'));
        if (cluster) {
            body += big(0x1F43B675, 4) + std::string("\x01\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8) + std::string(500, 'c');
        }
        return head + big(0x18538067, 4) + std::string("\x01\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8) + body;
    }

    const int64_t SEGMENT = 4 + 8 + 20 + 4 + 8;   // where the positions count from
    const int64_t BYTES = 4LL << 30;

    std::string box(const char *type, uint64_t size, const std::string &body = "") {
        return big(size, 4) + type + body;
    }
}

TEST(film_layout_matroska) {
    // mkvmerge: Cues, then Tags, at the end
    filmlayout::Layout l = filmlayout::read(mkv(seek(0x1C53BB6B, BYTES - 900000) + seek(0x1254C367, BYTES - 2000)), BYTES);
    CHECK(l.known && l.late == SEGMENT + BYTES - 900000 && !l.onlyIndex);
    // only the Cues: not needed at the start of the film
    l = filmlayout::read(mkv(seek(0x1549A966, 200) + seek(0x1C53BB6B, BYTES - 900000)), BYTES);
    CHECK(l.known && l.onlyIndex && l.late == SEGMENT + BYTES - 900000);
    // everything in front
    l = filmlayout::read(mkv(seek(0x1549A966, 200)), BYTES);
    CHECK(l.known && l.late < 0);
    // a position beyond the file, or a "late" part of gigabytes
    l = filmlayout::read(mkv(seek(0x1C53BB6B, BYTES * 2)), BYTES);
    CHECK(l.known && l.late < 0);
    l = filmlayout::read(mkv(seek(0x1C53BB6B, BYTES / 4)), BYTES);
    CHECK(l.known && l.late < 0);
    // the head ends before the first cluster: the list alone tells when it points to the end; otherwise later
    const std::string far = mkv(seek(0x1C53BB6B, BYTES - 5000), false, 90000);
    CHECK(filmlayout::read(far.substr(0, 4096), BYTES).late == SEGMENT + BYTES - 5000);
    CHECK(!filmlayout::read(mkv(seek(0x1549A966, 200), false, 90000).substr(0, 4096), BYTES).known);
    // cut anywhere, or changed: never a crash, never a place outside of the file
    const std::string whole = mkv(seek(0x1C53BB6B, BYTES - 900000) + seek(0x1254C367, BYTES - 2000));
    for (size_t n = 0; n < whole.size(); n++) {
        const filmlayout::Layout c = filmlayout::read(whole.substr(0, n), BYTES);
        CHECK(c.late < BYTES);
        std::string bad = whole;
        bad[n] = (char) (bad[n] ^ 0xA5);
        CHECK(filmlayout::read(bad, BYTES).late < BYTES);
    }
}

TEST(film_layout_mp4) {
    const std::string ftyp = box("ftyp", 24, std::string(16, 'f'));
    filmlayout::Layout l = filmlayout::read(ftyp + box("moov", 900000, "xxxxxxxxxxxxxxxx"), BYTES);
    CHECK(l.known && l.late < 0 && l.front == 24 + 900000);
    l = filmlayout::read(ftyp + box("mdat", 1, big((uint64_t) BYTES - 24 - 700000, 8)) + "data", BYTES);
    CHECK(l.known && l.late == BYTES - 700000 && !l.onlyIndex);
    l = filmlayout::read(ftyp + box("free", 8) + box("mdat", 1000000, "12345678"), 1500000);
    CHECK(l.known && l.late == 24 + 8 + 1000000);
    l = filmlayout::read(ftyp + box("mdat", 0, "12345678"), BYTES);   // to the end of the file
    CHECK(l.known && l.late < 0);
    CHECK(!filmlayout::read(ftyp + box("free", 100000, "12345678"), BYTES).known);
    CHECK(!filmlayout::read(ftyp + box("free", 3, "12345678"), BYTES).known);
    CHECK(filmlayout::read(std::string(200, 'G'), BYTES).known);
}

TEST(film_layout_playlists) {
    CHECK(filmlayout::playlist("#EXTM3U\n", ""));
    CHECK(filmlayout::playlist("\xEF\xBB\xBF#EXTM3U\n", "text/plain"));
    CHECK(filmlayout::playlist("", " Application/vnd.apple.mpegURL\r\n"));
    CHECK(filmlayout::playlist("<?xml version", "") && filmlayout::playlist("x", "application/dash+xml"));
    CHECK(!filmlayout::playlist("\x1A\x45\xDF\xA3", "video/x-matroska"));
}

TEST(stream_answers_are_used_again_for_a_while) {
    StreamAnswers a;
    double t = 100;
    auto clock = [&t]() { return t; };
    auto no = []() { return false; };
    std::string body;
    CHECK(!a.find("x", false, clock, no, body));
    a.done("x", "answer", t);
    CHECK(a.find("x", false, clock, no, body) && body == "answer");
    CHECK(!a.find("x", true, clock, no, body));                 // asked again on purpose
    a.done("x", "", t);                                         // and failed: nothing old is used
    CHECK(!a.find("x", false, clock, no, body));
    a.done("x", "new", t);
    t += StreamAnswers::KEPT + 1;
    CHECK(!a.find("x", false, clock, no, body));
    a.done("x", "", t);
    CHECK(a.size() == 0);
    for (int i = 0; i < 40; i++) {                              // the memory stays bounded, the newest stay
        const std::string k = std::to_string(i);
        CHECK(!a.find(k, false, clock, no, body));
        a.done(k, std::string(1 << 20, 'x'), t += 1);
    }
    CHECK(a.size() <= 8 && a.find("39", false, clock, no, body) && !a.find("0", false, clock, no, body));
}

TEST(stream_answers_share_a_request) {
    StreamAnswers a;
    std::atomic<int> asked{0}, right{0};
    auto clock = []() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    std::vector<std::thread> all;
    for (int i = 0; i < 6; i++) {
        all.emplace_back([&, i]() {
            std::string body;
            if (!a.find("x", i == 3, clock, []() { return false; }, body)) {
                asked++;
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                a.done("x", "answer", clock());
                body = "answer";
            }
            right += body == "answer";
        });
    }
    for (auto &t: all) {
        t.join();
    }
    CHECK(asked >= 1 && asked <= 2 && right == 6);
    std::string body;                                           // a canceled one does not wait
    CHECK(!a.find("y", false, clock, []() { return false; }, body));
    const double from = clock();
    CHECK(!a.find("y", false, clock, []() { return true; }, body) && clock() - from < 0.02);
}

TEST(sources_are_asked_ahead_once) {
    AheadOfPlay r;
    CHECK(!r.rest("a", 10) && !r.rest("a", 11) && r.rest("a", 11.3) && !r.rest("a", 12));
    CHECK(!r.rest("b", 12.1) && !r.rest("a", 12.2) && !r.rest("a", 14));      // passing by; "a" is known
    CHECK(!r.rest("", 20) && !r.rest("", 30));
    CHECK(!r.rest("a", 1000) && r.rest("a", 1002));
}

TEST(opening_wait_follows_the_connection) {
    using namespace bufferpolicy;
    CHECK(openingWait(StabilityPreset::Balanced, 0) == 3 && openingWait(StabilityPreset::Balanced, 1.2) == 3);
    CHECK(openingWait(StabilityPreset::Balanced, 1.5) == 2 && openingWait(StabilityPreset::Balanced, 2.5) == 1);
    CHECK(openingWait(StabilityPreset::MaxStability, 1.2) == 8 && openingWait(StabilityPreset::MaxStability, 4) == 2);
    CHECK(openingWait(StabilityPreset::Fast, 0) == 1 && openingWait(StabilityPreset::Fast, 9) == 1);

    Adaptive a;
    a.begin(Kind::Vod, StabilityPreset::Balanced, 0);
    Sample s;
    s.now = 1;
    s.cachePaused = true;
    CHECK(a.opening() && !a.update(s).waitChanged);             // nothing measured: the preset's
    s.sourceBits = 30e6;
    s.averageBits = 10e6;
    s.now = 1.1;
    Decision d = a.update(s);
    CHECK(d.waitChanged && d.wait == 1);
    s.started = true;
    s.now = 1.3;
    CHECK(!a.update(s).waitChanged && a.opening());             // the first picture stands and waits
    s.cachePaused = false;
    s.now = 1.6;
    d = a.update(s);
    CHECK(d.waitChanged && d.wait == 3 && !a.opening() && a.waits() == 0);   // for any later wait: the preset's
    a.begin(Kind::Live, StabilityPreset::Balanced, 0);
    CHECK(!a.opening());
}
