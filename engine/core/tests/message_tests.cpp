#include <rccfrg/core/message.hpp>

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <thread>
#include <vector>

using rccfrg::core::msg;

TEST_CASE("сообщения: русский текст из кода, подстановки {0}…") {
    rccfrg::core::setMessageTable(nullptr);
    CHECK(msg("test.plain", "файла нет") == "файла нет");
    CHECK(msg("test.args", "состояния {0} нет в {1}", 7, std::string("states.json")) ==
          "состояния 7 нет в states.json");
    CHECK(msg("test.repeat", "{0} и {0}, {1}", "а", std::string_view("б")) == "а и а, б");
    // Нет аргумента или не номер — остаётся как есть.
    CHECK(msg("test.missing", "{0} {1} {x} {", "один") == "один {1} {x} {");
    // Подстановка не разбирается повторно.
    CHECK(msg("test.nested", "{0}!", "{0}") == "{0}!");
}

TEST_CASE("сообщения: таблица перевода, нет ключа — русский") {
    auto table = std::make_shared<rccfrg::core::MessageTable>();
    (*table)["test.args"] = "no state {0} in {1}";
    const unsigned before = rccfrg::core::messageTableGeneration();
    rccfrg::core::setMessageTable(table);
    CHECK(rccfrg::core::messageTableGeneration() != before);
    CHECK(msg("test.args", "состояния {0} нет в {1}", 7, "states.json") == "no state 7 in states.json");
    CHECK(msg("test.other", "файла нет") == "файла нет");
    rccfrg::core::setMessageTable(nullptr);
    CHECK(msg("test.args", "состояния {0} нет в {1}", 7, "states.json") == "состояния 7 нет в states.json");
}

TEST_CASE("сообщения: смена таблицы во время сборки сообщений в другом потоке") {
    auto table = std::make_shared<rccfrg::core::MessageTable>();
    (*table)["test.thread"] = "file {0}";
    std::thread worker([] {
        for (int i = 0; i < 2000; ++i) {
            const std::string text = msg("test.thread", "файл {0}", i);
            CHECK((text == "файл " + std::to_string(i) || text == "file " + std::to_string(i)));
        }
    });
    for (int i = 0; i < 200; ++i) {
        rccfrg::core::setMessageTable(i % 2 == 0 ? table : nullptr);
    }
    worker.join();
    rccfrg::core::setMessageTable(nullptr);
}
