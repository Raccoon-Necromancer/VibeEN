#pragma once

// Перевод проекта в новый формат данных. Пока один перевод — снаряжение по видам (M5d): до M5d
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

} // namespace rccfrg::editor
