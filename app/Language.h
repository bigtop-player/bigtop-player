/// @file Language.h
/// @brief Loads the app's UI texts from its language file.
///
/// Every text on screen goes through tr("...") (or is marked NEEDS_TRANS("...") where a
/// plain char pointer must travel, and goes through tr() where it is shown). The texts live in
/// app/lang/en.txt, built into the app; tools/update-language.py rewrites that file from the
/// code. Texts with numbers or names use %1, %2 placeholders, filled with juce::String::replace.
#pragma once

#include <initializer_list>

#include <juce_core/juce_core.h>

namespace bigtop::app {

/// @brief A UI text in the current language.
/// @param utf8 The English text as written in the code, UTF-8 (unlike TRANS, which takes ASCII only).
/// @return The current language file's text for it, or the English text if the file lacks it.
/// @note Any thread: JUCE guards the current translation with a lock.
juce::String tr(const char* utf8);

/// @brief Puts values into a text's %1, %2, ... placeholders, in one pass.
/// @param text A text from tr(), with %1 to %9.
/// @param values The values for %1, %2, ... in that order.
/// @return The text with each placeholder that has a value replaced; a value is never searched
///         again, so a name holding "%2" (a file name with "%20") stays as it is.
juce::String fill(const juce::String& text, std::initializer_list<juce::String> values);

/// @brief Which language the app starts in.
/// @param saved The language picked in Settings ("" when never picked).
/// @param systemLanguage The system's language, e.g. "de-DE" (SystemStats::getUserLanguage()).
/// @return "de" or "en": a saved pick wins; else German for a German system; else English.
juce::String chooseLanguage(const juce::String& saved, const juce::String& systemLanguage);

/// @brief Makes a built-in language file the current translation, for the app and for core/io's msg().
/// @param code "de" or "en"; anything else loads English.
/// @note Message thread, once at start before any window exists (tests switch it). A text the file
///       lacks shows as written in the code.
void loadLanguage(const juce::String& code);

}  // namespace bigtop::app
