#include "i18n.h"
#include "test.h"

TEST(texts) {
    CHECK(ic::textsComplete());
    CHECK_EQ(std::string(ic::setLang("sk")), "sk");
    CHECK_EQ(ic::Tf("items", 3), "Položky: 3");
    CHECK_EQ(std::string(ic::setLang("xx")), "en");
}
