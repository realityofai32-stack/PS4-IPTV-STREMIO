// app/link_desk.h: which add-on streams can be downloaded, how one is found again, and the question between the threads.
#include "check.h"

#include <thread>

#include "../../src/app/link_desk.h"

namespace {
    sources::StreamOption direct(const std::string &url, const std::string &file) {
        sources::StreamOption o;
        o.addonId = "org.example";
        o.name = "Add-on 1080p";
        o.url = url;
        o.filename = file;
        o.videoSize = 4000000000ll;
        return o;
    }

    dl::Item itemOf(const std::string &key) {
        dl::Item i;
        i.key = key;
        return i;
    }
}

TEST(link_desk_what_can_be_saved) {
    for (const char *ok: {"http://a.example/f.mkv", "https://a.example/play/123?x=.m3u8", "https://a.example/F.MP4#t"}) {
        CHECK(linkdesk::savable(direct(ok, "")));
    }
    for (const char *no: {"", "https://a.example/f.m3u8?token=1", "https://a.example/F.M3U8", "http://a.example/x.mpd", "ftp://a.example/f.mkv"}) {
        CHECK(!linkdesk::savable(direct(no, "")));
    }
}

TEST(link_desk_the_stream_is_found_again) {
    const auto a = direct("https://a.example/KEY1/f.mkv", "Film.1080p.mkv");
    const std::string mark = linkdesk::markOf(a);
    CHECK(mark.find("example") == std::string::npos && mark.find("KEY1") == std::string::npos && mark.size() <= 80);
    CHECK(linkdesk::match(mark, a) == 2);
    auto said = a;
    said.name = "Add-on 1080p, now cached";
    CHECK(linkdesk::match(mark, said) >= 1);
    CHECK(linkdesk::match(mark, direct("https://a.example/KEY1/g.mkv", "Other.1080p.mkv")) == 0);
    CHECK(linkdesk::match("", a) == 0);
}

TEST(link_desk_question_and_answer) {
    linkdesk::Desk desk;
    dl::Item q;
    CHECK(!desk.take(q));
    dl::Link l;
    l.ok = true;
    l.url = "http://picked";
    desk.keep("k", "other:stream", l);
    CHECK(!desk.resolve(itemOf("k"), nullptr, 0.05).ok);        // another stream's address is never used
    desk.keep("k", "", l);
    CHECK(desk.resolve(itemOf("k"), nullptr, 1).url == "http://picked");        // once, without asking
    dl::Link got;
    std::thread worker([&] { got = desk.resolve(itemOf("k"), nullptr, 20); });
    while (!desk.take(q)) {
        std::this_thread::yield();
    }
    CHECK(q.key == "k" && desk.waiting("k") && !desk.waiting("other"));
    desk.answer("other", l);
    CHECK(desk.waiting("k"));
    l.url = "http://asked";
    desk.answer("k", l);
    worker.join();
    CHECK(got.ok && got.url == "http://asked" && !desk.waiting("k"));
    auto cancel = std::make_shared<std::atomic<bool>>(true);
    CHECK(!desk.resolve(itemOf("k"), cancel, 20).ok);       // a pause withdraws the question
    CHECK(!desk.resolve(itemOf("k"), nullptr, 0.05).ok && !desk.take(q));
}
