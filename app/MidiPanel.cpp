// MidiPanel.cpp: Learn hands the session a one-shot learner; the next press is stored for the
// row's control. Nothing fires while a row learns, so learning a GO button never starts a step.
#include "MidiPanel.h"

#include "Language.h"

namespace bigtop::app {

namespace {
constexpr int kRowHeight = 44;
}  // namespace

MidiPanel::MidiPanel(ShowSession& session) : session_(session) {
    title_.setText(tr("MIDI triggers"), juce::dontSendNotification);
    title_.setFont(juce::FontOptions(16.0f, juce::Font::bold));
    addAndMakeVisible(title_);
    std::vector<io::MidiTarget> targets{{io::MidiControl::Go}, {io::MidiControl::FadeOut}, {io::MidiControl::Pause}};
    const int pads = session_.isOpen() ? static_cast<int>(session_.controller().show().pads.size()) : 8;
    for (int i = 0; i < pads; ++i) targets.push_back({io::MidiControl::Pad, i});
    for (const auto& t : targets) {
        auto row = std::make_unique<Row>();
        row->target = t;
        juce::String name = midiControlName(t);
        if (t.control == io::MidiControl::Pad && session_.isOpen()) {
            const auto& pad = session_.controller().show().pads[static_cast<size_t>(t.pad)];
            if (!pad.name.empty()) name += " (" + juce::String::fromUTF8(pad.name.c_str()) + ")";
        }
        row->name.setText(name, juce::dontSendNotification);
        row->binding.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
        row->learn.setButtonText(tr("Learn"));
        row->clear.setButtonText(tr("Clear"));
        row->learn.onClick = [this, t] { learn(t); };
        row->clear.onClick = [this, t] { clear(t); };
        for (auto* c : std::initializer_list<juce::Component*>{&row->name, &row->binding, &row->learn, &row->clear}) addAndMakeVisible(c);
        rows_.push_back(std::move(row));
    }
    refresh();
}

MidiPanel::~MidiPanel() { stopLearning(); }

void MidiPanel::learn(const io::MidiTarget& target) {
    learning_ = target;
    session_.midiLearner = [this](const io::MidiBinding& b) {
        const auto target = *learning_;
        stopLearning();
        if (const auto lost = session_.learnMidi(target, b); lost && !(*lost == target))
            session_.flash(fill(tr("Moved from %1"), {midiControlName(*lost)}));
        refresh();
    };
    refresh();
}

void MidiPanel::clear(const io::MidiTarget& target) {
    if (learning_ && *learning_ == target) stopLearning();
    session_.clearMidi(target);
    refresh();
}

void MidiPanel::stopLearning() {
    learning_.reset();
    session_.midiLearner = nullptr;  // a press after the panel is gone must not call into it
}

juce::String MidiPanel::bindingText(const io::MidiTarget& target) const {
    const auto b = session_.midiMap().bindingOf(target);
    return b ? io::describe(*b) : juce::String();
}

void MidiPanel::refresh() {
    for (auto& r : rows_) {
        const bool waiting = learning_ && *learning_ == r->target;
        r->binding.setText(waiting ? tr("Press a button on the controller...") : bindingText(r->target), juce::dontSendNotification);
        r->learn.setToggleState(waiting, juce::dontSendNotification);
        r->clear.setEnabled(session_.midiMap().bindingOf(r->target).has_value());
    }
}

int MidiPanel::preferredHeight() const { return 32 + kRowHeight * static_cast<int>(rows_.size()); }

void MidiPanel::resized() {
    auto r = getLocalBounds().reduced(8, 0);
    title_.setBounds(r.removeFromTop(32));
    for (auto& row : rows_) {
        auto line = r.removeFromTop(kRowHeight).reduced(0, 2);
        row->name.setBounds(line.removeFromLeft(150));
        row->clear.setBounds(line.removeFromRight(80));
        line.removeFromRight(4);
        row->learn.setBounds(line.removeFromRight(80));
        row->binding.setBounds(line);
    }
}

}  // namespace bigtop::app
