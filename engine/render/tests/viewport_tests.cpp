// Примеры совпадают с таблицей в docs/decisions/0002-resolution-and-tiles.md.

#include <rccfrg/render/viewport.hpp>

#include <doctest/doctest.h>

using rccfrg::render::computeUiArea;
using rccfrg::render::computeViewport;
using rccfrg::render::defaultUiScale;
using rccfrg::render::PixelRect;
using rccfrg::render::UiArea;
using rccfrg::render::UiMetrics;
using rccfrg::render::Viewport;
using rccfrg::render::ViewportSettings;

namespace {

struct Expected {
    int screenWidth;
    int screenHeight;
    double scale;
    double visibleWidth;
    double visibleHeight;
};

constexpr double kTile = 48.0;

void checkFullScreen(const Expected& e) {
    CAPTURE(e.screenWidth);
    CAPTURE(e.screenHeight);
    const Viewport vp = computeViewport(e.screenWidth, e.screenHeight);

    // Экран в допустимом диапазоне пропорций: картинка занимает его целиком, полей нет.
    CHECK(vp.output.x == 0);
    CHECK(vp.output.y == 0);
    CHECK(vp.output.width == e.screenWidth);
    CHECK(vp.output.height == e.screenHeight);

    CHECK(vp.scale == doctest::Approx(e.scale).epsilon(1e-3));
    CHECK(vp.visibleWidth == doctest::Approx(e.visibleWidth).epsilon(1e-3));
    CHECK(vp.visibleHeight == doctest::Approx(e.visibleHeight).epsilon(1e-3));

    // Безопасная область 1280×720 видна всегда.
    CHECK(vp.visibleWidth >= 1280.0 - 1e-6);
    CHECK(vp.visibleHeight >= 720.0 - 1e-6);
}

} // namespace

TEST_CASE("16:9 — ровно безопасная область, 15 тайлов по вертикали") {
    checkFullScreen({1920, 1080, 1.5, 1280, 720});
    checkFullScreen({2560, 1440, 2.0, 1280, 720});
    checkFullScreen({3840, 2160, 3.0, 1280, 720});
    checkFullScreen({1280, 720, 1.0, 1280, 720});
    checkFullScreen({1366, 768, 1.0667, 1280.6, 720});

    const Viewport vp = computeViewport(1920, 1080);
    CHECK(vp.visibleHeight / kTile == doctest::Approx(15.0));
    CHECK(vp.visibleWidth / kTile == doctest::Approx(26.667).epsilon(1e-3));
}

TEST_CASE("16:10 и 4:3 — видимая область растёт по высоте") {
    checkFullScreen({1920, 1200, 1.5, 1280, 800});
    checkFullScreen({2560, 1600, 2.0, 1280, 800});
    checkFullScreen({2048, 1536, 1.6, 1280, 960});

    CHECK(computeViewport(2048, 1536).visibleHeight / kTile == doctest::Approx(20.0));
}

TEST_CASE("широкие мониторы и телефоны — видимая область растёт по ширине") {
    checkFullScreen({2560, 1080, 1.5, 1706.67, 720});
    checkFullScreen({3440, 1440, 2.0, 1720, 720});
    checkFullScreen({2400, 1080, 1.5, 1600, 720});
    checkFullScreen({2340, 1080, 1.5, 1560, 720});
    checkFullScreen({3200, 1440, 2.0, 1600, 720});
}

TEST_CASE("шире 2,4:1 — поля по бокам") {
    const Viewport vp = computeViewport(3840, 1080);
    CHECK(vp.output.width == 2592);
    CHECK(vp.output.height == 1080);
    CHECK(vp.output.x == 624);
    CHECK(vp.output.y == 0);
    CHECK(vp.scale == doctest::Approx(1.5));
    CHECK(vp.visibleWidth == doctest::Approx(1728.0));
    CHECK(vp.visibleHeight == doctest::Approx(720.0));
}

TEST_CASE("уже 4:3 — поля сверху и снизу") {
    const Viewport vp = computeViewport(1024, 1024);
    CHECK(vp.output.width == 1024);
    CHECK(vp.output.height == 768);
    CHECK(vp.output.x == 0);
    CHECK(vp.output.y == 128);
    CHECK(vp.scale == doctest::Approx(0.8));
    CHECK(vp.visibleWidth == doctest::Approx(1280.0));
    CHECK(vp.visibleHeight == doctest::Approx(960.0));
}

TEST_CASE("увеличение для режима «пиксель-арт» — ближайшее целое сверху") {
    CHECK(computeViewport(1280, 720).pixelArtPrescale == 1);
    CHECK(computeViewport(1920, 1080).pixelArtPrescale == 2);
    CHECK(computeViewport(2560, 1440).pixelArtPrescale == 2);
    CHECK(computeViewport(3840, 2160).pixelArtPrescale == 3);
    CHECK(computeViewport(1024, 1024).pixelArtPrescale == 1);
}

TEST_CASE("свёрнутое окно — пустая область вывода") {
    CHECK(computeViewport(0, 0).isEmpty());
    CHECK(computeViewport(1920, 0).isEmpty());
    CHECK(computeViewport(-1, 1080).isEmpty());
    CHECK_FALSE(computeViewport(1, 1).isEmpty());
}

