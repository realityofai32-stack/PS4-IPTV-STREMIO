// NG18: the console test's verdict on a playback step with Picture Restoration (bench::judge): every source picture shown
// restored, or the step fails; restoration's own faults fail it; its numbers are in the line. The judge's older test
// (tests/v7-ng3/test_bench.cpp) still uses fields NG15 removed and does not build since; this one covers NG18's rules
// and the NG15 rules a restoration step depends on.   tests/v7-ng18/check_judge.sh
#include <cstdio>
#include <cstdlib>
#include <string>

#include "player/bench/suite.h"
#include "player/enhance/pipeline.h"

using namespace bench;

static int checks = 0, failures = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// 20 s of a 24 fps film shown at 24 fps on a 60 Hz screen, restored, measured as a good console run would be
static Played restoredFilm() {
    Played p;
    p.started = true;
    p.seconds = p.wanted = p.positionAdvance = 20;
    p.sourceFps = 24;
    p.screenHz = 60;
    p.smooth = (int) enhance::Smooth::Off;
    p.rendered = p.swapped = 480;
    p.swapMeasured = true;
    p.sustainedSeconds = 15;
    p.sustainedSwaps = 360;
    p.sustainedGaps[1] = 180;   // 24 on 60: 2 and 3 refreshes
    p.sustainedGaps[2] = 180;
    p.dropped = 1;
    p.hardware = p.hardwareRequired = true;
    p.running = true;
    p.askedRestore = true;
    p.restored = 480;
    return p;
}

static bool fails(Played p, const std::string &why) {
    const Outcome o = judge(p);
    const bool ok = o.state == consoletest::State::Failed && o.text.compare(0, why.size(), why) == 0;
    if (!ok) fprintf(stderr, "  expected \"%s\", got %s: %s\n", why.c_str(), consoletest::stateName(o.state), o.text.c_str());
    return ok;
}

