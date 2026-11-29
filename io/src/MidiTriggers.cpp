// MidiTriggers.cpp: MIDI presses, the learned map and the open inputs. The MIDI thread only
// turns a message into a binding and posts it; everything that acts on it runs on the
// message thread, through the same paths as the keys.
#include "bigtop/io/MidiTriggers.h"

#include <algorithm>

namespace bigtop::io {

namespace {
const char* kindName(MidiBinding::Kind k) {
    switch (k) {
        case MidiBinding::Kind::Note: return "note";
        case MidiBinding::Kind::Cc: return "cc";
        case MidiBinding::Kind::Program: return "program";
    }
    return "note";
}

std::optional<MidiBinding::Kind> kindFrom(const juce::String& s) {
    if (s == "note") return MidiBinding::Kind::Note;
    if (s == "cc") return MidiBinding::Kind::Cc;
    if (s == "program") return MidiBinding::Kind::Program;
    return std::nullopt;
}

const char* controlName(MidiControl c) {
    switch (c) {
        case MidiControl::Go: return "go";
        case MidiControl::FadeOut: return "fadeOut";
        case MidiControl::Pause: return "pause";
        case MidiControl::Pad: return "pad";
    }
    return "go";
}

std::optional<MidiControl> controlFrom(const juce::String& s) {
    for (auto c : {MidiControl::Go, MidiControl::FadeOut, MidiControl::Pause, MidiControl::Pad})
        if (s == controlName(c)) return c;
    return std::nullopt;
}
}  // namespace

std::optional<MidiBinding> pressOf(const juce::MidiMessage& m, const juce::String& device, int order) {
    // Many controllers send a release as note-on with velocity 0: only a real note-on presses.
    if (m.isNoteOn(false)) return MidiBinding{device, order, MidiBinding::Kind::Note, m.getChannel(), m.getNoteNumber()};
    // A button sending CC sends a high value on press and 0 on release.
    if (m.isController() && m.getControllerValue() > 63)
        return MidiBinding{device, order, MidiBinding::Kind::Cc, m.getChannel(), m.getControllerNumber()};
    if (m.isProgramChange()) return MidiBinding{device, order, MidiBinding::Kind::Program, m.getChannel(), m.getProgramChangeNumber()};
    return std::nullopt;
}

std::vector<int> deviceOrders(const juce::StringArray& names) {
    std::vector<int> out;
    for (int i = 0; i < names.size(); ++i) {
        int before = 0;
        for (int j = 0; j < i; ++j)
            if (names[j] == names[i]) ++before;
        out.push_back(before);
    }
    return out;
}

juce::String describe(const MidiBinding& b) {
    const juce::String device = b.deviceOrder > 0 ? b.device + " (" + juce::String(b.deviceOrder + 1) + ")" : b.device;
    const juce::String kind = b.kind == MidiBinding::Kind::Note ? "note" : b.kind == MidiBinding::Kind::Cc ? "CC" : "program";
    return device + ": " + kind + " " + juce::String(b.number) + " ch " + juce::String(b.channel);
}

std::optional<MidiTarget> MidiMap::find(const MidiBinding& b) const {
    for (const auto& [t, bound] : entries_)
        if (bound == b) return t;
    return std::nullopt;
}

std::optional<MidiBinding> MidiMap::bindingOf(const MidiTarget& t) const {
    for (const auto& [target, b] : entries_)
        if (target == t) return b;
    return std::nullopt;
}

std::optional<MidiTarget> MidiMap::learn(const MidiTarget& t, const MidiBinding& b) {
    std::optional<MidiTarget> lost;
    for (const auto& [target, bound] : entries_)
        if (bound == b && !(target == t)) lost = target;
    // One message fires one control, and a control listens to one message.
    std::erase_if(entries_, [&](const auto& e) { return e.first == t || e.second == b; });
    entries_.emplace_back(t, b);
    return lost;
}

void MidiMap::clear(const MidiTarget& t) {
    std::erase_if(entries_, [&](const auto& e) { return e.first == t; });
}

std::unique_ptr<juce::XmlElement> MidiMap::toXml() const {
    auto xml = std::make_unique<juce::XmlElement>("midi");
    for (const auto& [t, b] : entries_) {
        auto* e = xml->createNewChildElement("binding");
        e->setAttribute("control", controlName(t.control));
        if (t.control == MidiControl::Pad) e->setAttribute("pad", t.pad);
        e->setAttribute("device", b.device);
        e->setAttribute("order", b.deviceOrder);
        e->setAttribute("kind", kindName(b.kind));
        e->setAttribute("channel", b.channel);
        e->setAttribute("number", b.number);
    }
    return xml;
}

MidiMap MidiMap::fromXml(const juce::XmlElement* xml) {
    MidiMap map;
    if (xml == nullptr) return map;
    for (const auto* e : xml->getChildWithTagNameIterator("binding")) {
        const auto control = controlFrom(e->getStringAttribute("control"));
        const auto kind = kindFrom(e->getStringAttribute("kind"));
        const int channel = e->getIntAttribute("channel"), number = e->getIntAttribute("number"), pad = e->getIntAttribute("pad", -1);
        // A hand-edited or damaged entry is dropped rather than firing something unexpected.
        if (!control || !kind || channel < 1 || channel > 16 || number < 0 || number > 127) continue;
        if (*control == MidiControl::Pad && pad < 0) continue;
        map.learn({*control, *control == MidiControl::Pad ? pad : -1},
                  {e->getStringAttribute("device"), std::max(e->getIntAttribute("order"), 0), *kind, channel, number});
    }
    return map;
}

MidiInputs::MidiInputs(std::function<void(const MidiBinding&)> onPress) : onPress_(std::move(onPress)) {
    rescan();
    startTimer(kRescanMs);
}

MidiInputs::~MidiInputs() {
    stopTimer();
    *alive_ = false;
    for (auto& o : open_) o.input->stop();
    open_.clear();  // each input goes before its listener (member order in Open)
}

juce::StringArray MidiInputs::connected() const {
    juce::StringArray out;
    for (const auto& o : open_) out.add(o.info.name);
    return out;
}

void MidiInputs::timerCallback() { rescan(); }

void MidiInputs::rescan() {
    const auto devices = juce::MidiInput::getAvailableDevices();
    juce::StringArray names;
    for (const auto& d : devices) names.add(d.name);
    const auto orders = deviceOrders(names);
    // Gone: closed. A device whose order changed is reopened, so its presses carry the new order.
    std::erase_if(open_, [&](Open& o) {
        for (int i = 0; i < devices.size(); ++i)
            if (devices[i].identifier == o.info.identifier && orders[static_cast<size_t>(i)] == o.order) return false;
        o.input->stop();
        return true;
    });
    for (int i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        const bool isOpen = std::any_of(open_.begin(), open_.end(), [&](const Open& o) { return o.info.identifier == d.identifier; });
        if (isOpen) continue;
        auto listener = std::make_unique<Listener>(d.name, orders[static_cast<size_t>(i)], *this);
        auto input = juce::MidiInput::openDevice(d.identifier, listener.get());
        if (input == nullptr) continue;  // in use by another program: tried again on the next rescan
        input->start();
        open_.push_back({d, orders[static_cast<size_t>(i)], std::move(listener), std::move(input)});
    }
}

void MidiInputs::Listener::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m) {
    if (m.isController()) {
        // Edge only: a press is a CC crossing above 63, not every value while it stays up.
        auto& last = lastCc_[(m.getChannel() - 1) & 15][m.getControllerNumber() & 127];
        const bool wasUp = last > 63;
        last = static_cast<juce::uint8>(m.getControllerValue());
        if (wasUp) return;
    }
    const auto press = pressOf(m, name, order);
    if (!press) return;
    juce::MessageManager::callAsync([alive = alive_, &owner = owner_, b = *press] {
        if (const auto a = alive.lock(); a != nullptr && *a && owner.onPress_) owner.onPress_(b);
    });
}

}  // namespace bigtop::io
