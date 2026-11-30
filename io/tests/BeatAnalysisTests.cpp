// BeatAnalysisTests.cpp: the samples file for the beat helper, running the helper (a fake), cleanup.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "bigtop/io/BeatAnalysis.h"

using namespace bigtop::io;

namespace {

struct TempDir {
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("bigtop_beat_" + juce::String(juce::Random::getSystemRandom().nextInt64()));
    TempDir() { dir.createDirectory(); }
    ~TempDir() { dir.deleteRecursively(); }
};

/// Sets BIGTOP_FAKE_ANALYZER for the fake helper's runs, unsets it again at the end of the scope.
struct FakeMode {
    explicit FakeMode(const char* mode) {
#ifdef _WIN32
        _putenv_s("BIGTOP_FAKE_ANALYZER", mode);
#else
        setenv("BIGTOP_FAKE_ANALYZER", mode, 1);
#endif
    }
    ~FakeMode() {
#ifdef _WIN32
        _putenv_s("BIGTOP_FAKE_ANALYZER", "");  // an empty value counts as unset for the fake
#else
        unsetenv("BIGTOP_FAKE_ANALYZER");
#endif
    }
};

/// A stereo 48 kHz FLAC of `seconds` with a one-sample click (1.0) at `clickAt` seconds, or silence when negative.
juce::File writeClickFlac(const juce::File& f, double seconds, double clickAt) {
    const int frames = static_cast<int>(seconds * 48000.0);
    juce::AudioBuffer<float> buf(2, frames);
    buf.clear();
    if (clickAt >= 0.0)
        for (int ch = 0; ch < 2; ++ch) buf.setSample(ch, static_cast<int>(clickAt * 48000.0), 1.0f);
    std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::FileOutputStream>(f);
    auto w = juce::FlacAudioFormat().createWriterFor(
        out, juce::AudioFormatWriterOptions{}.withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(24));
    REQUIRE(w != nullptr);
    REQUIRE(w->writeFromAudioSampleBuffer(buf, 0, frames));
    return f;
}

std::vector<float> readSamples(const juce::File& f) {
    juce::MemoryBlock block;
    REQUIRE(f.loadFileAsData(block));
    std::vector<float> v(block.getSize() / sizeof(float));
    std::memcpy(v.data(), block.getData(), v.size() * sizeof(float));
    return v;
}

/// The fake helper.
juce::File fake() { return juce::File(BIGTOP_FAKE_ANALYZER); }

/// A samples file name only: the fake helper reads its mode from it and never opens the file.
juce::File named(const char* name) { return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name); }

int filesIn(const juce::File& dir) { return dir.getNumberOfChildFiles(juce::File::findFiles); }

}  // namespace

TEST_CASE("The samples file is mono 22.05 kHz float with the click where it was") {
    TempDir t;
    const auto flac = writeClickFlac(t.dir.getChildFile("click.flac"), 2.0, 1.0);
    const auto out = t.dir.getChildFile("click.f32");
    REQUIRE(writeAnalysisSamples(flac, out));
    const auto s = readSamples(out);
    CHECK(std::abs(static_cast<int>(s.size()) - 44100) <= 1);
    size_t peak = 0;
    for (size_t i = 0; i < s.size(); ++i)
        if (std::abs(s[i]) > std::abs(s[peak])) peak = i;
    CHECK(std::abs(static_cast<int>(peak) - 22050) <= 2);
}

TEST_CASE("A short silent file gives that many zeros") {
    TempDir t;
    const auto flac = writeClickFlac(t.dir.getChildFile("quiet.flac"), 0.2, -1.0);
    const auto out = t.dir.getChildFile("quiet.f32");
    REQUIRE(writeAnalysisSamples(flac, out));
    const auto s = readSamples(out);
    CHECK(std::abs(static_cast<int>(s.size()) - 4410) <= 1);
    for (const float v : s) CHECK(v == 0.0f);
}

TEST_CASE("A cancelled or unreadable samples file leaves nothing behind") {
    TempDir t;
    const auto flac = writeClickFlac(t.dir.getChildFile("a.flac"), 1.0, 0.5);
    std::atomic<bool> cancel{true};
    CHECK_FALSE(writeAnalysisSamples(flac, t.dir.getChildFile("c.f32"), &cancel));
    CHECK_FALSE(t.dir.getChildFile("c.f32").exists());
    CHECK_FALSE(writeAnalysisSamples(t.dir.getChildFile("missing.flac"), t.dir.getChildFile("m.f32")));
    CHECK_FALSE(t.dir.getChildFile("m.f32").exists());
}

