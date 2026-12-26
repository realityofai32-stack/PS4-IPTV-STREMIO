// Pictures fetched before anybody looks at them: how much and how fast (images/ahead.h), the disk part
// (images::loadAhead, DiskCache::has), and Home's pictures kept for the next start (ui2/home_list.h).

#include <atomic>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "../../src/images/ahead.h"
#include "../../src/images/image_pipeline.h"
#include "../../src/images/picture_hosts.h"
#include "../../src/platform/fs.h"
#include "../../src/ui2/home_list.h"

using images::Ahead;

namespace {
    std::vector<Ahead::Item> posters(int n, const std::string &name = "p") {
        std::vector<Ahead::Item> out;
        for (int i = 0; i < n; i++) {
            out.push_back({name + std::to_string(i), false});
        }
        return out;
    }

    // every picture takes `seconds` for `kb` KB; how many were stored in `length` s
    int run(Ahead &a, double seconds, size_t kb, double length, double &now) {
        struct Flight { Ahead::Item item; double end; };
        std::vector<Flight> flights;
        int stored = 0;
        for (const double until = now + length; now < until; now += 0.01) {
            for (size_t i = 0; i < flights.size();) {
                if (now >= flights[i].end) {
                    a.took(kb * 1024, seconds);
                    a.ended(flights[i].item, Ahead::End::Stored, kb * 1024, seconds, now);
                    flights.erase(flights.begin() + (long) i);
                    stored++;
                } else {
                    i++;
                }
            }
            Ahead::Item item;
            while (a.next(now, 4 - (int) flights.size(), item)) {
                flights.push_back({item, now + seconds});
            }
            CHECK((int) flights.size() <= a.paceOf(Ahead::Speed::Fast).together && (int) flights.size() == a.inFlight());
        }
        for (const Flight &f: flights) {
            a.ended(f.item, Ahead::End::Cancelled, 0, 0, now);
        }
        return stored;
    }

    std::string png() {     // a file the format check takes for a PNG (never decoded here)
        return std::string("\x89PNG\r\n\x1a\n", 8) + std::string(300, 'x');
    }

    std::string folder(const char *name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        const std::string dir = std::string(base ? base : "/tmp") + "/" + name;
        fs::ensureDir(dir);
        for (const auto &e: fs::listDir(dir)) {
            fs::removeFile(fs::join(dir, e.name));
        }
        return dir;
    }
}

TEST(ahead_speed_is_what_pictures_really_took) {
    Ahead a;
    CHECK(a.speed() == Ahead::Speed::Unknown);
    a.took(60 * 1024, 0.1);
    a.took(60 * 1024, 0.1);
    CHECK(a.speed() == Ahead::Speed::Unknown);           // two pictures say little
    a.took(60 * 1024, 0.1);
    CHECK(a.speed() == Ahead::Speed::Fast);
    a.took(60 * 1024, 9);                                // one slow answer changes nothing
    CHECK(a.speed() == Ahead::Speed::Fast);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 1.0);
    CHECK(a.speed() == Ahead::Speed::Fair);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 4);
    CHECK(a.speed() == Ahead::Speed::Slow);
    // a landscape picture of 500 KB in 1 s is a good connection, 20 KB in the same second is not
    CHECK(Ahead::usual(500 * 1024, 1) < 0.25 && Ahead::usual(20 * 1024, 1) > 1.5);
    a.took(0, 1);
    a.took(1024, 0);                                     // nothing came: says nothing
    CHECK(a.speed() == Ahead::Speed::Slow);
}

TEST(ahead_speed_does_not_flap_at_a_limit) {
    Ahead a;
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 0.5);
    CHECK(a.speed() == Ahead::Speed::Good);
    int changes = 0;
    Ahead::Speed was = a.speed();
    for (int i = 0; i < 400; i++) {                      // the median crosses 0.6 s again and again
        a.took(60 * 1024, i / 9 % 2 == 0 ? 0.65 : 0.55);
        changes += a.speed() != was;
        was = a.speed();
    }
    CHECK(changes == 0 && was == Ahead::Speed::Good);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 0.8);  // clearly slower
    CHECK(a.speed() == Ahead::Speed::Fair);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 0.55);
    CHECK(a.speed() == Ahead::Speed::Fair);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 0.45);
    CHECK(a.speed() == Ahead::Speed::Good);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 0.05); // two classes at once
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 5);
    CHECK(a.speed() == Ahead::Speed::Slow);
}

