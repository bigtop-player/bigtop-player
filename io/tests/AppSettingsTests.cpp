// AppSettingsTests.cpp: remembered last show and audio device state.
#include <catch2/catch_test_macros.hpp>

#include "bigtop/io/AppSettings.h"
#include "bigtop/io/MidiTriggers.h"

using bigtop::io::AppSettings;

TEST_CASE("AppSettings remembers last show and forgets a vanished folder") {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()));
    const auto show = root.getChildFile("myshow");
    show.createDirectory();
    const auto file = root.getChildFile("sub").getChildFile("settings.xml");  // parent created on write

    AppSettings s(file);
    CHECK_FALSE(s.lastShow().has_value());
    CHECK(s.audioDeviceState() == nullptr);

    s.setLastShow(show);
    juce::XmlElement dev("DEVICESETUP");
    dev.setAttribute("deviceType", "ASIO");
    s.setAudioDeviceState(dev);

    AppSettings again(file);  // a new instance reads it back from disk
    REQUIRE(again.lastShow().has_value());
    CHECK(*again.lastShow() == show);
    const auto state = again.audioDeviceState();
    REQUIRE(state != nullptr);
    CHECK(state->getStringAttribute("deviceType") == "ASIO");
    CHECK(again.lastShow().has_value());  // device write did not drop it

    show.deleteRecursively();
    CHECK_FALSE(again.lastShow().has_value());
    root.deleteRecursively();
}

TEST_CASE("AppSettings round-trips the Art-Net adapter without disturbing the device state") {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".xml");
    AppSettings s(file);
    CHECK(s.artNetAdapter() == "");  // unset = Default
    juce::XmlElement dev("DEVICESETUP");
    s.setAudioDeviceState(dev);
    s.setArtNetAdapter("192.168.1.20");
    AppSettings again(file);
    CHECK(again.artNetAdapter() == "192.168.1.20");
    CHECK(again.audioDeviceState() != nullptr);  // adapter write did not drop it
    again.setAudioDeviceState(dev);
    CHECK(again.artNetAdapter() == "192.168.1.20");  // nor the other way round
    again.setArtNetAdapter("");
    CHECK(again.artNetAdapter() == "");
    file.deleteFile();
}

TEST_CASE("AppSettings remembers the step list's Details choice, off by default") {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".xml");
    AppSettings s(file);
    CHECK_FALSE(s.stepDetails());
    s.setArtNetAdapter("192.0.2.15");
    s.setStepDetails(true);
    AppSettings again(file);
    CHECK(again.stepDetails());
    CHECK(again.artNetAdapter() == "192.0.2.15");  // the other settings stay
    again.setStepDetails(false);
    CHECK_FALSE(AppSettings(file).stepDetails());
    file.deleteFile();
}
TEST_CASE("The stored last-show path is kept when the folder is gone") {
    const auto dir = juce::File::createTempFile("bigtop-settings");
    REQUIRE(dir.createDirectory());
    const auto show = dir.getChildFile("Winter gala");
    REQUIRE(show.createDirectory());
    bigtop::io::AppSettings s(dir.getChildFile("settings.xml"));
    s.setLastShow(show);
    REQUIRE(show.deleteRecursively());
    CHECK_FALSE(s.lastShow().has_value());
    CHECK(s.lastShowPath() == show.getFullPathName());
    dir.deleteRecursively();
}

TEST_CASE("The ffmpeg path is stored, empty by default") {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".xml");
    bigtop::io::AppSettings s(file);
    CHECK(s.ffmpegPath().isEmpty());
    s.setFfmpegPath("C:/Tools/ffmpeg/bin/ffmpeg.exe");
    CHECK(bigtop::io::AppSettings(file).ffmpegPath() == "C:/Tools/ffmpeg/bin/ffmpeg.exe");
    file.deleteFile();
}

TEST_CASE("The MIDI map is stored and survives a change of audio device") {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".xml");
    bigtop::io::AppSettings s(file);
    bigtop::io::MidiMap map;
    const bigtop::io::MidiBinding b{"Wing", 0, bigtop::io::MidiBinding::Kind::Note, 1, 60};
    map.learn({bigtop::io::MidiControl::Go}, b);
    s.setMidiMap(map);
    juce::XmlElement device("DEVICESETUP");
    device.setAttribute("audioOutputDeviceName", "Desk USB");
    s.setAudioDeviceState(device);
    bigtop::io::AppSettings again(file);
    CHECK(again.midiMap().find(b) == std::optional<bigtop::io::MidiTarget>(bigtop::io::MidiTarget{bigtop::io::MidiControl::Go}));
    const auto state = again.audioDeviceState();
    REQUIRE(state != nullptr);
    CHECK(state->getStringAttribute("audioOutputDeviceName") == "Desk USB");
    s.setMidiMap(map);  // and the other way round: storing the map keeps the device
    CHECK(bigtop::io::AppSettings(file).audioDeviceState() != nullptr);
    file.deleteFile();
}

TEST_CASE("The language pick is stored, empty while never picked") {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("bigtop_settings_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".xml");
    bigtop::io::AppSettings s(file);
    CHECK(s.language().isEmpty());
    s.setLanguage("de");
    CHECK(bigtop::io::AppSettings(file).language() == "de");
    file.deleteFile();
}

TEST_CASE("Beat detection is on unless it was switched off") {
    const auto file = juce::File::createTempFile("bigtop-settings.xml");
    AppSettings s(file);
    CHECK(s.beatDetection());
    s.setBeatDetection(false);
    CHECK_FALSE(AppSettings(file).beatDetection());
    s.setBeatDetection(true);
    CHECK(AppSettings(file).beatDetection());
    file.deleteFile();
}
