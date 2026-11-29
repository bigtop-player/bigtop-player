/// @file MidiTriggers.h
/// @brief MIDI triggers: which messages are a press, the learned map from messages to
///        controls (GO, Fade out, Pause, pads), and the inputs that deliver them.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>

namespace bigtop::io {

/// @brief What a learned MIDI message triggers.
enum class MidiControl {
    Go,       ///< @brief GO, like Space.
    FadeOut,  ///< @brief Fade out, like Esc.
    Pause,    ///< @brief Pause / Resume, like P.
    Pad,      ///< @brief One pad (MidiTarget::pad).
};

/// @brief A control a binding fires: a control, and for MidiControl::Pad its index.
struct MidiTarget {
    MidiControl control = MidiControl::Go;  ///< @brief The control.
    int pad = -1;                           ///< @brief Pad index for MidiControl::Pad, else -1.
    /// @brief Same control (and pad).
    /// @return True when equal.
    bool operator==(const MidiTarget&) const = default;
};

/// @brief One exact press message from one input.
///
/// Matched exactly: device name and its order among inputs of that name, kind, channel,
/// number. So a fader or a scene recall on a desk fires nothing unless it sends exactly this.
struct MidiBinding {
    /// @brief The kind of message.
    enum class Kind {
        Note,     ///< @brief Note-on with velocity above 0.
        Cc,       ///< @brief Control change with value above 63.
        Program,  ///< @brief Program change.
    };
    juce::String device;     ///< @brief The input's name (stays the same after a USB re-plug).
    int deviceOrder = 0;     ///< @brief Order among inputs with the same name (0 = first).
    Kind kind = Kind::Note;  ///< @brief The kind.
    int channel = 1;         ///< @brief MIDI channel 1-16.
    int number = 0;          ///< @brief Note, controller or program number 0-127.
    /// @brief Same message from the same input.
    /// @return True when equal.
    bool operator==(const MidiBinding&) const = default;
};

/// @brief The press a message is, if any.
/// @param m The message.
/// @param device The input's name.
/// @param order The input's order among same-named inputs (deviceOrders()).
/// @return A binding for a note-on with velocity above 0, a CC with a value above 63, or a
///         program change; nullopt for everything else (releases, note-on velocity 0, clock).
std::optional<MidiBinding> pressOf(const juce::MidiMessage& m, const juce::String& device, int order);

/// @brief Each input's order among inputs with the same name.
/// @param names The input names in the system's order.
/// @return For each name, how many inputs of that name came before it.
std::vector<int> deviceOrders(const juce::StringArray& names);

/// @brief A binding as shown in Settings, e.g. "Wing: note 60 ch 1", "Wing (2): CC 20 ch 3".
/// @param b The binding.
/// @return The text; the device's order is shown from the second input of a name on.
juce::String describe(const MidiBinding& b);

/// @brief The learned bindings; a binding fires at most one control, a control has at most one binding.
class MidiMap {
public:
    /// @brief The control a press fires.
    /// @param b The press.
    /// @return Its control, or nullopt when nothing learned it.
    std::optional<MidiTarget> find(const MidiBinding& b) const;
    /// @brief A control's binding.
    /// @param t The control.
    /// @return Its binding, or nullopt.
    std::optional<MidiBinding> bindingOf(const MidiTarget& t) const;
    /// @brief Gives a control a binding, taking it from any other control.
    /// @param t The control.
    /// @param b The binding.
    /// @return The other control that had it, or nullopt.
    std::optional<MidiTarget> learn(const MidiTarget& t, const MidiBinding& b);
    /// @brief Removes a control's binding.
    /// @param t The control.
    void clear(const MidiTarget& t);
    /// @brief Every binding.
    /// @return Control and binding pairs.
    const std::vector<std::pair<MidiTarget, MidiBinding>>& entries() const { return entries_; }
    /// @brief The map as XML, for the app settings.
    /// @return A "midi" element.
    std::unique_ptr<juce::XmlElement> toXml() const;
    /// @brief Reads toXml()'s element; unknown or broken entries are skipped.
    /// @param xml The element, or nullptr (empty map).
    /// @return The map.
    static MidiMap fromXml(const juce::XmlElement* xml);

private:
    std::vector<std::pair<MidiTarget, MidiBinding>> entries_;
};

/// @brief Opens every MIDI input and reports presses on the message thread.
///
/// The input list is checked every kRescanMs, so a controller plugged in later, or a desk
/// after a USB re-plug, works without a restart; a vanished input is closed.
/// A CC fires only on its edge (its last value was 63 or below), so a fader moved across 64
/// fires once, not on every step.
/// @note Message thread for every member. Each input has its own listener that knows its name
///       and order, so the MIDI thread takes no lock (a lock shared with closing an input could
///       deadlock: JUCE waits for a running callback when an input is removed).
class MidiInputs : private juce::Timer {
public:
    static constexpr int kRescanMs = 3000;  ///< @brief How often the input list is checked.

    /// @brief Opens the inputs.
    /// @param onPress Called on the message thread for every press (pressOf()).
    explicit MidiInputs(std::function<void(const MidiBinding&)> onPress);
    /// @brief Closes the inputs; presses still on their way are dropped.
    ~MidiInputs() override;

    /// @brief The names of the open inputs.
    /// @return Names, in the system's order.
    juce::StringArray connected() const;

private:
    void timerCallback() override;
    void rescan();

    // One per open input; called on that input's MIDI thread only.
    struct Listener : juce::MidiInputCallback {
        Listener(juce::String n, int o, MidiInputs& owner) : name(std::move(n)), order(o), owner_(owner), alive_(owner.alive_) {}
        void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m) override;
        const juce::String name;
        const int order;

    private:
        MidiInputs& owner_;
        std::weak_ptr<bool> alive_;
        juce::uint8 lastCc_[16][128] = {};  // per channel and controller, for edge detection
    };
    struct Open {
        juce::MidiDeviceInfo info;
        int order = 0;
        std::unique_ptr<Listener> listener;    // outlives input: declared first, destroyed last
        std::unique_ptr<juce::MidiInput> input;
    };
    std::function<void(const MidiBinding&)> onPress_;
    std::vector<Open> open_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  // presses posted after destruction are dropped
};

}  // namespace bigtop::io
