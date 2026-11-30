// BeatTests.cpp: the beat analysis queue in the app, driven through the windowless app with a
// fake analyser in place of the helper process (no process starts, no model loads).
#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "AppTestSupport.h"
#include "BeatQueue.h"
#include "SettingsTabs.h"
#include "UiClock.h"
#include "bigtop/io/EventLog.h"
#include "bigtop/io/ShowFolder.h"

namespace bigtop::app {

namespace {

// Stands in for the helper: counts its runs, can hold a run until released or cancelled, and
// returns a chosen result.
struct FakeAnalyser {
    std::atomic<int> calls{0};
    std::atomic<int> running{0};
    std::atomic<int> maxRunning{0};
    std::atomic<bool> hold{false};
    std::atomic<int> cancels{0};
    std::mutex mutex;
    io::AnalysisResult result{true, {{0.5, 1.0, 1.5, 2.0, 2.5}, {0.5, 2.5}}, {}};

    ShowSession::Offline::Analyse fn() {
        return [this](const juce::File&, const std::atomic<bool>& cancel) {
            ++calls;
            const int now = ++running;
            int seen = maxRunning.load();
            while (now > seen && !maxRunning.compare_exchange_weak(seen, now)) {}
            juce::Thread::sleep(5);  // long enough for a second run to overlap, were it allowed
            while (hold && !cancel) juce::Thread::sleep(2);
            --running;
            if (cancel) {
                ++cancels;
                return io::AnalysisResult{false, {}, "cancelled"};
            }
            const std::lock_guard<std::mutex> lock(mutex);
            return result;
        };
    }
};

bool hasGrid(TestApp& app, FileId id) {
    for (const auto& f : app.session().controller().show().files)
        if (f.id == id) return f.beats.has_value();
    return false;
}

const BeatGrid* gridOf(TestApp& app, FileId id) {
    for (const auto& f : app.session().controller().show().files)
        if (f.id == id && f.beats) return &*f.beats;
    return nullptr;
}

// Whether a label with exactly this text is anywhere under @p root.
bool hasLabel(juce::Component& root, const juce::String& text) {
    if (auto* l = dynamic_cast<juce::Label*>(&root); l != nullptr && l->getText() == text) return true;
    for (auto* c : root.getChildren())
        if (hasLabel(*c, text)) return true;
    return false;
}

// Milliseconds of real time a call takes.
template <typename F>
juce::uint32 timed(F&& f) {
    const auto start = juce::Time::getMillisecondCounter();
    f();
    return juce::Time::getMillisecondCounter() - start;
}

}  // namespace

TEST_CASE("Files without a grid are analysed on show open in Edit mode, one at a time") {
    const ManualClock clock;
    FakeAnalyser fake;
    Show show = threeSoundSteps();
    show.files[0].beats = BeatGrid{{1.0, 2.0}, {1.0}, {}};  // analysed before: left alone
    TestApp app(show, 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return hasGrid(app, 2) && hasGrid(app, 3); });
    CHECK(fake.calls == 2);
    CHECK(fake.maxRunning == 1);
    const auto* grid = gridOf(app, 2);
    REQUIRE(grid != nullptr);
    CHECK(grid->beats == std::vector<double>{0.5, 1.0, 1.5, 2.0, 2.5});
    CHECK(grid->modelDownbeats == std::vector<double>{0.5, 2.5});
    CHECK(grid->handBars.empty());
    CHECK(gridOf(app, 1)->beats == std::vector<double>{1.0, 2.0});
    CHECK(app.session().beatState(2) == BeatState::Done);
    // The grid is in show.json, so it is not analysed again on the next open.
    const auto saved = io::ShowFolder(app.session().showDir()).open(juce::Time::getCurrentTime());
    REQUIRE(saved.show.has_value());
    CHECK(saved.show->files[1].beats.has_value());
}