TEST(ahead_amount_and_rest_follow_the_connection) {
    int stored[4];
    const double each[4] = {0.1, 0.4, 1.0, 3.0};
    const Ahead::Speed speeds[4] = {Ahead::Speed::Fast, Ahead::Speed::Good, Ahead::Speed::Fair, Ahead::Speed::Slow};
    for (int i = 0; i < 4; i++) {
        Ahead a;
        a.plan(posters(3000));
        double now = 0;
        stored[i] = run(a, each[i], 60, 60, now);
        CHECK(a.speed() == speeds[i]);
    }
    CHECK(stored[0] > stored[1] && stored[1] > stored[2] && stored[2] > stored[3]);
    CHECK(stored[0] <= 240 && stored[1] <= 120 && stored[2] <= 40);
    CHECK(stored[3] <= 3);        // slow: once that is known nothing is fetched before it is asked for
    // the whole list is not fetched on a slow line, however long it stands
    Ahead slow;
    slow.plan(posters(3000));
    double now = 0;
    CHECK(run(slow, 2.0, 60, 2000, now) <= 3);
}

TEST(ahead_the_order_is_kept_and_nothing_is_asked_twice) {
    Ahead a;
    a.plan(posters(5));
    Ahead::Item i;
    CHECK(a.next(0, 4, i) && i.url == "p0");
    CHECK(!a.next(0, 4, i));                              // unknown speed: one at a time
    a.ended(i, Ahead::End::There, 0, 0, 0);
    CHECK(a.next(0, 4, i) && i.url == "p1");
    a.ended(i, Ahead::End::Cancelled, 0, 0, 0);
    CHECK(a.next(0, 4, i) && i.url == "p1");              // stopped: the next one again
    a.ended(i, Ahead::End::Stored, 1000, 0.1, 0);
    a.plan(posters(5));                                   // the same list anew: only what is missing
    CHECK(a.next(1, 4, i) && i.url == "p2");
    a.ended(i, Ahead::End::Unusable, 0, 0, 1);
    CHECK(a.next(1, 4, i) && i.url == "p3");
    CHECK(!a.next(1, 0, i));                              // no room: the page's own pictures run
    a.ended(i, Ahead::End::Stored, 1000, 0.1, 1);
    a.forget();
    CHECK(a.next(2, 4, i) && i.url == "p0");
}

TEST(ahead_a_failing_network_is_left_alone) {
    Ahead a;
    a.plan(posters(50));
    Ahead::Item i;
    double now = 0, last = 0;
    int asked = 0;
    for (; now < 1200; now += 0.5) {
        if (a.next(now, 4, i)) {
            CHECK(i.url == "p0");
            if (asked > 0) CHECK(now - last >= Ahead::HOLD_FIRST);
            last = now;
            asked++;
            a.ended(i, Ahead::End::Network, 0, 0, now);
        }
    }
    CHECK(asked >= 6 && asked <= 9);                      // 15, 30, 60, 120, 240, 300 s apart
    while (!a.next(now, 4, i)) now += 1;
    a.ended(i, Ahead::End::Stored, 1000, 0.1, now);
    CHECK(a.next(now + 0.1, 4, i) && i.url == "p1");      // it works again
}

TEST(ahead_landscapes_only_as_far_as_the_connection_allows) {
    Ahead a;
    std::vector<Ahead::Item> list;
    for (int i = 0; i < 400; i++) {
        list.push_back({"l" + std::to_string(i), true});
        list.push_back({"p" + std::to_string(i), false});
    }
    a.plan(list);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 1.0);   // fair: 40 posters, 4 landscape pictures
    Ahead::Item i;
    int large = 0, small = 0;
    double now = 0;
    for (int n = 0; n < 5000; n++, now += 1) {
        if (a.next(now, 4, i)) {
            (i.large ? large : small)++;
            a.ended(i, Ahead::End::Stored, 1000, 0.1, now);
        }
    }
    CHECK(large == 4 && small == 40);
    // a download runs: as on an ordinary line at most
    for (int n = 0; n < 9; n++) a.took(60 * 1024, 0.1);
    CHECK(a.pace().together == 2);
    a.setGentle(true);
    CHECK(a.pace().together == 1 && a.pace().posters == 40);
    for (int n = 0; n < 9; n++) a.took(60 * 1024, 5);
    CHECK(a.pace().together == 0);
    // and never more than its share of the disk cache in one run
    Ahead big;
    big.plan(posters(3000));
    now = 0;
    int stored = 0;
    for (int n = 0; n < 5000; n++, now += 1) {
        if (big.next(now, 4, i)) {
            big.took(400 * 1024, 0.1);
            big.ended(i, Ahead::End::Stored, 400 * 1024, 0.1, now);
            stored++;
        }
    }
    CHECK(big.fetched() >= Ahead::MOST_BYTES && big.fetched() < Ahead::MOST_BYTES + 400 * 1024 && stored == 103);
}

