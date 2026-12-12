#include <rccfrg/ui/snapshots.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/render/canvas.hpp>
#include <rccfrg/render/text.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

namespace rccfrg::ui {

namespace {

// Миниатюра уменьшается в два шага (кадр → 480 × 270 → 240 × 135): линейная выборка за один шаг теряет детали.
constexpr int kMidWidth = gameplay::kThumbnailWidth * 2;
constexpr int kMidHeight = gameplay::kThumbnailHeight * 2;
// Сколько кадров ждать снимка для requestThumbnail (обычно хватает двух-трёх).
constexpr int kWaitFrames = 12;

// Середина источника width × height с соотношением сторон 16:9.
render::RectF centerCrop(int width, int height) {
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const float aspect = static_cast<float>(gameplay::kThumbnailWidth) / static_cast<float>(gameplay::kThumbnailHeight);
    if (w / h > aspect) {
        const float cropped = h * aspect;
        return {(w - cropped) / 2.0f, 0.0f, cropped, h};
    }
    const float cropped = w / aspect;
    return {0.0f, (h - cropped) / 2.0f, w, cropped};
}

void destroy(render::Renderer& renderer, render::RenderTarget& target) {
    if (target.valid()) {
        renderer.destroyRenderTarget(target);
        target = {};
    }
}

} // namespace

void Snapshots::release() noexcept {
    if (m_users <= 0) {
        return;
    }
    --m_users;
    if (m_users == 0) {
        // Карта пойдёт дальше — снимок устарел; миниатюра этого открытия экрана больше не годится.
        m_ready = false;
        m_blurDone = false;
        m_thumbnailWanted = false;
        m_latest.reset();
    }
}

const render::Texture* Snapshots::sharp() const noexcept {
    return ready() && m_sharp.valid() ? &m_sharp.texture : nullptr;
}

const render::Texture* Snapshots::blurred() const noexcept {
    return ready() && m_blurDone && m_blurred.valid() && m_quality != data::EffectsQuality::Low ? &m_blurred.texture
                                                                                                : nullptr;
}

void Snapshots::requestThumbnail(ThumbnailDone done) {
    m_waiting.push_back(std::move(done));
    if (ready()) {
        m_thumbnailWanted = true; // экран открыт — карта стоит, снимок фона свежий
    }
}

void Snapshots::ensureTargets(render::Renderer& renderer) {
    const render::PixelRect& output = renderer.viewport().output;
    if (output.width <= 0 || output.height <= 0) {
        return;
    }
    if (m_sharp.valid() && (m_sharp.width() != output.width || m_sharp.height() != output.height)) {
        // Окно сменило размер: снимок — заново (цели пересоздаются, это ждёт GPU — редко).
        destroy(renderer, m_sharp);
        destroy(renderer, m_blurred);
        m_ready = false;
        m_capturing = false;
        m_blurDone = false;
    }
    if (!m_sharp.valid()) {
        m_sharp = renderer.createRenderTarget(output.width, output.height);
    }
    if (!m_blurred.valid() && m_users > 0 && m_quality != data::EffectsQuality::Low) {
        // Размытый — в половину разрешения: он и так мягкий, а памяти вчетверо меньше. Только для фона экранов:
        // миниатюре автосохранения он не нужен.
        m_blurred = renderer.createRenderTarget(std::max(1, output.width / 2), std::max(1, output.height / 2));
    }
    if (!m_thumbnail.valid()) {
        m_thumbnailMid = renderer.createRenderTarget(kMidWidth, kMidHeight);
        m_thumbnail = renderer.createRenderTarget(gameplay::kThumbnailWidth, gameplay::kThumbnailHeight);
    }
}

void Snapshots::prepare(render::Renderer& renderer) {
    const bool wanted = m_users > 0 || !m_waiting.empty();
    if (!wanted && !m_capturing) {
        return;
    }
    ensureTargets(renderer);
    if (!m_sharp.valid()) {
        return; // окно свёрнуто или цели не создались (ошибка — в логе рендера)
    }
    if (m_capturing) {
        // Снимок прошлого кадра готов (копия была в его beginUi).
        m_capturing = false;
        m_ready = true;
        m_blurDone = false;
        m_thumbnailWanted = true;
        ++m_generation;
    }
    if (m_ready && m_users > 0 && !m_blurDone) {
        if (m_quality != data::EffectsQuality::Low && m_blurred.valid()) {
            // Сильное размытие (σ ≈ 1/80 высоты кадра): карта под окнами — только цвет и формы. Проход по горизонтали
            // идёт в уменьшенную цель — на среднем качестве вдвое меньшую.
            const int downscale = m_quality == data::EffectsQuality::Medium ? 4 : 2;
            const float radius = std::max(4.0f, static_cast<float>(m_blurred.height()) / 40.0f);
            renderer.blurTexture(m_sharp.texture, m_blurred, radius, downscale);
        }
        m_blurDone = true;
    }
    if (m_ready && m_thumbnailWanted) {
        m_thumbnailWanted = false;
        makeThumbnail(renderer);
        if (m_users == 0) {
            m_ready = false; // снимок был только для миниатюры: карта идёт дальше, для фона он устареет
        }
    }
    if (!m_waiting.empty() && ++m_waitFrames > kWaitFrames) {
        // Мир не снимается (его не рисуют: бой, титул) — ждущие получают пустую картинку, сохранение — без миниатюры.
        RCCFRG_LOG_WARN("render", "Миниатюра не снялась за %d кадров — без неё", kWaitFrames);
        failWaiting();
    }
    if (m_waiting.empty()) {
        m_waitFrames = 0;
    }
    if (m_users == 0 && m_waiting.empty()) {
        return;
    }
    if (!m_ready && !m_capturing) {
        // Мир этого кадра — в снимок; false — мир пока идёт сразу на экран: со следующего кадра пойдёт через цель.
        m_capturing = renderer.snapshotWorld(m_sharp);
    }
}

void Snapshots::makeThumbnail(render::Renderer& renderer) {
    if (!m_thumbnail.valid() || !m_thumbnailMid.valid()) {
        return;
    }
    const render::Color black{0.0f, 0.0f, 0.0f, 1.0f};
    if (renderer.beginPass(m_thumbnailMid, black)) {
        renderer.drawSprite(m_sharp.texture, centerCrop(m_sharp.width(), m_sharp.height()),
                            {0.0f, 0.0f, static_cast<float>(kMidWidth), static_cast<float>(kMidHeight)});
        renderer.endPass();
    }
    if (!renderer.beginPass(m_thumbnail, black)) {
        return;
    }
    renderer.drawSprite(
        m_thumbnailMid.texture, {0.0f, 0.0f, static_cast<float>(kMidWidth), static_cast<float>(kMidHeight)},
        {0.0f, 0.0f, static_cast<float>(gameplay::kThumbnailWidth), static_cast<float>(gameplay::kThumbnailHeight)});
    renderer.endPass();
    // Ответ рендера может прийти и после shutdown() — признак жизни в общем владении.
    if (!m_alive) {
        m_alive = std::make_shared<bool>(true);
    }
    std::weak_ptr<bool> alive = m_alive;
    std::vector<ThumbnailDone> waiting = std::exchange(m_waiting, {});
    const bool forBackdrop = m_users > 0;
    renderer.readTarget(m_thumbnail, [this, alive, waiting = std::move(waiting), generation = m_generation,
                                      forBackdrop](render::Image image) {
        // Мир рисуется с прозрачностью частиц и окон — миниатюра непрозрачная.
        for (std::size_t i = 3; i < image.pixels.size(); i += 4) {
            image.pixels[i] = 255;
        }
        if (!alive.expired() && forBackdrop && generation == m_generation && m_users > 0 && image.width > 0) {
            m_latest = image;
        }
        for (const ThumbnailDone& done : waiting) {
            if (done) {
                done(image);
            }
        }
    });
}

const render::Texture* Snapshots::slotTexture(render::Renderer& renderer, int slot,
                                              const gameplay::SaveHeader& header) {
    if (header.thumbnail.empty()) {
        return nullptr;
    }
    auto it = m_slots.find(slot);
    if (it != m_slots.end() && it->second.savedAt == header.savedAt && it->second.bytes == header.thumbnail.size()) {
        return it->second.texture.valid() ? &it->second.texture : nullptr;
    }
    if (it != m_slots.end() && it->second.texture.valid()) {
        renderer.destroyTexture(it->second.texture); // сохранение в слоте сменилось (редко)
    }
    SlotTexture entry;
    entry.savedAt = header.savedAt;
    entry.bytes = header.thumbnail.size();
    if (const std::optional<render::Image> image = render::decodePng(header.thumbnail)) {
        entry.texture = renderer.createTexture(*image, render::TextureFilter::Linear);
    } else {
        RCCFRG_LOG_WARN("save", "Миниатюра слота %d не читается — рамка без картинки", slot);
    }
    it = m_slots.insert_or_assign(slot, entry).first;
    return it->second.texture.valid() ? &it->second.texture : nullptr;
}

void Snapshots::shutdown(render::Renderer& renderer) {
    m_alive.reset();
    destroy(renderer, m_sharp);
    destroy(renderer, m_blurred);
    destroy(renderer, m_thumbnailMid);
    destroy(renderer, m_thumbnail);
    for (auto& [slot, entry] : m_slots) {
        if (entry.texture.valid()) {
            renderer.destroyTexture(entry.texture);
        }
    }
    m_slots.clear();
    m_ready = false;
    m_capturing = false;
    failWaiting();
}

void Snapshots::failWaiting() {
    for (const ThumbnailDone& done : std::exchange(m_waiting, {})) {
        if (done) {
            done({});
        }
    }
    m_waitFrames = 0;
}

render::Image captionThumbnail(render::Image image, std::string_view caption, render::Font* font) {
    if (image.width <= 0 || image.height <= 0) {
        return image;
    }
    render::Canvas canvas(image);
    const float w = static_cast<float>(image.width);
    const float h = static_cast<float>(image.height);
    const float band = std::round(h * 0.3f);
    const std::array<render::GradientStop, 2> stops{
        render::GradientStop{0.0f, {0.0f, 0.0f, 0.0f, 0.0f}},
        render::GradientStop{1.0f, {0.0f, 0.0f, 0.0f, 0.75f}},
    };
    canvas.linearGradient({0.0f, h - band, w, band}, 0.0f, h - band, 0.0f, h, stops);
    if (font != nullptr && !caption.empty()) {
        render::TextStyle style;
        style.pixelSize = std::max(10, image.height / 7);
        style.color = {1.0f, 1.0f, 1.0f, 1.0f};
        style.shadow = true;
        const float margin = std::round(h * 0.05f);
        canvas.drawText(*font, caption, margin, h - margin - static_cast<float>(style.pixelSize) * 1.2f, style);
    }
    // Тень и полоса — тоже непрозрачные: картинка ляжет на любой фон.
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) {
        image.pixels[i] = 255;
    }
    return image;
}

} // namespace rccfrg::ui
