#pragma once

// Автотайлы (M5e): набор — вода, дорожка, обрыв — рисуется одной кистью, а форма каждой клетки
// (середина, край, внешний и внутренний угол) подбирается по соседям при построении слоя — в игре и
// в окне карты редактора одинаково (решение 1 плана M5e). В клетке слоя карты хранится код набора,
// а не номер тайла.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace rccfrg::data {

struct MapDef;

// Раскладка набора в изображении тайлсета (решение 2 плана M5e).
enum class AutotileLayout : std::uint8_t {
    // Четвертинки: блок 2×3 тайла —
    //   строка 0: значок набора (палитра) | внутренние углы (четыре четвертинки);
    //   строки 1–2: рамка 2×2 — маленький «пруд»: внешние углы, края и середина.
    // Клетка собирается из четырёх четвертинок (тайл 48 → четвертинки 24×24) — так получаются все 47 форм.
    Quarters
};

// Набор автотайлов — элемент "autotiles" записи тайлсета (data/database/tilesets.json):
//
//   "autotiles": [ { "id": 1, "name": "Вода", "tile": 32, "layout": "quarters", "frames": 3, "frameTime": 20 } ]
//
// tile — левый верхний тайл блока; кадры анимации — такие же блоки правее (кадр k — через 2·k столбцов).
// Проходимость, закрытые стороны и terrain-тег клетки набора — свойства тайла tile ("tiles" тайлсета).
// Размер тайла тайлсета с наборами — чётный.
struct AutotileDef {
    int id = 0;
    std::string name;
    int tile = 0;
    AutotileLayout layout = AutotileLayout::Quarters;
    int frames = 1;
    // Длительность кадра в логических шагах (60 в секунду).
    int frameTime = 20;
};

inline constexpr int kAutotileBlockColumns = 2;
inline constexpr int kAutotileBlockRows = 3;
inline constexpr int kMaxAutotileId = 999;

// Код набора в клетке слоя карты: -1 - ID (-2 — набор 1, -3 — набор 2, …); -1 (kNoTile) — пусто.
[[nodiscard]] constexpr int autotileCode(int id) noexcept {
    return -1 - id;
}
[[nodiscard]] constexpr bool isAutotileCode(int value) noexcept {
    return value <= -2;
}
[[nodiscard]] constexpr int autotileIdOf(int code) noexcept {
    return -1 - code;
}

// Соседи клетки — биты маски. Бит стоит, если в соседней клетке тот же набор на том же слое или
// соседняя клетка за краем карты (решение 3 плана M5e: вода у края карты не рисует берег).
inline constexpr std::uint8_t kNeighborUp = 1U << 0U;
inline constexpr std::uint8_t kNeighborUpRight = 1U << 1U;
inline constexpr std::uint8_t kNeighborRight = 1U << 2U;
inline constexpr std::uint8_t kNeighborDownRight = 1U << 3U;
inline constexpr std::uint8_t kNeighborDown = 1U << 4U;
inline constexpr std::uint8_t kNeighborDownLeft = 1U << 5U;
inline constexpr std::uint8_t kNeighborLeft = 1U << 6U;
inline constexpr std::uint8_t kNeighborUpLeft = 1U << 7U;

// Четвертинка блока набора: столбец 0–3 и строка 0–5 в половинах тайла (блок 2×3 тайла — 4×6 четвертинок).
struct AutotileQuarter {
    int x = 0;
    int y = 0;

    friend bool operator==(const AutotileQuarter&, const AutotileQuarter&) = default;
};

// Четвертинки клетки по маске соседей: [0] — левая верхняя, [1] — правая верхняя, [2] — левая нижняя,
// [3] — правая нижняя. Каждая выбирается по соседу сверху или снизу, соседу слева или справа и соседу
// по диагонали между ними: оба сбоку чужие — внешний угол, один — край, оба свои — середина, если и по
// диагонали свой, иначе внутренний угол. Сосед по диагонали важен, только когда оба соседа сбоку свои.
[[nodiscard]] std::array<AutotileQuarter, 4> autotileQuarters(std::uint8_t neighbors) noexcept;

// Маска соседей клетки (x, y) сетки width × height (значения построчно): свои — клетки с тем же
// значением, что в (x, y), и клетки за краем.
[[nodiscard]] std::uint8_t autotileNeighbors(std::span<const int> cells, int width, int height, int x,
                                             int y) noexcept;
// То же для слоя layer карты.
[[nodiscard]] std::uint8_t autotileNeighbors(const MapDef& map, std::size_t layer, int x, int y) noexcept;

// Имя раскладки в файле ("quarters").
[[nodiscard]] const char* autotileLayoutName(AutotileLayout layout) noexcept;

} // namespace rccfrg::data
