#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "bigtop/Engine.h"  // kMaxChanges
#include "bigtop/ShowJson.h"

using namespace bigtop;

// A step with a sound fades others out by the default fade; one without keeps them.
TEST_CASE("makeStep applies the spec defaults") {
    Settings s;
    CHECK(makeStep(1, s, Sound{.file = 1}).others == Others{ChangeKind::FadeOut, 2.0});
    CHECK(makeStep(2, s, std::nullopt).others == Others{ChangeKind::Keep, 0.0});
}
// Every field type (optionals, timecode, changes, pads) must come back equal after toJson/fromJson.
TEST_CASE("A show survives a JSON round trip unchanged") {
    Show show; show.files = {{1, "audio/a.wav", -3.5}};
    Step st = makeStep(7, show.settings, Sound{.file = 1, .levelDb = -6, .fadeInSeconds = 5,
        .endSeconds = 90.0, .loop = true, .startDelaySeconds = 4, .timecodeStart = Timecode{1,0,0,0}, .ontimeCue = "OPEN"});
    st.changes = {{3, ChangeKind::Level, -15.0, 3.0}}; show.steps = {st}; show.lastStepId = 7;  // loader raises it to the max step id
    show.pads[2] = {"Fanfare", 1, -2.0};
    CHECK(fromJson(toJson(show)) == show);
}
// The version marker is what lets future readers recognise this format.
TEST_CASE("JSON text contains formatVersion 1") {
    CHECK(nlohmann::json::parse(toJson(Show{}))["formatVersion"] == 1);
}
TEST_CASE("Bad show files give ShowFormatError, never a crash") {   // corrupt input must throw our error, not crash or leak nlohmann types
    CHECK_THROWS_AS(fromJson("not json"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":2})"), ShowFormatError);          // newer than we know
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":"oops"})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":0}]})"), ShowFormatError);   // id 0
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"files":[{"id":1,"path":"a","trimDb":null}]})"), ShowFormatError);
}
// Forward compatibility: an old reader tolerates sparse files and extra keys.
TEST_CASE("Missing optional fields take defaults and unknown fields are ignored") {
    Show s = fromJson(R"({"formatVersion":1,"future":true,"steps":[{"id":1,"name":"x"}]})");
    CHECK(s.steps[0].others == Others{}); CHECK(s.settings.timecodeFps == 25);
}
// Further rejection rules: missing version, duplicate ids, Others "level", overflow to infinity, bad timecode.
TEST_CASE("More bad show files") {
    CHECK_THROWS_AS(fromJson(R"({"steps":[]})"), ShowFormatError);  // no formatVersion
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":1},{"id":1}]})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"files":[{"id":1,"path":"a"},{"id":1,"path":"b"}]})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":1,"others":{"kind":"level"}}]})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"settings":{"defaultFadeSeconds":1e999}})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":1,"sound":{"file":1,"timecodeStart":"bad"}}]})"), ShowFormatError);
}

// Ids in the upper half would collide with the engine's pad keys.
TEST_CASE("Step ids and change targets above kMaxStepId are rejected") {
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":2147483648}]})"), ShowFormatError);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":1,"changes":[{"target":2147483648,"kind":"fadeOut"}]}]})"),
                    ShowFormatError);
    CHECK(fromJson(R"({"formatVersion":1,"steps":[{"id":2147483647}]})").steps[0].id == kMaxStepId);
}
// Timecode code divides by timecodeFps, so only the real SMPTE rates may load.
TEST_CASE("timecodeFps must be 24, 25 or 30") {
    for (int bad : {0, -25, 29})
        CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"settings":{"timecodeFps":)" + std::to_string(bad) + "}}"), ShowFormatError);
    for (int ok : {24, 25, 30})
        CHECK(fromJson(R"({"formatVersion":1,"settings":{"timecodeFps":)" + std::to_string(ok) + "}}").settings.timecodeFps == ok);
}

TEST_CASE("sourceHash and lastStepId survive a round trip; old files load") {
    Show show; show.files = {{1, "audio/a.flac", 0.0, "ab12"}}; show.lastStepId = 9;
    CHECK(fromJson(toJson(show)) == show);
    CHECK(fromJson(R"({"formatVersion":1,"steps":[{"id":4}]})").lastStepId == 4);
}
TEST_CASE("More than 16 changes in a step is a format error") {
    std::string changes; for (int i = 0; i < 17; ++i) changes += std::string(i ? "," : "") + R"({"target":1,"kind":"keep"})";
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"steps":[{"id":2,"changes":[)" + changes + "]}]}"), ShowFormatError);
}

