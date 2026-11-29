/// @file MidiPanel.h
/// @brief The MIDI section of Settings: one row per control with its learned press, Learn and Clear.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ShowSession.h"

namespace bigtop::app {

/// @brief Rows for GO, Fade out, Pause and every pad: the learned press ("Wing: note 60 ch 1"),
///        Learn (takes the next press) and Clear.
///
/// While a row learns, presses go to it instead of firing controls; closing the panel stops
/// learning. A press another control had is moved, and a notice names that control.
/// @note Message thread.
class MidiPanel : public juce::Component {
public:
    /// @brief Builds the rows for the open show's pads (8 when no show is open).
    /// @param session Where bindings are read and stored; must outlive the panel.
    explicit MidiPanel(ShowSession& session);
    /// @brief Stops a Learn still waiting.
    ~MidiPanel() override;

    /// @brief Starts learning for a control (the row's Learn button).
    /// @param target The control.
    void learn(const io::MidiTarget& target);
    /// @brief Clears a control's press (the row's Clear button).
    /// @param target The control.
    void clear(const io::MidiTarget& target);
    /// @brief The control waiting for a press.
    /// @return It, or nullopt.
    std::optional<io::MidiTarget> learning() const { return learning_; }
    /// @brief A control's learned press as shown.
    /// @param target The control.
    /// @return describe() of its binding, or "" when it has none.
    juce::String bindingText(const io::MidiTarget& target) const;
    /// @brief Height for all rows.
    /// @return Pixels.
    int preferredHeight() const;

    /// @brief Lays out the rows.
    void resized() override;

private:
    struct Row {
        io::MidiTarget target;
        juce::Label name, binding;
        juce::TextButton learn, clear;
    };
    void refresh();
    void stopLearning();

    ShowSession& session_;
    juce::Label title_;
    std::vector<std::unique_ptr<Row>> rows_;
    std::optional<io::MidiTarget> learning_;
};

}  // namespace bigtop::app
