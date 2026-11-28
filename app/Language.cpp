#include "Language.h"

#include <BinaryData.h>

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

void loadLanguage() {
    juce::LocalisedStrings::setCurrentMappings(
        new juce::LocalisedStrings(juce::String::fromUTF8(BinaryData::en_txt, BinaryData::en_txtSize), false));
}

}  // namespace bigtop::app
