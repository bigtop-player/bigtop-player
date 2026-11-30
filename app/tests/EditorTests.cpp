// EditorTests.cpp: the step editor's number fields, typed into as keys would and committed the
// way JUCE commits them (Enter, focus loss), plus the -/+ buttons, the start / end check and the
// timecode field. Fields are found by their label (AppTestAccess::field).
#include <algorithm>
#include <atomic>
#include <memory>
#include <cmath>
#include <optional>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "AppTestSupport.h"
#include "WaveformEditor.h"
#include "UiClock.h"
#include "bigtop/ShowEdits.h"

namespace bigtop::app {

namespace {

// threeSoundSteps() with a time away from both limits (Intro's start delay 2 s) and an end point
// (Song A ends at 5 s).
Show editorShow() {
    Show show = threeSoundSteps();
    show.steps[0].sound->startDelaySeconds = 2.0;
    show.steps[1].sound->endSeconds = 5.0;
    return show;
}

// The windowless app with the editor open on step @p id, its fields laid out for the panel width.
struct Editing {
    ManualClock clock;
    TestApp app;
    StepEditor& editor = AppTestAccess::editor(app.main());

    explicit Editing(StepId id, const Show& show = editorShow()) : app(show) {
        AppTestAccess::openEditor(app.main(), id);
        app.tick();  // the panel got its size after open(): the fields are rebuilt for it once
        requireHittable(editor);
    }

    // Looked up again on every use: a refused edit rebuilds the fields on the next tick.
    NumberField& field(const juce::String& label) { return AppTestAccess::field(editor, label); }

    const Sound& sound(StepId id) {
        const auto& steps = app.session().controller().show().steps;
        const auto it = std::find_if(steps.begin(), steps.end(), [id](const Step& s) { return s.id == id; });
        REQUIRE((it != steps.end() && it->sound));
        return *it->sound;
    }
};

// Types @p text into the field's box key by key, replacing what it showed (the box selects all
// when it gains focus, so the first key replaces the text).
void type(NumberField& f, const juce::String& text) {
    auto& box = AppTestAccess::box(f);
    requireHittable(box);
    box.setText({}, false);
    for (const auto c : text) REQUIRE(box.keyPressed(juce::KeyPress(static_cast<int>(c), {}, c)));
    REQUIRE(box.getText() == text);
}

// JUCE posts Enter and focus loss as messages to the box and then calls these handlers; the tests
// call them directly, so no other queued message (the 30 Hz timer) can run in between.
void enter(NumberField& f) { AppTestAccess::box(f).onReturnKey(); }
void loseFocus(NumberField& f) { AppTestAccess::box(f).onFocusLost(); }

// The editor's waveform with the file's summary read, so its handles can be dragged.
WaveformEditor& readyWave(Editing& e, FileId file) {
    e.app.waitUntil([&] { return e.app.session().peaks(file) != nullptr; });
    e.app.tick();
    auto& w = AppTestAccess::waveform(e.editor);
    requireHittable(w);
    return w;
}

// Drags from one time on the waveform to another, as a finger would.
void dragWave(WaveformEditor& w, double fromSeconds, double toSeconds) {
    const int y = w.getHeight() / 2;
    const juce::Point<int> from(w.xOf(fromSeconds), y), to(w.xOf(toSeconds), y);
    press(w, from);
    drag(w, from, to);
    release(w, from, to);
}

}  // namespace

TEST_CASE("dragging the start handle sets the step's start, like typing it") {
    Editing e(2);  // Song A: 8 s file, end at 5 s
    auto& w = readyWave(e, 2);
    dragWave(w, 0.0, 2.0);
    const double perPixel = w.visibleSeconds() / static_cast<double>(w.getWidth());
    CHECK(std::abs(e.sound(2).startSeconds - 2.0) <= perPixel);
}

TEST_CASE("dragging the end handle sets the step's end") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    dragWave(w, 5.0, 7.0);
    REQUIRE(e.sound(2).endSeconds);
    const double perPixel = w.visibleSeconds() / static_cast<double>(w.getWidth());
    CHECK(std::abs(*e.sound(2).endSeconds - 7.0) <= perPixel);
}

TEST_CASE("dragging start past end is refused with the typing message") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    dragWave(w, 0.0, 6.0);
    CHECK(e.sound(2).startSeconds == 0.0);
    CHECK(e.app.session().status().message == "Start must be before End");
}

