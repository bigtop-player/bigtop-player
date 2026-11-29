// LanguageRow.cpp: the language pick. Applied at the next start: a live switch would have to
// rebuild every component and cached text, which is not worth it for a setting changed once.
#include "LanguageRow.h"

#include "Language.h"

namespace bigtop::app {

LanguageRow::LanguageRow(io::AppSettings& settings) : settings_(settings) {
    label_.setText(tr("Language"), juce::dontSendNotification);
    const bool systemGerman = chooseLanguage({}, juce::SystemStats::getUserLanguage()) == "de";
    // The language names stay in their own language, so anyone finds theirs.
    box_.addItem(fill(tr("System (%1)"), {systemGerman ? juce::String("Deutsch") : juce::String("English")}), kSystem);
    box_.addItem("Deutsch", kGerman);
    box_.addItem("English", kEnglish);
    const auto saved = settings_.language();
    box_.setSelectedId(saved == "de" ? kGerman : saved == "en" ? kEnglish : kSystem, juce::dontSendNotification);
    box_.onChange = [this] {
        const int id = box_.getSelectedId();
        settings_.setLanguage(id == kGerman ? "de" : id == kEnglish ? "en" : "");
    };
    note_.setText(tr("Takes effect at the next start."), juce::dontSendNotification);
    note_.setColour(juce::Label::textColourId, juce::Colours::grey);
    for (auto* c : std::initializer_list<juce::Component*>{&label_, &box_, &note_}) addAndMakeVisible(c);
}

void LanguageRow::resized() {
    auto r = getLocalBounds().reduced(8, 4);
    auto top = r.removeFromTop(32);
    label_.setBounds(top.removeFromLeft(100));
    box_.setBounds(top.removeFromLeft(220));
    note_.setBounds(r.withTrimmedLeft(100));
}

}  // namespace bigtop::app