TEST_CASE("A show opened in Rehearsal mode analyses nothing until Edit mode") {
    const ManualClock clock;
    FakeAnalyser fake;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return fake.calls == 3; });
    TempDir other;
    const auto dir = writeShow(other, threeSoundSteps());
    REQUIRE(io::ShowFolder(dir).saveState({0, ShowMode::Rehearsal}) == io::SaveResult::Saved);
    std::string error;
    REQUIRE(app.session().open(dir, error, nullptr));
    REQUIRE(app.session().mode() == ShowMode::Rehearsal);
    app.pumpMessages(150);
    CHECK(fake.calls == 3);
    CHECK(app.session().beatState(1) == BeatState::Waiting);
    AppTestAccess::pickMode(app.main(), ShowMode::Edit);
    app.waitUntil([&] { return hasGrid(app, 1) && hasGrid(app, 2) && hasGrid(app, 3); });
    CHECK(fake.calls == 6);
}

TEST_CASE("An imported file is analysed once its import is done") {
    const ManualClock clock;
    FakeAnalyser fake;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return fake.calls == 3 && hasGrid(app, 3); });
    TempDir drop;
    Show one;
    one.files = {AudioFile{1, "audio/new.flac"}};
    const auto source = writeShow(drop, one, 2.0).getChildFile("audio/new.flac");
    app.session().importFiles({source.getFullPathName()}, 3);
    app.waitUntil([&] { return app.session().controller().show().files.size() == 4; });
    const FileId added = app.session().controller().show().files.back().id;
    app.waitUntil([&] { return hasGrid(app, added); });
    CHECK(fake.calls == 4);
}

TEST_CASE("Leaving Edit mode cancels the running analysis at once; Edit mode runs it again") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return fake.running == 1; });
    CHECK(app.session().beatState(1) == BeatState::Analysing);
    CHECK(timed([&] { AppTestAccess::pickMode(app.main(), ShowMode::Rehearsal); }) < 1000);
    CHECK(fake.cancels == 1);
    CHECK(fake.running == 0);
    app.pumpMessages(100);
    CHECK(fake.calls == 1);
    CHECK_FALSE(hasGrid(app, 1));
    CHECK(app.session().beatState(1) == BeatState::Waiting);
    fake.hold = false;
    AppTestAccess::pickMode(app.main(), ShowMode::Edit);
    app.waitUntil([&] { return hasGrid(app, 1) && hasGrid(app, 2) && hasGrid(app, 3); });
    CHECK(fake.calls == 4);  // the cancelled file ran once more
    CHECK(fake.maxRunning == 1);
}

TEST_CASE("Beat detection off analyses nothing and says Off") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    CHECK(timed([&] { app.session().setBeatDetection(false); }) < 1000);
    CHECK_FALSE(app.settings().beatDetection());
    fake.hold = false;
    const int before = fake.calls;  // a run started before the switch was cancelled
    app.pumpMessages(150);
    CHECK(fake.calls == before);
    CHECK(fake.running == 0);
    for (const FileId id : std::vector<FileId>{1, 2, 3}) {
        CHECK_FALSE(hasGrid(app, id));
        CHECK(app.session().beatState(id) == BeatState::Off);
    }
    app.session().setBeatDetection(true);
    app.waitUntil([&] { return hasGrid(app, 1) && hasGrid(app, 2) && hasGrid(app, 3); });
}

TEST_CASE("A failed analysis is logged once and not tried again in this session") {
    const ManualClock clock;
    const juce::TemporaryFile tmp;
    io::EventLog log(tmp.getFile(), [] { return juce::Time(2026, 10, 30, 20, 0, 0, 0, true); });
    io::setEventLog(&log);
    {
        FakeAnalyser fake;
        fake.result = {false, {}, "helper exited with code 3"};
        TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
        app.waitUntil([&] { return app.session().beatState(3) == BeatState::Failed; });
        CHECK(app.session().beatState(1) == BeatState::Failed);
        CHECK_FALSE(hasGrid(app, 1));
        // Edit mode again: still not retried.
        AppTestAccess::pickMode(app.main(), ShowMode::Rehearsal);
        AppTestAccess::pickMode(app.main(), ShowMode::Edit);
        app.pumpMessages(150);
        CHECK(fake.calls == 3);
    }
    io::setEventLog(nullptr);
    const auto text = tmp.getFile().getChildFile("bigtop-2026-11-30.log").loadFileAsString();
    CHECK(juce::StringArray::fromLines(text).joinIntoString("\n").contains("Beat analysis failed: Step 2 'Song A': helper exited with code 3"));
    int lines = 0;
    for (const auto& l : juce::StringArray::fromLines(text))
        if (l.contains("Beat analysis failed")) ++lines;
    CHECK(lines == 3);  // one per file
    tmp.getFile().deleteRecursively();
}