TEST_CASE("a drag away from the handles moves nothing") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    dragWave(w, 3.0, 4.0);
    CHECK(e.sound(2).startSeconds == 0.0);
    CHECK(*e.sound(2).endSeconds == 5.0);
}

TEST_CASE("zoom goes down to 1 s across and back out to the whole file") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    CHECK(w.visibleSeconds() == Catch::Approx(8.0));
    for (int i = 0; i < 10; ++i) w.zoomIn();
    CHECK(w.visibleSeconds() == Catch::Approx(1.0));
    for (int i = 0; i < 10; ++i) w.zoomOut();
    CHECK(w.visibleSeconds() == Catch::Approx(8.0));
}

// Zoomed in while the step plays, the view turns the page when the playhead leaves it, so the
// running position stays in sight; inside the view it stays put (no constant scrolling).
TEST_CASE("a zoomed editor waveform follows the playhead") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    for (int i = 0; i < 10; ++i) w.zoomIn();  // 1 s across
    const double start = w.viewStartSeconds();
    w.setPlayhead(start + 0.5);
    CHECK(w.viewStartSeconds() == start);  // inside: no move
    w.setPlayhead(6.0);                     // past the right edge
    CHECK(w.viewStartSeconds() <= 6.0);
    CHECK(w.viewStartSeconds() + w.visibleSeconds() > 6.0);
    CHECK(w.visibleSeconds() == Catch::Approx(1.0));  // the zoom stays
    w.setPlayhead(1.0);                     // a seek back, left of the view
    CHECK(w.viewStartSeconds() <= 1.0);
    CHECK(w.viewStartSeconds() + w.visibleSeconds() > 1.0);
}

TEST_CASE("a file shorter than 1 s zooms no further than itself") {
    ManualClock clock;
    TestApp app(threeSoundSteps(), 1366, 768, 0.2);
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    app.waitUntil([&] { return app.session().peaks(2) != nullptr; });
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    w.zoomIn();
    CHECK(w.visibleSeconds() == Catch::Approx(0.2).margin(0.001));
    CHECK(w.secondsAt(w.getWidth()) <= 0.2 + 1e-9);
}

TEST_CASE("zoomed into a long file the waveform reads the part it shows in detail") {
    ManualClock clock;
    TestApp app(threeSoundSteps(), 1366, 768, 60.0);  // 60 s: 4000 points are 15 ms each, coarse at 1 s across
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    app.waitUntil([&] { return app.session().peaks(2) != nullptr; });
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    CHECK_FALSE(w.showsFine());
    for (int i = 0; i < 8; ++i) w.zoomIn();
    app.waitUntil([&] { return w.showsFine(); });
    CHECK(w.showsFine());
    w.zoomOut();  // a new view: the old detail no longer fits it
    CHECK_FALSE(w.showsFine());
}

// The show for the marker tests: Song A's file has one marker at 2 s.
Show markerShow() {
    Show show = editorShow();
    show.files[1].markers = {{2.0, "Drop"}};
    return show;
}

const std::vector<Marker>& markersOf(Editing& e, FileId file) {
    const auto& files = e.app.session().controller().show().files;
    const auto it = std::find_if(files.begin(), files.end(), [file](const AudioFile& f) { return f.id == file; });
    REQUIRE(it != files.end());
    return it->markers;
}

TEST_CASE("Add marker puts one in the middle of the view, and it is saved with the file") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    w.addMarkerButton().triggerClick();
    e.app.pumpMessages(10);
    REQUIRE(markersOf(e, 2).size() == 1);
    CHECK(markersOf(e, 2)[0].seconds == Catch::Approx(4.0));
    CHECK(markersOf(e, 2)[0].label == "Marker 1");
}

TEST_CASE("dragging a marker along the bottom strip moves it") {
    Editing e(2, markerShow());
    auto& w = readyWave(e, 2);
    const int y = w.getHeight() - WaveformEditor::kMarkerStrip / 2;
    const juce::Point<int> from(w.xOf(2.0), y), to(w.xOf(3.0), y);
    press(w, from);
    drag(w, from, to);
    release(w, from, to);
    REQUIRE(markersOf(e, 2).size() == 1);
    const double perPixel = w.visibleSeconds() / static_cast<double>(w.getWidth());
    CHECK(std::abs(markersOf(e, 2)[0].seconds - 3.0) <= perPixel);
}

