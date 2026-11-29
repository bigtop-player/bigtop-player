// LanguageTests.cpp: the language file and the texts the code marks agree, and
// placeholder texts keep their values.
#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <regex>
#include <set>
#include <string>

#include <juce_core/juce_core.h>

#include "Language.h"
#include "bigtop/Text.h"

namespace {
// \xNN escapes as the bytes they spell, as tools/update-language.py writes them.
std::string decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] == 'x' && std::isxdigit(static_cast<unsigned char>(s[i + 2])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 3]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 2, 2), nullptr, 16));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

// The texts marked in the .cpp and .h files under a folder: tr("...") and NEEDS_TRANS("...") in
// the app, msg("...") in core and io.
std::set<std::string> marked(const juce::File& dir, bool recursive, const std::regex& mark) {
    std::set<std::string> out;
    for (const auto& f : dir.findChildFiles(juce::File::findFiles, recursive, "*.cpp;*.h")) {
        const auto text = f.loadFileAsString().toStdString();
        for (std::sregex_iterator it(text.begin(), text.end(), mark), end; it != end; ++it) out.insert(decode((*it)[1].str()));
    }
    return out;
}

std::set<std::string> engineKeys() {
    const std::regex msgMark(R"re(\bmsg\("((?:[^"\\]|\\.)*)")re");
    const auto root = juce::File(BIGTOP_APP_SOURCES).getParentDirectory();
    std::set<std::string> out;
    for (const char* d : {"core/src", "core/include", "io/src", "io/include"}) {
        const auto found = marked(root.getChildFile(d), true, msgMark);
        out.insert(found.begin(), found.end());
    }
    return out;
}

std::set<std::string> keysInCode() {
    auto out = marked(juce::File(BIGTOP_APP_SOURCES), false, std::regex(R"re(\b(?:tr|NEEDS_TRANS)\("((?:[^"\\]|\\.)*)"\))re"));
    const auto engine = engineKeys();
    out.insert(engine.begin(), engine.end());
    return out;
}

std::set<std::string> keysInFile(const char* file = "lang/en.txt") {
    const std::regex entry(R"re(^"((?:[^"\\]|\\.)*)" = ")re");
    std::set<std::string> out;
    juce::StringArray lines;
    juce::File(BIGTOP_APP_SOURCES).getChildFile(file).readLines(lines);
    for (const auto& l : lines) {
        const auto s = l.toStdString();
        std::smatch m;
        if (std::regex_search(s, m, entry)) out.insert(m[1].str());
    }
    return out;
}
}  // namespace

TEST_CASE("Every marked text is in the language file and every entry is used") {
    const auto code = keysInCode(), file = keysInFile();
    REQUIRE(code.size() > 100);  // the scan found the app's texts at all
    REQUIRE(engineKeys().size() > 40);  // and the engine's and importer's
    for (const auto& k : code) {
        INFO("missing in app/lang/en.txt (run tools/update-language.py): " << k);
        CHECK(file.count(k) == 1);
    }
    for (const auto& k : file) {
        INFO("unused in app/lang/en.txt (run tools/update-language.py): " << k);
        CHECK(code.count(k) == 1);
    }
}

TEST_CASE("A placeholder text keeps its values, and a text with a dash reads back whole") {
    bigtop::app::loadLanguage("en");
    using bigtop::app::tr;
    CHECK(tr("Importing %1 of %2").replace("%1", "3").replace("%2", "10") == "Importing 3 of 10");
    CHECK(tr("Paused \xe2\x80\x93 press Resume") == juce::String::fromUTF8("Paused \xe2\x80\x93 press Resume"));
    CHECK(tr("A text the file lacks") == "A text the file lacks");
}

TEST_CASE("fill puts every value in one pass, so a value with %2 in it stays as it is") {
    using bigtop::app::fill;
    CHECK(fill("'%1' was not found at %2", {"Intro%20Mix.flac", "C:/Shows"}) == "'Intro%20Mix.flac' was not found at C:/Shows");
    CHECK(fill("%2 before %1", {"a", "b"}) == "b before a");
    CHECK(fill("100% sure, %3 missing", {"x"}) == "100% sure, %3 missing");
}

TEST_CASE("engine and importer texts go through the language file once it is loaded") {
    bigtop::app::loadLanguage("en");
    // A stand-in language with one entry, as a second language file would give.
    juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings("\"loop\" = \"Schleife\"\n\"wait %1\" = \"warten %1\"", false));
    const auto loop = bigtop::msg("loop");
    const auto wait = bigtop::msg("wait %1", {"2.0 s"});
    bigtop::app::loadLanguage("en");  // back to the built-in English for the other tests
    CHECK(loop == "Schleife");
    CHECK(wait == "warten 2.0 s");
}

TEST_CASE("the first start follows the system language; a saved pick wins; anything else is English") {
    using bigtop::app::chooseLanguage;
    CHECK(chooseLanguage("", "de-DE") == "de");
    CHECK(chooseLanguage("", "de") == "de");
    CHECK(chooseLanguage("", "fr-FR") == "en");
    CHECK(chooseLanguage("", "") == "en");
    CHECK(chooseLanguage("en", "de-DE") == "en");
    CHECK(chooseLanguage("de", "en-US") == "de");
    CHECK(chooseLanguage("xx", "de-AT") == "de");  // an unknown saved value counts as never picked
}

TEST_CASE("the German file has every text of the English one, translated, and nothing else") {
    const auto en = keysInFile("lang/en.txt"), de = keysInFile("lang/de.txt");
    for (const auto& k : en) {
        INFO("missing or untranslated in app/lang/de.txt (run tools/update-language.py, then translate): " << k);
        CHECK(de.count(k) == 1);
    }
    for (const auto& k : de) {
        INFO("unused in app/lang/de.txt: " << k);
        CHECK(en.count(k) == 1);
    }
}

TEST_CASE("loading German makes app and engine texts German; English comes back") {
    bigtop::app::loadLanguage("de");
    const auto quit = bigtop::app::tr("Quit");
    const auto loop = bigtop::msg("loop");
    bigtop::app::loadLanguage("en");
    CHECK(quit == juce::String::fromUTF8("Beenden"));
    CHECK(loop == "Schleife");
    CHECK(bigtop::app::tr("Quit") == "Quit");
}
