// Повреждённые и необычные данные (M7a): ошибка с местом, а не падение, зависание или тихая потеря.

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <zstd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

std::string nested(std::string_view open, std::string_view close, int depth) {
    std::string text;
    for (int i = 0; i < depth; ++i) {
        text += open;
    }
    for (int i = 0; i < depth; ++i) {
        text += close;
    }
    return text;
}

// CBOR: depth вложенных массивов [[…[]…]] — 0x81 (массив из одного элемента) и в глубине 0x80 (пустой).
std::vector<std::uint8_t> nestedArrays(std::size_t depth) {
    std::vector<std::uint8_t> cbor(depth - 1, 0x81);
    cbor.push_back(0x80);
    return cbor;
}

const std::vector<std::uint8_t> kEmptyMap = {0xA0}; // CBOR: {}

// Контейнер сохранения (save_file.hpp) из готовых заголовка и тела в CBOR — в обход encodeSaveFile.
std::vector<std::uint8_t> saveContainer(const std::vector<std::uint8_t>& header,
                                        const std::vector<std::uint8_t>& body) {
    std::vector<std::uint8_t> packed(ZSTD_compressBound(body.size()));
    const std::size_t packedSize = ZSTD_compress(packed.data(), packed.size(), body.data(), body.size(), 1);
    REQUIRE(ZSTD_isError(packedSize) == 0);
    packed.resize(packedSize);
    std::vector<std::uint8_t> out = {'R', 'C', 'C', 'F', 'S', 'A', 'V', 'E'};
    const auto put = [&](std::size_t value) {
        for (int i = 0; i < 4; ++i) {
            out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
        }
    };
    put(kSaveContainerVersion);
    put(header.size());
    out.insert(out.end(), header.begin(), header.end());
    put(body.size());
    put(packed.size());
    out.insert(out.end(), packed.begin(), packed.end());
    put(crc32(out));
    return out;
}

} // namespace

TEST_CASE("Число вне диапазона double — ошибка разбора, а не падение") {
    // nlohmann бросает на 1e999 out_of_range, а не parse_error — раньше его никто не ловил.
    const auto system =
        parseSystem(bytes(R"({"format": "rccfrg.system", "version": 1, "party": [1], "gold": 1e999})"), "system.json");
    REQUIRE_FALSE(system.ok());
    CHECK(contains(system.error, "число вне допустимого диапазона"));
    const auto names = parseNames(
        bytes(R"({"format": "rccfrg.names", "version": 1, "x": 1)" + std::string(400, '9') + "}"), "names.json");
    CHECK_FALSE(names.ok());
}

TEST_CASE("Слишком глубокая вложенность JSON и CBOR — ошибка, а не переполнение стека") {
    // Команды событий, запись документов и dump() рекурсивны: документ в тысячи уровней отсекается сразу.
    const std::string deepCommands = R"({"format": "rccfrg.common-event", "version": 1, "id": 1, "name": "x",
        "commands": [)" + nested(R"({"cmd": "loop", "commands": [)", "]}", 5000) +
                                     "]}";
    const auto common = parseCommonEvent(bytes(deepCommands), "1.json");
    REQUIRE_FALSE(common.ok());
    CHECK(contains(common.error, "вложенность JSON больше"));

    std::string error;
    CHECK_FALSE(parseJsonDocument(bytes(nested("[", "]", 5000)), error));
    CHECK(contains(error, "вложенность JSON больше"));
    CHECK(parseJsonDocument(bytes(nested("[", "]", 100)), error));

    // Сохранение с телом из вложенных массивов: CBOR проверяется до from_cbor (он тоже рекурсивный).
    // encodeSaveFile глубже kMaxSaveDepth не пишет — файл собран вручную.
    const auto save = decodeSaveFile(saveContainer(kEmptyMap, nestedArrays(5000)), "slot01.rccsave");
    REQUIRE_FALSE(save.ok());
    CHECK(contains(save.error, "тело повреждено"));
    const auto header = decodeSaveFile(saveContainer(nestedArrays(5000), kEmptyMap), "slot01.rccsave", false);
    REQUIRE_FALSE(header.ok());
    CHECK(contains(header.error, "заголовок повреждён"));
    CHECK_FALSE(decodeSaveFile(saveContainer(kEmptyMap, nestedArrays(kMaxSaveDepth + 1)), "slot01.rccsave").ok());
    CHECK(decodeSaveFile(saveContainer(kEmptyMap, nestedArrays(kMaxSaveDepth)), "slot01.rccsave").ok());
    CHECK(decodeSaveFile(encodeSaveFile(R"({"version": 2})", nested("[", "]", 100)), "slot01.rccsave").ok());
}