TEST_CASE("tapping a marker reports it; renaming and deleting change the file") {
    Editing e(2, markerShow());
    auto& w = readyWave(e, 2);
    std::optional<size_t> tapped;
    const auto old = w.onMarkerTapped;
    w.onMarkerTapped = [&](size_t i) { tapped = i; };
    const juce::Point<int> at(w.xOf(2.0), w.getHeight() - WaveformEditor::kMarkerStrip / 2);
    press(w, at);
    release(w, at, at);
    CHECK(tapped == std::optional<size_t>(0));
    w.onMarkerTapped = old;
    AppTestAccess::renameMarker(e.editor, 0, "Chorus");
    CHECK(markersOf(e, 2)[0].label == "Chorus");
    AppTestAccess::deleteMarker(e.editor, 0);
    CHECK(markersOf(e, 2).empty());
}

TEST_CASE("in Rehearsal mode markers show but cannot be added or moved") {
    Editing e(2, markerShow());
    AppTestAccess::pickMode(e.app.main(), ShowMode::Rehearsal);
    e.app.tick();
    auto& w = readyWave(e, 2);
    CHECK_FALSE(w.addMarkerButton().isEnabled());
    const int y = w.getHeight() - WaveformEditor::kMarkerStrip / 2;
    const juce::Point<int> from(w.xOf(2.0), y), to(w.xOf(3.0), y);
    press(w, from);
    drag(w, from, to);
    release(w, from, to);
    CHECK(markersOf(e, 2)[0].seconds == 2.0);
}

TEST_CASE("markers export as an Onyx CSV and import back onto the step's file") {
    ManualClock clock;
    Show show = markerShow();
    show.steps[1].sound->timecodeStart = Timecode{1, 0, 0, 0};
    TestApp app(show);
    app.waitHeads();
    const juce::TemporaryFile csv(".csv");
    const auto written = app.session().exportMarkers(csv.getFile());
    CHECK(written.startsWith("Exported:"));
    CHECK(csv.getFile().loadFileAsString().contains("M1,Drop,01:00:02:00,,"));
    // Back in, onto Song B's file, which has no timecode start: the times are file positions.
    const auto note = app.session().importMarkers(3, csv.getFile());
    CHECK(note == "1 markers imported, 0 skipped");
    const auto& files = app.session().controller().show().files;
    REQUIRE(files[2].markers.size() == 1);
    CHECK(files[2].markers[0].label == "Drop");
    // Importing the same list onto Song A again adds nothing: the marker is there already.
    CHECK(app.session().importMarkers(2, csv.getFile()) == "0 markers imported, 0 skipped");
}

TEST_CASE("a file that is no marker list is refused with a reason, nothing changes") {
    ManualClock clock;
    TestApp app(markerShow());
    app.waitHeads();
    const juce::TemporaryFile junk(".csv");
    REQUIRE(junk.getFile().replaceWithText("not a list"));
    CHECK(app.session().importMarkers(2, junk.getFile()).startsWith("Cannot import markers:"));
    CHECK(app.session().controller().show().files[1].markers.size() == 1);
}

TEST_CASE("a burst of zoom steps reads the detail once, and a newer read cancels the older") {
    ManualClock clock;
    TestApp app(threeSoundSteps(), 1366, 768, 60.0);
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    app.waitUntil([&] { return app.session().peaks(2) != nullptr; });
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    int reads = 0;
    std::vector<std::shared_ptr<std::atomic<bool>>> cancels;
    w.readFine = [&](int64_t, int64_t, int, std::shared_ptr<std::atomic<bool>> cancel, std::function<void(io::Peaks)>) {
        ++reads;
        cancels.push_back(std::move(cancel));
    };
    for (int i = 0; i < 8; ++i) w.zoomIn();
    CHECK(reads == 0);  // nothing yet: the view is still moving
    app.pumpMessages(WaveformEditor::kFineDelayMs + 100);
    CHECK(reads == 1);
    w.zoomOut();
    app.pumpMessages(WaveformEditor::kFineDelayMs + 100);
    REQUIRE(reads == 2);
    CHECK(cancels[0]->load());  // the first read is told to stop
    CHECK_FALSE(cancels[1]->load());
}

// A button of the open editor by its text (the editor builds its rows itself).
juce::TextButton* editorButton(juce::Component& c, const juce::String& text) {
    for (auto* child : c.getChildren()) {
        if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == text) return b;
        if (auto* found = editorButton(*child, text)) return found;
    }
    return nullptr;
}

