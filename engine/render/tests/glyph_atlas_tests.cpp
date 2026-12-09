#include <rccfrg/render/glyph_atlas.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

using namespace rccfrg::render;

namespace {

// Страница 32×32: полки высоты 12 (глиф 10 + отступ), по две на странице, по два глифа 14 px на полке.
GlyphAtlas::Config smallAtlas(int maxPages = 2, std::uint64_t oldAge = 10) {
    GlyphAtlas::Config config;
    config.pageSize = 32;
    config.maxPages = maxPages;
    config.padding = 1;
    config.oldAge = oldAge;
    return config;
}

const GlyphAtlas::Glyph* put(GlyphAtlas& atlas, std::uint64_t key, std::uint64_t frame,
                             GlyphAtlas::Insert* out = nullptr) {
    const std::uint64_t protectFrom = frame > 0 ? frame - 1 : 0; // два кадра в полёте
    const GlyphAtlas::Insert result = atlas.insert(key, 14, 10, 1, 9, frame, protectFrom);
    if (out != nullptr) {
        *out = result;
    }
    return result.glyph;
}

} // namespace

TEST_CASE("Атлас глифов: полки по классу высоты") {
    GlyphAtlas::Config config;
    config.pageSize = 64;
    config.maxPages = 1;
    GlyphAtlas atlas(config);
    CHECK(GlyphAtlas::shelfHeight(11) == 12);
    CHECK(GlyphAtlas::shelfHeight(12) == 12);
    CHECK(GlyphAtlas::shelfHeight(65) == 72);

    const GlyphAtlas::Glyph* a = atlas.insert(1, 20, 10, 2, 8, 1, 0).glyph;
    REQUIRE(a != nullptr);
    CHECK(a->page == 0);
    CHECK(a->rect == PixelRect{1, 1, 20, 10});
    CHECK(a->left == 2);
    CHECK(a->top == 8);
    const GlyphAtlas::Glyph* b = atlas.insert(2, 20, 10, 0, 0, 1, 0).glyph;
    REQUIRE(b != nullptr);
    CHECK(b->rect == PixelRect{22, 1, 20, 10}); // 1 + 20 + отступ
    // Глиф пониже, но того же класса высоты, — на ту же полку.
    const GlyphAtlas::Glyph* c = atlas.insert(3, 10, 9, 0, 0, 1, 0).glyph;
    REQUIRE(c != nullptr);
    CHECK(c->rect.y == 1);
    // Другой класс высоты — своя полка ниже.
    const GlyphAtlas::Glyph* tall = atlas.insert(4, 10, 20, 0, 0, 1, 0).glyph;
    REQUIRE(tall != nullptr);
    CHECK(tall->rect == PixelRect{1, 13, 10, 20});

    // Пробел — без места в атласе, повторная вставка находит тот же глиф.
    const GlyphAtlas::Glyph* space = atlas.insert(5, 0, 0, 0, 0, 1, 0).glyph;
    REQUIRE(space != nullptr);
    CHECK(space->page < 0);
    CHECK(atlas.insert(1, 20, 10, 2, 8, 1, 0).glyph == a);
    CHECK(atlas.find(5, 1) == space);
    // Больше страницы — места нет.
    CHECK(atlas.insert(6, 100, 5, 0, 0, 1, 0).glyph == nullptr);
    CHECK(atlas.stats().glyphs == 4);
    CHECK(atlas.stats().pages == 1);
}

TEST_CASE("Атлас глифов: давно не нужная полка вытесняется раньше новой страницы") {
    GlyphAtlas atlas(smallAtlas());
    for (std::uint64_t key = 1; key <= 4; ++key) {
        REQUIRE(put(atlas, key, 1) != nullptr);
    }
    // Ключи 3 и 4 (вторая полка) показывались недавно.
    CHECK(atlas.find(3, 15) != nullptr);

    GlyphAtlas::Insert placed;
    const GlyphAtlas::Glyph* e = put(atlas, 5, 20, &placed);
    REQUIRE(e != nullptr);
    CHECK(e->page == 0);
    CHECK(e->rect.y == 1); // на месте первой полки
    CHECK(placed.clearedPage == 0);
    CHECK(placed.cleared == PixelRect{0, 1, 32, 12});
    CHECK(atlas.find(1, 20) == nullptr); // вытеснены — растеризуются заново при следующем показе
    CHECK(atlas.find(2, 20) == nullptr);
    CHECK(atlas.find(4, 20) != nullptr);
    CHECK(atlas.stats().evicted == 2);
    CHECK(atlas.stats().pages == 1);
    CHECK(atlas.stats().glyphs == 3);
}

