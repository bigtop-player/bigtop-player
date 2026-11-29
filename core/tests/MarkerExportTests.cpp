// MarkerExportTests.cpp: markers to and from the Reaper region/marker CSV that Onyx imports as
// timecode cuelists. Shows and names are invented.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "bigtop/MarkerExport.h"
#include "bigtop/ShowEdits.h"

using namespace bigtop;

namespace {
// One step "Opening" with timecode 01:00:00:00 at 25 fps, playing 10 s to 70 s of a 120 s file
// with markers at 15 s (inside) and 80 s (after its end).
Show openingShow() {
    Show show;
    show.settings.timecodeFps = 25;
    show.files = {{1, "audio/opening.flac", 0.0}};
    show.files[0].markers = {{15.0, "Drop"}, {80.0, "Outro"}};
    Sound s;
    s.file = 1;
    s.startSeconds = 10.0;
    s.endSeconds = 70.0;
    s.timecodeStart = Timecode{1, 0, 0, 0};
    Step st = makeStep(1, show.settings, s);
    st.name = "Opening";
    show.steps = {st};
    return show;
}
double fileOf120(FileId) { return 120.0; }
}  // namespace

TEST_CASE("a step with timecode and markers becomes one region with its markers") {
    const auto csv = onyxMarkerCsv(openingShow(), fileOf120);
    CHECK(csv ==
          "#,Name,Start,End,Length\n"
          "R1,Opening,01:00:00:00,01:01:00:00,00:01:00:00\n"
          "M1,Drop,01:00:05:00,,\n");
}

TEST_CASE("a step without timecode start or without markers gives no rows") {
    Show show = openingShow();
    show.steps[0].sound->timecodeStart.reset();
    CHECK(onyxMarkerCsv(show, fileOf120) == "#,Name,Start,End,Length\n");
    show = openingShow();
    show.files[0].markers.clear();
    CHECK(onyxMarkerCsv(show, fileOf120) == "#,Name,Start,End,Length\n");
}

TEST_CASE("a step without an end runs to the file's end; names with commas and quotes are quoted") {
    Show show = openingShow();
    show.steps[0].sound->endSeconds.reset();
    show.steps[0].name = "Act 2, \"Fire\"";
    const auto csv = onyxMarkerCsv(show, fileOf120);
    CHECK(csv.find("R1,\"Act 2, \"\"Fire\"\"\",01:00:00:00,01:01:50:00,00:01:50:00\n") != std::string::npos);
    CHECK(csv.find("M2,Outro,01:01:10:00,,\n") != std::string::npos);  // 80 s is inside now
}

TEST_CASE("an exported list imports back to the same markers") {
    const Show show = openingShow();
    const auto r = importMarkerCsv(onyxMarkerCsv(show, fileOf120), show.steps[0], 120.0, 25);
    CHECK(r.error.empty());
    REQUIRE(r.markers.size() == 1);
    CHECK(r.markers[0].seconds == Catch::Approx(15.0));
    CHECK(r.markers[0].label == "Drop");
    CHECK(r.skipped == 0);
}

TEST_CASE("times in seconds are file positions; regions are skipped; outside the file counts as skipped") {
    Step plain = makeStep(1, Settings{}, Sound{});
    const auto r = importMarkerCsv("#,Name,Start,End,Length\nR1,Song,0:00.000,3:00.000,3:00.000\n"
                                   "M1,Chorus,1:05.500,,\nM2,Bridge,95,,\nM3,Late,9:00.000,,\n",
                                   plain, 120.0, 25);
    CHECK(r.error.empty());
    REQUIRE(r.markers.size() == 2);
    CHECK(r.markers[0].seconds == Catch::Approx(65.5));
    CHECK(r.markers[1].seconds == Catch::Approx(95.0));
    CHECK(r.skipped == 1);
}

TEST_CASE("something that is not a marker list is an error") {
    Step plain = makeStep(1, Settings{}, Sound{});
    CHECK_FALSE(importMarkerCsv("hello world", plain, 120.0, 25).error.empty());
    CHECK_FALSE(importMarkerCsv("#,Name,Start\nM1,Drop,soon,,\n", plain, 120.0, 25).error.empty());
}

TEST_CASE("merging imported markers skips ones already there") {
    AudioFile f{1, "audio/a.flac", 0.0};
    f.markers = {{15.0, "Drop"}};
    const int added = mergeMarkers(f, {{15.004, "Drop"}, {15.0, "Other"}, {30.0, "Bridge"}});
    CHECK(added == 2);
    REQUIRE(f.markers.size() == 3);
    CHECK(f.markers[2].label == "Bridge");
}

TEST_CASE("markers after a region count from the region's start, onto the step's start point") {
    Sound s;
    s.file = 1;
    s.startSeconds = 4.0;
    Step st = makeStep(1, Settings{}, s);  // no timecode start: its region is found by name
    st.name = "Song 2";
    const auto r = importMarkerCsv("#,Name,Start,End,Length\nR1,Song 2,0:01:00.000,0:04:00.000,3:00.000\nM1,Verse,0:01:05.000,,\n"
                                   "R2,Show,01:00:00:00,01:02:00:00,00:02:00:00\nM2,Drop,01:00:02:00,,\n",
                                   st, 120.0, 25);
    CHECK(r.error.empty());
    REQUIRE(r.markers.size() == 1);
    CHECK(r.markers[0].seconds == Catch::Approx(9.0));  // 4 s start + 5 s into its region
    CHECK(r.skipped == 1);                               // the other region's marker
}

TEST_CASE("from a whole-show list only the step's own region is imported") {
    const std::string csv = "#,Name,Start,End,Length\n"
                            "R1,Opening,01:00:00:00,01:01:00:00,00:01:00:00\nM1,Drop,01:00:05:00,,\n"
                            "R2,Finale,02:00:00:00,02:01:00:00,00:01:00:00\nM2,Bang,02:00:07:00,,\n";
    Show show = openingShow();  // step "Opening", timecode 01:00:00:00, start 10 s
    auto r = importMarkerCsv(csv, show.steps[0], 120.0, 25);
    REQUIRE(r.markers.size() == 1);
    CHECK(r.markers[0].label == "Drop");
    CHECK(r.skipped == 1);
    // Without a timecode start, the region is found by the step's name.
    show.steps[0].sound->timecodeStart.reset();
    show.steps[0].name = "Finale";
    r = importMarkerCsv(csv, show.steps[0], 120.0, 25);
    REQUIRE(r.markers.size() == 1);
    CHECK(r.markers[0].label == "Bang");
    CHECK(r.markers[0].seconds == Catch::Approx(17.0));
}
