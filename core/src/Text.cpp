// Text.cpp: msg() and its translator. The translator is a plain function pointer so core
// needs no JUCE; the app points it at its language file.
#include "bigtop/Text.h"

#include <atomic>

namespace bigtop {

namespace {
std::atomic<Translator> g_translator{nullptr};
}  // namespace

void setTranslator(Translator t) noexcept { g_translator.store(t); }

std::string msg(const char* english, std::initializer_list<std::string_view> values) {
    const Translator t = g_translator.load();
    const std::string text = t != nullptr ? t(english) : std::string(english);
    // One pass: a value is copied as it is, never searched for placeholders again.
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && text[i + 1] >= '1' && text[i + 1] <= '9') {
            const auto n = static_cast<size_t>(text[i + 1] - '1');
            if (n < values.size()) {
                out += *(values.begin() + n);
                ++i;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

}  // namespace bigtop
