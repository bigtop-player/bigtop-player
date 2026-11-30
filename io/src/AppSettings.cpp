// AppSettings.cpp: settings.xml with a "lastShow" attribute and the audio
// device state as the root's one child element.
#include "bigtop/io/AppSettings.h"

namespace bigtop::io {

AppSettings::AppSettings(juce::File settingsFile) : file_(std::move(settingsFile)) {}

std::unique_ptr<juce::XmlElement> AppSettings::load() const {
    // A missing or corrupt file yields a fresh root: settings are a
    // convenience, never a reason to fail.
    auto root = juce::XmlDocument::parse(file_);
    if (root == nullptr) root = std::make_unique<juce::XmlElement>("settings");
    return root;
}

void AppSettings::store(const juce::XmlElement& root) const {
    file_.getParentDirectory().createDirectory();
    // Best effort: losing a setting only costs the owner one re-selection.
    root.writeTo(file_);
}

std::optional<juce::File> AppSettings::lastShow() const {
    const auto path = load()->getStringAttribute("lastShow");
    if (path.isEmpty()) return std::nullopt;
    const juce::File dir(path);
    if (!dir.isDirectory()) return std::nullopt;  // moved or deleted since
    return dir;
}

juce::String AppSettings::lastShowPath() const { return load()->getStringAttribute("lastShow"); }

void AppSettings::setLastShow(const juce::File& dir) {
    auto root = load();
    root->setAttribute("lastShow", dir.getFullPathName());
    store(*root);
}

namespace {
constexpr const char* kMidiTag = "midi";
}  // namespace

// The audio state is JUCE's own element (DEVICESETUP); the root also holds the MIDI map, so
// each is found and replaced by its tag, never as "the first child".
std::unique_ptr<juce::XmlElement> AppSettings::audioDeviceState() const {
    const auto root = load();
    for (const auto* child : root->getChildIterator())
        if (!child->hasTagName(kMidiTag)) return std::make_unique<juce::XmlElement>(*child);
    return nullptr;
}

void AppSettings::setAudioDeviceState(const juce::XmlElement& state) {
    auto root = load();
    for (auto* child = root->getFirstChildElement(); child != nullptr;) {
        auto* next = child->getNextElement();
        if (!child->hasTagName(kMidiTag)) root->removeChildElement(child, true);
        child = next;
    }
    root->addChildElement(new juce::XmlElement(state));
    store(*root);
}

juce::String AppSettings::artNetAdapter() const { return load()->getStringAttribute("artNetAdapter"); }

void AppSettings::setArtNetAdapter(const juce::String& address) {
    auto root = load();
    // An attribute, like lastShow: the child element is reserved for the audio state.
    root->setAttribute("artNetAdapter", address);
    store(*root);
}

bool AppSettings::stepDetails() const { return load()->getBoolAttribute("stepDetails", false); }

void AppSettings::setStepDetails(bool on) {
    auto root = load();
    root->setAttribute("stepDetails", on);
    store(*root);
}

juce::String AppSettings::ffmpegPath() const { return load()->getStringAttribute("ffmpegPath"); }

void AppSettings::setFfmpegPath(const juce::String& path) {
    auto root = load();
    root->setAttribute("ffmpegPath", path);
    store(*root);
}

int AppSettings::sidePanelWidth() const { return load()->getIntAttribute("sidePanelWidth", 0); }

void AppSettings::setSidePanelWidth(int px) {
    auto root = load();
    root->setAttribute("sidePanelWidth", px);
    store(*root);
}

juce::String AppSettings::language() const { return load()->getStringAttribute("language"); }

void AppSettings::setLanguage(const juce::String& code) {
    auto root = load();
    root->setAttribute("language", code);
    store(*root);
}

bool AppSettings::beatDetection() const { return load()->getBoolAttribute("beatDetection", true); }

void AppSettings::setBeatDetection(bool on) {
    auto root = load();
    root->setAttribute("beatDetection", on);
    store(*root);
}

MidiMap AppSettings::midiMap() const {
    const auto root = load();
    return MidiMap::fromXml(root->getChildByName(kMidiTag));
}

void AppSettings::setMidiMap(const MidiMap& map) {
    auto root = load();
    if (auto* old = root->getChildByName(kMidiTag)) root->removeChildElement(old, true);
    root->addChildElement(map.toXml().release());
    store(*root);
}

}  // namespace bigtop::io