TEST(ahead_goes_to_the_disk_only_and_only_pictures) {
    images::DiskCache::Config cfg;
    cfg.dir = folder("ahead-cache");
    images::DiskCache disk(cfg);
    CHECK(disk.has("http://a/1", 100) == -1);             // the folder was not read yet: not known, never waited for
    int asked = 0;
    images::FetchResponse answer;
    answer.status = 200;
    answer.contentType = "image/png";
    answer.body = png();
    images::Fetcher fetch = [&](const std::string &) { asked++; return answer; };
    images::AheadOutcome o = images::loadAhead("http://a/1", disk, fetch, 100);
    CHECK(o.stored && !o.there && !o.network && o.took == png().size() && asked == 1);
    CHECK(disk.has("http://a/1", 100) == 1 && disk.has("http://a/2", 100) == 0);
    o = images::loadAhead("http://a/1", disk, fetch, 200);
    CHECK(o.there && !o.stored && asked == 1);            // there already: not asked again
    CHECK(disk.has("http://a/1", 100 + cfg.maxAgeSeconds + 1) == 0);      // too old: worth another request
    answer.body = "<html>";
    o = images::loadAhead("http://a/3", disk, fetch, 100);
    CHECK(!o.stored && !o.network && disk.has("http://a/3", 100) == 0);   // an error page is never kept
    answer.status = 404;
    o = images::loadAhead("http://a/4", disk, fetch, 100);
    CHECK(!o.stored && !o.network);
    answer.status = 503;
    CHECK(images::loadAhead("http://a/4", disk, fetch, 100).network);
    answer.networkError = true;
    CHECK(images::loadAhead("http://a/5", disk, fetch, 100).network);
    // after a start the file's own time says how old it is
    images::DiskCache again(cfg);
    CHECK(again.fileCount() == 1);
    CHECK(again.has("http://a/1", 100) == 1);
}

TEST(image_disk_cache_with_many_workers) {
    images::DiskCache::Config cfg;
    cfg.dir = folder("ahead-workers");
    cfg.maxBytes = 60 * 1024;
    cfg.trimTo = 40 * 1024;
    images::DiskCache disk(cfg);
    std::atomic<int> wrong{0}, good{0};
    std::vector<std::thread> workers;
    for (int w = 0; w < 6; w++) {
        workers.emplace_back([&, w] {
            for (int i = 0; i < 400; i++) {
                const int n = (i * 7 + w) % 40;
                const std::string url = "http://a/" + std::to_string(n), body((size_t) (1000 + n * 50), (char) ('a' + n % 26));
                std::string read;
                if (i % 3 == 0) {
                    disk.put(url, body, 1000);
                } else if (disk.get(url, 1000, read) != images::DiskCache::Lookup::Miss) {
                    (read == body ? good : wrong)++;
                }
                disk.has(url, 1000);
            }
        });
    }
    for (auto &w: workers) w.join();
    CHECK(wrong == 0 && good > 100);
    CHECK(disk.totalBytes() <= cfg.maxBytes);
    images::DiskCache after(cfg);                         // what is counted is what is there
    CHECK(after.totalBytes() == disk.totalBytes() && after.fileCount() == disk.fileCount());
}