TEST_CASE("the loop point choice is stored and only offered while the step loops") {
    {
        Editing plain(3);  // Song B does not loop: the choice is greyed
        auto* cut = editorButton(plain.editor, "Cut");
        REQUIRE(cut != nullptr);
        CHECK_FALSE(cut->isEnabled());
    }
    Show show = editorShow();
    show.steps[1].sound->loop = true;
    Editing e(2, show);
    auto* crossfade = editorButton(e.editor, "Crossfade");
    REQUIRE(crossfade != nullptr);
    CHECK(crossfade->isEnabled());
    crossfade->onClick();
    CHECK(e.sound(2).loopSeam == LoopSeam::Crossfade);
    e.app.tick();
    auto* fade = editorButton(e.editor, "Fade out and in");
    REQUIRE(fade != nullptr);
    fade->onClick();
    CHECK(e.sound(2).loopSeam == LoopSeam::FadeOutIn);
}

TEST_CASE("the editor waveform shows where the playing sound is") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    CHECK_FALSE(w.playheadSeconds());  // not playing: no playhead
    e.app.session().controller().selectNext(1);
    AppTestAccess::go(e.app.main());
    e.app.audio(100);  // 100 blocks of the test engine: some way into the sound
    e.app.tick();
    auto& now = AppTestAccess::waveform(e.editor);  // GO changed what the editor expects to run: it rebuilt its rows
    REQUIRE(now.playheadSeconds());
    const auto snap = e.app.session().snapshot();
    REQUIRE(snap.numVoices == 1);
    CHECK(*now.playheadSeconds() == Catch::Approx(static_cast<double>(snap.voices[0].positionFrame) / 48000.0).margin(0.05));
}

namespace {
// Plays step 3 (file 2) a little way in and returns its editor waveform.
WaveformEditor& playing(Editing& e) {
    readyWave(e, 2);
    e.app.session().controller().selectNext(1);
    AppTestAccess::go(e.app.main());
    e.app.audio(20);
    e.app.tick();
    return AppTestAccess::waveform(e.editor);
}
double voiceSeconds(Editing& e) {
    const auto snap = e.app.session().snapshot();
    return snap.numVoices == 1 ? static_cast<double>(snap.voices[0].positionFrame) / 48000.0 : -1.0;
}
}  // namespace

TEST_CASE("a tap on the editor waveform seeks the playing step") {
    Editing e(2);
    auto& w = playing(e);
    REQUIRE(w.playheadSeconds());
    const juce::Point<int> at(static_cast<int>(w.getWidth() * 0.4), w.getHeight() / 3);
    press(w, at);
    release(w, at, at);
    e.app.audio(2);
    e.app.tick();
    const double want = w.secondsAt(at.x);
    CHECK(voiceSeconds(e) == Catch::Approx(want).margin(0.1));
}

TEST_CASE("a drag from the start handle on the playing step moves it and does not seek") {
    Editing e(2);
    auto& w = playing(e);
    const double before = voiceSeconds(e);
    dragWave(w, 0.0, 2.0);
    e.app.audio(2);
    e.app.tick();
    CHECK(e.sound(2).startSeconds > 1.0);
    CHECK(voiceSeconds(e) < before + 0.5);  // not at 2 s from a seek, only what the audio advanced
}

TEST_CASE("a tap on the editor waveform does nothing while the step is not playing") {
    Editing e(2);
    auto& w = readyWave(e, 2);
    const juce::Point<int> at(w.getWidth() / 2, w.getHeight() / 3);
    press(w, at);
    release(w, at, at);
    e.app.audio(2);
    CHECK(e.app.session().snapshot().numVoices == 0);
}

TEST_CASE("the open editor follows the selected row") {
    Editing e(1);
    AppTestAccess::steps(e.app.main()).onSelect(2);  // a tap on the third row
    e.app.tick();
    CHECK(AppTestAccess::editorStep(e.editor) == 3);
    CHECK(e.editor.isVisible());
}

TEST_CASE("in Rehearsal mode the waveform shows start and end but they cannot be dragged") {
    Editing e(2);
    AppTestAccess::pickMode(e.app.main(), ShowMode::Rehearsal);
    e.app.tick();
    auto& w = readyWave(e, 2);
    dragWave(w, 0.0, 2.0);
    CHECK(e.sound(2).startSeconds == 0.0);
}
TEST_CASE("Enter, focus loss and tap away store the value") {
    Editing e(1);
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);
    type(e.field("Start delay"), "3.5");
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);  // never per keystroke

    SECTION("Enter") { enter(e.field("Start delay")); }
    // A tap anywhere else takes the focus, so it ends in the same handler.
    SECTION("focus loss or a tap away") { loseFocus(e.field("Start delay")); }

    REQUIRE(e.sound(1).startDelaySeconds == 3.5);
    REQUIRE(AppTestAccess::box(e.field("Start delay")).getText() == "3.5");
}

