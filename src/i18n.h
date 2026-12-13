// The interface in English and Russian (Settings > General > Interface language; "System" follows the Windows display
// language). Strings are looked up by semantic keys; logs stay English. Model names and "Live Dictate" are not
// translated.
#pragma once

#include "settings.h"

#include <initializer_list>
#include <string>

namespace ldw {

void set_ui_language(UiLanguage l);
bool ui_russian();
// The string for `key` in the interface language (the key itself, logged, when missing).
const std::wstring & T(const char * key);
// T(key) with %1, %2, ... replaced.
std::wstring TF(const char * key, std::initializer_list<std::wstring> args);
// A language code of Multilingual-v2 ("de") as its name in the interface language.
std::wstring language_name(const std::string & code);
// Every key in the table has both languages and the same %n placeholders (checked by `--l10n-check`).
bool i18n_self_check(std::string & report);

}  // namespace ldw