TEST_CASE("Атлас глифов: новая страница, глифы кадров в полёте не вытесняются") {
    GlyphAtlas atlas(smallAtlas());
    for (std::uint64_t key = 1; key <= 4; ++key) {
        REQUIRE(put(atlas, key, 5) != nullptr);
    }
    // Давно не нужных полок нет — вторая страница.
    for (std::uint64_t key = 5; key <= 8; ++key) {
        const GlyphAtlas::Glyph* glyph = put(atlas, key, 6);
        REQUIRE(glyph != nullptr);
        CHECK(glyph->page == 1);
    }
    CHECK(atlas.stats().pages == 2);

    // Страниц больше нет: вытесняются полки кадра 5 (GPU их уже не читает), но не кадров 6 и 7.
    GlyphAtlas::Insert placed;
    for (std::uint64_t key = 9; key <= 12; ++key) {
        REQUIRE(put(atlas, key, 7, &placed) != nullptr);
        CHECK(placed.glyph->page == 0);
    }
    CHECK(atlas.find(1, 7) == nullptr);
    CHECK(atlas.find(5, 7) != nullptr); // показ в кадре 7 защищает полку глифов 5 и 6
    CHECK(put(atlas, 13, 7) == nullptr); // всё занято кадрами в полёте
    CHECK(atlas.stats().evicted == 4);

    // Кадр 8: кадр 6 закончен — его полка (глифы 7 и 8) освобождается, полка глифов 5 и 6 — нет.
    const GlyphAtlas::Glyph* late = put(atlas, 13, 8);
    REQUIRE(late != nullptr);
    CHECK(late->page == 1);
    CHECK(atlas.find(7, 8) == nullptr);
    CHECK(atlas.find(5, 8) != nullptr);
    CHECK(atlas.stats().pages == 2);
}

TEST_CASE("Атлас глифов: низкие полки сливаются под крупный глиф, остаток — пустая полка") {
    GlyphAtlas atlas(smallAtlas(1));
    // Мелкий текст: полки высоты 8 (y = 1, 9, 17), по два глифа.
    for (std::uint64_t key = 1; key <= 6; ++key) {
        REQUIRE(atlas.insert(key, 14, 4, 0, 4, 1, 0).glyph != nullptr);
    }
    // Крупный глиф (полка 16): две верхние полки освобождаются вместе.
    GlyphAtlas::Insert placed = atlas.insert(7, 14, 14, 0, 14, 5, 4);
    REQUIRE(placed.glyph != nullptr);
    CHECK(placed.glyph->rect == PixelRect{1, 1, 14, 14});
    CHECK(placed.cleared == PixelRect{0, 1, 32, 16});
    CHECK(atlas.find(1, 5) == nullptr);
    CHECK(atlas.find(4, 5) == nullptr);
    CHECK(atlas.find(5, 5) != nullptr);
    CHECK(atlas.stats().evicted == 4);

    // Глиф пониже (полка 12) на месте полки 16: остаток 4 — пустая полка ниже.
    placed = atlas.insert(8, 14, 10, 0, 10, 20, 19);
    REQUIRE(placed.glyph != nullptr);
    CHECK(placed.glyph->rect == PixelRect{1, 1, 14, 10});
    CHECK(placed.cleared == PixelRect{0, 1, 32, 16});
    placed = atlas.insert(9, 14, 10, 0, 10, 20, 19);
    REQUIRE(placed.glyph != nullptr);
    CHECK(placed.glyph->rect == PixelRect{16, 1, 14, 10}); // та же полка
    CHECK(placed.clearedPage < 0);
    // Следующему — пустой остаток вместе с полкой 8 под ним.
    placed = atlas.insert(10, 14, 10, 0, 10, 20, 19);
    REQUIRE(placed.glyph != nullptr);
    CHECK(placed.glyph->rect == PixelRect{1, 13, 14, 10});
    CHECK(placed.cleared == PixelRect{0, 13, 32, 12});
    CHECK(atlas.find(5, 20) == nullptr);
    CHECK(atlas.find(8, 20) != nullptr);
}

