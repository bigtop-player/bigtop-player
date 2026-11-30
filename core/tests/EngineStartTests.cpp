#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "TestSources.h"

using Catch::Approx;
using namespace bigtop;

TEST_CASE("A started sound plays sample-exactly from its start point and then stops") {
    Engine e(1000); RampSource src(300);
    auto c = startCmd(1, src); c.start.startFrame = 100; e.post(c);
    auto out = render(e, 400);
    // A start inside the file rises over the 10-frame declick; from then on it is sample-exact.
    CHECK(out[0] < 100.0f); CHECK(out[10] == 110.0f); CHECK(out[199] == 299.0f); CHECK(out[200] == 0.0f);
    CHECK(e.snapshot().numVoices == 0);
}
TEST_CASE("Start delay holds the sound back and shows it as pending") {
    Engine e(1000); ConstSource src(1000);
    auto c = startCmd(1, src); c.start.delayFrames = 250; e.post(c);
    auto out = render(e, 128);
    CHECK(e.snapshot().voices[0].pending);
    auto rest = render(e, 372); out.insert(out.end(), rest.begin(), rest.end());
    CHECK(out[249] == 0.0f); CHECK(out[250] == 1.0f);
}
// Fade-in starts at 0, is at sin(pi/4) halfway, and lands exactly on the gain.
TEST_CASE("Fade-in follows the fader shape") {
    Engine e(1000); ConstSource src(5000);
    auto c = startCmd(1, src); c.start.fadeInFrames = 1000; e.post(c);
    auto out = render(e, 1200);
    CHECK(out[0] == 0.0f); CHECK(out[500] == Approx(0.70711f).margin(1e-3)); CHECK(out[1000] == 1.0f);
}
TEST_CASE("A looped sound wraps from end point to start point without a gap") {
    Engine e(1000); RampSource src(1000);
    auto c = startCmd(1, src); c.start.startFrame = 10; c.start.endFrame = 20; c.start.loop = true; e.post(c);
    auto out = render(e, 35);  // the first 10 frames are the declick rise of a start inside the file
    CHECK(out[19] == 19.0f); CHECK(out[20] == 10.0f); CHECK(out[29] == 19.0f); CHECK(out[30] == 10.0f);
}
TEST_CASE("Two sounds are summed") {
    Engine e(1000); ConstSource a(100, 0.25f), b(100, 0.5f);
    e.post(startCmd(1, a)); e.post(startCmd(2, b));
    CHECK(render(e, 10)[5] == Approx(0.75f));
}
TEST_CASE("A 33rd voice is refused and running sounds are untouched") {   // never steal a running sound
    Engine e(1000); ConstSource src(100000, 0.01f);
    for (VoiceKey k = 1; k <= 33; ++k) { e.post(startCmd(k, src)); render(e, 64); }
    CHECK(e.snapshot().numVoices == 32); CHECK(e.snapshot().droppedStarts == 1);
    CHECK(render(e, 64)[0] == Approx(0.32f));
}
TEST_CASE("post reports a full queue") {                                   // capacity 64; a full queue is reported, not blocked
    Engine e(1000); ConstSource src(10); int accepted = 0;
    for (int i = 0; i < 100; ++i) accepted += e.post(startCmd(1, src)) ? 1 : 0;
    CHECK(accepted == 64);
}
TEST_CASE("process with zero frames does nothing") {
    Engine e(1000); float l = 7, r = 7; e.process(&l, &r, 0); CHECK(l == 7.0f);
}
// Invalid starts are ignored quietly: no voice, no sound, not a dropped start.
TEST_CASE("A start with no source or an empty range is ignored") {
    Engine e(1000); ConstSource src(100);
    auto none = startCmd(1, src); none.start.source = nullptr; e.post(none);
    auto empty = startCmd(2, src); empty.start.startFrame = 50; empty.start.endFrame = 50; e.post(empty);
    auto pastEnd = startCmd(3, src); pastEnd.start.startFrame = 100; pastEnd.start.endFrame = 500; e.post(pastEnd);
    auto out = render(e, 64);
    CHECK(*std::max_element(out.begin(), out.end()) == 0.0f);
    CHECK(e.snapshot().numVoices == 0); CHECK(e.snapshot().droppedStarts == 0);
}
// A start gain past +24 dB (faulty controller) is capped.
TEST_CASE("A huge start gain is capped at kMaxProgrammedGain") {
    Engine e(1000); ConstSource src(1000);
    auto loud = startCmd(1, src); loud.start.gain = 1e6f; e.post(loud);
    CHECK(render(e, 10)[5] == kMaxProgrammedGain);
}
// An end point beyond the source is clamped to the source length.
TEST_CASE("An end point past the source length is clamped") {
    Engine e(1000); RampSource src(100);
    auto c = startCmd(1, src); c.start.startFrame = 80; c.start.endFrame = 1000; e.post(c);
    auto out = render(e, 64);  // past the 10-frame declick rise, then the file's own end (no end ramp)
    CHECK(out[19] == 99.0f); CHECK(out[20] == 0.0f); CHECK(e.snapshot().numVoices == 0);
}
// The snapshot is passed through raw atomic words; every field of the first
// and last voice plus the trailing counters must survive, which catches a
// wrong word count or memcpy size.
TEST_CASE("Snapshot carries every field of every voice") {
    Engine e(1000); RampSource a(1000), b(1000); ConstSource filler(100000, 0.0f);
    auto c1 = startCmd(5, a); c1.start.startFrame = 100; c1.start.gain = 0.5f; e.post(c1);
    auto c2 = startCmd(9, b); c2.start.startFrame = 300; c2.start.gain = 0.25f; c2.start.delayFrames = 200; e.post(c2);
    for (VoiceKey k = 100; k < 130; ++k) e.post(startCmd(k, filler));   // fills slots 2..31
    e.post(startCmd(200, filler));                                         // refused: no slot left
    render(e, 64);
    const Snapshot s = e.snapshot();
    CHECK(s.numVoices == 32); CHECK(s.droppedStarts == 1);
    CHECK(s.timecodeKey == 0); CHECK(s.timecodeFrame == 0);
    CHECK(s.voices[0].key == 5); CHECK_FALSE(s.voices[0].pending); CHECK(s.voices[0].positionFrame == 164);
    CHECK(s.voices[0].gain == 0.5f); CHECK(s.voices[0].trim == 1.0f);
    CHECK(s.voices[1].key == 9); CHECK(s.voices[1].pending); CHECK(s.voices[1].positionFrame == 300);
    CHECK(s.voices[1].gain == 0.25f); CHECK(s.voices[1].trim == 1.0f);
    CHECK(s.voices[31].key == 129); CHECK(s.voices[31].positionFrame == 64);
}

