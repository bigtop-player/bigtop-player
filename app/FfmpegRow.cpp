// FfmpegRow.cpp: the ffmpeg path field in Settings. Stored at once, so an import started
// while Settings is still open already uses it.
#include "FfmpegRow.h"

#include "Language.h"

namespace bigtop::app {

FfmpegRow::FfmpegRow(ShowSession& session) : session_(session) {
    label_.setText(tr("ffmpeg"), juce::dontSendNotification);
    hint_.setText(tr("For m4a, AAC, MP4, Opus and WMA. Empty: search PATH."), juce::dontSendNotification);
    hint_.setColour(juce::Label::textColourId, juce::Colours::grey);
    field_.setText(session_.ffmpegPath(), false);
    field_.onReturnKey = [this] { store(); };
    field_.onFocusLost = [this] { store(); };
    browse_.setButtonText(tr("Browse..."));
    browse_.onClick = [this] {
        chooser_ = std::make_unique<juce::FileChooser>(tr("Choose ffmpeg"), juce::File(), "*");
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this](const juce::FileChooser& c) {
                                  if (c.getResult() == juce::File()) return;  // cancelled
                                  field_.setText(c.getResult().getFullPathName(), false);
                                  store();
                              });
    };
    for (auto* c : std::initializer_list<juce::Component*>{&label_, &field_, &browse_, &hint_}) addAndMakeVisible(c);
}

void FfmpegRow::store() { session_.setFfmpegPath(field_.getText().trim()); }

void FfmpegRow::resized() {
    auto r = getLocalBounds().reduced(8, 4);
    auto top = r.removeFromTop(32);
    label_.setBounds(top.removeFromLeft(70));
    browse_.setBounds(top.removeFromRight(100));
    field_.setBounds(top.reduced(4, 0));
    hint_.setBounds(r.withTrimmedLeft(70));
}

}  // namespace bigtop::app