TEST(home_list_keeps_each_sources_pictures) {
    using L = ui2::HomeList;
    L l;
    l.set("a", {{L::Kind::Stage, "http://x/1"}, {L::Kind::Card, "http://x/2"}, {L::Kind::Logo, "http://x/3"}});
    CHECK(l.dirty() && l.of("a").size() == 3 && l.of("b").empty());
    l.set("b", {{L::Kind::Wide, "http://y/1"}, {L::Kind::Small, ""}, {L::Kind::Small, "bad\tone"}});
    CHECK(l.of("b").size() == 1);                         // nothing empty, nothing that would break a line
    L read;
    read.read(l.text());
    CHECK(!read.dirty() && read.of("a") == l.of("a") && read.of("b") == l.of("b") && read.text() == l.text());
    read.set("a", {});                                    // an empty Home forgets nothing
    CHECK(!read.dirty() && read.of("a").size() == 3);
    read.set("b", l.of("b"));
    CHECK(!read.dirty());                                 // the same again: no write
    for (int i = 0; i < 9; i++) read.set("s" + std::to_string(i), {{L::Kind::Card, "http://z"}});
    CHECK(read.of("a").empty() && read.of("s8").size() == 1 && read.of("s3").size() == 1 && read.of("s2").empty());
    std::vector<L::Picture> many(200, {L::Kind::Card, "http://z"});
    read.set("m", many);
    CHECK(read.of("m").size() == L::PICTURES);
    read.read("no tabs\na\tz\thttp://x\na\tc\t\n\ta\nq\tc\thttp://q\n");
    CHECK(read.of("a").empty() && read.of("q").size() == 1);
}

// 2026-12-26: covers on a server the connection cannot reach (images/picture_hosts.h)
TEST(picture_hosts_leave_a_silent_server_alone) {
    images::Hosts h;
    const std::string dead = "https://covers.example.com/1.jpg", dead2 = "https://covers.example.com/2.jpg?a=/b", fine = "https://art.example.org/1.jpg";
    CHECK_EQ(images::Hosts::of(dead2), std::string("covers.example.com"));
    CHECK_EQ(images::Hosts::of("http://a.example.com:8080/x"), std::string("a.example.com:8080"));
    // no connection at all: nobody answers, so no server is singled out and everything is asked again as always
    for (int i = 0; i < 6; i++) {
        CHECK(!h.silent(dead, i) && !h.down(dead, i));
        CHECK(!h.silent(fine, i) && !h.down(fine, i));
    }
    // the connection is back: the first server that answers is used, the other is the silent one
    h.answered(fine, 7);
    CHECK(h.good(fine) && !h.good(dead) && !h.down(fine, 7) && h.down(dead, 7) && h.down(dead2, 7));
    // its rest over: one request finds out, the others still do not wait for it
    CHECK(h.down(dead, 7 + images::Hosts::HOLD_FIRST - 1));
    double now = 7 + images::Hosts::HOLD_FIRST;
    CHECK(!h.down(dead, now) && h.down(dead2, now));
    h.answered(fine, now + 1);
    CHECK(!h.silent(dead, now + 5));                    // said once
    CHECK(h.down(dead, now + 5 + images::Hosts::HOLD_FIRST * 3 - 1) && !h.down(dead, now + 5 + images::Hosts::HOLD_FIRST * 3));
    // it answers again: as if nothing had been
    h.answered(dead, now + 80);
    CHECK(h.good(dead) && !h.down(dead, now + 80));
    CHECK(!h.silent(dead, now + 81) && !h.down(dead, now + 81));        // one failure is not a silent server
    CHECK(!h.good(dead));
    h.answered(fine, now + 82);
    CHECK(h.silent(dead, now + 83) && h.down(dead, now + 83));
    // failures of requests that were on their way when it was given up do not lengthen its rest
    CHECK(!h.silent(dead, now + 84) && !h.silent(dead, now + 85));
    CHECK(!h.down(dead, now + 83 + images::Hosts::HOLD_FIRST));
    // the longest rest
    double t = now + 200;
    for (int i = 0; i < 8; i++) {
        h.answered(fine, t);
        h.down(dead, t);
        h.silent(dead, t);
        t += images::Hosts::HOLD_MOST + 1;
    }
    CHECK(!h.down(dead, t));
    h.forget();
    CHECK(!h.down(dead, t) && !h.good(fine));
}