TEST_CASE("промежуточная текстура мира — видимая область × целое увеличение") {
    using rccfrg::render::pixelArtTarget;
    using rccfrg::render::WorldTarget;

    const WorldTarget fullHd = pixelArtTarget(computeViewport(1920, 1080), 16384);
    CHECK(fullHd.prescale == 2);
    CHECK(fullHd.width == 2560);
    CHECK(fullHd.height == 1440);
    CHECK(fullHd.usedWidth == doctest::Approx(2560.0));

    // 1366×768: видимая область 1280,6 лп — текстура на пиксель шире используемой части.
    const WorldTarget laptop = pixelArtTarget(computeViewport(1366, 768), 16384);
    CHECK(laptop.prescale == 2);
    CHECK(laptop.width == 2562);
    CHECK(laptop.height == 1440);
    CHECK(laptop.usedWidth == doctest::Approx(2561.25).epsilon(1e-4));

    const WorldTarget phone = pixelArtTarget(computeViewport(2400, 1080), 16384);
    CHECK(phone.prescale == 2);
    CHECK(phone.width == 3200);
    CHECK(phone.height == 1440);

    const WorldTarget uhd = pixelArtTarget(computeViewport(3840, 2160), 16384);
    CHECK(uhd.prescale == 3);
    CHECK(uhd.width == 3840);
    CHECK(uhd.height == 2160);
}

TEST_CASE("промежуточная текстура мира — пределы GPU снижают увеличение") {
    using rccfrg::render::pixelArtTarget;

    // 4K: ×3 = 3840 не помещается в 2048, ×1 = 1280 помещается.
    const auto limited = pixelArtTarget(computeViewport(3840, 2160), 2048);
    CHECK(limited.prescale == 1);
    CHECK(limited.width == 1280);

    CHECK(pixelArtTarget(computeViewport(3840, 2160), 1000).isEmpty());
    CHECK(pixelArtTarget(computeViewport(0, 0), 16384).isEmpty());
}

TEST_CASE("область интерфейса — безопасная область, вырез камеры и масштаб UI") {
    // Телефон 2400×1080: видно 1600×720 лп, масштаб 1,5; безопасная область — 1920 px по центру.
    const Viewport phone = computeViewport(2400, 1080);
    UiMetrics metrics;
    UiArea area = computeUiArea(phone, metrics);
    CHECK(area.x == doctest::Approx(240.0f));
    CHECK(area.y == doctest::Approx(0.0f));
    CHECK(area.width == doctest::Approx(1920.0f));
    CHECK(area.height == doctest::Approx(1080.0f));
    CHECK(area.unit == doctest::Approx(1.5f));
    CHECK(area.logicalWidth() == doctest::Approx(1280.0f));
    CHECK(area.px(10.3f) == doctest::Approx(15.0f));

    // Масштаб UI 1,25 — те же пиксели, но лп интерфейса крупнее.
    metrics.scale = 1.25;
    area = computeUiArea(phone, metrics);
    CHECK(area.unit == doctest::Approx(1.875f));
    CHECK(area.logicalWidth() == doctest::Approx(1024.0f));
    CHECK(area.logicalHeight() == doctest::Approx(576.0f));

    // Широкий вырез камеры слева (300 px) срезает безопасную область.
    metrics.deviceSafeArea = PixelRect{300, 0, 2100, 1080};
    area = computeUiArea(phone, metrics);
    CHECK(area.x == doctest::Approx(300.0f));
    CHECK(area.width == doctest::Approx(1860.0f));
    // Узкий вырез внутри полей ничего не меняет.
    metrics.deviceSafeArea = PixelRect{120, 0, 2160, 1080};
    CHECK(computeUiArea(phone, metrics).x == doctest::Approx(240.0f));

    // Поля сверху и снизу: системная область — в координатах окна, UI — от угла области вывода.
    // Вывод 1000×750 с y = 125, масштаб 0,78125: безопасная область — y 94…656 от угла вывода.
    const Viewport tall = computeViewport(1000, 1000);
    metrics = {};
    metrics.deviceSafeArea = PixelRect{0, 300, 1000, 500}; // от угла вывода — 175…675
    area = computeUiArea(tall, metrics);
    CHECK(area.y == doctest::Approx(175.0f));
    CHECK(area.height == doctest::Approx(481.0f));

    // Вытянутый телефон: отступы сверху и снизу — зоны жестов, область их не учитывает; слева — да.
    metrics = {};
    metrics.deviceSafeArea = PixelRect{300, 110, 2000, 860};
    area = computeUiArea(phone, metrics);
    CHECK(area.y == doctest::Approx(0.0f));
    CHECK(area.height == doctest::Approx(1080.0f));
    CHECK(area.x == doctest::Approx(300.0f));

    CHECK(computeUiArea(computeViewport(0, 0), {}).width == doctest::Approx(0.0f));
}

TEST_CASE("масштаб UI по умолчанию — пункт не меньше 7 мм") {
    // 2400×1080 при 420 dpi: 56 лп × 1,5 = 84 px ≈ 5,1 мм → нужно ×1,4.
    CHECK(defaultUiScale(1.5, 420.0) == doctest::Approx(1.4));
    // Огромный экран — 1 (не меньше).
    CHECK(defaultUiScale(1.5, 96.0) == doctest::Approx(1.0));
    // Очень плотный маленький экран — не больше 1,5.
    CHECK(defaultUiScale(1.0, 600.0) == doctest::Approx(1.5));
    CHECK(defaultUiScale(1.5, 0.0) == doctest::Approx(1.0));
}

TEST_CASE("вывод на всё окно (редактор) — без полей, масштаб 1") {
    ViewportSettings settings;
    settings.fillWindow = true;
    const Viewport viewport = computeViewport(1000, 3000, settings);
    CHECK(viewport.output == PixelRect{0, 0, 1000, 3000});
    CHECK(viewport.scale == doctest::Approx(1.0));
    CHECK(viewport.visibleWidth == doctest::Approx(1000.0));
    CHECK(viewport.visibleHeight == doctest::Approx(3000.0));
    CHECK(viewport.pixelArtPrescale == 1);
    CHECK(computeViewport(0, 10, settings).isEmpty());
}
