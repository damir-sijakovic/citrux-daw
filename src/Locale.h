#pragma once
// The interface's language: resources/locale/<code>.json (and ~/Documents/citrux-files/locale/, which
// wins), a flat JSON object: English text -> translation ("_language": the language's own name).
// The English text is the key; a text a file lacks shows in English. tools/locale_extract.py
// writes en.json, the list of every text (the template for a new language).
// Most texts are translated as RmlUi builds the interface (SystemInterface::TranslateString, main.cpp):
// menus, labels, window titles, parameter names and choices, panels built at run time.
#include <string>
#include <utility>
#include <vector>

namespace daw {

bool LoadLocale(const std::string& code);     // "en" (or "") = English; false: no such file
const std::string& LocaleCode();
// The translation of an English text (trimmed), or nullptr.
const std::string* LocaleFind(const std::string& english);
// The translation, or the text itself.
std::string Tr(const std::string& english);
// A text that is not to be translated (a file, folder, sample or preset name): it carries an invisible
// mark the translation sees and removes (put it in the rml after escaping).
std::string NoTr(const std::string& text);
constexpr const char* kNoTrMark = "\xE2\x81\xA0"; // U+2060 WORD JOINER
// The languages there are: (code, name), English first.
std::vector<std::pair<std::string, std::string>> LocaleLanguages();

} // namespace daw