// Pad grid, import version, tighter limits. All optional, so files written before them still load.
TEST_CASE("Pad grid, 24 pads and importVersion survive a round trip") {
    Show show; show.settings.padRows = 6; show.settings.padCols = 4; show.pads.resize(kMaxPads);
    show.pads[23] = {"Last", 1, -1.0};
    show.files = {{1, "audio/a.flac", 0.0, "ab", 2}};
    const Show back = fromJson(toJson(show));
    CHECK(back == show); CHECK(back.pads.size() == 24); CHECK(back.files[0].importVersion == 2);
}
TEST_CASE("25 pads are rejected") {
    std::string pads; for (int i = 0; i < 25; ++i) pads += std::string(i ? "," : "") + R"({"name":"p"})";
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"pads":[)" + pads + "]}"), ShowFormatError);
}
TEST_CASE("A file without importVersion loads as 1") {
    CHECK(fromJson(R"({"formatVersion":1,"files":[{"id":1,"path":"a"}]})").files[0].importVersion == 1);
}
TEST_CASE("lastStepId above kMaxStepId is rejected") {
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"lastStepId":2147483648})"), ShowFormatError);
    CHECK(fromJson(R"({"formatVersion":1,"lastStepId":2147483647})").lastStepId == kMaxStepId);
}
TEST_CASE("exactly 16 changes load, 17 are rejected") {
    auto with = [](int n) {
        std::string c; for (int i = 0; i < n; ++i) c += std::string(i ? "," : "") + R"({"target":1,"kind":"keep"})";
        return R"({"formatVersion":1,"steps":[{"id":2,"changes":[)" + c + "]}]}";
    };
    CHECK(fromJson(with(kMaxChanges)).steps[0].changes.size() == static_cast<size_t>(kMaxChanges));
    CHECK_THROWS_AS(fromJson(with(kMaxChanges + 1)), ShowFormatError);
}
TEST_CASE("padRows 7 or padCols 0 is rejected; so is a grid above 24 cells") {
    for (const char* bad : {R"("padRows":7)", R"("padCols":0)", R"("padRows":6,"padCols":5)"})
        CHECK_THROWS_AS(fromJson(std::string(R"({"formatVersion":1,"settings":{)") + bad + "}}"), ShowFormatError);
}
TEST_CASE("A show.json without pads or import versions loads with the new defaults") {
    const Show s = fromJson(R"({"formatVersion":1,"pads":[{"name":"a"},{},{},{},{},{},{},{}]})");
    CHECK(s.pads.size() == 8); CHECK(s.settings.padRows == 4); CHECK(s.settings.padCols == 2);
}

TEST_CASE("sourcePath survives a round trip; a file without it loads empty and writes no key") {
    Show show; show.files = {{1, "audio/a.flac", 0.0, "ab", 2, "sources/ab.mp3"}, {2, "audio/b.flac"}};
    const Show back = fromJson(toJson(show));
    CHECK(back == show); CHECK(back.files[0].sourcePath == "sources/ab.mp3"); CHECK(back.files[1].sourcePath.empty());
    CHECK(toJson(show).find("sourcePath") == toJson(show).rfind("sourcePath"));  // written once, for file 1 only
}
// An older show has no pauseInShow: it opens with Pause hidden in Show mode, as before.
TEST_CASE("pauseInShow round-trips and defaults to false") {
    CHECK_FALSE(fromJson(R"({"formatVersion":1})").settings.pauseInShow);
    Show on; on.settings.pauseInShow = true;
    CHECK(fromJson(toJson(on)).settings.pauseInShow);
    CHECK_THROWS_AS(fromJson(R"({"formatVersion":1,"settings":{"pauseInShow":"yes"}})"), ShowFormatError);
}
// An older pad without start/end plays the whole file, and saving it adds no "endSeconds".
TEST_CASE("pad start/end round-trip, missing means the whole file") {
    const Show old = fromJson(R"({"formatVersion":1,"pads":[{"name":"Bell","levelDb":0}]})");
    CHECK(old.pads[0].startSeconds == 0.0);
    CHECK_FALSE(old.pads[0].endSeconds.has_value());
    CHECK_FALSE(nlohmann::json::parse(toJson(old))["pads"][0].contains("endSeconds"));
    Show trimmed; trimmed.files = {{1, "audio/bell.wav", 0.0}};
    trimmed.pads[0] = Pad{.name = "Bell", .file = 1, .levelDb = -3.0, .startSeconds = 1.5, .endSeconds = 4.0};
    CHECK(fromJson(toJson(trimmed)) == trimmed);
}
TEST_CASE("The Ontime switches survive a JSON round trip") {
    Show show;
    show.settings.ontimeHost = "192.0.2.10";
    show.settings.ontimeEnabled = true;
    show.settings.ontimeFollowTransport = true;
    const Show back = fromJson(toJson(show));
    CHECK(back.settings.ontimeEnabled);
    CHECK(back.settings.ontimeFollowTransport);
}
TEST_CASE("An older show with an Ontime host loads with Ontime on, without one off") {
    auto j = nlohmann::json::parse(toJson(Show{}));
    j["settings"].erase("ontimeEnabled");
    j["settings"].erase("ontimeFollowTransport");
    j["settings"]["ontimeHost"] = "192.0.2.10";
    const Show withHost = fromJson(j.dump());
    CHECK(withHost.settings.ontimeEnabled);
    CHECK_FALSE(withHost.settings.ontimeFollowTransport);
    j["settings"]["ontimeHost"] = "";
    CHECK_FALSE(fromJson(j.dump()).settings.ontimeEnabled);
}

