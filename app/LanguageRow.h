/// @file LanguageRow.h
/// @brief The Settings row that picks the app's language (applied at the next start).
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "bigtop/io/AppSettings.h"

namespace bigtop::app {

/// @brief "Language" with System / Deutsch / English, and a note that it applies at the next start.
///
/// System stores nothing, so the app keeps following the system language; a pick is stored and
/// wins from then on.
class LanguageRow : public juce::Component {
public:
    static constexpr int kSystem = 1;   ///< @brief Item id: follow the system.
    static constexpr int kGerman = 2;   ///< @brief Item id: Deutsch.
    static constexpr int kEnglish = 3;  ///< @brief Item id: English.
    static constexpr int kHeight = 64;  ///< @brief Height the row needs.

    /// @brief Shows the stored pick.
    /// @param settings Where the pick is read and stored; must outlive the row.
    explicit LanguageRow(io::AppSettings& settings);

    /// @brief The choice box, for tests.
    /// @return The combo box.
    juce::ComboBox& box() { return box_; }

    /// @brief Lays out label, box and note.
    void resized() override;

private:
    io::AppSettings& settings_;
    juce::Label label_, note_;
    juce::ComboBox box_;
};

}  // namespace bigtop::app
