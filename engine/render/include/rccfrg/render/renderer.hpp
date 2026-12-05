#pragma once

#include <rccfrg/render/viewport.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct SDL_Window;

namespace rccfrg::render {

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;

    [[nodiscard]] static constexpr Color rgba8(int red, int green, int blue, int alpha = 255) noexcept {
        return {static_cast<float>(red) / 255.0f, static_cast<float>(green) / 255.0f, static_cast<float>(blue) / 255.0f,
                static_cast<float>(alpha) / 255.0f};
    }
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

// Изображение в памяти: RGBA, 8 бит на канал, строки сверху вниз.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
};

// Наибольшая сторона картинки: больше не примет и GPU (maxImageDimension2D — обычно 16384). Свой предел
// stb_image — 1 ГиБ исходных данных: серый PNG 30000×30000 он пропускает и по заголовку в сотню байт
// выделяет 0,9 ГБ ещё до разбора данных, а целиком такая картинка в RGBA — 3,6 ГБ.
inline constexpr int kMaxImageSide = 16384;

// Пустой результат — не PNG, повреждён или сторона больше kMaxImageSide (размер — по заголовку,
// до выделения памяти).
[[nodiscard]] std::optional<Image> decodePng(std::span<const std::uint8_t> data);
// Пустой результат — ошибка кодирования.
[[nodiscard]] std::vector<std::uint8_t> encodePng(const Image& image);

enum class TextureFilter {
    Nearest, // пиксель-арт
    Linear // рисованная графика
};

struct Texture {
    std::uint32_t id = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// Как мир выводится в область вывода (ADR-0002).
enum class WorldScaling {
    // Мир рисуется в промежуточную текстуру с целым увеличением (ближайший сосед),
    // затем плавно сводится к размеру области вывода: пиксели чёткие и одинаковые при любом масштабе.
    PixelArt,
    // Мир рисуется сразу в область вывода, текстуры фильтруются как заданы (для рисованной графики).
    Smooth
};

// Прямоугольник статичного меша: source — в пикселях текстуры, target — в логических пикселях.
struct SpriteQuad {
    RectF source;
    RectF target;
    Color tint;
};

// Набор спрайтов в памяти GPU (например, чанк тайлмапа): рисуется одним вызовом без
// пересылки вершин каждый кадр. Все прямоугольники берутся из одной текстуры.
struct SpriteMesh {
    std::uint32_t id = 0;
    std::uint32_t quads = 0;

    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// Вершина произвольной геометрии (интерфейс редактора): позиция в координатах вида, текстурные
// координаты 0…1, цвет RGBA8 (R — в младшем байте). Раскладка совпадает с ImDrawVert Dear ImGui.
struct Vertex2D {
    float x = 0.0f;
    float y = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    std::uint32_t color = 0xffffffffu;
};
static_assert(sizeof(Vertex2D) == 20);

// Геометрия, загруженная в буферы текущего кадра (uploadGeometry). Действует до endFrame.
struct GeometryRange {
    std::uint32_t chunk = 0; // 0 — загрузить не удалось
    std::uint32_t firstVertex = 0;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;

    [[nodiscard]] bool valid() const noexcept { return chunk != 0; }
};

// Статистика кадра для профайлера (решение 1 плана M6e).
struct FrameStats {
    std::uint32_t drawCalls = 0; // вызовы рисования последнего кадра
    std::uint32_t vertices = 0; // вершин (индексов произвольной геометрии) последнего кадра
    std::uint32_t textures = 0; // текстур в памяти GPU сейчас
    std::uint64_t textureBytes = 0; // их память и память промежуточных текстур мира
    std::uint64_t bufferBytes = 0; // память буферов (вершины, индексы, меши, снимок кадра)
    double gpuMs = -1.0; // время кадра на GPU по меткам времени; < 0 — устройство их не умеет
};

struct RendererConfig {
    // Слой проверки Vulkan (VK_LAYER_KHRONOS_validation), если он установлен в системе.
    bool validation = false;
    bool vsync = true;
    ViewportSettings viewport;
    WorldScaling worldScaling = WorldScaling::PixelArt;
};

// Рендерер. Сейчас один бэкенд — Vulkan 1.1 (см. ADR-0001).
//
// Кадр состоит из двух проходов:
//   beginFrame() → мир: setView(), drawSprite(), drawSpriteMesh()…
//   → beginUi()  → интерфейс: drawSprite()… → endFrame().
// В проходе мира координаты — логические пиксели текущего вида (setView); вид отображается
// в область вывода viewport().output по правилам ADR-0002 (в режиме «пиксель-арт» — через
// промежуточную текстуру). В проходе интерфейса вид по умолчанию — физические пиксели
// области вывода: (0, 0) — её левый верхний угол, (output.width, output.height) — правый нижний.
// Если beginUi() не вызван, endFrame() вызывает его сам.
class Renderer {
public:
    // При ошибке возвращает nullptr, причина — в error (на русском, для показа пользователю).
    [[nodiscard]] static std::unique_ptr<Renderer> create(SDL_Window* window, const RendererConfig& config,
                                                          std::string& error);