// Loop seams. 100-frame loop, 20-frame seam; the first pass starts at the file's start (no declick).
TEST_CASE("Fade out and in at the loop point dips to silence at every seam") {
    Engine e(1000); ConstSource src(1000);
    auto c = startCmd(1, src); c.start.endFrame = 100; c.start.loop = true;
    c.start.loopSeam = LoopSeam::FadeOutIn; c.start.seamFrames = 20; e.post(c);
    auto out = render(e, 250);
    CHECK(out[0] == 1.0f);                          // the first pass has its own (here: no) fade-in
    CHECK(out[79] == 1.0f);                         // full level until the seam
    CHECK(out[90] < 0.8f); CHECK(out[99] < 0.1f);   // fading out before the end point
    CHECK(out[100] < 0.1f);                         // and in again after the start point
    CHECK(out[110] > 0.6f); CHECK(out[121] == 1.0f);
    CHECK(out[199] < 0.1f);                         // every pass
}
TEST_CASE("Crossfade at the loop point mixes the end into the start, with no jump") {
    Engine e(1000); RampSource src(1000);
    auto c = startCmd(1, src); c.start.endFrame = 100; c.start.loop = true;
    c.start.loopSeam = LoopSeam::Crossfade; c.start.seamFrames = 20; e.post(c);
    auto out = render(e, 200);
    CHECK(out[79] == 79.0f);                                     // before the seam: the pass alone
    CHECK(out[80] == Approx(80.0f).margin(0.5f));                // the seam starts at full end, silent start
    CHECK(out[90] == Approx(0.70711f * 90.0f + 0.70711f * 10.0f).margin(0.5f));  // equal power halfway
    CHECK(out[100] == 20.0f);                                    // the next pass goes on after its faded-in start
    CHECK(out[159] == 79.0f);
}
TEST_CASE("A seam longer than half the loop is shortened to half of it") {
    Engine e(1000); ConstSource src(1000);
    auto c = startCmd(1, src); c.start.endFrame = 100; c.start.loop = true;
    c.start.loopSeam = LoopSeam::FadeOutIn; c.start.seamFrames = 500; e.post(c);
    auto out = render(e, 120);
    CHECK(out[49] == 1.0f);   // the seam begins at 50, not before the pass even started
    CHECK(out[99] < 0.1f);
}

// A looping sound whose end point moves before the playhead, with no free voice for the wrap
// crossfade: it must end through the end ramp (no click), never sit past its end.
TEST_CASE("A new end point before a looping voice's playhead ends it by the ramp when no slot is free") {
    Engine e(1000); ConstSource src(10000);
    auto loopCmd = startCmd(1, src); loopCmd.start.loop = true; loopCmd.start.endFrame = 5000; e.post(loopCmd);
    for (VoiceKey k = 2; k <= kMaxVoices; ++k) { e.post(startCmd(k, src)); render(e, 64); }
    render(e, 1000);
    REQUIRE(e.snapshot().numVoices == kMaxVoices);
    std::vector<float> out = render(e, 1);
    e.post(EndPointCommand{1, 500});  // the playhead is near 2000
    const auto after = render(e, 40);
    out.insert(out.end(), after.begin(), after.end());
    const auto snap = e.snapshot();
    CHECK(snap.numVoices == kMaxVoices - 1);
    for (int i = 0; i < snap.numVoices; ++i) CHECK(snap.voices[i].key != 1);
    float step = 0.0f;
    for (size_t i = 1; i < out.size(); ++i) step = std::max(step, std::abs(out[i] - out[i - 1]));
    CHECK(step <= 1.1f * 1.5708f / 10.0f);  // one voice of DC 1.0 ramped over the 10-frame declick
}

