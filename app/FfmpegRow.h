/// @file FfmpegRow.h
/// @brief The Settings row that sets which ffmpeg imports use.
#pragma once

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ShowSession.h"

namespace bigtop::app {

/// @brief "ffmpeg" label, a path field, Browse… and a hint; the path goes to the app settings.
///
/// Return or leaving the field stores what it holds (trimmed); blank means "search PATH".
class FfmpegRow : public juce::Component {
public:
    /// @brief Shows the stored path.
    /// @param session Where the path is read from and stored; must outlive the row.
    explicit FfmpegRow(ShowSession& session);

    /// @brief The path field, for tests.
    /// @return The text editor holding the path.
    juce::TextEditor& field() { return field_; }

    /// @brief Height the row needs.
    static constexpr int kHeight = 64;

    /// @brief Lays out label, field, Browse and hint.
    void resized() override;

private:
    void store();

    ShowSession& session_;
    juce::Label label_;
    juce::TextEditor field_;
    juce::TextButton browse_;
    juce::Label hint_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

}  // namespace bigtop::app