int main() {
    const Played good = restoredFilm();
    const Outcome o = judge(good);
    printf("restored film: %s: %s\n", consoletest::stateName(o.state), o.text.c_str());
    CHECK(o.state == consoletest::State::Passed && o.text.find("restored 480 of 480") != std::string::npos);

    Played p = good;   // one picture shown as decoded: every displayed picture is treated alike, or the step fails
    p.restored = 479;
    p.unrestored = 1;
    CHECK(fails(p, "1 pictures were shown without restoration"));
    p = good;
    p.restored = 0;
    CHECK(fails(p, "no picture was restored"));
    // NG18-FIX1: footage measured clean is shown as decoded, as restoration asks: it passes, all or part of it
    p = good;
    p.restored = 0;
    p.clean = 480;
    {
        const Outcome c = judge(p);
        printf("clean film: %s: %s\n", consoletest::stateName(c.state), c.text.c_str());
        CHECK(c.state == consoletest::State::Passed && c.text.find("restored 0 of 480 (480 clean") != std::string::npos);
    }
    p.restored = 200;
    p.clean = 280;
    p.restoreP50 = 4.2;
    p.restoreP95 = 6.5;
    {
        const Outcome c = judge(p);
        CHECK(c.state == consoletest::State::Passed && c.text.find("restoration ms p50 4.2 p95 6.5") != std::string::npos);
    }
    p.unrestored = 1;   // ... but one shown without it still fails
    CHECK(fails(p, "1 pictures were shown without restoration"));
    p = good;
    p.restoreProblem = "a wrong pixel in row 540";
    CHECK(fails(p, "picture restoration stopped (a wrong pixel in row 540)"));
    p = good;
    p.running = false;   // the filter left the chain
    CHECK(fails(p, "the processing did not run"));

    // restoration's cost shows in the playback rules, unchanged: a slower GPU must not pass on fewer pictures
    p = good;
    p.sustainedSwaps = 340;
    CHECK(fails(p, "too few new pictures reached the screen"));
    p = good;
    p.dropped = 6;   // over 1 % of 480
    CHECK(fails(p, "too many dropped pictures"));
    p = good;
    p.longestGapMs = 300;
    CHECK(fails(p, "the picture froze for 300 ms"));

    // restoration with 60 FPS: both rules at once, and the smoothing's own ones still apply
    Played both = good;
    both.smooth = (int) enhance::Smooth::Fixed60;
    both.askedSmooth = true;
    both.sustainedSwaps = (uint64_t) (enhance::FIXED_60_HZ * 15);
    both.sustainedGaps[0] = both.sustainedSwaps;
    both.sustainedGaps[1] = both.sustainedGaps[2] = 0;
    both.swapped = both.rendered = 1200;
    both.created = 720;
    both.askedGpu = true;
    both.drawnByGpu = 720;
    CHECK(judge(both).state == consoletest::State::Passed);
    p = both;
    p.unrestored = 2;
    CHECK(fails(p, "2 pictures were shown without restoration"));
    p = both;
    p.missed = 20;
    CHECK(fails(p, "the smoothing missed pictures"));
    p = both;
    p.gpuProblem = "the drawing took too long";
    CHECK(fails(p, "GPU drawing stopped"));

    // NG26-FIX2: the 50 FPS target on the console's 59.94 Hz output: 50 new pictures a second are the cadence (each
    // held one or two refreshes: not "repeated", never judged per refresh), fewer fail; restoration's rules as before
    Played fifty = both;
    fifty.smooth = (int) enhance::Smooth::Fixed50;
    fifty.sourceFps = 25;
    fifty.screenHz = enhance::FIXED_60_HZ;
    fifty.sustainedSwaps = 50 * 15;
    fifty.sustainedGaps[0] = 600;   // 59.94 / 50: four in five held one refresh, one in five two
    fifty.sustainedGaps[1] = 150;
    fifty.sustainedGaps[2] = 0;
    fifty.swapped = fifty.rendered = 1000;
    fifty.created = 500;
    fifty.drawnByGpu = 500;
    const Outcome fiftyOutcome = judge(fifty);
    printf("50 FPS: %s: %s\n", consoletest::stateName(fiftyOutcome.state), fiftyOutcome.text.c_str());
    CHECK(fiftyOutcome.state == consoletest::State::Passed && fiftyOutcome.text.find("of 50.00") != std::string::npos);
    p = fifty;
    p.sustainedSwaps = 30 * 15;   // the source's own 25 and a few: the target not met
    CHECK(fails(p, "too few new pictures reached the screen"));
    // 60 FPS on that output is judged against 59.94 (never more: the PS4 sends 59.94 Hz)
    p = both;
    p.screenHz = enhance::FIXED_60_HZ;
    CHECK(judge(p).text.find("of 59.94") != std::string::npos);
    // a source above 31 fps with either target: its own rate is the cadence (nothing to make)
    Played native = good;
    native.askedRestore = false;
    native.smooth = (int) enhance::Smooth::Fixed60;
    native.sourceFps = 50;
    native.screenHz = enhance::FIXED_60_HZ;
    native.sustainedSwaps = 50 * 15;
    native.sustainedGaps[0] = 600;
    native.sustainedGaps[1] = 150;
    native.sustainedGaps[2] = 0;
    native.swapped = native.rendered = 1000;
    const Outcome nativeOutcome = judge(native);
    CHECK(nativeOutcome.state == consoletest::State::Passed && nativeOutcome.text.find("of 50.00") != std::string::npos);
    native.smooth = (int) enhance::Smooth::Fixed50;
    CHECK(judge(native).state == consoletest::State::Passed);

    // a step without restoration knows nothing of it
    Played off = good;
    off.askedRestore = false;
    off.restored = 0;
    off.unrestored = 480;
    const Outcome offOutcome = judge(off);
    CHECK(offOutcome.state == consoletest::State::Passed && offOutcome.text.find("restored") == std::string::npos);

    // NG28FIX1K2: the film's own pace over the sustained part. Real time passes and is in the line; the owner's
    // NG28FIX1K console run (0.88 of real time, no drop) fails, also where the screen's cadence looked right
    Played paced = good;
    paced.sustainedAdvance = 15.0;
    paced.sustainedClock = 15.05;
    const Outcome pacedOutcome = judge(paced);
    CHECK(pacedOutcome.state == consoletest::State::Passed
          && pacedOutcome.text.find("media 99.7 % of real time") != std::string::npos);
    paced.sustainedAdvance = 0.88 * 15.05;
    CHECK(fails(paced, "the film played slower than real time"));
    paced.sustainedAdvance = 0.981 * 15.05;   // the margin: a picture at each end of 15 s is about 0.6 %
    CHECK(judge(paced).state == consoletest::State::Passed);
    paced = good;   // under MIN_REALTIME_SECONDS, or not measured (a step that seeks): not judged on it
    paced.sustainedAdvance = 2;
    paced.sustainedClock = 4;
    CHECK(judge(paced).state == consoletest::State::Passed);
    CHECK(judge(good).text.find("of real time") == std::string::npos);

    // NATIVE5-FIX1: a smoothing step whose motion engine stepped down to NATIVE4's fails (Selection did not keep up),
    // as NATIVE5's guard turning the smoothing off failed it; a step without smoothing is not judged on it
    Played smooth = good;
    smooth.askedRestore = false;
    smooth.restored = 0;
    smooth.askedSmooth = true;
    smooth.smooth = (int) enhance::Smooth::Fixed60;
    smooth.sustainedSwaps = 900;
    smooth.sustainedGaps[0] = 900;
    smooth.sustainedGaps[1] = smooth.sustainedGaps[2] = 0;
    smooth.created = 720;
    const Outcome smoothOutcome = judge(smooth);
    CHECK(smoothOutcome.state == consoletest::State::Passed && smoothOutcome.text.find("motion engine") == std::string::npos);
    smooth.engineStepDowns = 2;
    CHECK(fails(smooth, "the motion engine stepped down 2 times"));
    // NATIVE5-FIX2: each pair's engine in the line; more than 5 % of the pairs made by NATIVE4 at their deadline fail
    smooth.engineStepDowns = 0;
    smooth.selectionPairs = 290;
    smooth.deadlinePairs = 10;
    const Outcome shared = judge(smooth);
    CHECK(shared.state == consoletest::State::Passed
          && shared.text.find("Selection made 290 of 300 pairs (96.7 %; NATIVE4 0 stepped down, 10 at their deadline, "
                              "0 by the film gate)") != std::string::npos);
    smooth.selectionPairs = 280;
    smooth.deadlinePairs = 20;
    CHECK(fails(smooth, "Selection was too late for 20 of 300 pairs"));
    // NATIVE5-FIX4: pairs NATIVE4 made by the film gate are planned, not late: they pass, and are in the line with the
    // gate's decisions, the grace's misses (judged with all the missed), the workers' load and the GPU search's times
    Played gated = smooth;
    gated.selectionPairs = 0;
    gated.deadlinePairs = 0;
    gated.gatePairs = 300;
    gated.gateWhy = "not admitted: restoration works on this source (Selection would slow it)";
    gated.graceMisses = 2;
    gated.missed = 2;
    gated.workerLoad = 0.51;
    gated.gpuSearchP50 = 9.5;
    gated.gpuSearchP95 = 14.0;
    gated.gpuQueueP50 = 7.4;
    gated.gpuQueueP95 = 11.0;
    const Outcome gatedOutcome = judge(gated);
    CHECK(gatedOutcome.state == consoletest::State::Passed
          && gatedOutcome.text.find("Selection made 0 of 300 pairs (0.0 %; NATIVE4 0 stepped down, 0 at their deadline, "
                                    "300 by the film gate)") != std::string::npos
          && gatedOutcome.text.find("film gate: admitted 0, gave way 0 (not admitted: restoration") != std::string::npos
          && gatedOutcome.text.find("2 of the missed in the start/seek grace") != std::string::npos
          && gatedOutcome.text.find("motion workers 51 %") != std::string::npos
          && gatedOutcome.text.find("GPU search ms p50 9.5 p95 14.0 (queue p50 7.4 p95 11.0)") != std::string::npos);
    gated.graceMisses = gated.missed = 5;   // 5 of 720 made: over 0.5 %, grace or not
    CHECK(fails(gated, "the smoothing missed pictures"));
    // UI3B: pictures the engine decided not to make are not missed ones, are always in the line, and have their own limit
    Played flashes = smooth;
    flashes.missed = 0;
    flashes.deadlinePairs = 0;
    CHECK(judge(flashes).text.find("too little in common") == std::string::npos);
    flashes.different = 10;   // of 720 made
    CHECK(judge(flashes).state == consoletest::State::Passed
          && judge(flashes).text.find("10 not made (too little in common between two pictures)") != std::string::npos);
    flashes.different = 15;   // over 2 %
    CHECK(fails(flashes, "the smoothing gave up on too many pictures"));
    flashes.different = 10;
    flashes.missed = 5;       // and a missed one is still a missed one
    CHECK(fails(flashes, "the smoothing missed pictures"));
    // NATIVE5-FIX4: 4K smoothing back to Original fails a step that asked for it, with why
    Played large = smooth;
    large.selectionPairs = large.deadlinePairs = 0;
    large.motionYields = 1;
    large.largeFellBack = true;
    large.yieldsDrops = 1;
    CHECK(fails(large, "motion smoothing gave way 1 times"));
    CHECK(judge(large).text.find("back to Original for the rest of the video (missed 0, mpv drops 1, slower than real "
                                 "time 0)") != std::string::npos);
    // NATIVE5-FIX5: the GPU's busy share by its own clock: only where measured, the sum of its three kinds of work; a
    // measurement in the line, never a verdict
    CHECK(judge(gated).text.find("GPU busy") == std::string::npos);
    Played busy = gated;
    busy.graceMisses = busy.missed = 2;
    busy.gpuDrawMsPerS = 480;
    busy.gpuSearchMsPerS = 345;
    busy.gpuRestoreMsPerS = 177;
    const Outcome busyOutcome = judge(busy);
    CHECK(busyOutcome.state == consoletest::State::Passed
          && busyOutcome.text.find("GPU busy 100 % by its own clock (drawing 480, search 345, restoration 177 ms a "
                                   "second)") != std::string::npos);
    busy.gpuSearchMsPerS = busy.gpuRestoreMsPerS = -1;   // drawing only: the others count 0
    CHECK(judge(busy).text.find("GPU busy 48 % by its own clock (drawing 480, search 0, restoration 0 ms a second)")
          != std::string::npos);
    // NATIVE5-FIX6: the last picture of pairs with three, the misses' first picture, the ready pairs and the GPU order:
    // measurements in the line, never a verdict (missed still decides alone)
    CHECK(judge(gated).text.find("last of 3") == std::string::npos
          && judge(gated).text.find("ready pairs") == std::string::npos
          && judge(gated).text.find("drawing first") == std::string::npos
          && judge(gated).text.find("room and frame pool") == std::string::npos);
    Played last3 = busy;
    last3.lastOf3 = 141;
    last3.lastOf3Late = 2;
    last3.lastOf3InputsLate = 0;
    last3.lastOf3Waited = 2;
    last3.lastOf3MarginP5 = 3.25;
    last3.lastOf3MarginP50 = 11.5;
    last3.missedLastOf3 = 2;
    last3.missedOther = 0;
    last3.readyPairs = 1.4;
    last3.searchGaveWay = 300;
    last3.restoreGaveWay = 120;
    last3.drawFirst = true;   // NATIVE5-FIX6's candidate (an engineering step since NATIVE6)
    const Outcome last3Outcome = judge(last3);
    CHECK(last3Outcome.state == busyOutcome.state
          && last3Outcome.text.find("last of 3: 141 drawn, 2 late (inputs late 0, waited 2), margin ms p5 3.2 p50 11.5")
                     != std::string::npos
          && last3Outcome.text.find("first missed at the last of 3 2, elsewhere 0") != std::string::npos
          && last3Outcome.text.find("ready pairs 1.4") != std::string::npos
          && last3Outcome.text.find("drawing first (search waited 300, restoration 120 times)") != std::string::npos);
    last3.drawFirst = false;   // NATIVE6: the product's order (NATIVE5-FIX5's)
    last3.searchGaveWay = last3.restoreGaveWay = 0;
    CHECK(judge(last3).text.find("drawing first") == std::string::npos
          && judge(last3).text.find("room and frame pool") == std::string::npos);
    last3.fix5Lookahead = true;   // NATIVE6 A/B: NATIVE5-FIX5's room and pool
    CHECK(judge(last3).text.find("NATIVE5-FIX5's room and frame pool") != std::string::npos
          && judge(last3).state == last3Outcome.state);
    // the detail is never cut (NATIVE5-FIX1's 400 characters)
    Played longText = smooth;
    longText.gpuProblem = std::string(700, 'x');
    longText.askedGpu = true;
    CHECK(judge(longText).text.find(std::string(700, 'x')) != std::string::npos);
    Played plain = good;
    plain.engineStepDowns = 1;   // not asked: only in the line
    CHECK(judge(plain).state == consoletest::State::Passed
          && judge(plain).text.find("motion engine stepped down 1 times") != std::string::npos);

    printf("%s judge: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
