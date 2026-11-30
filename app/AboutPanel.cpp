// AboutPanel.cpp: see AboutPanel.h.
#include "AboutPanel.h"

#include "Language.h"

namespace bigtop::app {

namespace {
constexpr const char* kProjectUrl = "https://github.com/bigtop-player/bigtop-player";
}  // namespace

AboutPanel::AboutPanel() : link_(kProjectUrl, juce::URL(kProjectUrl)) {
    lines_.setText(juce::String("Bigtop Player, Version ") + BIGTOP_VERSION +
                       "\nGNU Affero General Public License v3\nBuilt with JUCE, r8brain-free-src and nlohmann/json",
                   juce::dontSendNotification);
    lines_.setJustificationType(juce::Justification::topLeft);
    link_.setJustificationType(juce::Justification::centredLeft);
    licences_.setButtonText(tr("Third-party licences"));
    // The file ships in the zip next to the app; the system's default viewer opens it.
    licences_.onClick = [] {
        const auto file = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("THIRD-PARTY-NOTICES.txt");
        if (!file.startAsProcess()) juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("Third-party licences"), fill(tr("The file %1 is not next to the app."), {"THIRD-PARTY-NOTICES.txt"}));
    };
    addAndMakeVisible(licences_);
    addAndMakeVisible(lines_);
    addAndMakeVisible(link_);
}

juce::String AboutPanel::text() const { return lines_.getText() + "\n" + link_.getButtonText() + "\n" + licences_.getButtonText(); }

void AboutPanel::resized() {
    auto r = getLocalBounds().reduced(8, 4);
    auto bottom = r.removeFromBottom(24);
    licences_.setBounds(bottom.removeFromRight(170));
    link_.setBounds(bottom);
    lines_.setBounds(r);
}

}  // namespace bigtop::app
