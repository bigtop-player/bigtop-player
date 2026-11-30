#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "bigtop/BeatGrid.h"

using namespace bigtop;
using Catch::Approx;

namespace {

// A curve of `n` frames at -5 with a +5 bump at each given frame.
std::vector<float> curve(size_t n, std::initializer_list<size_t> bumps) {
    std::vector<float> v(n, -5.0f);
    for (size_t b : bumps) v[b] = 5.0f;
    return v;
}

// `count` beats 0.5 s apart from 1.0 s, model downbeats every 4th beat.
BeatGrid grid(int count) {
    BeatGrid g;
    for (int i = 0; i < count; ++i) {
        g.beats.push_back(1.0 + 0.5 * i);
        if (i % 4 == 0) g.modelDownbeats.push_back(1.0 + 0.5 * i);
    }
    return g;
}

}  // namespace

TEST_CASE("chunkFrames: nothing for no frames, one chunk for a short file") {
    CHECK(chunkFrames(0).empty());
    const auto c = chunkFrames(1000);
    REQUIRE(c.size() == 1);
    CHECK(c[0].start + c[0].keepBegin == 0);
    CHECK(c[0].start + c[0].keepEnd == 1000);
}

TEST_CASE("chunkFrames keeps every frame exactly once and chunks overlap by 2 * border") {
    for (int64_t frames : {1494, 1500, 1501, 2988, 4000, 9999}) {
        const auto c = chunkFrames(frames);
        int64_t next = 0;
        for (size_t i = 0; i < c.size(); ++i) {
            CHECK(c[i].start + c[i].keepBegin == next);
            CHECK(c[i].keepBegin >= 6);
            CHECK(c[i].keepEnd <= c[i].length - 6);
            next = c[i].start + c[i].keepEnd;
            if (i > 0) CHECK(c[i - 1].start + c[i - 1].length - c[i].start >= 12);
        }
        CHECK(next == frames);
    }
    const auto c = chunkFrames(4000);
    REQUIRE(c.size() == 3);
    CHECK(c[0].start + c[0].length - c[1].start == 12);
}

TEST_CASE("pickPeaks finds beats and merges a plateau") {
    const auto b = curve(300, {50, 100, 150});
    auto r = pickPeaks(b, curve(300, {102}));
    REQUIRE(r.beats.size() == 3);
    CHECK(r.beats[0] == Approx(1.0));
    CHECK(r.beats[1] == Approx(2.0));
    CHECK(r.beats[2] == Approx(3.0));
    REQUIRE(r.downbeats.size() == 1);
    CHECK(r.downbeats[0] == Approx(2.0));  // frame 102 moves to the beat at 100

    r = pickPeaks(curve(300, {200, 201}), curve(300, {}));
    REQUIRE(r.beats.size() == 1);
    CHECK(r.beats[0] == Approx(4.01));
}

TEST_CASE("pickPeaks of a silent file is empty") {
    const std::vector<float> quiet(500, -3.0f);
    const auto r = pickPeaks(quiet, quiet);
    CHECK(r.beats.empty());
    CHECK(r.downbeats.empty());
}

TEST_CASE("downbeats: model only, bars of n, and a second hand bar ends the first") {
    BeatGrid g = grid(12);
    CHECK(downbeats(g) == g.modelDownbeats);
    barsOfN(g, 3, 3);
    CHECK(downbeats(g) == std::vector<double>{1.0, g.beats[3], g.beats[6], g.beats[9]});
    barsOfN(g, 9, 2);
    CHECK(downbeats(g) == std::vector<double>{1.0, g.beats[3], g.beats[6], g.beats[9], g.beats[11]});
}

TEST_CASE("downbeats cope with unsorted hand bars, a duplicate beat and a cleared beat") {
    BeatGrid g = grid(12);
    g.handBars = {{g.beats[9], 2}, {g.beats[3], 3}};
    CHECK(downbeats(g) == std::vector<double>{1.0, g.beats[3], g.beats[6], g.beats[9], g.beats[11]});
    barsOfN(g, 3, 4);  // replaces the one on beat 3
    CHECK(g.handBars.size() == 2);
    g.handBars = {{99.0, 3}};  // no such beat: ignored
    CHECK(downbeats(g) == g.modelDownbeats);
}

TEST_CASE("barsOfN at the last beat, out of range and bad n") {
    BeatGrid g = grid(12);
    barsOfN(g, 11, 4);
    CHECK(downbeats(g) == std::vector<double>{1.0, g.beats[4], g.beats[8], g.beats[11]});
    const BeatGrid before = g;
    barsOfN(g, 3, 1);
    barsOfN(g, 3, 8);
    barsOfN(g, 12, 4);
    CHECK(g == before);
}

