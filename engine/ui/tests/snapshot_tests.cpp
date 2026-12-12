// Снимки мира для экранов (шаг M13a): фон меню, миниатюры, подпись миниатюры.

#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/ui/snapshots.hpp>

#include <doctest/doctest.h>

#include <optional>

using namespace rccfrg;

TEST_CASE("Снимки: фон готов кадром позже, размытие — один раз, миниатюра — сама") {
    test::FakeRenderer renderer(1280, 720);
    ui::Snapshots snapshots;
    snapshots.prepare(renderer);
    CHECK(renderer.snapshots == 0); // экранов нет — мир не снимается

    snapshots.acquire();
    snapshots.prepare(renderer); // снимок — в этом кадре
    CHECK(renderer.snapshots == 1);
    CHECK_FALSE(snapshots.ready());
    snapshots.prepare(renderer); // готов: размытие и миниатюра
    CHECK(snapshots.ready());
    REQUIRE(snapshots.sharp() != nullptr);
    CHECK(snapshots.sharp()->width == renderer.vp.output.width);
    REQUIRE(snapshots.blurred() != nullptr);
    CHECK(renderer.filterDraws == 1);
    REQUIRE(snapshots.latestThumbnail() != nullptr);
    CHECK(snapshots.latestThumbnail()->width == gameplay::kThumbnailWidth);
    CHECK(snapshots.latestThumbnail()->height == gameplay::kThumbnailHeight);
    CHECK(snapshots.latestThumbnail()->pixels[3] == 255); // непрозрачная

    snapshots.prepare(renderer); // дальше — ничего нового
    CHECK(renderer.snapshots == 1);
    CHECK(renderer.filterDraws == 1);

    snapshots.release(); // карта пошла дальше — снимок устарел
    CHECK_FALSE(snapshots.ready());
    CHECK(snapshots.latestThumbnail() == nullptr);
    snapshots.acquire();
    snapshots.prepare(renderer);
    CHECK(renderer.snapshots == 2); // новое открытие — новый снимок
    snapshots.release();
    snapshots.shutdown(renderer);
}

TEST_CASE("Снимки: низкое качество — без размытия") {
    test::FakeRenderer renderer;
    ui::Snapshots snapshots;
    snapshots.setQuality(data::EffectsQuality::Low);
    snapshots.acquire();
    snapshots.prepare(renderer);
    snapshots.prepare(renderer);
    CHECK(snapshots.ready());
    CHECK(snapshots.blurred() == nullptr);
    CHECK(renderer.filterDraws == 0);
    snapshots.shutdown(renderer);
}

TEST_CASE("Снимки: миниатюра без экрана — и снимок потом не служит фоном") {
    test::FakeRenderer renderer;
    ui::Snapshots snapshots;
    std::optional<render::Image> got;
    snapshots.requestThumbnail([&](render::Image image) { got = std::move(image); });
    snapshots.prepare(renderer);
    snapshots.prepare(renderer);
    REQUIRE(got.has_value());
    CHECK(got->width == gameplay::kThumbnailWidth);
    CHECK(snapshots.latestThumbnail() == nullptr); // не для фона
    snapshots.acquire();
    CHECK_FALSE(snapshots.ready()); // фон — свежим снимком
    snapshots.release();

    // Ждущий без снимков получает пустую картинку при shutdown.
    std::optional<render::Image> late;
    snapshots.requestThumbnail([&](render::Image image) { late = std::move(image); });
    snapshots.shutdown(renderer);
    REQUIRE(late.has_value());
    CHECK(late->width == 0);
}

TEST_CASE("Снимки: текстура слота — по заголовку, новая, когда сохранение сменилось") {
    test::FakeRenderer renderer;
    ui::Snapshots snapshots;
    gameplay::SaveHeader header;
    CHECK(snapshots.slotTexture(renderer, 1, header) == nullptr); // старое сохранение — без миниатюры

    render::Image image;
    image.width = 4;
    image.height = 2;
    image.pixels.assign(std::size_t{4} * 2 * 4, 200);
    header.thumbnail = render::encodePng(image);
    header.savedAt = 100;
    const render::Texture* first = snapshots.slotTexture(renderer, 1, header);
    REQUIRE(first != nullptr);
    CHECK(first->width == 4);
    const std::uint32_t id = first->id;
    CHECK(snapshots.slotTexture(renderer, 1, header)->id == id); // тот же слот — та же текстура
    header.savedAt = 200;
    CHECK(snapshots.slotTexture(renderer, 1, header)->id != id);
    CHECK(renderer.destroyedTextures == 1);
    snapshots.shutdown(renderer);
}

TEST_CASE("Подпись миниатюры: полоса внизу, картинка непрозрачная") {
    render::Image image;
    image.width = gameplay::kThumbnailWidth;
    image.height = gameplay::kThumbnailHeight;
    image.pixels.assign(static_cast<std::size_t>(image.width * image.height) * 4u, 0);
    for (std::size_t i = 0; i < image.pixels.size(); ++i) {
        image.pixels[i] = (i % 4 == 3) ? 255 : 200;
    }
    const render::Image captioned = ui::captionThumbnail(image, "", nullptr);
    const auto pixel = [&](int x, int y, int channel) {
        return captioned.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(captioned.width) +
                                 static_cast<std::size_t>(x)) *
                                    4u +
                                static_cast<std::size_t>(channel)];
    };
    CHECK(pixel(10, 5, 0) == 200); // верх — как был
    CHECK(pixel(10, captioned.height - 1, 0) < 100); // низ — затемнён
    CHECK(pixel(10, captioned.height - 1, 3) == 255);
}