TEST(picture_standins_are_stremios_own_posters) {
    images::Standins s;
    s.note("https://covers.example.com/1.jpg", "tt0111161");
    s.note(" https://covers.example.com/ 2.jpg", "tt18270542");
    CHECK_EQ(s.of("https://covers.example.com/1.jpg", false), std::string("https://images.metahub.space/poster/small/tt0111161/img"));
    CHECK_EQ(s.of("https://covers.example.com/1.jpg", true), std::string("https://images.metahub.space/poster/medium/tt0111161/img"));
    CHECK_EQ(s.of("https://covers.example.com/%202.jpg", false), std::string("https://images.metahub.space/poster/small/tt18270542/img"));
    // ids of other kinds, an episode's, no address, Stremio's own cover: nothing
    for (const char *id: {"", "tt", "tt12a4567", "kitsu:12", "tt0111161:1:2", "12345678", "tt123456789012"}) {
        s.note("https://covers.example.com/3.jpg", id);
    }
    s.note("https://images.metahub.space/poster/medium/tt0111161/img", "tt0111161");
    s.note("", "tt0111161");
    CHECK(s.of("https://covers.example.com/3.jpg", false).empty() && s.of("", false).empty());
    CHECK(s.of("https://images.metahub.space/poster/medium/tt0111161/img", false).empty());
}

TEST(picture_from_its_second_address) {
    images::DiskCache::Config cfg;
    cfg.dir = folder("second-address");
    cfg.maxAgeSeconds = 1000;
    images::DiskCache disk(cfg);
    const std::string own = "https://covers.example.com/1.jpg", other = "https://images.metahub.space/poster/small/tt0111161/img";
    // a 1 x 1 PNG
    static const unsigned char DOT[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 0x0d, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0x1f,
                                        0x15, 0xc4, 0x89, 0, 0, 0, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0, 5, 0, 1, 0xff, 0x89, 0x99,
                                        0x3d, 0x1d, 0, 0, 0, 0, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
    images::FetchResponse picture, nothing, gone;
    picture.status = 200;
    picture.contentType = "image/png";
    picture.body = std::string((const char *) DOT, sizeof(DOT));
    nothing.networkError = true;
    gone.status = 404;
    std::vector<std::string> asked;
    images::FetchResponse ownAnswer = nothing, otherAnswer = picture;
    const images::Fetcher fetch = [&](const std::string &u) {
        asked.push_back(u);
        return u == own ? ownAnswer : otherAnswer;
    };
    bool good = false;
    std::string second = other;
    const auto load = [&](int64_t now) {
        asked.clear();
        return images::loadImage(own, [&] { return second; }, [&] { return good; }, disk, fetch, now, {{8, 8}});
    };
    // its own server gives nothing: the second address
    images::LoadOutcome o = load(100);
    CHECK(o.result == images::Scheduler::Result::Ok && o.standIn && !o.fromDisk && asked.size() == 2);
    // on the disk now: at once, without asking the silent server first
    o = load(110);
    CHECK(o.result == images::Scheduler::Result::Ok && o.standIn && o.fromDisk && asked.empty());
    // its own server works again: its own cover, and from then on that one
    good = true;
    ownAnswer = picture;
    o = load(120);
    CHECK(o.result == images::Scheduler::Result::Ok && !o.standIn && asked == std::vector<std::string>{own});
    good = false;
    o = load(130);
    CHECK(o.result == images::Scheduler::Result::Ok && !o.standIn && o.fromDisk && asked.empty());
    // an old copy of its own comes before the second address
    ownAnswer = nothing;
    o = load(5000);
    CHECK(o.result == images::Scheduler::Result::Ok && !o.standIn && o.staleUsed);
    // neither: tried again later when one of them may come back, else never; a title without a second address as before
    disk.clear();
    otherAnswer = nothing;
    ownAnswer = gone;
    CHECK(load(200).result == images::Scheduler::Result::RetryLater && asked.size() == 2);
    otherAnswer = gone;
    CHECK(load(200).result == images::Scheduler::Result::Permanent && asked.size() == 2);
    ownAnswer = nothing;
    CHECK(load(200).result == images::Scheduler::Result::RetryLater && asked.size() == 2);
    second.clear();
    CHECK(load(200).result == images::Scheduler::Result::RetryLater && asked.size() == 1);
    // ahead of time: the same, onto the disk only
    otherAnswer = picture;
    images::AheadOutcome a = images::loadAhead(own, [&] { return other; }, disk, fetch, 300);
    CHECK(a.stored && disk.has(other, 300) == 1 && disk.has(own, 300) == 0);
    a = images::loadAhead(own, [&] { return other; }, disk, fetch, 310);
    CHECK(a.there);
    a = images::loadAhead(own, [] { return std::string(); }, disk, fetch, 310);
    CHECK(!a.there && !a.stored && a.network);
}
