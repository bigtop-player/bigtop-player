/// @file Text.h
/// @brief Texts that core and io show to the user, in the app's language, without JUCE.
///
/// Every such text is written as a msg() call with an English template and its values. The language tool
/// (tools/update-language.py) collects those templates into the language file
/// like the app's tr() texts. The app installs a translator once at start; msg() runs the
/// template through it and then fills the values, so a message is made in the current language.
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>

namespace bigtop {

/// @brief Turns an English template into the current language; returns it unchanged if unknown.
using Translator = std::string (*)(const char* english);

/// @brief Installs the translator msg() uses.
/// @param t The translator, or nullptr for English (the default; tests run without one).
/// @note Call before other threads use msg(); the pointer is read atomically.
void setTranslator(Translator t) noexcept;

/// @brief A user-facing text in the current language, with %1 to %9 filled in one pass.
/// @param english The English template (a literal, so the language tool finds it).
/// @param values The values for %1, %2, ...; a value is never searched again.
/// @return The translated, filled text.
/// @note Any thread except the audio thread (it allocates).
std::string msg(const char* english, std::initializer_list<std::string_view> values = {});

}  // namespace bigtop
