// The texts in the language of the reader.
#pragma once
#include <string>

namespace ic {
const char* setLang(const std::string& code);  // the language used, "en" for an unknown one
const char* T(const char* key);
std::string Tf(const char* key, ...);
bool textsComplete();  // for the tests: every text in every language, with the same formats
}  // namespace ic