TEST_CASE("1,5 is 1.5") {
    Editing e(1);
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);
    type(e.field("Start delay"), "1,5");
    enter(e.field("Start delay"));
    REQUIRE(e.sound(1).startDelaySeconds == 1.5);
    REQUIRE(AppTestAccess::box(e.field("Start delay")).getText() == "1.5");
}

TEST_CASE("junk puts the stored value back") {
    const juce::String junk = GENERATE("abc", "", "nan", "1e999", "1.2.3", "-");
    INFO("typed: \"" << junk << "\"");
    Editing e(1);
    const auto shown = AppTestAccess::box(e.field("Start delay")).getText();
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);
    type(e.field("Start delay"), junk);
    enter(e.field("Start delay"));
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);
    REQUIRE(AppTestAccess::box(e.field("Start delay")).getText() == shown);
}

TEST_CASE("a finite number outside the range is clamped to it") {
    // Out of range is clamped (a typo should not lose the whole value); only non-numbers are refused.
    Editing e(1);
    REQUIRE(e.sound(1).startDelaySeconds == 2.0);
    SECTION("1e40 s is the longest time") {
        type(e.field("Start delay"), "1e40");
        enter(e.field("Start delay"));
        REQUIRE(e.sound(1).startDelaySeconds == kEditMaxSeconds);
    }
    SECTION("-3 s is no time") {
        type(e.field("Start delay"), "-3");
        enter(e.field("Start delay"));
        REQUIRE(e.sound(1).startDelaySeconds == 0.0);
    }
}

TEST_CASE("start at or after end is refused with a message") {
    Editing e(2);  // Song A: start 0, end 5 s
    REQUIRE(e.sound(2).startSeconds == 0.0);
    REQUIRE(e.sound(2).endSeconds == 5.0);
    e.app.session().flash({});

    SECTION("start at the end") {
        const auto shown = AppTestAccess::box(e.field("Start")).getText();
        type(e.field("Start"), "0:05");
        enter(e.field("Start"));
        REQUIRE(e.sound(2).startSeconds == 0.0);
        REQUIRE(e.app.session().status().message == "Start must be before End");
        REQUIRE(AppTestAccess::box(e.field("Start")).getText() == shown);
    }
    SECTION("end at the start") {
        const auto shown = AppTestAccess::box(e.field("End")).getText();
        type(e.field("End"), "0");
        enter(e.field("End"));
        REQUIRE(e.sound(2).endSeconds == 5.0);
        REQUIRE(e.app.session().status().message == "End must be after Start");
        REQUIRE(AppTestAccess::box(e.field("End")).getText() == shown);
    }
}

TEST_CASE("the - and + buttons step by 0.5") {
    Editing e(1);
    const double before = e.sound(1).levelDb;
    auto& plus = AppTestAccess::plus(e.field("Level"));
    auto& minus = AppTestAccess::minus(e.field("Level"));
    requireHittable(plus);
    requireHittable(minus);
    tap(plus, plus.getLocalBounds().getCentre());
    REQUIRE(e.sound(1).levelDb == before + 0.5);
    tap(minus, minus.getLocalBounds().getCentre());
    tap(minus, minus.getLocalBounds().getCentre());
    REQUIRE(e.sound(1).levelDb == before - 0.5);
}

TEST_CASE("an untouched field does not re-save a rounded value") {
    // 1.23 as the plan names it, and 1.234, which the box shows as "1.23": re-reading the
    // shown text would store a different value.
    const double stored = GENERATE(1.23, 1.234);
    Show show = editorShow();
    show.steps[0].sound->fadeInSeconds = stored;
    Editing e(1, show);
    REQUIRE(e.sound(1).fadeInSeconds == stored);
    // Focus in (nothing typed) and out again, and an Enter on the untouched box.
    loseFocus(e.field("Fade in"));
    enter(e.field("Fade in"));
    REQUIRE(e.sound(1).fadeInSeconds == stored);
}