    virtual ~Renderer() = default;

    [[nodiscard]] virtual Texture createTexture(const Image& image, TextureFilter filter) = 0;
    // Заменить часть текстуры (x, y — левый верхний угол области). Ждёт завершения работы GPU,
    // поэтому годится для редких обновлений (атлас глифов), а не для каждого кадра.
    virtual bool updateTexture(const Texture& texture, int x, int y, const Image& region) = 0;
    // Заменить изображение текстуры целиком (горячая перезагрузка, M12c): номер текстуры прежний — меши и копии
    // Texture рисуют новое изображение; размер может стать другим (width и height texture обновляются). Ждёт
    // завершения работы GPU. false — ошибка, текстура прежняя.
    virtual bool replaceTexture(Texture& texture, const Image& image, TextureFilter filter) = 0;
    // Белая текстура 1×1 для заливки прямоугольников цветом.
    [[nodiscard]] virtual Texture whiteTexture() const = 0;
    // Удалить текстуру (её номер может достаться следующей). Ждёт завершения работы GPU, поэтому
    // годится для редких случаев: смена проекта в редакторе, перестройка атласа шрифта ImGui.
    virtual void destroyTexture(Texture& texture) = 0;

    // Статичный меш из прямоугольников текстуры texture (не больше 16384 штук).
    [[nodiscard]] virtual SpriteMesh createSpriteMesh(const Texture& texture, std::span<const SpriteQuad> quads) = 0;
    // Без ожидания GPU: буфер меша удаляется, когда его перестанут читать кадры в полёте.
    virtual void destroySpriteMesh(SpriteMesh& mesh) = 0;

    // Режим вывода мира. Меняется между кадрами.
    virtual void setWorldScaling(WorldScaling scaling) = 0;
    [[nodiscard]] virtual WorldScaling worldScaling() const = 0;
    // Масштаб сетки, к которой привязываются позиции в мире (см. snapToPixels): в режиме
    // «пиксель-арт» — увеличение промежуточной текстуры, в гладком — viewport().scale.
    [[nodiscard]] virtual double worldSnapScale() const = 0;

    // false — рисовать сейчас некуда (окно свёрнуто, приложение в фоне); кадр нужно пропустить.
    [[nodiscard]] virtual bool beginFrame(Color barColor) = 0;
    [[nodiscard]] virtual const Viewport& viewport() const = 0;

    // Какой прямоугольник логических координат показать в области вывода.
    // По умолчанию в начале кадра: (0, 0, visibleWidth, visibleHeight).
    virtual void setView(const RectF& logicalRect) = 0;
    // source — в пикселях текстуры, target — в координатах вида.
    virtual void drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint = {}) = 0;
    void drawRect(const RectF& target, Color color) {
        drawSprite(whiteTexture(), {0.0f, 0.0f, 1.0f, 1.0f}, target, color);
    }
    virtual void drawSpriteMesh(const SpriteMesh& mesh) = 0;

    // Треугольники с индексами (интерфейс Dear ImGui в редакторе): вершины и индексы копируются
    // в буферы текущего кадра. Индексы — от первой вершины этой загрузки.
    [[nodiscard]] virtual GeometryRange uploadGeometry(std::span<const Vertex2D> vertices,
                                                       std::span<const std::uint32_t> indices) = 0;
    // Нарисовать indexCount индексов загруженной геометрии, начиная с firstIndex (от начала загрузки),
    // текстурой texture в текущем виде и с текущей обрезкой.
    virtual void drawGeometry(const Texture& texture, const GeometryRange& geometry, std::uint32_t firstIndex,
                              std::uint32_t indexCount) = 0;

    // Обрезка в проходе интерфейса: рисуется только внутри rect (физические пиксели области вывода,
    // как координаты прохода UI). Сбрасывается в начале прохода UI и вызовом resetClip().
    // В проходе мира не действует.
    virtual void setClip(const PixelRect& rect) = 0;
    virtual void resetClip() = 0;

    // Закончить проход мира и начать проход интерфейса (вид — физические пиксели области вывода).
    virtual void beginUi() = 0;

    virtual void endFrame() = 0;

    // События окна и жизненного цикла.
    virtual void onWindowResized() = 0;
    virtual void onSurfaceLost() = 0; // Android: приложение уходит в фон, поверхность окна исчезает
    virtual void onSurfaceRestored() = 0; // Android: приложение вернулось

    // Сохранить следующий кадр в PNG (для отладки и автоматических проверок).
    virtual void requestScreenshot(const std::string& path) = 0;

    [[nodiscard]] virtual std::string deviceName() const = 0;
    // Статистика последнего законченного кадра; GPU-время — последнего кадра, метки которого готовы.
    [[nodiscard]] virtual FrameStats frameStats() const = 0;
};

} // namespace rccfrg::render
