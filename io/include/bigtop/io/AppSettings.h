/// @file AppSettings.h
/// @brief Per-user app settings (not part of any show): the last opened show,
///        the audio device choice, the Art-Net adapter and the step list's Details choice, kept in one XML file.
#pragma once

#include <memory>
#include <optional>

#include <juce_core/juce_core.h>

#include "bigtop/io/MidiTriggers.h"

namespace bigtop::io {

/// @brief Reads and writes the settings file. Every call re-reads the file,
///        so there is no cached state to go stale; call from one thread.
class AppSettings {
public:
    /// @param settingsFile XML file; created (with its folder) on first write.
    explicit AppSettings(juce::File settingsFile);

    /// @brief The show folder opened last.
    /// @return nullopt when unset or the folder no longer exists.
    std::optional<juce::File> lastShow() const;
    /// @brief The stored last-show path, whether or not the folder is still there.
    /// @return The full path; empty when none was stored.
    juce::String lastShowPath() const;

    /// @brief Remembers the show folder.
    /// @param dir The show folder just opened.
    void setLastShow(const juce::File& dir);

    /// @brief The saved audio device state (from AudioDeviceManager::createStateXml()).
    /// @return A copy, or null when none is saved.
    std::unique_ptr<juce::XmlElement> audioDeviceState() const;

    /// @brief Remembers the audio device state; replaces any earlier one.
    /// @param state The device state to keep.
    void setAudioDeviceState(const juce::XmlElement& state);

    /// @brief The network adapter Art-Net is sent from (machine-specific, so
    ///        kept here and not in the show).
    /// @return The adapter's IPv4 address, or "" for Default (system choice).
    juce::String artNetAdapter() const;

    /// @brief Remembers the Art-Net adapter; leaves the other settings alone.
    /// @param address Adapter IPv4 address, or "" for Default.
    void setArtNetAdapter(const juce::String& address);

    /// @brief Whether the step list shows its Details lines (a viewing
    ///        preference of this laptop, not part of the show).
    /// @return True when on; false when off or never set.
    bool stepDetails() const;

    /// @brief Remembers the Details choice; leaves the other settings alone.
    /// @param on True to show the Details lines.
    void setStepDetails(bool on);

    /// @brief The ffmpeg imports use for the formats only ffmpeg reads (a tool installed
    ///        on this computer, so kept here and not in the show).
    /// @return The path to the ffmpeg executable, or "" to search PATH.
    juce::String ffmpegPath() const;

    /// @brief Remembers the ffmpeg path; leaves the other settings alone.
    /// @param path The ffmpeg executable, or "" to search PATH.
    void setFfmpegPath(const juce::String& path);

    /// @brief The language picked in Settings ("de" or "en").
    /// @return The pick, or "" while none was made (the app then follows the system).
    juce::String language() const;

    /// @brief Remembers the language pick; leaves the other settings alone.
    /// @param code "de", "en", or "" to follow the system again.
    void setLanguage(const juce::String& code);

    /// @brief The side panel's width (editors, show settings, pads), dragged at its border.
    /// @return Pixels, or 0 for the default.
    int sidePanelWidth() const;

    /// @brief Remembers the side panel's width; leaves the other settings alone.
    /// @param px Pixels, or 0 for the default.
    void setSidePanelWidth(int px);

    /// @brief Whether new audio files get their beats found by the helper (a choice of this computer).
    /// @return True when on, also when never set.
    bool beatDetection() const;

    /// @brief Remembers the beat detection choice; leaves the other settings alone.
    /// @param on True to find beats in new audio files.
    void setBeatDetection(bool on);

    /// @brief The learned MIDI triggers (they belong to this computer's controllers, not to a show).
    /// @return The map; empty when none was learned.
    MidiMap midiMap() const;

    /// @brief Stores the MIDI triggers; leaves the other settings, the audio device too, alone.
    /// @param map The map.
    void setMidiMap(const MidiMap& map);

private:
    juce::File file_;
    std::unique_ptr<juce::XmlElement> load() const;
    void store(const juce::XmlElement& root) const;
};

}  // namespace bigtop::io
