#include "i18n.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ic {

namespace {
const int COUNT = 8;
const char* const CODES[COUNT] = {"en", "sk", "cs", "de", "pl", "fr", "es", "it"};
struct Text {
    const char* key;
    const char* in[COUNT];
};
const Text TEXTS[] = {
#include "texts.inc"
};
int current = 0;

std::string formats(const char* s) {
    std::string out;
    for (; *s; ++s)
        if (*s == '%') out += *++s;
    return out;
}
}  // namespace

const char* setLang(const std::string& code) {
    std::string c = code.substr(0, 2);
    if (c == "cz") c = "cs";
    current = 0;
    for (int i = 0; i < COUNT; ++i)
        if (c == CODES[i]) current = i;
    return CODES[current];
}

const char* T(const char* key) {
    for (const Text& t : TEXTS)
        if (!std::strcmp(t.key, key)) return t.in[current];
    return key;
}

std::string Tf(const char* key, ...) {
    va_list ap, again;
    va_start(ap, key);
    va_copy(again, ap);
    const char* fmt = T(key);
    const int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    std::vector<char> buf(static_cast<size_t>(n > 0 ? n : 0) + 1);
    std::vsnprintf(buf.data(), buf.size(), fmt, again);
    va_end(again);
    return buf.data();
}

bool textsComplete() {
    for (const Text& t : TEXTS)
        for (const char* s : t.in)
            if (!s || !*s || formats(s) != formats(t.in[0])) return false;
    return true;
}

}  // namespace ic
