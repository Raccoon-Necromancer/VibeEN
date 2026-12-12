#pragma once

// Снимки мира для экранов (шаг M13a, решение 8 плана M13): фон меню и миниатюры сохранений.
//
// Фон меню. Экран поверх карты (меню, магазин, сохранение) берёт фон: acquire(). Со следующего кадра мир снимается
// в цель (Renderer::snapshotWorld — мир идёт через промежуточную текстуру один кадр), ещё кадром позже снимок один
// раз размывается (Renderer::blurTexture; на низком качестве эффектов — без размытия). Пока фон готов (ready()),
// экран непрозрачен: карта под ним не рисуется — меньше работы на телефоне, — а экран рисует снимок сам. Отпустили
// все экраны (release()) — снимок устарел; цели живут до смены размера окна и до shutdown() (цель размытия —
// с первого фона: миниатюре без экрана она не нужна).
//
// Миниатюры. Из снимка — уменьшенная копия kThumbnailWidth × kThumbnailHeight (середина кадра 16:9) на GPU и чтение
// на CPU после забора кадра (Renderer::readTarget). Каждый снимок фона даёт миниатюру сам: latestThumbnail() — для
// сохранения из меню. requestThumbnail() снимает мир для миниатюры и без меню (автосохранение после перехода).
// captionThumbnail() подписывает миниатюру названием карты (render::Canvas). Для окна слотов slotTexture() держит
// текстуры миниатюр слотов (по одной на слот, новая — когда сохранение в слоте сменилось).
//
// Всё — в главном потоке. prepare() вызывается каждый кадр после beginFrame и до рисования сцен.

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/render/renderer.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace rccfrg::render {
class Font;
}

namespace rccfrg::ui {

class Snapshots {
public:
    using ThumbnailDone = std::function<void(render::Image)>;

    Snapshots() = default;
    Snapshots(const Snapshots&) = delete;
    Snapshots& operator=(const Snapshots&) = delete;

    // Качество эффектов (уже без «авто»): размытие фона — в полразрешения, в четверть или без размытия.
    void setQuality(data::EffectsQuality quality) noexcept { m_quality = quality; }

    void acquire() noexcept { ++m_users; }
    void release() noexcept;

    // Кадр: снять мир, размыть, уменьшить миниатюру — что нужно сейчас.
    void prepare(render::Renderer& renderer);

    // Фон готов: снимок мира этого открытия экрана (и размытый, если качество позволяет).
    [[nodiscard]] bool ready() const noexcept { return m_ready && m_users > 0; }
    [[nodiscard]] const render::Texture* sharp() const noexcept;
    // Размытый снимок; nullptr — без размытия (низкое качество).
    [[nodiscard]] const render::Texture* blurred() const noexcept;

    // Последняя миниатюра снимка фона (без подписи); nullptr — нет (фон ещё не готов или экраны отпущены).
    [[nodiscard]] const render::Image* latestThumbnail() const noexcept { return m_latest ? &*m_latest : nullptr; }
    // Снять миниатюру мира ближайших кадров; done — в начале одного из следующих кадров (пустая картинка — не
    // вышло: мир не рисуется дюжину кадров или shutdown()).
    void requestThumbnail(ThumbnailDone done);

    // Текстура миниатюры слота slot по заголовку сохранения; nullptr — миниатюры нет (старое сохранение).
    [[nodiscard]] const render::Texture* slotTexture(render::Renderer& renderer, int slot,
                                                     const gameplay::SaveHeader& header);

    // Освободить цели и текстуры (до удаления рендера); ждущие миниатюры получают пустую картинку.
    void shutdown(render::Renderer& renderer);

private:
    void ensureTargets(render::Renderer& renderer);
    void makeThumbnail(render::Renderer& renderer);
    void failWaiting();

    data::EffectsQuality m_quality = data::EffectsQuality::High;
    int m_users = 0;
    render::RenderTarget m_sharp;
    render::RenderTarget m_blurred;
    render::RenderTarget m_thumbnailMid;
    render::RenderTarget m_thumbnail;
    std::shared_ptr<bool> m_alive; // ответ рендера (readTarget) проверяет, что объект ещё жив
    bool m_capturing = false; // снимок мира идёт в этом кадре — готов к следующему
    bool m_ready = false; // m_sharp — свежий снимок
    bool m_blurDone = false;
    bool m_thumbnailWanted = false; // миниатюра с текущего снимка
    std::vector<ThumbnailDone> m_waiting; // requestThumbnail — ждут снимка
    int m_waitFrames = 0; // кадров ждут
    std::optional<render::Image> m_latest;
    std::uint64_t m_generation = 0; // номер снимка: миниатюра старого снимка в m_latest не попадает
    struct SlotTexture {
        std::int64_t savedAt = 0;
        std::size_t bytes = 0;
        render::Texture texture;
    };
    std::map<int, SlotTexture> m_slots;
};

// Миниатюра с подписью внизу: полоса затемнения и название карты шрифтом font (nullptr — без подписи).
[[nodiscard]] render::Image captionThumbnail(render::Image image, std::string_view caption, render::Font* font);

} // namespace rccfrg::ui
