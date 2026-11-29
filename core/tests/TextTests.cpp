// TextTests.cpp: core's message texts: placeholders filled in one pass, and the app's
// translator (installed once at start) applied to the template before filling.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "bigtop/Text.h"

using namespace bigtop;

namespace {
std::string toGerman(const char* english) {
    const std::string e = english;
    if (e == "Cannot read %1: install ffmpeg to import this format") return "%1 nicht lesbar: ffmpeg installieren";
    return e;
}
}  // namespace

TEST_CASE("msg fills placeholders once, so a value holding %2 stays as it is") {
    CHECK(msg("Cannot read %1") == "Cannot read %1");
    CHECK(msg("%1 fades out %2", {"Atmo", "in 3.0 s"}) == "Atmo fades out in 3.0 s");
    CHECK(msg("Cannot read %1 or %2", {"a%20b.m4a", "c"}) == "Cannot read a%20b.m4a or c");
}

TEST_CASE("with a translator installed, msg translates the template and then fills it") {
    setTranslator(toGerman);
    const auto text = msg("Cannot read %1: install ffmpeg to import this format", {"song.m4a"});
    const auto untouched = msg("loop");
    setTranslator(nullptr);
    CHECK(text == "song.m4a nicht lesbar: ffmpeg installieren");
    CHECK(untouched == "loop");
    CHECK(msg("Cannot read %1: install ffmpeg to import this format", {"x"}) == "Cannot read x: install ffmpeg to import this format");
}
