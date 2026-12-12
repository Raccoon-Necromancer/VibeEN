#pragma once

// Таблица тайлов карты (M11a): во что разворачивается каждый код клетки слоя (map.hpp) по назначениям
// слоя и тайлмапам карты — свойства тайла (проходимость) и ячейки мастер-файлов (отрисовка, атлас карты).
// Общая для игры (проходимость, графика) и окна карты редактора. Одинаковые тайлы разных слоёв — один
// тайл таблицы; одинаковые ячейки мастер-файлов разных тайлмапов — одна ячейка таблицы.

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rccfrg::data {

// Тайл таблицы: тайл палитры тайлсета, автотайл, анитайл или часть тенетайла.
struct TableTile {
    CellKind kind = CellKind::Tile;
    TileProps props;
    int frames = 1; // кадров (у тайла — 1)
    int frameTime = 1; // шагов логики на кадр
    // Часть тенетайла (доработка M13d): столбец и строка части в мультитайле и его размер в клетках. У остальных —
    // одна часть 1 × 1.
    int partColumn = 0;
    int partRow = 0;
    int partsWide = 1;
    int partsHigh = 1;
    // Рисуется с персонажами по основанию, а не мешем слоя (последние штрихи M13d): часть тенетайла, автотайл или
    // анитайл с тенью.
    bool standing = false;
    // Отбрасывает тень: часть тенетайла с флажком тени (по умолчанию), автотайл или анитайл с тенью.
    bool shadow = false;
    // Ячейки (номера в MapTileTable::cells()): тайл — одна; автотайл — по 6 на кадр (блок 2×3 построчно);
    // анитайл — по одной на кадр.
    std::vector<int> cells;

    // Кадр в момент time (шаги логики, 60 в секунду).
    [[nodiscard]] int frameAt(std::uint64_t time) const noexcept {
        return frames <= 1 ? 0
                           : static_cast<int>(time / static_cast<std::uint64_t>(frameTime) %
                                              static_cast<std::uint64_t>(frames));
    }
    // Ячейка кадра frame: у тайла и анитайла — сама ячейка кадра.
    [[nodiscard]] int frameCell(int frame) const noexcept {
        return cells.empty() ? -1 : cells[static_cast<std::size_t>(frame) % cells.size()];
    }
    // Ячейка блока автотайла: кадр frame, столбец 0–1, строка 0–2.
    [[nodiscard]] int blockCell(int frame, int column, int row) const noexcept {
        const int index = (frame * kAutotileBlockColumns * kAutotileBlockRows) + (row * kAutotileBlockColumns) + column;
        return index >= 0 && static_cast<std::size_t>(index) < cells.size() ? cells[static_cast<std::size_t>(index)]
                                                                            : -1;
    }
};

class MapTileTable {
public:
    // Что попадает в таблицу (и в атлас карты): Used — только то, что нарисовано на слоях, и тайлы событий
    // (игра: в памяти только нужное); Assigned — всё, что назначено слоям (редактор: рисование кистью
    // таблицу не перестраивает), и тайлы событий.
    enum class Scope : std::uint8_t { Used, Assigned };

    MapTileTable() = default;
    // Назначения и тайлы событий, которых нет в тайлмапах, в таблицу не попадают: такие клетки пусты
    // (ошибку показывает validateMapTiles).
    MapTileTable(const MapDef& map, const TilemapDatabase& tilemaps, Scope scope);

    // Мастер-файлы всех тайлмапов карты без повторов.
    [[nodiscard]] const std::vector<MasterImage>& images() const noexcept { return m_images; }
    // Ячейки мастер-файлов (image — номер в images()).
    [[nodiscard]] const std::vector<ImageCell>& cells() const noexcept { return m_cells; }
    [[nodiscard]] const std::vector<TableTile>& tiles() const noexcept { return m_tiles; }

    // Тайл кода клетки code слоя layer; -1 — пусто, или назначения нет, или (Scope::Used) клетка не была
    // нарисована при построении.
    [[nodiscard]] int tileOf(std::size_t layer, int code) const noexcept;
    [[nodiscard]] const TableTile* tile(std::size_t layer, int code) const noexcept;
    [[nodiscard]] const TableTile* tile(int index) const noexcept {
        return index >= 0 && static_cast<std::size_t>(index) < m_tiles.size()
                   ? &m_tiles[static_cast<std::size_t>(index)]
                   : nullptr;
    }
    // Тайл графики события; -1 — нет.
    [[nodiscard]] int eventTile(const EventTileRef& ref) const noexcept;

private:
    struct SlotTiles {
        // Столбцов палитры тайлсета; у тенетайла — 8 (части — строка · 8 + столбец).
        int columns = 0;
        std::vector<int> tiles; // ячейка палитры (строка · columns + столбец) → тайл; у автотайла и анитайла — один
    };
    struct LayerTiles {
        std::vector<SlotTiles> tilesets;
        std::vector<int> autotiles;
        std::vector<int> anitiles;
        std::vector<SlotTiles> shadowtiles;
    };
    struct EventTile {
        EventTileRef ref;
        int tile = -1;
    };

    std::vector<MasterImage> m_images;
    std::vector<ImageCell> m_cells;
    std::vector<TableTile> m_tiles;
    std::vector<LayerTiles> m_layers;
    std::vector<EventTile> m_events;
};

} // namespace rccfrg::data
