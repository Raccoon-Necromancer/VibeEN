// Фаззинг разборщиков данных проекта (решение 2 плана M7): содержимое файла — все разборщики по
// очереди. Каждый сначала проверяет "format", поэтому корпусом служат файлы демо как есть
// (samples/demo/game.rccfrg, data/**/*.json, assets/**/*.meta.json, plugins/*/plugin.json).
// Ошибка разбора — нормальный ответ; падение, зависание или срабатывание санитайзера — ошибка движка.

#include <rccfrg/data/animation.hpp>
#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

using namespace rccfrg;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::uint8_t> bytes(data, size);
    constexpr std::string_view kSource = "fuzz.json";
    (void)data::parseProject(bytes, kSource);
    (void)data::parseMapIndex(bytes, kSource);
    (void)data::parseMap(bytes, kSource);
    (void)data::parseTilesets(bytes, kSource);
    (void)data::parseStrings(bytes, kSource);
    (void)data::parsePlugin(bytes, kSource);
    (void)data::parseCharacterSheet(bytes, kSource);
    (void)data::parseWindowSkin(bytes, kSource);
    (void)data::parseSettings(bytes, kSource);
    (void)data::parseActors(bytes, kSource);
    (void)data::parseClasses(bytes, kSource);
    (void)data::parseItems(bytes, kSource);
    (void)data::parseWeapons(bytes, kSource);
    (void)data::parseArmors(bytes, kSource);
    (void)data::parseAccessories(bytes, kSource);
    (void)data::parseSets(bytes, kSource);
    (void)data::parseSkills(bytes, kSource);
    (void)data::parseEnemies(bytes, kSource);
    (void)data::parseTroops(bytes, kSource);
    (void)data::parseStates(bytes, kSource);
    (void)data::parseSystem(bytes, kSource);
    (void)data::parseNames(bytes, kSource);
    (void)data::parseAnimations(bytes, kSource);
    (void)data::parseCommonEvent(bytes, kSource);
    (void)data::parseCommonEventIndex(bytes, kSource);
    return 0;
}
