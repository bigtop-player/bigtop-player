// MidiTriggersTests.cpp: which MIDI messages count as a press, the learned map, and its
// storage. Messages are built in the test; no MIDI device is opened.
#include <catch2/catch_test_macros.hpp>

#include <juce_audio_basics/juce_audio_basics.h>

#include "bigtop/io/MidiTriggers.h"

using namespace bigtop::io;

namespace {
const juce::String kWing = "Wing";  // an invented device name
MidiBinding note(int ch, int n, int order = 0) { return {kWing, order, MidiBinding::Kind::Note, ch, n}; }
}  // namespace

TEST_CASE("a note-on with velocity is a press") {
    const auto b = pressOf(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), kWing, 0);
    REQUIRE(b);
    CHECK(*b == note(1, 60));
}

TEST_CASE("a note-on with velocity 0 is a release, not a press") {
    CHECK_FALSE(pressOf(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(0)), kWing, 0));
    CHECK_FALSE(pressOf(juce::MidiMessage::noteOff(1, 60), kWing, 0));
}

TEST_CASE("a CC above 63 is a press, 63 and below is not") {
    const auto b = pressOf(juce::MidiMessage::controllerEvent(2, 64, 64), kWing, 0);
    REQUIRE(b);
    CHECK(*b == MidiBinding{kWing, 0, MidiBinding::Kind::Cc, 2, 64});
    CHECK_FALSE(pressOf(juce::MidiMessage::controllerEvent(2, 64, 63), kWing, 0));
}

TEST_CASE("a program change is a press; clock and pitch bend are not") {
    const auto b = pressOf(juce::MidiMessage::programChange(16, 5), kWing, 1);
    REQUIRE(b);
    CHECK(*b == MidiBinding{kWing, 1, MidiBinding::Kind::Program, 16, 5});
    CHECK_FALSE(pressOf(juce::MidiMessage::midiClock(), kWing, 0));
    CHECK_FALSE(pressOf(juce::MidiMessage::pitchWheel(1, 9000), kWing, 0));
}

TEST_CASE("a learned binding finds its control; device, channel and number must all match") {
    MidiMap map;
    CHECK_FALSE(map.learn({MidiControl::Go}, note(1, 60)));
    REQUIRE(map.find(note(1, 60)));
    CHECK(map.find(note(1, 60)) == std::optional<MidiTarget>(MidiTarget{MidiControl::Go}));
    CHECK_FALSE(map.find(note(2, 60)));
    CHECK_FALSE(map.find(note(1, 61)));
    CHECK_FALSE(map.find(note(1, 60, 1)));  // the second "Wing" input
    CHECK_FALSE(map.find({"Other", 0, MidiBinding::Kind::Note, 1, 60}));
}

TEST_CASE("learning a binding that is in use moves it and names the control that lost it") {
    MidiMap map;
    map.learn({MidiControl::Go}, note(1, 60));
    const auto lost = map.learn({MidiControl::FadeOut}, note(1, 60));
    REQUIRE(lost);
    CHECK(*lost == MidiTarget{MidiControl::Go});
    CHECK(map.find(note(1, 60)) == std::optional<MidiTarget>(MidiTarget{MidiControl::FadeOut}));
    CHECK_FALSE(map.bindingOf({MidiControl::Go}));
}

TEST_CASE("learning again replaces a control's binding; clear removes it") {
    MidiMap map;
    map.learn({MidiControl::Pad, 3}, note(1, 60));
    map.learn({MidiControl::Pad, 3}, note(1, 62));
    CHECK_FALSE(map.find(note(1, 60)));
    CHECK(map.find(note(1, 62)) == std::optional<MidiTarget>(MidiTarget{MidiControl::Pad, 3}));
    map.clear({MidiControl::Pad, 3});
    CHECK_FALSE(map.find(note(1, 62)));
}

TEST_CASE("the map survives XML") {
    MidiMap map;
    map.learn({MidiControl::Go}, note(1, 60));
    map.learn({MidiControl::Pause}, {kWing, 1, MidiBinding::Kind::Cc, 3, 20});
    map.learn({MidiControl::Pad, 7}, {"Pad controller", 0, MidiBinding::Kind::Program, 10, 4});
    const auto xml = map.toXml();
    const auto back = MidiMap::fromXml(xml.get());
    CHECK(back.find(note(1, 60)) == std::optional<MidiTarget>(MidiTarget{MidiControl::Go}));
    CHECK(back.find({kWing, 1, MidiBinding::Kind::Cc, 3, 20}) == std::optional<MidiTarget>(MidiTarget{MidiControl::Pause}));
    CHECK(back.find({"Pad controller", 0, MidiBinding::Kind::Program, 10, 4}) == std::optional<MidiTarget>(MidiTarget{MidiControl::Pad, 7}));
    CHECK(MidiMap::fromXml(nullptr).find(note(1, 60)) == std::nullopt);
}

TEST_CASE("inputs with the same name are told apart by their order") {
    CHECK(deviceOrders({"Wing", "Launchpad", "Wing"}) == std::vector<int>{0, 0, 1});
}

TEST_CASE("a binding reads as device, kind, number and channel") {
    CHECK(describe(note(1, 60)) == "Wing: note 60 ch 1");
    CHECK(describe({kWing, 1, MidiBinding::Kind::Cc, 3, 20}) == "Wing (2): CC 20 ch 3");
    CHECK(describe({kWing, 0, MidiBinding::Kind::Program, 10, 4}) == "Wing: program 4 ch 10");
}