TEST_CASE("An empty result is a grid without beats: No beats found") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.result = {true, {}, {}};
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return hasGrid(app, 1) && hasGrid(app, 2) && hasGrid(app, 3); });
    CHECK(gridOf(app, 1)->beats.empty());
    CHECK(app.session().beatState(1) == BeatState::NoneFound);
    app.pumpMessages(100);
    CHECK(fake.calls == 3);  // an empty grid is analysed: it is not queued again
}

TEST_CASE("Without the helper nothing is analysed and the state says so") {
    const ManualClock clock;
    TestApp app(threeSoundSteps());
    CHECK_FALSE(app.session().beatsAvailable());
    CHECK(app.session().beatState(1) == BeatState::Unavailable);
    SettingsTabs tabs(app.session(), std::make_unique<juce::Component>());
    tabs.setSize(800, 600);
    tabs.setCurrentTabIndex(2);
    CHECK(hasLabel(*tabs.getTabContentComponent(2), "Beat detection not available in this build"));
}

TEST_CASE("The Beat detection toggle in Settings switches analysis off and on") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    SettingsTabs tabs(app.session(), std::make_unique<juce::Component>());
    tabs.setSize(800, 600);
    tabs.setCurrentTabIndex(2);
    auto& toggle = button(*tabs.getTabContentComponent(2), "Beat detection");
    REQUIRE(toggle.getToggleState());
    toggle.setToggleState(false, juce::sendNotificationSync);
    CHECK_FALSE(app.settings().beatDetection());
    CHECK(app.session().beatState(1) == BeatState::Off);
    toggle.setToggleState(true, juce::sendNotificationSync);
    CHECK(app.settings().beatDetection());
    fake.hold = false;
    app.waitUntil([&] { return hasGrid(app, 1) && hasGrid(app, 2) && hasGrid(app, 3); });
}

TEST_CASE("Closing the session while an analysis runs returns at once") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    auto app = std::make_unique<TestApp>(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app->waitUntil([&] { return fake.running == 1; });
    CHECK(timed([&] { app.reset(); }) < 1000);
    CHECK(fake.cancels == 1);
}

TEST_CASE("A result for a show no longer open is dropped") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return fake.running == 1; });
    const auto oldDir = app.session().showDir();
    fake.hold = false;
    // The result is posted but not yet handed over when the other show opens.
    for (int i = 0; i < 500 && fake.calls < 2; ++i) juce::Thread::sleep(2);
    REQUIRE(fake.calls >= 2);  // the first file's result is posted: the second file has started
    TempDir other;
    std::string error;
    REQUIRE(app.session().createNew(other.dir.getChildFile("Other show"), error));
    app.pumpMessages(150);
    const auto saved = io::ShowFolder(oldDir).open(juce::Time::getCurrentTime());
    REQUIRE(saved.show.has_value());
    for (const auto& f : saved.show->files) CHECK_FALSE(f.beats.has_value());
}