TEST_CASE("A new end point reaches a voice still in its start delay") {
    Engine e(1000); ConstSource src(5000);
    auto c = startCmd(1, src); c.start.delayFrames = 500; e.post(c);
    render(e, 64);
    e.post(EndPointCommand{1, 1000});
    render(e, 1400);  // 500 delay + 1000 played = 1500 in all
    CHECK(e.snapshot().numVoices == 1);
    render(e, 140);
    CHECK(e.snapshot().numVoices == 0);
}

TEST_CASE("A new end point reaches a paused voice and is played to after resume") {
    Engine e(1000); ConstSource src(5000);
    e.post(startCmd(1, src));
    render(e, 100);
    e.post(PauseCommand{true});
    render(e, 2000);  // well past the pause fade: frozen
    e.post(EndPointCommand{1, 1000});
    e.post(PauseCommand{false});
    render(e, 600);
    CHECK(e.snapshot().numVoices == 1);  // still short of 1000
    render(e, 1000);
    CHECK(e.snapshot().numVoices == 0);
}

namespace {
float largestStep(const std::vector<float>& v) {
    float m = 0.0f;
    for (size_t i = 1; i < v.size(); ++i) m = std::max(m, std::abs(v[i] - v[i - 1]));
    return m;
}
}  // namespace

// A fade-out-and-in dip already under way comes back up when the end moves away, as when Loop is edited.
TEST_CASE("Moving the end later during a FadeOutIn dip brings the sound back up") {
    Engine e(1000); ConstSource src(10000);
    auto c = startCmd(1, src); c.start.loop = true; c.start.endFrame = 2000;
    c.start.loopSeam = LoopSeam::FadeOutIn; c.start.seamFrames = 200; e.post(c);
    render(e, 1900);  // the dip runs 1800..2000
    e.post(EndPointCommand{1, 4000});
    const auto out = render(e, 300);
    CHECK(*std::min_element(out.begin() + 20, out.end()) > 0.9f);
}

// A new end that puts the playhead inside a Crossfade seam must not start the crossfade half way.
TEST_CASE("Moving the end into a Crossfade seam does not click") {
    Engine e(1000); ConstSource src(10000);
    auto c = startCmd(1, src); c.start.loop = true; c.start.endFrame = 5000;
    c.start.loopSeam = LoopSeam::Crossfade; c.start.seamFrames = 1000; e.post(c);
    std::vector<float> out = render(e, 2000);
    out.erase(out.begin(), out.end() - 1);
    e.post(EndPointCommand{1, 2300});
    const auto after = render(e, 600);
    out.insert(out.end(), after.begin(), after.end());
    CHECK(largestStep(out) <= 1.1f * 1.5708f / 10.0f);  // the seek's 10-frame crossfade, not a jump
}

// The wrap by seek must leave the configured seam alone: the next pass crosses over its full length.
TEST_CASE("A Crossfade seam keeps its configured length after the end moved into it") {
    Engine e(1000); RampSource src(10000);
    auto c = startCmd(1, src); c.start.loop = true; c.start.endFrame = 5000;
    c.start.loopSeam = LoopSeam::Crossfade; c.start.seamFrames = 1000; e.post(c);
    render(e, 2000);
    e.post(EndPointCommand{1, 2300});
    const auto out = render(e, 3400);  // index k = position k on the first pass; 2300 + m = position 1000 + m after the wrap
    CHECK(out[1000] == Approx(1000.0f));              // before the first seam
    CHECK(out[2300 + 250] == Approx(1250.0f));        // second pass, before its seam (starts at 1300)
    const float t = 0.5f * 3.14159265f / 2.0f;        // half way through the seam: position 1800, head at 500
    CHECK(out[2300 + 800] == Approx(1800.0f * std::cos(t) + 500.0f * std::sin(t)).margin(1.0));
}

// The end moved away while its ramp runs: the sound comes back up over the declick and plays on.
TEST_CASE("Moving the end away during the end ramp keeps the sound playing without a click") {
    Engine e(1000); ConstSource src(10000);
    auto c = startCmd(1, src); c.start.endFrame = 2000; e.post(c);
    std::vector<float> out = render(e, 1995);  // the ramp began at 1990
    out.erase(out.begin(), out.end() - 1);
    e.post(EndPointCommand{1, 5000});
    const auto after = render(e, 200);
    out.insert(out.end(), after.begin(), after.end());
    CHECK(e.snapshot().numVoices == 1);
    CHECK(out.back() == 1.0f);
    CHECK(largestStep(out) <= 1.1f * 1.5708f / 10.0f);
}