TEST_CASE("Атлас глифов: 5000 разных глифов, места хватает всегда") {
    // Как стресс CI: по 100 новых глифов CJK 32 px за кадр. В 4 страницы 1024×1024 их помещается около 4000 —
    // дальше вытесняются полки прошлых кадров.
    GlyphAtlas atlas;
    std::vector<std::uint64_t> keys;
    for (std::uint64_t frame = 1; frame <= 50; ++frame) {
        for (int i = 0; i < 100; ++i) {
            const auto key = static_cast<std::uint64_t>(keys.size()) + 1;
            const int width = 26 + static_cast<int>(key % 5);
            const int height = 26 + static_cast<int>(key % 4);
            const GlyphAtlas::Glyph* glyph = atlas.insert(key, width, height, 1, 28, frame, frame - 1).glyph;
            REQUIRE(glyph != nullptr);
            CHECK(glyph->page < 4);
            keys.push_back(key);
        }
    }
    const GlyphAtlas::Stats stats = atlas.stats();
    CHECK(stats.pages == 4);
    CHECK(stats.evicted > 0);
    CHECK(stats.glyphs + stats.evicted == keys.size());

    // Глифы в атласе не перекрываются и не выходят за страницу.
    const int size = atlas.config().pageSize;
    const auto stride = static_cast<std::size_t>(size);
    std::vector<std::vector<std::uint8_t>> used(4, std::vector<std::uint8_t>(stride * stride));
    std::size_t present = 0;
    bool overlap = false;
    for (const std::uint64_t key : keys) {
        const GlyphAtlas::Glyph* glyph = atlas.find(key, 51);
        if (glyph == nullptr) {
            continue;
        }
        ++present;
        const PixelRect& rect = glyph->rect;
        REQUIRE(rect.x >= 1);
        REQUIRE(rect.y >= 1);
        REQUIRE(rect.x + rect.width < size);
        REQUIRE(rect.y + rect.height < size);
        for (int y = rect.y; y < rect.y + rect.height; ++y) {
            for (int x = rect.x; x < rect.x + rect.width; ++x) {
                std::uint8_t& cell = used[static_cast<std::size_t>(glyph->page)]
                                         [static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)];
                overlap = overlap || cell != 0;
                cell = 1;
            }
        }
    }
    CHECK_FALSE(overlap);
    CHECK(present == stats.glyphs);
    // Глифы последних кадров — на месте.
    CHECK(atlas.find(keys.back(), 51) != nullptr);
}

TEST_CASE("Атлас глифов: у растровых и SDF-глифов — свои страницы и свой предел (M13e)") {
    // По одной странице на группу: 4 глифа 14×10 на странице 32×32.
    GlyphAtlas atlas(smallAtlas(1));
    CHECK(atlas.addPage(0) == 0); // первая страница растровых глифов — заранее
    CHECK(atlas.addPage(0) == -1); // предел группы
    CHECK(atlas.pageCount() == 1);

    const std::uint64_t frame = 100;
    for (std::uint64_t key = 1; key <= 4; ++key) {
        const GlyphAtlas::Glyph* glyph = put(atlas, key, frame);
        REQUIRE(glyph != nullptr);
        CHECK(glyph->page == 0);
    }
    // SDF-глиф не ложится на страницу растровых, а получает свою, хотя растровые уже упёрлись в предел.
    const GlyphAtlas::Glyph* sdf = atlas.insert(1000, 14, 10, 0, 0, frame, frame - 1, /*group=*/1).glyph;
    REQUIRE(sdf != nullptr);
    CHECK(sdf->page == 1);
    CHECK(atlas.pageGroup(1) == 1);
    CHECK(atlas.pageCount() == 2);
    // Пятый растровый глиф не вытесняет SDF-полки: страница растровых полна глифами кадров в полёте.
    CHECK(put(atlas, 5, frame) == nullptr);
    CHECK(atlas.find(1000, frame) != nullptr);
}