// Review Focus 1: a grid arriving while its file plays never reaches the engine.
TEST_CASE("A grid arriving while its step plays leaves the sound untouched") {
    const auto render = [](bool withAnalyser) {
        ManualClock clock;
        FakeAnalyser fake;
        fake.hold = true;
        TestApp app(threeSoundSteps(), 1366, 768, 8.0, withAnalyser ? fake.fn() : ShowSession::Offline::Analyse{});
        app.waitHeads();
        if (withAnalyser) app.waitUntil([&] { return fake.running == 1; });  // Intro's file is being analysed
        clock.advance(400);
        app.session().controller().selectNext(0);
        AppTestAccess::go(app.main());
        std::vector<float> out;
        std::vector<float> left(512), right(512);
        const auto blocks = [&](int n) {
            for (int i = 0; i < n; ++i) {
                app.session().engineForScreenshots().process(left.data(), right.data(), 512);
                out.insert(out.end(), left.begin(), left.end());
                out.insert(out.end(), right.begin(), right.end());
            }
        };
        blocks(10);
        if (withAnalyser) {
            fake.hold = false;
            app.waitUntil([&] { return hasGrid(app, 1); });  // committed while Intro plays
        }
        blocks(10);
        return out;
    };
    const auto plain = render(false);
    const auto analysed = render(true);
    REQUIRE(plain.size() == analysed.size());
    CHECK(plain == analysed);
}

TEST_CASE("A retry that changes the file's length drops its grid and says so if bars were set by hand") {
    ManualClock clock;
    FakeAnalyser fake;
    Show show = threeSoundSteps();
    show.files[1].sourcePath = "sources/b.flac";
    show.files[1].beats = BeatGrid{{1.0, 2.0, 3.0}, {1.0}, {HandBar{1.0, 3}}};
    fake.hold = true;  // the other files wait, so only the retried one is checked
    TestApp app(show, 1366, 768, 8.0, fake.fn());
    app.waitHeads();
    const auto dir = app.session().showDir();
    TempDir shorter;
    const auto shortFile = writeShow(shorter, threeSoundSteps(), 3.0).getChildFile("audio/sound1.flac");
    const auto original = dir.getChildFile("sources/b.flac");
    REQUIRE(original.getParentDirectory().createDirectory().wasOk());
    REQUIRE(shortFile.copyFileTo(original));  // the original is now 3 s, the analysed file 8 s
    // The file changed on disk, so Retry may replace it.
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(dir.getChildFile("audio/sound2.flac").replaceWithText("changed"));
    clock.advance(ShowSession::kFileCheckMs);
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(app.session().fileProblem(2));
    REQUIRE(app.session().retryImport(2));
    app.waitUntil([&] { return !app.session().importing(2); });
    REQUIRE(app.session().importError(2).isEmpty());
    CHECK_FALSE(hasGrid(app, 2));
    CHECK(app.session().status().message == "Beats analysed again: bar changes were dropped");
    fake.hold = false;
    app.waitUntil([&] { return hasGrid(app, 2); });  // queued again
}

TEST_CASE("A retry of the same length keeps the grid and its hand bars") {
    ManualClock clock;
    Show show = threeSoundSteps();
    show.files[1].sourcePath = "sources/b.flac";
    const BeatGrid grid{{1.0, 2.0, 3.0}, {1.0}, {HandBar{1.0, 3}}};
    show.files[1].beats = grid;
    TestApp app(show);
    app.waitHeads();
    const auto dir = app.session().showDir();
    const auto original = dir.getChildFile("sources/b.flac");
    REQUIRE(original.getParentDirectory().createDirectory().wasOk());
    REQUIRE(dir.getChildFile("audio/sound1.flac").copyFileTo(original));  // 8 s, as analysed
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(dir.getChildFile("audio/sound2.flac").replaceWithText("changed"));
    clock.advance(ShowSession::kFileCheckMs);
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(app.session().retryImport(2));
    app.waitUntil([&] { return !app.session().importing(2); });
    REQUIRE(app.session().importError(2).isEmpty());
    REQUIRE(hasGrid(app, 2));
    CHECK(*gridOf(app, 2) == grid);
}