TEST_CASE("timecode 00:00:10:30 refused at 25 fps, 00:00:10:12 accepted") {
    Editing e(1);
    REQUIRE(e.app.session().controller().show().settings.timecodeFps == 25);
    REQUIRE(!e.sound(1).timecodeStart);
    type(e.field("Timecode"), "00:00:10:30");
    enter(e.field("Timecode"));
    REQUIRE(!e.sound(1).timecodeStart);
    REQUIRE(AppTestAccess::box(e.field("Timecode")).getText().isEmpty());

    type(e.field("Timecode"), "00:00:10:12");
    enter(e.field("Timecode"));
    REQUIRE(e.sound(1).timecodeStart);
    const auto tc = *e.sound(1).timecodeStart;
    REQUIRE((tc.h == 0 && tc.m == 0 && tc.s == 10 && tc.f == 12));
    REQUIRE(AppTestAccess::box(e.field("Timecode")).getText() == "00:00:10:12");
}

}  // namespace bigtop::app

namespace bigtop::app {
namespace {
juce::Component* findById(juce::Component& root, const juce::String& id) {
    for (auto* child : root.getChildren()) {
        if (child->getComponentID() == id) return child;
        if (auto* found = findById(*child, id)) return found;
    }
    return nullptr;
}
// JUCE posts Enter as a message and then calls onReturnKey; calling it directly keeps the test synchronous.
void typeAndReturn(juce::TextEditor& e, const juce::String& text) {
    e.setText(text, false);
    REQUIRE(e.onReturnKey != nullptr);
    e.onReturnKey();
}
}  // namespace

TEST_CASE("The Ontime cue field stores trimmed text and is Edit-only") {
    const ManualClock clock;
    TestApp app(threeSoundSteps());
    AppTestAccess::openEditor(app.main(), 1);
    app.tick();
    auto* cue = dynamic_cast<juce::TextEditor*>(findById(AppTestAccess::editor(app.main()), "ontimeCue"));
    REQUIRE(cue != nullptr);
    typeAndReturn(*cue, "  OPEN 1 ");
    CHECK(app.session().controller().show().steps[0].sound->ontimeCue == "OPEN 1");
    AppTestAccess::pickMode(app.main(), ShowMode::Rehearsal);
    app.tick();
    cue = dynamic_cast<juce::TextEditor*>(findById(AppTestAccess::editor(app.main()), "ontimeCue"));
    REQUIRE(cue != nullptr);
    CHECK_FALSE(cue->isEnabled());
}

TEST_CASE("Show settings edit the Ontime switch, host and port; a junk host is refused") {
    const ManualClock clock;
    TestApp app(threeSoundSteps());
    AppTestAccess::openShowSettings(app.main());
    app.tick();
    auto& panel = AppTestAccess::settingsPanel(app.main());
    auto* on = dynamic_cast<juce::ToggleButton*>(findById(panel, "ontimeEnabled"));
    auto* follow = dynamic_cast<juce::ToggleButton*>(findById(panel, "ontimeFollow"));
    auto* host = dynamic_cast<juce::TextEditor*>(findById(panel, "ontimeHost"));
    REQUIRE(on != nullptr);
    REQUIRE(follow != nullptr);
    REQUIRE(host != nullptr);
    const auto& s = app.session().controller().show().settings;
    CHECK_FALSE(on->getToggleState());
    tap(*on, on->getLocalBounds().getCentre());
    CHECK(s.ontimeEnabled);
    tap(*follow, follow->getLocalBounds().getCentre());
    CHECK(s.ontimeFollowTransport);
    typeAndReturn(*host, "192.0.2.10");
    CHECK(s.ontimeHost == "192.0.2.10");
    typeAndReturn(*host, "ontime.example");
    CHECK(s.ontimeHost == "ontime.example");
    typeAndReturn(*host, "no spaces/allowed");
    CHECK(s.ontimeHost == "ontime.example");
    CHECK(app.session().status().message == "Not a host name or IPv4 address");
    CHECK(s.ontimePort == 4001);
}


namespace {

// Eight beats a second apart, bars of four from the first.
BeatGrid eightBeats() { return BeatGrid{{1, 2, 3, 4, 5, 6, 7, 8}, {1.0, 5.0}, {}}; }

const BeatGrid& gridOf(Editing& e, FileId file) {
    for (const auto& f : e.app.session().controller().show().files)
        if (f.id == file && f.beats) return *f.beats;
    FAIL("no grid");
    std::abort();
}

Show gridShow() {
    Show show = editorShow();
    for (auto& f : show.files) f.beats = eightBeats();
    return show;
}

}  // namespace

TEST_CASE("app: a bars-of-3 request on beat 4 changes the file's downbeats and Undo gives the model's back") {
    Editing e(2, gridShow());
    auto& w = readyWave(e, 2);
    BeatGrid expected = eightBeats();
    barsOfN(expected, 3, 3);
    REQUIRE(downbeats(expected) != downbeats(eightBeats()));
    w.chooseBeatEdit({BeatEditRequest::BarsOfN, 3, 3});
    CHECK(downbeats(gridOf(e, 2)) == downbeats(expected));
    CHECK_FALSE(gridOf(e, 2).handBars.empty());
    w.chooseBeatEdit({BeatEditRequest::UndoBarChanges, 0, 4});
    CHECK(downbeats(gridOf(e, 2)) == std::vector<double>{1.0, 5.0});
}

TEST_CASE("app: Analyse again asks first; after a yes the grid is gone and the file is queued") {
    ManualClock clock;
    std::atomic<int> calls{0};
    TestApp app(gridShow(), 1366, 768, 8.0, [&](const juce::File&, const std::atomic<bool>&) {
        ++calls;
        return io::AnalysisResult{true, {{0.5, 1.0}, {0.5}}, {}};
    });
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    app.waitUntil([&] { return app.session().peaks(2) != nullptr; });
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    w.chooseBeatEdit({BeatEditRequest::AnalyseAgain, 0, 4});
    auto* box = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
    REQUIRE(box != nullptr);
    box->exitModalState(0);  // Cancel
    app.pumpMessages(50);
    CHECK(calls == 0);
    CHECK(app.session().beatGrid(2) != nullptr);
    w.chooseBeatEdit({BeatEditRequest::AnalyseAgain, 0, 4});
    box = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
    REQUIRE(box != nullptr);
    box->exitModalState(1);
    app.pumpMessages(50);
    app.waitUntil([&] { return calls == 1; });
    app.waitUntil([&] { return app.session().beatGrid(2) != nullptr && app.session().beatGrid(2)->beats == std::vector<double>{0.5, 1.0}; });
}

TEST_CASE("app: the status line follows the beat state, and no grid is drawn or menu offered while detection is off") {
    CHECK(beatStatusText(BeatState::Analysing) == "Analysing beats...");
    CHECK(beatStatusText(BeatState::Waiting) == "Beats not analysed yet");
    CHECK(beatStatusText(BeatState::NoneFound) == "No beats found");
    CHECK(beatStatusText(BeatState::Off) == "Beat detection is off");
    CHECK(beatStatusText(BeatState::Done).isEmpty());
    ManualClock clock;
    TestApp app(gridShow(), 1366, 768, 8.0, [](const juce::File&, const std::atomic<bool>&) { return io::AnalysisResult{true, {{0.5}, {0.5}}, {}}; });
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    CHECK(w.beatNear(w.xOf(3.0)) == 2);
    CHECK_FALSE(w.beatNear(w.xOf(3.0) + WaveformEditor::kGrabPx + 3).has_value());
    app.session().setBeatDetection(false);
    app.tick();
    CHECK(app.session().beatGrid(2) == nullptr);
    CHECK_FALSE(w.beatNear(w.xOf(3.0)).has_value());  // no grid, so no menu
}

namespace {

// Song A (file 2) with a beat every half second up to 7.5 s, bars of four beats, and a pause
// (three seconds without beats) on Intro's file.
Show snapShow(Snap snap) {
    Show show = editorShow();
    BeatGrid even;
    for (int i = 0; i < 16; ++i) even.beats.push_back(0.5 * i);
    even.modelDownbeats = {0.0, 2.0, 4.0, 6.0};
    show.files[1].beats = even;
    show.files[0].beats = BeatGrid{{0.5, 1.0, 4.0, 4.5}, {0.5}, {}};
    show.settings.snap = snap;
    return show;
}

}  // namespace

TEST_CASE("app: Snap Beat moves a dropped start and a typed end to the nearest beat") {
    Editing e(2, snapShow(Snap::Beat));
    auto& w = readyWave(e, 2);
    const double perPixel = w.visibleSeconds() / static_cast<double>(w.getWidth());
    dragWave(w, 0.0, 1.12);
    CHECK(e.sound(2).startSeconds == Catch::Approx(1.0));
    REQUIRE(perPixel < 0.2);  // the drop was nearer to 1.0 than to 1.5
    e.field("End").onCommit(3.3);
    REQUIRE(e.sound(2).endSeconds);
    CHECK(*e.sound(2).endSeconds == Catch::Approx(3.5));
}

TEST_CASE("app: Snap Bar moves a typed start to the nearest bar start") {
    Editing e(2, snapShow(Snap::Bar));
    e.field("Start").onCommit(2.9);
    CHECK(e.sound(2).startSeconds == Catch::Approx(2.0));
}

TEST_CASE("app: nothing snaps with snap off, without a grid, with detection off or inside a pause") {
    SECTION("snap off") {
        Editing e(2, snapShow(Snap::Off));
        e.field("Start").onCommit(1.12);
        CHECK(e.sound(2).startSeconds == Catch::Approx(1.12));
    }
    SECTION("a file without a grid") {
        Show show = snapShow(Snap::Beat);
        show.files[1].beats.reset();
        Editing e(2, show);
        e.field("Start").onCommit(1.12);
        CHECK(e.sound(2).startSeconds == Catch::Approx(1.12));
    }
    SECTION("beat detection off") {
        Editing e(2, snapShow(Snap::Beat));
        e.app.session().setBeatDetection(false);
        e.field("Start").onCommit(1.12);
        CHECK(e.sound(2).startSeconds == Catch::Approx(1.12));
    }
    SECTION("inside a gap of more than 2 s") {
        Editing e(1, snapShow(Snap::Beat));
        e.field("Start").onCommit(2.5);  // between the beats at 1.0 and 4.0
        CHECK(e.sound(1).startSeconds == Catch::Approx(2.5));
    }
}

TEST_CASE("app: switching snap from Off to Bar leaves every stored start and end alone") {
    Show show = snapShow(Snap::Off);
    show.steps[1].sound->startSeconds = 1.12;
    Editing e(2, show);
    AppTestAccess::openShowSettings(e.app.main());
    e.app.tick();
    auto* bar = dynamic_cast<juce::TextButton*>(findById(AppTestAccess::settingsPanel(e.app.main()), "snap2"));
    REQUIRE(bar != nullptr);
    tap(*bar, bar->getLocalBounds().getCentre());
    CHECK(e.app.session().controller().show().settings.snap == Snap::Bar);
    CHECK(e.sound(2).startSeconds == Catch::Approx(1.12));
    CHECK(e.sound(2).endSeconds == std::optional<double>(5.0));
}

TEST_CASE("app: a failed file offers Analyse again in Edit mode, and a click queues it") {
    ManualClock clock;
    std::atomic<int> calls{0};
    std::atomic<bool> fail{true};
    TestApp app(threeSoundSteps(), 1366, 768, 8.0, [&](const juce::File&, const std::atomic<bool>&) {
        ++calls;
        if (fail) return io::AnalysisResult{false, {}, "helper exited with code 3"};
        return io::AnalysisResult{true, {{0.5, 1.0}, {0.5}}, {}};
    });
    app.waitUntil([&] { return app.session().beatState(2) == BeatState::Failed; });
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    app.waitUntil([&] { return app.session().peaks(2) != nullptr; });
    app.tick();
    auto& w = AppTestAccess::waveform(AppTestAccess::editor(app.main()));
    auto* retry = dynamic_cast<juce::TextButton*>(findById(w, "analyseAgain"));
    REQUIRE(retry != nullptr);
    CHECK(retry->isVisible());
    SECTION("not in Rehearsal mode") {
        AppTestAccess::pickMode(app.main(), ShowMode::Rehearsal);
        app.tick();
        CHECK_FALSE(retry->isVisible());
    }
    SECTION("a click analyses the file again") {
        const int before = calls;
        fail = false;
        tap(*retry, retry->getLocalBounds().getCentre());
        app.waitUntil([&] { return app.session().beatGrid(2) != nullptr; });
        CHECK(calls > before);
        app.tick();
        CHECK_FALSE(retry->isVisible());  // no longer failed
    }
}

TEST_CASE("app: the button is hidden while analysing or done") {
    ManualClock clock;
    TestApp app(gridShow(), 1366, 768, 8.0, [](const juce::File&, const std::atomic<bool>&) { return io::AnalysisResult{true, {{0.5}, {0.5}}, {}}; });
    AppTestAccess::openEditor(app.main(), 2);
    app.tick();
    auto* retry = dynamic_cast<juce::TextButton*>(findById(AppTestAccess::waveform(AppTestAccess::editor(app.main())), "analyseAgain"));
    REQUIRE(retry != nullptr);
    CHECK_FALSE(retry->isVisible());  // Done
}


}  // namespace bigtop::app
