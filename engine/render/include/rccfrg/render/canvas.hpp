#pragma once

// Программное рисование на CPU (M13a, решение 6 плана M13): заливки, градиенты, круги, копирование областей с
// масштабом и текст — в картинку RGBA8 (Image). Готовая картинка грузится в текстуру (Renderer::createTexture).
// Им рисуются текстуры по умолчанию (частицы, пятно света), подписи миниатюр сохранений, предпросмотры. Смешивание —
// обычное, по прозрачности (картинка — без умножения цвета на прозрачность). Работает без GPU: тесты сравнивают
// пиксели.

#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace rccfrg::render {

class Font;

struct GradientStop {
    float position = 0.0f; // 0…1 вдоль градиента
    Color color;
};

class Canvas {
public:
    // Рисует в image (размер не меняется). Пустая картинка — все вызовы ничего не делают.
    explicit Canvas(Image& image) : m_image(image) {}

    [[nodiscard]] int width() const noexcept { return m_image.width; }
    [[nodiscard]] int height() const noexcept { return m_image.height; }

    // Залить всю картинку цветом (без смешивания).
    void clear(Color color);
    // Прямоугольник; дробные края — частичным покрытием.
    void fillRect(const RectF& rect, Color color);
    // Рамка толщиной thickness внутрь rect.
    void stroke(const RectF& rect, float thickness, Color color);
    // Круг; край сглажен на softness пикселей (0 — жёсткий).
    void fillCircle(float centerX, float centerY, float radius, Color color, float softness = 1.0f);
    // Линейный градиент от (x0, y0) к (x1, y1) внутри area. Ключей — от 1 до 8, по возрастанию position.
    void linearGradient(const RectF& area, float x0, float y0, float x1, float y1, std::span<const GradientStop> stops);
    // Радиальный градиент от центра (stops[0]) к радиусу (последний ключ) внутри area.
    void radialGradient(const RectF& area, float centerX, float centerY, float radius,
                        std::span<const GradientStop> stops);
    // Копия области source (в пикселях источника) в target с масштабом: smooth — билинейно, иначе ближайший сосед.
    void blit(const Image& source, const RectF& sourceRect, const RectF& target, float opacity = 1.0f,
              bool smooth = true);
    // Текст шрифтом font: точка (x, y) — левый верхний угол первой строки (с выравниванием — край или середина
    // по ширине maxWidth). maxWidth > 0 — перенос по словам. Тень — по style.shadow. Возвращает размер текста.
    TextSize drawText(Font& font, std::string_view utf8, float x, float y, const TextStyle& style,
                      float maxWidth = 0.0f);

    // Цвет пикселя (тесты). За пределами — прозрачный.
    [[nodiscard]] Color pixel(int x, int y) const noexcept;

private:
    // Смешать цвет с покрытием coverage (0…1) в пиксель (x, y).
    void blend(int x, int y, Color color, float coverage) noexcept;
    void drawTextPass(Font& font, std::string_view utf8, float x, float y, const TextStyle& style, float maxWidth,
                      Color color, float offset);

    Image& m_image;
};

// Цвет градиента в точке t (0…1) — между ближайшими ключами.
[[nodiscard]] Color gradientAt(std::span<const GradientStop> stops, float t) noexcept;

// Текстуры по умолчанию (M13a): ими рисуются частицы и свет, если у эффекта нет своей картинки. Белые — цвет даёт
// оттенок рисования.
enum class DefaultTexture : std::uint8_t {
    SoftDot, // мягкая точка (пыльца, дым)
    Drop, // капля (дождь)
    Snowflake, // снежинка
    Light, // пятно света (радиальный спад)
    Spark // искра (яркий центр, лучи)
};
inline constexpr int kDefaultTextureCount = 5;

// Картинка текстуры по умолчанию размером size × size (капля — size/4 × size).
[[nodiscard]] Image makeDefaultImage(DefaultTexture kind, int size = 32);
// Имя для данных (particles.json): "softDot", "drop", "snowflake", "light", "spark".
[[nodiscard]] std::string_view defaultTextureName(DefaultTexture kind) noexcept;
[[nodiscard]] std::optional<DefaultTexture> defaultTextureFromName(std::string_view name) noexcept;

// Все текстуры по умолчанию в памяти GPU (линейный фильтр). Создаются один раз на рендерер.
class DefaultTextures {
public:
    explicit DefaultTextures(Renderer& renderer);
    ~DefaultTextures();
    DefaultTextures(const DefaultTextures&) = delete;
    DefaultTextures& operator=(const DefaultTextures&) = delete;

    [[nodiscard]] const Texture& get(DefaultTexture kind) const noexcept {
        return m_textures[static_cast<std::size_t>(kind)];
    }

private:
    Renderer& m_renderer;
    std::array<Texture, kDefaultTextureCount> m_textures{};
};

} // namespace rccfrg::render
