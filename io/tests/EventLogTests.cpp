// EventLogTests.cpp: the event log's rotation, repeat counting and rate cap, on a fake clock
// in a temporary folder. No real time passes.
#include <catch2/catch_test_macros.hpp>

#include <juce_core/juce_core.h>

#include "bigtop/io/EventLog.h"

using bigtop::io::EventLog;

namespace {
struct Fixture {
    juce::TemporaryFile tmp;
    juce::File dir = tmp.getFile();
    juce::Time now{2026, 11, 29, 20, 0, 0, 0, true};  // 29 Dec 2026 (month is 0-based), 20:00:00
    Fixture() { REQUIRE(dir.createDirectory()); }
    ~Fixture() { dir.deleteRecursively(); }
    std::function<juce::Time()> clock() { return [this] { return now; }; }
    void advanceMs(int ms) { now = now + juce::RelativeTime::milliseconds(ms); }
    juce::StringArray lines() const {
        juce::StringArray out;
        for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.log")) out.addLines(f.loadFileAsString());
        out.removeEmptyStrings();
        return out;
    }
};
}  // namespace

TEST_CASE("a line is written with its time to the day's file") {
    Fixture f;
    EventLog log(f.dir, f.clock());
    log.write("Show opened: Winter gala");
    CHECK(f.dir.getChildFile("bigtop-2026-12-29.log").existsAsFile());
    REQUIRE(f.lines().size() == 1);
    CHECK(f.lines()[0] == "20:00:00.000 Show opened: Winter gala");
}

TEST_CASE("the same line within 10 s is counted, not written again") {
    Fixture f;
    EventLog log(f.dir, f.clock());
    for (int i = 0; i < 57; ++i) {
        log.write("Device lost");
        f.advanceMs(100);
    }
    CHECK(f.lines().size() == 1);
    f.advanceMs(EventLog::kRepeatWindowMs);
    log.flushRepeats();
    REQUIRE(f.lines().size() == 2);
    CHECK(f.lines()[1].endsWith("Device lost (repeated 56 times)"));
    log.write("Device lost");  // after the window: written again
    CHECK(f.lines().size() == 3);
}

TEST_CASE("more than 200 lines a minute pause the log until the minute is over") {
    Fixture f;
    EventLog log(f.dir, f.clock());
    for (int i = 0; i < 300; ++i) log.write("line " + juce::String(i));
    CHECK(f.lines().size() == EventLog::kMaxLinesPerMinute + 1);
    CHECK(f.lines()[EventLog::kMaxLinesPerMinute].endsWith("log paused for this minute"));
    f.advanceMs(60'000);
    log.write("after the pause");
    CHECK(f.lines()[f.lines().size() - 1].endsWith("after the pause"));
}

TEST_CASE("a file past 1 MB goes on in a new one, and only the newest 10 are kept") {
    Fixture f;
    EventLog log(f.dir, f.clock());
    const juce::String big = juce::String::repeatedString("x", 2000);
    // 12 MB in lines of 2 kB, spread out so neither the repeat window nor the rate cap kicks in.
    for (int i = 0; i < 6100; ++i) {
        log.write(big + juce::String(i));
        f.advanceMs(400);
    }
    const auto files = f.dir.findChildFiles(juce::File::findFiles, false, "*.log");
    CHECK(files.size() == EventLog::kMaxFiles);
    for (const auto& file : files) CHECK(file.getSize() <= EventLog::kMaxBytes + 4096);
}

TEST_CASE("a folder that cannot be written leaves the log quiet, without throwing") {
    Fixture f;
    const auto notADir = f.dir.getChildFile("a-file");
    REQUIRE(notADir.replaceWithText("x"));
    EventLog log(notADir, f.clock());
    log.write("anything");
    CHECK_FALSE(log.writable());
}