TEST_CASE("Ключи-номера пишутся без нулей впереди: «1» и «01» не сливаются молча") {
    const auto names = parseNames(bytes(R"({"format": "rccfrg.names", "version": 1,
        "variables": {"1": "apples", "01": "pears"}})"),
                                  "names.json");
    REQUIRE_FALSE(names.ok());
    CHECK(contains(names.error, "«variables.01»"));
}

TEST_CASE("Тайлмап (M11a): пределы палитр, кадров и мастер-файлов — ошибка разбора, а не память") {
    const auto tilemapError = [](std::string_view body) {
        return parseTilemap(bytes(std::string(R"({"format": "rccfrg.tilemap", "version": 1, "id": "t",
            "images": [{"path": "a.png"}], )") +
                                  std::string(body) + "}"),
                            "t.json")
            .error;
    };
    CHECK(contains(tilemapError(R"("tilesets": [{"id": 1, "columns": 65, "rows": 1}])"), "«tilesets[0].columns»"));
    CHECK(contains(tilemapError(R"("tilesets": [{"id": 1, "columns": 64, "rows": 1000000}])"), "«tilesets[0].rows»"));
    CHECK(contains(tilemapError(R"("autotiles": {"columns": 64, "rows": 64, "items": []})"), "«autotiles»"));
    std::string frames;
    for (int i = 0; i < 33; ++i) {
        frames += std::string(i == 0 ? "" : ", ") + "[0, 0, 0]";
    }
    CHECK(
        contains(tilemapError(R"("anitiles": {"columns": 8, "rows": 1, "items": [{"id": 1, "at": [0, 0], "frames": [)" +
                              frames + "]}]}"),
                 "«anitiles.items[0].frames»"));
    CHECK(contains(tilemapError(R"("tilesets": [{"id": 1, "columns": 1, "rows": 1,
        "cells": [{"at": [0, 0], "src": [0, 2147483647, 0]}]}])"),
                   "«tilesets[0].cells[0].src"));
    const auto images = parseTilemap(bytes(R"({"format": "rccfrg.tilemap", "version": 1, "id": "t",
        "images": [{"path": "a"}, {"path": "b"}, {"path": "c"}, {"path": "d"}, {"path": "e"}, {"path": "f"}]})"),
                                     "t.json");
    CHECK(contains(images.error, "«images»"));
}

TEST_CASE("Дерево карт без циклов: карта не может быть сама себе родителем") {
    const auto self = parseMapIndex(bytes(R"({"format": "rccfrg.map-index", "version": 1, "maps": [
        {"id": "a", "file": "a.json", "parent": "a"}]})"),
                                    "index.json");
    REQUIRE_FALSE(self.ok());
    CHECK(contains(self.error, "цикл родителей"));
    const auto loop = parseMapIndex(bytes(R"({"format": "rccfrg.map-index", "version": 1, "maps": [
        {"id": "root", "file": "root.json"}, {"id": "a", "file": "a.json", "parent": "b"},
        {"id": "b", "file": "b.json", "parent": "a"}]})"),
                                    "index.json");
    CHECK_FALSE(loop.ok());
    const auto tree = parseMapIndex(bytes(R"({"format": "rccfrg.map-index", "version": 1, "maps": [
        {"id": "root", "file": "root.json"}, {"id": "a", "file": "a.json", "parent": "root"},
        {"id": "b", "file": "b.json", "parent": "a"}]})"),
                                    "index.json");
    CHECK_MESSAGE(tree.ok(), tree.error);
}