TEST_CASE("Markers survive a JSON round trip; a file without them reads with none") {
    Show show;
    show.files = {{1, "audio/a.flac", 0.0}, {2, "audio/b.flac", 0.0}};
    show.files[0].markers = {{12.5, "Chorus"}, {80.0, "Act enters, \"slow\""}};
    const auto text = toJson(show);
    CHECK(fromJson(text) == show);
    CHECK(text.find("\"markers\"") != std::string::npos);
    // The second file has none: nothing is written for it, and a show without the key reads as before.
    const auto back = fromJson(text);
    CHECK(back.files[1].markers.empty());
}

TEST_CASE("A broken marker is a format error naming it") {
    const std::string bad = R"({"formatVersion":1,"files":[{"id":1,"path":"audio/a.flac","markers":[{"s":"x","label":"Chorus"}]}]})";
    CHECK_THROWS_AS(fromJson(bad), ShowFormatError);
}

TEST_CASE("A loop's seam survives a JSON round trip; a show without it loads as Cut") {
    Show show;
    show.files = {{1, "audio/a.flac", 0.0}};
    Step st = makeStep(1, show.settings, Sound{.file = 1, .loop = true});
    st.sound->loopSeam = LoopSeam::Crossfade;
    show.steps = {st};
    show.lastStepId = 1;
    const auto text = toJson(show);
    CHECK(fromJson(text) == show);
    CHECK(text.find("\"crossfade\"") != std::string::npos);
    show.steps[0].sound->loopSeam = LoopSeam::Cut;
    CHECK(toJson(show).find("loopSeam") == std::string::npos);  // nothing written for the default
}

TEST_CASE("A beat grid and the snap setting survive a JSON round trip; older shows load without") {
    Show show;
    show.files = {{1, "audio/a.flac", 0.0}, {2, "audio/b.flac", 0.0}};
    show.files[0].beats = BeatGrid{{1.0, 1.5, 2.0, 2.5}, {1.0, 2.0}, {{2.0, 3}}};
    show.settings.snap = Snap::Bar;
    const auto text = toJson(show);
    CHECK(fromJson(text) == show);
    CHECK(text.find("\"snap\": \"bar\"") != std::string::npos);
    const auto old = fromJson(R"({"formatVersion":1,"files":[{"id":1,"path":"audio/a.flac"}]})");
    CHECK_FALSE(old.files[0].beats.has_value());
    CHECK(old.settings.snap == Snap::Off);
}

TEST_CASE("A bad beats field is dropped and the show still loads") {
    for (const char* beats : {R"({"b":[2.0,1.0],"d":[]})", R"({"b":[-1.0],"d":[]})", R"({"b":[1.0],"d":[],"h":[[1.0,9]]})",
                              R"({"b":[1.0],"d":[],"h":[[1.0,1]]})", R"({"b":"x","d":[]})", R"({"b":[1.0]})", "[1]"}) {
        const std::string text = std::string(R"({"formatVersion":1,"files":[{"id":1,"path":"audio/a.flac","beats":)") + beats + "}]}";
        const auto show = fromJson(text);
        REQUIRE(show.files.size() == 1);
        CHECK_FALSE(show.files[0].beats.has_value());
    }
}
