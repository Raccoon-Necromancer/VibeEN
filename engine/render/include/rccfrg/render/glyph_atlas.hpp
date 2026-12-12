#pragma once

// Раскладка атласа глифов с вытеснением (шаг M13b, решение 10 плана M13). Только места и учёт — без пикселей
// и без GPU: страницы-текстуры и растры держит TextRenderer.
//
// Страница делится на полки: строки одной высоты, глифы на полке — слева направо. Высота полки — класс высоты
// глифа (кратна 4 пикселям, выше 64 — 8), поэтому глифы одного размера шрифта ложатся на несколько общих полок,
// и полка освобождается целиком, без дыр. У полки — номер кадра, в котором её глиф показывали последним.
//
// Куда новый глиф:
//   1. полка его класса высоты с местом;
//   2. новая полка в свободной части страницы;
//   3. давно не нужная полка (не показывалась oldAge кадров) — освобождается, её глифы растеризуются заново
//      при следующем показе;
//   4. новая страница (до maxPages в группе);
//   5. любая полка, не задетая кадрами в полёте (последний показ раньше protectFrom), — самая старая.
// Освобождаемое место — полка или несколько соседних полок подряд (низкие полки мелкого текста сливаются под
// крупный глиф); лишняя высота остаётся пустой полкой. Если места нет и так (все полки — в кадрах в полёте, или
// глиф больше страницы), строка рисуется без глифа.
//
// Группа страницы — какие глифы на ней: растровые (0) и, с M13e, SDF (1) — со своим фильтром и шейдером. Полки ищутся
// и вытесняются только в страницах своей группы, предел maxPages — у каждой группы свой.

#include <rccfrg/render/viewport.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace rccfrg::render {

class GlyphAtlas {
public:
    struct Config {
        int pageSize = 1024;
        int maxPages = 4; // в каждой группе
        int padding = 1; // пустые пиксели между глифами и у края страницы
        std::uint64_t oldAge = 120; // через сколько кадров без показа полка «давно не нужна»
    };

    // Глиф в атласе. page < 0 — глиф без растра (пробел): места не занимает и не вытесняется.
    struct Glyph {
        int page = -1;
        PixelRect rect;
        int left = 0;
        int top = 0;
    };

    struct Insert {
        const Glyph* glyph = nullptr; // nullptr — места нет
        // Освобождённая под глиф полка: её область страницы clearedPage нужно очистить (старые растры).
        int clearedPage = -1;
        PixelRect cleared;
    };

    struct Stats {
        std::size_t glyphs = 0; // глифов с растром в атласе сейчас
        int pages = 0;
        std::uint64_t evicted = 0; // глифов, вытесненных с создания атласа
    };

    GlyphAtlas();
    explicit GlyphAtlas(const Config& config);

    // Глиф по ключу; показ отмечается в его полке кадром frame. nullptr — глифа в атласе нет.
    [[nodiscard]] const Glyph* find(std::uint64_t key, std::uint64_t frame);

    // Место под глиф width × height (без отступа) в странице группы group. frame — текущий кадр, protectFrom —
    // первый кадр, который GPU ещё может читать (полки с показом в нём и позже не вытесняются).
    [[nodiscard]] Insert insert(std::uint64_t key, int width, int height, int left, int top, std::uint64_t frame,
                                std::uint64_t protectFrom, int group = 0);

    // Пустая страница группы group заранее (TextRenderer создаёт текстуру первой страницы при запуске, а не посреди
    // кадра). Номер страницы; -1 — у группы уже maxPages страниц.
    int addPage(int group);

    [[nodiscard]] int pageCount() const noexcept { return static_cast<int>(m_pages.size()); }
    [[nodiscard]] int pageGroup(int page) const { return m_pages[static_cast<std::size_t>(page)].group; }
    [[nodiscard]] const Config& config() const noexcept { return m_config; }
    [[nodiscard]] Stats stats() const noexcept;

    // Класс высоты: высота полки для глифа высотой height (с отступом).
    [[nodiscard]] static int shelfHeight(int height) noexcept;

private:
    struct Shelf {
        int y = 0;
        int height = 0; // 0 — полки нет (слита с соседней), её место в списке займёт следующая
        int x = 0; // следующая свободная позиция
        std::uint64_t lastUsed = 0;
        std::vector<std::uint64_t> keys;
    };
    // Полки подряд по высоте страницы, которые освобождаются вместе.
    struct Run {
        int page = -1;
        std::vector<int> shelves; // сверху вниз
        int height = 0;
    };
    struct Page {
        int group = 0;
        int nextY = 0; // начало свободной части
        std::vector<Shelf> shelves;
    };
    struct Entry {
        Glyph glyph;
        int shelf = -1;
    };

    const Glyph* place(std::uint64_t key, int page, int shelf, int width, int height, int left, int top,
                       std::uint64_t frame);
    std::optional<int> newShelf(int page, int height);
    // Самые старые полки подряд высотой не меньше height с показом раньше before (пустые — с любым).
    [[nodiscard]] std::optional<Run> oldestRun(int group, int height, std::uint64_t before) const;
    // Освободить полки: первая становится полкой высоты height, остаток — пустой полкой ниже. Возвращает номер
    // первой полки и очищаемую область.
    std::pair<int, PixelRect> evict(const Run& run, int height);

    Config m_config;
    std::vector<Page> m_pages;
    std::unordered_map<std::uint64_t, Entry> m_glyphs;
    std::size_t m_rasterGlyphs = 0;
    std::uint64_t m_evicted = 0;
};

} // namespace rccfrg::render
