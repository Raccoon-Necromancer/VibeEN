#include <rccfrg/core/version.hpp>

#include <doctest/doctest.h>

#include <string_view>

TEST_CASE("версия движка в формате мажор.минор.патч") {
    const std::string_view version = rccfrg::core::versionString();
    REQUIRE_FALSE(version.empty());

    int dots = 0;
    for (const char c : version) {
        if (c == '.') {
            ++dots;
        } else {
            CHECK((c >= '0' && c <= '9'));
        }
    }
    CHECK(dots == 2);
}
