/// @file SettingsTabs.h
/// @brief The Settings window's content: Audio, MIDI and General tabs.
#pragma once

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ShowSession.h"

namespace bigtop::app {

class MidiPanel;

/// @brief Audio (the device selector), MIDI (MidiPanel) and General (language, ffmpeg, logs, About).
/// @note Message thread.
class SettingsTabs : public juce::TabbedComponent {
public:
    /// @brief Builds the tabs.
    /// @param session For the MIDI and General tabs; must outlive the tabs.
    /// @param audio The Audio tab's content (the device selector; tests pass a stand-in).
    SettingsTabs(ShowSession& session, std::unique_ptr<juce::Component> audio);
    /// @brief Frees the tabs.
    ~SettingsTabs() override;

    /// @brief The MIDI tab's panel, for tests.
    /// @return The panel.
    MidiPanel* midiPanel() const { return midi_; }

private:
    MidiPanel* midi_ = nullptr;
};

}  // namespace bigtop::app