TEST_CASE("runAnalyzer parses the helper's grid") {
    std::atomic<bool> cancel{false};
    const auto r = runAnalyzer(fake(), named("ok.f32"), cancel);
    REQUIRE(r.ok);
    CHECK(r.beats.beats == std::vector<double>{0.5, 1.0, 1.5, 2.0});
    CHECK(r.beats.downbeats == std::vector<double>{0.5, 2.0});
}

TEST_CASE("runAnalyzer reports the helper's message and bad output") {
    std::atomic<bool> cancel{false};
    const auto bad = runAnalyzer(fake(), named("fail.f32"), cancel);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("model could not be loaded") != std::string::npos);
    const auto junk = runAnalyzer(fake(), named("junk.f32"), cancel);
    CHECK_FALSE(junk.ok);
    CHECK_FALSE(junk.error.empty());
    CHECK_FALSE(runAnalyzer(juce::File(), named("ok.f32"), cancel).ok);  // no helper to start
}

TEST_CASE("A hanging helper is stopped by cancel and by the timeout") {
    using clock = std::chrono::steady_clock;
    std::atomic<bool> cancel{false};
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        cancel = true;
    });
    auto t0 = clock::now();
    auto r = runAnalyzer(fake(), named("hang.f32"), cancel);
    later.join();
    CHECK_FALSE(r.ok);
    CHECK(clock::now() - t0 < std::chrono::seconds(1));

    std::atomic<bool> never{false};
    t0 = clock::now();
    r = runAnalyzer(fake(), named("hang.f32"), never, 0.5);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
    CHECK(clock::now() - t0 < std::chrono::milliseconds(1500));
}

TEST_CASE("analyseFile removes its samples file on every path") {
    TempDir t;
    const auto flac = writeClickFlac(t.dir.getChildFile("a.flac"), 1.0, 0.5);
    const auto work = t.dir.getChildFile("work");
    REQUIRE(work.createDirectory());
    std::atomic<bool> cancel{false};
    {
        FakeMode m("ok");
        const auto r = analyseFile(fake(), flac, cancel, work);
        CHECK(r.ok);
        CHECK(filesIn(work) == 0);
    }
    {
        FakeMode m("fail");
        CHECK_FALSE(analyseFile(fake(), flac, cancel, work).ok);
        CHECK(filesIn(work) == 0);
    }
    {
        FakeMode m("hang");
        std::thread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            cancel = true;
        });
        CHECK_FALSE(analyseFile(fake(), flac, cancel, work).ok);
        later.join();
        CHECK(filesIn(work) == 0);
    }
}

TEST_CASE("analyseFile does not start the helper when the samples cannot be written") {
    TempDir t;
    const auto flac = writeClickFlac(t.dir.getChildFile("a.flac"), 1.0, 0.5);
    std::atomic<bool> cancel{false};
    FakeMode m("ok");  // the helper would succeed, so a result of ok would mean it ran
    const auto r = analyseFile(fake(), flac, cancel, t.dir.getChildFile("no").getChildFile("such"));
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
}

TEST_CASE("The helper is looked for in beat-detection next to the running executable") {
    // Its VC runtime DLLs sit next to it; next to the show exe they would bind every DLL the show process loads.
    const auto helper = findAnalyzer();
    const auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    CHECK(helper.getParentDirectory() == exeDir.getChildFile("beat-detection"));
    CHECK(helper.getFileNameWithoutExtension() == "bigtop-analyze");
}

TEST_CASE("The helper timeout grows with long files") {
    CHECK(analysisTimeoutSeconds(0.0) == 300.0);
    CHECK(analysisTimeoutSeconds(240.0) == 300.0);
    CHECK(analysisTimeoutSeconds(600.0) == 300.0);
    CHECK(analysisTimeoutSeconds(5400.0) == 2700.0);  // 1.5 h of audio gets 45 min
}

TEST_CASE("The analyzer is available only with its model next to it") {
    TempDir t;
    const auto helper = t.dir.getChildFile("bigtop-analyze");
    CHECK_FALSE(analyzerAvailable(helper));
    REQUIRE(helper.replaceWithText("x"));
    CHECK_FALSE(analyzerAvailable(helper));
    REQUIRE(t.dir.getChildFile("beat-this.onnx").replaceWithText("x"));
    CHECK(analyzerAvailable(helper));
}
