#include <rccfrg/render/glyph_atlas.hpp>

#include <algorithm>
#include <tuple>

namespace rccfrg::render {

GlyphAtlas::GlyphAtlas() : GlyphAtlas(Config{}) {}

GlyphAtlas::GlyphAtlas(const Config& config) : m_config(config) {
    m_config.pageSize = std::max(1, m_config.pageSize);
    m_config.maxPages = std::max(1, m_config.maxPages);
    m_config.padding = std::max(0, m_config.padding);
}

int GlyphAtlas::shelfHeight(int height) noexcept {
    return height <= 64 ? (height + 3) / 4 * 4 : (height + 7) / 8 * 8;
}

const GlyphAtlas::Glyph* GlyphAtlas::find(std::uint64_t key, std::uint64_t frame) {
    const auto found = m_glyphs.find(key);
    if (found == m_glyphs.end()) {
        return nullptr;
    }
    const Entry& entry = found->second;
    if (entry.shelf >= 0) {
        Shelf& shelf =
            m_pages[static_cast<std::size_t>(entry.glyph.page)].shelves[static_cast<std::size_t>(entry.shelf)];
        shelf.lastUsed = std::max(shelf.lastUsed, frame);
    }
    return &entry.glyph;
}

GlyphAtlas::Insert GlyphAtlas::insert(std::uint64_t key, int width, int height, int left, int top, std::uint64_t frame,
                                      std::uint64_t protectFrom, int group) {
    Insert result;
    if (const Glyph* existing = find(key, frame)) {
        result.glyph = existing;
        return result;
    }
    if (width <= 0 || height <= 0) {
        Entry& entry = m_glyphs[key];
        entry.glyph = {-1, {}, left, top};
        result.glyph = &entry.glyph;
        return result;
    }
    const int padding = m_config.padding;
    const int needWidth = width + padding;
    const int needHeight = shelfHeight(height + padding);
    if (needWidth + padding > m_config.pageSize || needHeight + padding > m_config.pageSize) {
        return result; // больше страницы
    }
    const auto groupPages = [&](auto fn) -> bool {
        for (std::size_t page = 0; page < m_pages.size(); ++page) {
            if (m_pages[page].group == group && fn(static_cast<int>(page))) {
                return true;
            }
        }
        return false;
    };

    // 1. Полка того же класса высоты с местом.
    groupPages([&](int page) {
        std::vector<Shelf>& shelves = m_pages[static_cast<std::size_t>(page)].shelves;
        for (std::size_t shelf = 0; shelf < shelves.size(); ++shelf) {
            if (shelves[shelf].height == needHeight && shelves[shelf].x + needWidth <= m_config.pageSize) {
                result.glyph = place(key, page, static_cast<int>(shelf), width, height, left, top, frame);
                return true;
            }
        }
        return false;
    });
    if (result.glyph != nullptr) {
        return result;
    }
    // 2. Новая полка в свободной части страницы.
    if (groupPages([&](int page) {
            if (const std::optional<int> shelf = newShelf(page, needHeight)) {
                result.glyph = place(key, page, *shelf, width, height, left, top, frame);
                return true;
            }
            return false;
        })) {
        return result;
    }
    // 3. Давно не нужные полки; 4. новая страница; 5. любые полки не из кадров в полёте.
    std::optional<Run> victim;
    if (frame >= m_config.oldAge) {
        victim = oldestRun(group, needHeight, std::min(frame - m_config.oldAge + 1, protectFrom));
    }
    if (!victim) {
        if (const int page = addPage(group); page >= 0) {
            if (const std::optional<int> shelf = newShelf(page, needHeight)) {
                result.glyph = place(key, page, *shelf, width, height, left, top, frame);
            }
            return result;
        }
    }
    if (!victim) {
        victim = oldestRun(group, needHeight, protectFrom);
    }
    if (!victim) {
        return result;
    }
    const auto [shelf, cleared] = evict(*victim, needHeight);
    result.clearedPage = victim->page;
    result.cleared = cleared;
    result.glyph = place(key, victim->page, shelf, width, height, left, top, frame);
    return result;
}

int GlyphAtlas::addPage(int group) {
    // Предел страниц — у каждой группы свой: SDF-глифы не отнимают страниц у растровых и наоборот.
    const auto count =
        std::count_if(m_pages.begin(), m_pages.end(), [group](const Page& page) { return page.group == group; });
    if (count >= m_config.maxPages) {
        return -1;
    }
    Page fresh;
    fresh.group = group;
    m_pages.push_back(std::move(fresh));
    return static_cast<int>(m_pages.size()) - 1;
}

GlyphAtlas::Stats GlyphAtlas::stats() const noexcept {
    return {m_rasterGlyphs, static_cast<int>(m_pages.size()), m_evicted};
}

const GlyphAtlas::Glyph* GlyphAtlas::place(std::uint64_t key, int page, int shelf, int width, int height, int left,
                                           int top, std::uint64_t frame) {
    Shelf& target = m_pages[static_cast<std::size_t>(page)].shelves[static_cast<std::size_t>(shelf)];
    Entry& entry = m_glyphs[key];
    entry.glyph = {page, {target.x, target.y, width, height}, left, top};
    entry.shelf = shelf;
    target.x += width + m_config.padding;
    target.lastUsed = std::max(target.lastUsed, frame);
    target.keys.push_back(key);
    ++m_rasterGlyphs;
    return &entry.glyph;
}

std::optional<int> GlyphAtlas::newShelf(int page, int height) {
    Page& target = m_pages[static_cast<std::size_t>(page)];
    if (target.nextY == 0) {
        target.nextY = m_config.padding;
    }
    if (target.nextY + height > m_config.pageSize) {
        return std::nullopt;
    }
    Shelf shelf;
    shelf.y = target.nextY;
    shelf.height = height;
    shelf.x = m_config.padding;
    target.shelves.push_back(std::move(shelf));
    target.nextY += height;
    return static_cast<int>(target.shelves.size()) - 1;
}

std::optional<GlyphAtlas::Run> GlyphAtlas::oldestRun(int group, int height, std::uint64_t before) const {
    std::optional<Run> best;
    std::tuple<std::uint64_t, int> bestOrder{};
    std::vector<int> order;
    for (std::size_t page = 0; page < m_pages.size(); ++page) {
        if (m_pages[page].group != group) {
            continue;
        }
        const std::vector<Shelf>& shelves = m_pages[page].shelves;
        // Полки сверху вниз (после слияний порядок в списке и на странице расходится).
        order.clear();
        for (std::size_t shelf = 0; shelf < shelves.size(); ++shelf) {
            if (shelves[shelf].height > 0) {
                order.push_back(static_cast<int>(shelf));
            }
        }
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return shelves[static_cast<std::size_t>(a)].y < shelves[static_cast<std::size_t>(b)].y;
        });
        // От каждой полки — самый короткий ряд подряд нужной высоты из свободных полок.
        for (std::size_t first = 0; first < order.size(); ++first) {
            int total = 0;
            std::uint64_t newest = 0;
            std::size_t last = first;
            for (; last < order.size(); ++last) {
                const Shelf& shelf = shelves[static_cast<std::size_t>(order[last])];
                if (!shelf.keys.empty()) {
                    if (shelf.lastUsed >= before) {
                        break;
                    }
                    newest = std::max(newest, shelf.lastUsed);
                }
                total += shelf.height;
                if (total >= height) {
                    break;
                }
            }
            if (last >= order.size() || total < height) {
                continue;
            }
            // Самый старый ряд, из равных — самый низкий: меньше места пропадает.
            const std::tuple<std::uint64_t, int> candidate{newest, total};
            if (!best || candidate < bestOrder) {
                Run run;
                run.page = static_cast<int>(page);
                run.shelves.assign(order.begin() + static_cast<std::ptrdiff_t>(first),
                                   order.begin() + static_cast<std::ptrdiff_t>(last) + 1);
                run.height = total;
                best = std::move(run);
                bestOrder = candidate;
            }
        }
    }
    return best;
}

