#include <rccfrg/gameplay/tile_atlas.hpp>

#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/message.hpp>

#include <algorithm>
#include <cstring>

namespace rccfrg::gameplay {

namespace {

// Скопировать ячейку (sx, sy) изображения source в (dx, dy) страницы page с рамкой в 1 пиксель из краёв.
void copyCell(const render::Image& source, int sx, int sy, render::Image& page, int dx, int dy) {
    constexpr int size = data::kTileSize;
    const auto at = [](const render::Image& image, int x, int y) {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4U;
    };
    for (int y = -1; y <= size; ++y) {
        const int fromY = sy + std::clamp(y, 0, size - 1);
        for (int x = -1; x <= size; ++x) {
            const int fromX = sx + std::clamp(x, 0, size - 1);
            std::memcpy(&page.pixels[at(page, dx + x, dy + y)], &source.pixels[at(source, fromX, fromY)], 4);
        }
    }
}

} // namespace

TileAtlasImage buildTileAtlas(const data::MapTileTable& table, std::span<const render::Image* const> images) {
    TileAtlasImage atlas;
    const std::vector<data::ImageCell>& cells = table.cells();
    const auto count = static_cast<int>(cells.size());
    const int perPage = kAtlasPageCells * kAtlasPageCells;
    for (int first = 0; first < count; first += perPage) {
        const int onPage = std::min(perPage, count - first);
        const int columns = std::min(onPage, kAtlasPageCells);
        const int rows = (onPage + columns - 1) / columns;
        render::Image page;
        page.width = columns * kAtlasCellStride;
        page.height = rows * kAtlasCellStride;
        page.pixels.assign(static_cast<std::size_t>(page.width) * static_cast<std::size_t>(page.height) * 4U, 0);
        atlas.pages.push_back(std::move(page));
    }
    std::vector<bool> reported(table.images().size(), false);
    atlas.slots.reserve(cells.size());
    // Ячейки проверяются по порядку (ошибки — в порядке ячеек), а копируются параллельно (M12d): каждая — в своё
    // место страницы.
    struct Copy {
        const render::Image* source = nullptr;
        int x = 0;
        int y = 0;
        int page = 0;
        AtlasSlot slot;
    };
    std::vector<Copy> copies;
    copies.reserve(cells.size());
    for (int index = 0; index < count; ++index) {
        const int pageIndex = index / perPage;
        const int onPage = index % perPage;
        const int columns = atlas.pages[static_cast<std::size_t>(pageIndex)].width / kAtlasCellStride;
        const AtlasSlot slot{pageIndex, (onPage % columns) * kAtlasCellStride + 1,
                             (onPage / columns) * kAtlasCellStride + 1};
        atlas.slots.push_back(slot);

        const data::ImageCell& cell = cells[static_cast<std::size_t>(index)];
        const auto imageIndex = static_cast<std::size_t>(cell.image);
        const data::MasterImage& master = table.images()[imageIndex];
        const render::Image* source = imageIndex < images.size() ? images[imageIndex] : nullptr;
        if (source == nullptr) {
            if (!reported[imageIndex]) {
                reported[imageIndex] = true;
                atlas.errors.push_back(
                    core::msg("atlas.noImage", "{0}: изображение мастер-файла не прочитано", master.path));
            }
            continue;
        }
        const int columnsInImage = data::masterColumns(master, source->width);
        const int rowsInImage = data::masterRows(master, source->height);
        if (cell.column >= columnsInImage || cell.row >= rowsInImage) {
            atlas.errors.push_back(core::msg(
                "atlas.cellOutside", "{0}: ячейки ({1}, {2}) нет — в изображении {3}×{4} ячеек по {5} пикселей",
                master.path, cell.column, cell.row, columnsInImage, rowsInImage, data::kTileSize));
            continue;
        }
        copies.push_back(
            {source, data::masterCellX(master, cell.column), data::masterCellY(master, cell.row), pageIndex, slot});
    }
    core::jobs().parallelFor(copies.size(), 256, [&](std::size_t begin, std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
            const Copy& copy = copies[index];
            copyCell(*copy.source, copy.x, copy.y, atlas.pages[static_cast<std::size_t>(copy.page)], copy.slot.x,
                     copy.slot.y);
        }
    });
    return atlas;
}

render::RectF TileAtlas::cellRect(int cell) const noexcept {
    if (cell < 0 || static_cast<std::size_t>(cell) >= slots.size()) {
        return {};
    }
    const AtlasSlot& slot = slots[static_cast<std::size_t>(cell)];
    return {static_cast<float>(slot.x), static_cast<float>(slot.y), static_cast<float>(data::kTileSize),
            static_cast<float>(data::kTileSize)};
}

int TileAtlas::pageOf(int cell) const noexcept {
    if (cell < 0 || static_cast<std::size_t>(cell) >= slots.size()) {
        return -1;
    }
    return slots[static_cast<std::size_t>(cell)].page;
}

TileAtlas uploadTileAtlas(render::Renderer& renderer, const TileAtlasImage& image, render::TextureFilter filter) {
    TileAtlas atlas;
    atlas.slots = image.slots;
    for (const render::Image& page : image.pages) {
        atlas.pages.push_back(renderer.createTexture(page, filter));
    }
    return atlas;
}

void destroyTileAtlas(render::Renderer& renderer, TileAtlas& atlas) {
    for (render::Texture& page : atlas.pages) {
        if (page.valid()) {
            renderer.destroyTexture(page);
        }
    }
    atlas = {};
}

} // namespace rccfrg::gameplay