TEST_CASE("Длинная цепочка родителей в дереве карт разбирается быстро") {
    // Проверка циклов шла по цепочке родителей каждой карты, и каждый шаг — поиском по всему списку:
    // n³ сравнений (M7a). Теперь каждая карта проходится один раз. Карты записаны от самой глубокой к
    // корню: родитель — дальше по списку. 2500 карт: линейная проверка — сотые доли секунды, кубическая —
    // около 75 с в linux-debug и 22 с в linux-asan: откат падает на проверке времени ниже, а не по тайм-ауту
    // (при 5000 картах кубическая шла 11 минут).
    constexpr int kMaps = 2500;
    const auto chain = [](bool closed) {
        std::string text = R"({"format": "rccfrg.map-index", "version": 1, "maps": [)";
        for (int i = kMaps - 1; i >= 0; --i) {
            text += R"({"id": "m)" + std::to_string(i) + R"(", "file": "m.json")";
            if (i > 0 || closed) {
                text += R"(, "parent": "m)" + std::to_string(i > 0 ? i - 1 : kMaps - 1) + "\"";
            }
            text += i > 0 ? "}, " : "}";
        }
        return text + "]}";
    };
    const auto start = std::chrono::steady_clock::now();
    const auto open = parseMapIndex(bytes(chain(false)), "index.json");
    REQUIRE_MESSAGE(open.ok(), open.error);
    CHECK(open.value->maps.size() == static_cast<std::size_t>(kMaps));
    // Та же цепочка, замкнутая в кольцо (у m0 родитель — последняя карта): корня нет, ошибка — у первой карты.
    const auto ring = parseMapIndex(bytes(chain(true)), "index.json");
    REQUIRE_FALSE(ring.ok());
    CHECK(contains(ring.error, "«maps[0].parent»"));
    CHECK(contains(ring.error, "цикл родителей"));
    // С запасом в обе стороны: линейная проверка — примерно в 100 раз быстрее предела, кубическая и под ASan —
    // в 4 раза дольше него.
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("Кривая опыта не убывает: отрицательный рост — только пока шаг не меньше 1") {
    const auto classes = [](std::string_view exp) {
        return parseClasses(bytes(std::string(R"({"format": "rccfrg.classes", "version": 1, "classes": [
            {"id": 1, "name": "Енот", "exp": )") +
                                  std::string(exp) + R"(, "params": {"maxHp": {"base": 100}, "maxMp": {"base": 10},
            "attack": {"base": 10}, "defense": {"base": 10}, "magicAttack": {"base": 10},
            "magicDefense": {"base": 10}, "agility": {"base": 10}, "luck": {"base": 10}}}]})"),
                            "classes.json");
    };
    // 100 − 50·(k − 1): опыт до 6-го уровня уже меньше, чем до 5-го, — партия теряла бы уровни.
    const auto falling = classes(R"({"base": 100, "growth": -50})");
    REQUIRE_FALSE(falling.ok());
    CHECK(contains(falling.error, "«classes[0].exp.growth»"));
    CHECK_FALSE(classes(R"({"base": 30, "growth": -1})").ok());
    // 200 − 2·97 = 6 ≥ 1: опыт растёт до 99-го уровня, пусть всё медленнее.
    const auto slower = classes(R"({"base": 200, "growth": -2})");
    REQUIRE_MESSAGE(slower.ok(), slower.error);
    const ClassDef& def = slower.value->front();
    for (int level = 2; level <= kMaxLevel; ++level) {
        CHECK(def.expForLevel(level) > def.expForLevel(level - 1));
    }
}