std::pair<int, PixelRect> GlyphAtlas::evict(const Run& run, int height) {
    std::vector<Shelf>& shelves = m_pages[static_cast<std::size_t>(run.page)].shelves;
    const int top = shelves[static_cast<std::size_t>(run.shelves.front())].y;
    for (const int index : run.shelves) {
        Shelf& shelf = shelves[static_cast<std::size_t>(index)];
        for (const std::uint64_t key : shelf.keys) {
            m_glyphs.erase(key);
        }
        m_evicted += shelf.keys.size();
        m_rasterGlyphs -= std::min(m_rasterGlyphs, shelf.keys.size());
        shelf.keys.clear();
        shelf.x = m_config.padding;
        shelf.height = 0;
    }
    // Остаток ниже 4 пикселей пустой полкой не станет — он у новой полки.
    const int rest = run.height - height < 4 ? 0 : run.height - height;
    Shelf& first = shelves[static_cast<std::size_t>(run.shelves.front())];
    first.y = top;
    first.height = run.height - rest;
    if (rest > 0) {
        // Остаток — пустая полка: место в списке — от второй полки ряда или от слитой раньше.
        int index = run.shelves.size() > 1 ? run.shelves[1] : -1;
        if (index < 0) {
            const auto free =
                std::find_if(shelves.begin(), shelves.end(), [](const Shelf& s) { return s.height == 0; });
            if (free != shelves.end()) {
                index = static_cast<int>(free - shelves.begin());
            } else {
                shelves.emplace_back();
                index = static_cast<int>(shelves.size()) - 1;
            }
        }
        Shelf& remainder = shelves[static_cast<std::size_t>(index)];
        remainder.y = top + first.height;
        remainder.height = rest;
        remainder.x = m_config.padding;
        remainder.lastUsed = 0;
    }
    return {run.shelves.front(), {0, top, m_config.pageSize, run.height}};
}

} // namespace rccfrg::render
