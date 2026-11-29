// SettingsTabs.cpp: one tab per kind of setting, so MIDI's long list of controls does not
// push the device choice and the rest off the screen. Tall tabs scroll.
#include "SettingsTabs.h"

#include "AboutPanel.h"
#include "FfmpegRow.h"
#include "Language.h"
#include "LanguageRow.h"
#include "MidiPanel.h"
#include "bigtop/io/EventLog.h"

namespace bigtop::app {

namespace {
const juce::Colour kTabBackground(0xff22272b);

// Scrolls a component that is taller than the tab; its width follows the tab.
struct Scroller : juce::Viewport {
    explicit Scroller(std::unique_ptr<juce::Component> content, std::function<int()> height) : height_(std::move(height)) {
        setScrollBarsShown(true, false);
        setViewedComponent(content.release(), true);
    }
    void resized() override {
        juce::Viewport::resized();
        if (auto* c = getViewedComponent()) c->setSize(getMaximumVisibleWidth(), height_());
    }
    std::function<int()> height_;
};

// Language, ffmpeg, the logs folder and About.
struct General : juce::Component {
    explicit General(ShowSession& s) : language(s.appSettings()), ffmpeg(s) {
        // The folder of the event log and crash reports, to hand them on after a problem.
        logs.setEnabled(io::eventLog() != nullptr);
        logs.onClick = [] {
            if (const auto* log = io::eventLog()) log->folder().startAsProcess();
        };
        for (auto* c : std::initializer_list<juce::Component*>{&language, &ffmpeg, &logs, &about}) addAndMakeVisible(c);
    }
    static int height() { return LanguageRow::kHeight + FfmpegRow::kHeight + 48 + AboutPanel::kHeight; }
    void resized() override {
        auto r = getLocalBounds();
        language.setBounds(r.removeFromTop(LanguageRow::kHeight));
        ffmpeg.setBounds(r.removeFromTop(FfmpegRow::kHeight));
        logs.setBounds(r.removeFromTop(48).reduced(8, 6).withWidth(200));
        about.setBounds(r.removeFromTop(AboutPanel::kHeight));
    }
    LanguageRow language;
    FfmpegRow ffmpeg;
    juce::TextButton logs{tr("Open logs folder")};
    AboutPanel about;
};
}  // namespace

SettingsTabs::SettingsTabs(ShowSession& session, std::unique_ptr<juce::Component> audio)
    : juce::TabbedComponent(juce::TabbedButtonBar::TabsAtTop) {
    setTabBarDepth(40);  // touch size
    addTab(tr("Audio"), kTabBackground, audio.release(), true);
    auto midi = std::make_unique<MidiPanel>(session);
    midi_ = midi.get();
    addTab(tr("MIDI"), kTabBackground, new Scroller(std::move(midi), [p = midi_] { return p->preferredHeight(); }), true);
    addTab(tr("General"), kTabBackground, new Scroller(std::make_unique<General>(session), [] { return General::height(); }), true);
}

SettingsTabs::~SettingsTabs() = default;

}  // namespace bigtop::app
