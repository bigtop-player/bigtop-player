#include "Language.h"

#include <BinaryData.h>

#include "bigtop/Text.h"

namespace bigtop::app {

juce::String tr(const char* utf8) { return juce::translate(juce::String::fromUTF8(utf8)); }

juce::String fill(const juce::String& text, std::initializer_list<juce::String> values) {
    juce::String out;
    const auto* v = values.begin();
    for (int i = 0; i < text.length(); ++i) {
        const auto n = i + 1 < text.length() ? text[i + 1] - '1' : -1;
        if (text[i] == '%' && n >= 0 && n < static_cast<int>(values.size()) && n < 9) {
            out += v[n];
            ++i;
        } else {
            out += juce::String::charToString(text[i]);
        }
    }
    return out;
}

namespace {
// core and io make their texts with msg(); this hands each template to the same language file.
std::string translateForEngine(const char* english) { return tr(english).toStdString(); }
}  // namespace

juce::String chooseLanguage(const juce::String& saved, const juce::String& systemLanguage) {
    if (saved == "de" || saved == "en") return saved;  // a pick in Settings wins, also over a later system change
    return systemLanguage.toLowerCase().startsWith("de") ? "de" : "en";
}

void loadLanguage(const juce::String& code) {
    setTranslator(translateForEngine);
    const bool german = code == "de";
    const auto* data = german ? BinaryData::de_txt : BinaryData::en_txt;
    const int size = german ? BinaryData::de_txtSize : BinaryData::en_txtSize;
    juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings(juce::String::fromUTF8(data, size), false));
}

}  // namespace bigtop::app
