// UI5: the Validation's film reels: the table of what every pair looks like, and what a viewer saw of a playback.

#include <string>

#include "check.h"
#include "../../src/player/bench/film_table.h"

using namespace bench::film;
using enhance::pairtrace::Note;
using enhance::pairtrace::Shown;

namespace {
    const char *const GOOD = "v7film 1 e1 24000/1001 6\n"
                             "scene first 0 3\n"
                             "pair 0 0 0 0 400 0 0 0 0 420 0\n"
                             "pair 1 120 0 100 300 0 10 0 0 350 0\n"          // NATIVE4 tears it
                             "scene second 3 3\n"
                             "pair 3 0 250 300 250 0 0 210 200 280 0\n"      // neither engine draws it well
                             "pair 4 90 900 900 100 1 90 900 900 100 1\n";   // a cut: refused by both
}

TEST(film_table_reads_and_refuses) {
    Table t;
    std::string error;
    CHECK(parse(GOOD, "e1", t, error));
    CHECK(t.sources == 6 && t.scenes.size() == 2 && t.scenes[1].name == "second" && t.fps > 23.97 && t.fps < 23.98);
    CHECK(t.pairs[1].known && t.pairs[1].native4.torn == 120 && t.pairs[1].selection.psnr == 350 && !t.pairs[2].known);
    CHECK(faulty(t.pairs[1].native4) && !faulty(t.pairs[1].selection) && faulty(t.pairs[3].selection) && !faulty(t.pairs[4].native4));
    // made with other engines: its scores say nothing about this build
    CHECK(!parse(GOOD, "e2", t, error) && error.find("e1") != std::string::npos);
    for (const char *bad: {"", "nonsense", "v7film 2 e1 24/1 6\nscene a 0 3\n", "v7film 1 e1 24/0 6\nscene a 0 3\n",
                           "v7film 1 e1 24/1 6\n", "v7film 1 e1 24/1 6\nscene a 4 3\n", "v7film 1 e1 24/1 6\nscene a 0 3\npair 5 0 0 0 0 0 0 0 0 0 0\n",
                           "v7film 1 e1 24/1 6\nscene a 0 3\npair 1 0 0\n", "v7film 1 e1 24/1 999999999\nscene a 0 3\n"}) {
        CHECK(!parse(bad, "e1", t, error));
    }
}

TEST(film_table_tells_what_was_seen) {
    Table t;
    std::string error;
    CHECK(parse(GOOD, "e1", t, error));
    const double s = 1001.0 / 24000;
    const std::vector<Note> notes = {{0, Shown::Selection}, {0.0004, Shown::Selection}, {1 * s, Shown::Native4}, {1 * s, Shown::Repeated},
                                     {2 * s, Shown::Kept},   // between the scenes: not in the table
                                     {3 * s, Shown::Selection}, {4 * s, Shown::Kept}, {99, Shown::Selection}, {-1, Shown::Selection}};
    const Result r = judge(t, notes);
    CHECK(r.unknown == 3 && r.all.pictures == 6 && r.scenes[0].pictures == 4 && r.scenes[1].pictures == 2);
    CHECK(r.all.selection == 3 && r.all.native4 == 1 && r.all.repeated == 1 && r.all.kept == 1);
    // a repeated picture is counted as missed, not as a fault of a picture nobody made
    CHECK(r.scenes[0].faults == 1 && r.scenes[0].bestFaults == 0 && r.scenes[0].native4Faults == 2);
    CHECK(r.scenes[1].faults == 1 && r.scenes[1].bestFaults == 1);
    CHECK(line("x", r.all).find("visible faults 33.3 %") != std::string::npos);
    CHECK(judge(t, {}).all.pictures == 0);
}

TEST(pair_trace_only_when_armed) {
    using namespace enhance::pairtrace;
    take();
    note(1, Shown::Selection);
    CHECK(take().empty());
    arm(2);
    for (int i = 0; i < 5; i++) note(i, Shown::Native4);   // no more than asked for: no memory is taken while it plays
    const std::vector<Note> got = take();
    CHECK(got.size() == 2 && got[1].pairTime == 1);
    note(1, Shown::Selection);
    CHECK(take().empty());
}
