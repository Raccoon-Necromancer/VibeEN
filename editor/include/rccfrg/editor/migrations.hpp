#pragma once

// Перевод проекта в новый формат данных: снаряжение по видам (M5d) и тайлсеты в тайлмапы (M11a, ниже).
//
// Снаряжение по видам (M5d): до M5d
// снаряжение лежало одним файлом data/database/equipment.json с общими ID, ссылки на него —
// "equipment": N, в текстах — {equip:N}. Теперь это три файла с отдельными ID (weapons.json,
// armors.json, accessories.json), вид у слота (equipSlots[].kind), ссылки — "weapon", "armor",
// "accessory", разметка — {weapon:N}, {armor:N}, {accessory:N}.
//
// Вещь уходит в файл вида своего слота с тем же ID (ID одного файла не повторялись, значит, и в
// трёх файлах не повторятся): начальное снаряжение персонажей и старые сохранения (надетое — по виду
// слота, инвентарь — по ID в оружии, экипировке, аксессуарах) остаются верными без правок.

#include <rccfrg/editor/history.hpp>

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <map>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

inline constexpr std::string_view kLegacyEquipmentPath = "data/database/equipment.json";

// В проекте есть data/database/equipment.json — снаряжение в старом формате.
[[nodiscard]] bool hasLegacyEquipment(EditorProject& project);

// Слот снаряжения из system.json с видом, который ему предлагается.
struct LegacySlot {
    std::string id;
    std::string name; // как в данных ("str:…" или текст)
    data::ItemKind kind = data::ItemKind::Armor;
    int items = 0; // сколько вещей equipment.json в этом слоте
};
// Слоты по порядку system.json. Вид — поле "kind", если оно уже есть, иначе догадка по ID и имени
// слота (guessSlotKind).
[[nodiscard]] std::vector<LegacySlot> legacySlots(EditorProject& project);
// Вид слота по ID и имени: оружие — "weapon…" или «Оружие»; аксессуар — "accessory", "ring",
// "neck(lace)", "amulet", "earring", "bracelet", "charm" или «Аксессуар», «Кольцо», «Ожерелье»,
// «Серьги», «Амулет», «Браслет»; остальное — экипировка.
[[nodiscard]] data::ItemKind guessSlotKind(std::string_view id, std::string_view name);

struct EquipmentSplit {
    int weapons = 0; // вещей перенесено в weapons.json
    int armors = 0; // в armors.json
    int accessories = 0; // в accessories.json
    int references = 0; // ссылок "equipment" заменено (команды, условия, товары, добыча)
    int markup = 0; // вставок {equip:N} заменено
    std::vector<std::string> files; // изменённые файлы (в том числе новые и удалённый equipment.json)
    std::vector<std::string> plugins; // плагины, которые упоминают equipment() — их автор правит сам
    // Не переведено, ничего не изменено: файл вида вещей (weapons.json…) не разбирается как JSON — новый
    // раздел с перенесёнными вещами затёр бы его при сохранении.
    std::string error;
};
// Перевести снаряжение: виды слотов — slots (по ID; слот, которого нет в списке, — экипировка).
// Все файлы меняются в транзакции edit (отмена — одним шагом). Без equipment.json ничего не делает.
EquipmentSplit splitLegacyEquipment(EditorProject& project, Transaction& edit, std::span<const LegacySlot> slots);

// --- тайлсеты в тайлмапы (M11a, решение 10 плана M11)
//
// До M11 тайлсеты лежали в data/database/tilesets.json, карта (версии 1–2) ссылалась на один тайлсет
// ("tileset"), в клетке — номер тайла или код набора автотайлов (-2 — набор 1…), тайл события — номер тайла.
// Перевод: каждый тайлсет → тайлмап с тем же ID (мастер-файл — его изображение с полем и промежутком;
// тайлсеты — сетка изображения кусками до 64×64 со свойствами тайлов; наборы автотайлов → автотайлы со
// свойствами своего тайла; анимированные тайлы → анитайлы); карта → версия 3 с одним тайлмапом, слою —
// нарисованные на нём тайлсеты, автотайлы и анитайлы; тайл события — ссылкой. Изображения не меняются.

inline constexpr std::string_view kLegacyTilesetsPath = "data/database/tilesets.json";

// В проекте тайлсеты старого формата: есть data/database/tilesets.json.
[[nodiscard]] bool hasLegacyTilesets(EditorProject& project);

struct TilesetMigration {
    int tilemaps = 0; // тайлмапов создано
    int anitiles = 0; // анимированных тайлов стало анитайлами
    int maps = 0; // карт переведено
    std::vector<std::string> files; // изменённые файлы (в том числе новые и удалённый tilesets.json)
    // Не переведено, ничего не изменено: размер тайла не 48, тайлсет больше 10 кусков 64×64, на слое больше
    // 16 назначений, файл не разбирается…
    std::string error;
};
// Перевести тайлсеты и карты; всё — в транзакции edit (отмена — одним шагом). Без tilesets.json ничего не делает.
TilesetMigration migrateLegacyTilesets(EditorProject& project, Transaction& edit);

// Части перевода (для тестов): тайлмап из записи старого тайлсета и карта старого формата в версию 3 по
// переведённым тайлсетам. Пустая строка — без ошибок.
struct LegacyTileset {
    data::TilemapDef tilemap;
    std::map<int, data::EventTileRef> tiles; // номер старого тайла → тайл (ячейка тайлсета или анитайл)
    std::map<int, int> autotiles; // ID старого набора → ID автотайла (тот же)
};
[[nodiscard]] std::string convertLegacyTileset(const JsonDocument& tileset, LegacyTileset& out);
[[nodiscard]] std::string convertLegacyMap(JsonDocument& map, const std::map<std::string, LegacyTileset>& tilesets);

} // namespace rccfrg::editor