// Song A's file (id 2) changed on disk, so Retry may replace it from @p original's content.
void breakSongA(TestApp& app, ManualClock& clock, const juce::File& originalContent) {
    const auto dir = app.session().showDir();
    const auto original = dir.getChildFile("sources/b.flac");
    REQUIRE(original.getParentDirectory().createDirectory().wasOk());
    REQUIRE(originalContent.copyFileTo(original));
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(dir.getChildFile("audio/sound2.flac").replaceWithText("changed"));
    clock.advance(ShowSession::kFileCheckMs);
    app.session().checkFilesNow();
    app.waitUntil([&] { return !app.session().fileCheckRunning(); });
    REQUIRE(app.session().fileProblem(2));
}

// threeSoundSteps() with Song A's original kept, and only Song A's file without a grid.
Show onlySongAUnanalysed() {
    Show show = threeSoundSteps();
    show.files[1].sourcePath = "sources/b.flac";
    show.files[0].beats = BeatGrid{{1.0}, {1.0}, {}};
    show.files[2].beats = BeatGrid{{1.0}, {1.0}, {}};
    return show;
}

TEST_CASE("A file whose analysis failed is analysed again after a retry of its import") {
    ManualClock clock;
    FakeAnalyser fake;
    fake.result = {false, {}, "helper exited with code 3"};
    TestApp app(onlySongAUnanalysed(), 1366, 768, 8.0, fake.fn());
    app.waitHeads();
    app.waitUntil([&] { return app.session().beatState(2) == BeatState::Failed; });
    {
        const std::lock_guard<std::mutex> lock(fake.mutex);
        fake.result = {true, {{0.5, 1.0}, {0.5}}, {}};
    }
    breakSongA(app, clock, app.session().showDir().getChildFile("audio/sound1.flac"));
    REQUIRE(app.session().retryImport(2));
    app.waitUntil([&] { return !app.session().importing(2); });
    REQUIRE(app.session().importError(2).isEmpty());
    app.waitUntil([&] { return hasGrid(app, 2); });
    CHECK(gridOf(app, 2)->beats == std::vector<double>{0.5, 1.0});
    CHECK(fake.calls == 2);
}

TEST_CASE("A retry stops the running analysis of the old audio and analyses the new audio") {
    ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(onlySongAUnanalysed(), 1366, 768, 8.0, fake.fn());
    app.waitHeads();
    app.waitUntil([&] { return fake.running == 1; });  // Song A's old audio is being analysed
    TempDir shorter;
    breakSongA(app, clock, writeShow(shorter, threeSoundSteps(), 3.0).getChildFile("audio/sound1.flac"));
    REQUIRE(app.session().retryImport(2));
    CHECK(fake.cancels == 1);  // stopped before the import touches the file
    fake.hold = false;
    app.waitUntil([&] { return !app.session().importing(2); });
    REQUIRE(app.session().importError(2).isEmpty());
    app.waitUntil([&] { return hasGrid(app, 2); });
    CHECK(fake.calls == 2);  // the grid comes from a second run, on the new audio
}

TEST_CASE("A result that arrives after Edit mode ended is not committed; Edit mode analyses the file again") {
    const ManualClock clock;
    FakeAnalyser fake;
    fake.hold = true;
    TestApp app(onlySongAUnanalysed(), 1366, 768, 8.0, fake.fn());
    app.waitUntil([&] { return fake.running == 1; });
    fake.hold = false;
    // The result is posted but not yet handed over when the mode changes.
    for (int i = 0; i < 500 && fake.running != 0; ++i) juce::Thread::sleep(2);
    REQUIRE(fake.running == 0);
    juce::Thread::sleep(50);
    AppTestAccess::pickMode(app.main(), ShowMode::Rehearsal);
    app.pumpMessages(150);
    CHECK_FALSE(hasGrid(app, 2));
    const auto saved = io::ShowFolder(app.session().showDir()).open(juce::Time::getCurrentTime());
    REQUIRE(saved.show.has_value());
    CHECK_FALSE(saved.show->files[1].beats.has_value());
    CHECK(fake.calls == 1);
    AppTestAccess::pickMode(app.main(), ShowMode::Edit);
    app.waitUntil([&] { return hasGrid(app, 2); });
    CHECK(fake.calls == 2);
}

}  // namespace bigtop::app