TEST_CASE("barStartsHere uses the length of the bar before it, or 4") {
    BeatGrid g = grid(12);
    barStartsHere(g, 5);
    REQUIRE(g.handBars.size() == 1);
    CHECK(g.handBars[0] == HandBar{g.beats[5], 4});
    BeatGrid h = grid(12);
    barStartsHere(h, 0);
    CHECK(h.handBars == std::vector<HandBar>{{h.beats[0], 4}});
    BeatGrid e;
    barStartsHere(e, 0);  // empty grid: nothing
    CHECK(e.handBars.empty());
}

TEST_CASE("clearBeats removes the bar and the next beat becomes a hand bar") {
    BeatGrid g = grid(12);
    clearBeats(g, 4);
    CHECK(g.beats.size() == 8);
    CHECK(g.handBars == std::vector<HandBar>{{1.0 + 0.5 * 8, 4}});
    CHECK(downbeats(g) == std::vector<double>{1.0, 1.0 + 0.5 * 8});

    BeatGrid last = grid(12);
    clearBeats(last, 9);  // in the last bar: everything to the end goes
    CHECK(last.beats.size() == 9);
    CHECK(last.handBars.empty());
    CHECK(downbeats(last) == std::vector<double>{1.0, 3.0, 5.0});
}

TEST_CASE("resetHandEdits gives the model's downbeats back") {
    BeatGrid g = grid(12);
    barsOfN(g, 3, 3);
    resetHandEdits(g);
    CHECK(downbeats(g) == g.modelDownbeats);
}

TEST_CASE("snapped") {
    const BeatGrid g = grid(12);  // beats 1.0, 1.5, ... downbeats 1.0, 3.0, 5.0
    CHECK(snapped(nullptr, 1.7, Snap::Beat) == 1.7);
    CHECK(snapped(&g, 1.7, Snap::Off) == 1.7);
    const BeatGrid none;
    CHECK(snapped(&none, 1.7, Snap::Beat) == 1.7);
    CHECK(snapped(&g, 1.7, Snap::Beat) == Approx(1.5));
    CHECK(snapped(&g, 1.8, Snap::Beat) == Approx(2.0));
    CHECK(snapped(&g, 3.9, Snap::Bar) == Approx(3.0));
    CHECK(snapped(&g, 4.1, Snap::Bar) == Approx(5.0));
    CHECK(snapped(&g, 0.8, Snap::Beat) == Approx(1.0));  // within one interval before the first
    CHECK(snapped(&g, 0.2, Snap::Beat) == 0.2);
    CHECK(snapped(&g, 9.0, Snap::Beat) == 9.0);  // beyond the last beat (6.5) by more than an interval

    BeatGrid gap;
    gap.beats = {1.0, 1.9, 4.4, 4.9};
    CHECK(snapped(&gap, 3.0, Snap::Beat) == 3.0);
    CHECK(snapped(&gap, 2.0, Snap::Beat) == 2.0);
    CHECK(snapped(&gap, 1.8, Snap::Beat) == Approx(1.9));
    BeatGrid one;
    one.beats = {1.0};
    CHECK(snapped(&one, 1.2, Snap::Beat) == Approx(1.0));
}

TEST_CASE("clearBeats uses the bar length in force before the gap, not the one after it") {
    BeatGrid g = grid(16);  // model downbeats 0, 4, 8, 12
    g.handBars = {{g.beats[0], 3}, {g.beats[6], 4}};  // bars 0, 3 | 6, 10, 14
    clearBeats(g, 3);  // clears beats 3-5; beat 6 follows
    CHECK(g.beats.size() == 13);
    CHECK(g.handBars.front() == HandBar{1.0, 3});
    CHECK(g.handBars.size() == 2);
    CHECK(g.handBars[1] == HandBar{1.0 + 0.5 * 6, 3});  // was beat 6, now at index 3
}

TEST_CASE("Bar snap never crosses a pause") {
    BeatGrid g;
    g.beats = {0, 1, 2, 3, 5.5, 6.5, 7.5, 8.5};  // a 2.5 s gap between 3 and 5.5
    g.modelDownbeats = {0, 5.5};
    CHECK(snapped(&g, 2.9, Snap::Bar) == Approx(0.0));  // the downbeat in its own run, not the one across the gap
    g.modelDownbeats = {5.5};
    CHECK(snapped(&g, 2.9, Snap::Bar) == 2.9);  // none in its run
    CHECK(snapped(&g, 6.0, Snap::Bar) == Approx(5.5));
}
