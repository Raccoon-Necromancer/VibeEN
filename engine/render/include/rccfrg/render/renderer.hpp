#pragma once

#include <rccfrg/render/viewport.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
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

// Кадров в полёте: GPU может ещё читать данные стольких последних начатых кадров (вместе с текущим).
inline constexpr int kMaxFramesInFlight = 2;

// Пустой результат — не PNG, повреждён или сторона больше kMaxImageSide (размер — по заголовку,
// до выделения памяти).
[[nodiscard]] std::optional<Image> decodePng(std::span<const std::uint8_t> data);
// Пустой результат — ошибка кодирования.
[[nodiscard]] std::vector<std::uint8_t> encodePng(const Image& image);

// Выборка текстуры: фильтр и что за краем картинки.
enum class TextureFilter {
    Nearest, // пиксель-арт
    Linear, // рисованная графика
    // Те же — с повтором адресации (M13c, параллакс): координаты источника за краем картинки повторяют её, одна
    // текстура закрывает весь вид одним прямоугольником.
    NearestRepeat,
    LinearRepeat
};
// Тот же фильтр с повтором адресации.
[[nodiscard]] constexpr TextureFilter repeating(TextureFilter filter) noexcept {
    return filter == TextureFilter::Nearest || filter == TextureFilter::NearestRepeat ? TextureFilter::NearestRepeat
                                                                                      : TextureFilter::LinearRepeat;
}

struct Texture {
    std::uint32_t id = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// Режим смешивания (M13a): как цвет рисуемого ложится на уже нарисованное. Задаётся аргументом рисования; вызовы
// подряд с одной текстурой и одним режимом — один вызов рисования.
enum class BlendMode : std::uint8_t {
    Normal, // по прозрачности
    Add, // сложение: искры, свет, вспышки
    Multiply, // умножение: тени, карта освещения
    Screen, // экран: мягкое осветление
    Max, // максимум по каналам: маска теней (две тени на одном месте не темнее одной)
    // Свет (M13d): умножение ×2 — 2 · src · dst, прозрачность не учитывается. Карта освещения хранит половину света:
    // 0,5 оставляет мир как есть, 1 — вдвое ярче, 0 — темнота. Так свет бывает ярче окружения и в цели RGBA8, где
    // цвет рисуемого не больше 1 (render/lighting.hpp).
    Light
};
inline constexpr int kBlendModeCount = 6;

// Формат цели рендера. Rgba16F — для света ярче окружения; где формат не поддерживается, цель создаётся в Rgba8
// (RenderTarget::format говорит, какой получился).
enum class TargetFormat : std::uint8_t { Rgba8, Rgba16F };

// Цель рендера (M13a): текстура, в которую можно рисовать (beginPass … endPass) и которую можно читать, как любую
// текстуру (drawSprite(target.texture, …)). Чтение — линейным фильтром.
struct RenderTarget {
    std::uint32_t id = 0;
    Texture texture;
    TargetFormat format = TargetFormat::Rgba8;

    [[nodiscard]] bool valid() const noexcept { return id != 0; }
    [[nodiscard]] int width() const noexcept { return texture.width; }
    [[nodiscard]] int height() const noexcept { return texture.height; }
};

// Как нарисовать статичный меш (M13a): множитель цвета вершин (силуэт тени — чёрный), сдвиг в координатах вида
// (копии чанков зацикленной карты) и смешивание.
struct MeshDrawParams {
    Color colorMul;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    BlendMode blend = BlendMode::Normal;
};

struct ScreenFilter;
struct Shader;
struct ShaderParams;
struct ShaderFrame;
enum class ShaderKind : std::uint8_t;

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
    std::uint32_t renderTargets = 0; // целей рендера сейчас (M13a), с промежуточными целями мира
    std::uint64_t renderTargetBytes = 0; // их память (входит и в textureBytes)
    std::uint32_t filterPasses = 0; // полноэкранных проходов фильтров последнего кадра
    std::uint32_t renderPasses = 0; // проходов рендера последнего кадра (со сменой цели)
    std::uint32_t pipelines = 0; // готовых пайплайнов (M13b)
    std::uint32_t pipelinesCreatedInFrame = 0; // созданных кадром последним: фоновые задачи не успели
    std::uint32_t pipelinesCreatedInFrames = 0; // … и всеми кадрами с запуска
    std::uint64_t pipelineCacheLoaded = 0; // байт кэша пайплайнов, прочитанных с диска при запуске
    // Время отрезка кадра на GPU (beginGpuSection … endGpuSection, M13d: у карты — освещение и тени); < 0 — отрезка
    // в кадре не было или меток времени нет.
    double sectionGpuMs = -1.0;
    std::uint32_t shaders = 0; // шейдеров плагинов сейчас (M13e)
    std::uint32_t shaderDraws = 0; // вызовов рисования шейдерами плагинов (фильтры и материалы) последнего кадра
};

struct RendererConfig {
    // Слой проверки Vulkan (VK_LAYER_KHRONOS_validation), если он установлен в системе.
    bool validation = false;
    bool vsync = true;
    ViewportSettings viewport;
    WorldScaling worldScaling = WorldScaling::PixelArt;
    // Файл кэша пайплайнов (M13b, pipeline_cache.hpp): обычно "user://cache/pipelines.bin"; пусто — кэш только
    // в памяти. Читается при создании рендера, пишется после новых пайплайнов (не чаще раза в 10 с), при уходе
    // в фон (onSurfaceLost) и при удалении рендера.
    std::string pipelineCachePath;
    // Известные заранее пайплайны — задачами «фон» при запуске (иначе — каждый при первой нужде, в кадре).
    bool prewarmPipelines = true;
};

// Рендерер. Сейчас один бэкенд — Vulkan 1.1 (см. ADR-0001).
//
// Кадр состоит из двух частей:
//   beginFrame() → мир: setView(), drawSprite(), drawSpriteMesh()…
//   → beginUi()  → интерфейс: drawSprite()… → endFrame().
// В мире координаты — логические пиксели текущего вида (setView); вид отображается
// в область вывода viewport().output по правилам ADR-0002 (в режиме «пиксель-арт» — через
// промежуточную текстуру). В интерфейсе вид по умолчанию — физические пиксели
// области вывода: (0, 0) — её левый верхний угол, (output.width, output.height) — правый нижний.
// Если beginUi() не вызван, endFrame() вызывает его сам.
//
// Цели рендера (M13a): между beginPass(цель) и endPass() рисуется в цель, вид по умолчанию — её пиксели. Проход
// мира или интерфейса открывается при первом рисовании, а beginPass его закрывает: мир потом продолжается с
// загрузкой прежнего содержимого — это дороже, поэтому цели лучше рисовать до мира. Фильтры мира (setWorldFilters)
// и снимок мира (snapshotWorld) применяются в beginUi: мир тогда рисуется в промежуточную текстуру, а без них —
// сразу в swapchain, как раньше.
class Renderer {
public:
    // При ошибке возвращает nullptr, причина — в error (на русском, для показа пользователю).
    [[nodiscard]] static std::unique_ptr<Renderer> create(SDL_Window* window, const RendererConfig& config,
                                                          std::string& error);

    virtual ~Renderer() = default;

    [[nodiscard]] virtual Texture createTexture(const Image& image, TextureFilter filter) = 0;
    // Заменить часть текстуры RGBA8 (x, y — левый верхний угол области). Ждёт завершения работы GPU,
    // поэтому годится для редких обновлений (атлас шрифта ImGui), а не для каждого кадра; без ожидания — writeTexture.
    virtual bool updateTexture(const Texture& texture, int x, int y, const Image& region) = 0;
    // Текстура покрытия (M13b): один канал 8 бит (R8), в шейдере — белый цвет с прозрачностью, равной покрытию:
    // страницы атласа глифов (цвет текста — tint спрайта), с M13e — и SDF. Новая текстура прозрачна. Пустой
    // результат — ошибка (в лог).
    [[nodiscard]] virtual Texture createAlphaTexture(int width, int height, TextureFilter filter) = 0;
    // Записать область текстуры без ожидания GPU (M13b). pixels — строки области через rowPitch байт в формате
    // текстуры: RGBA8 — 4 байта на пиксель, покрытие — 1. В кадре (между beginFrame и endFrame) данные копируются
    // в промежуточный буфер кадра, а в текстуру попадают командами перед всеми проходами кадра: всё рисование этого
    // кадра — и сделанное до записи — видит новое содержимое, а кадры до него дочитывают прежнее (барьер). Вне кадра —
    // сразу, с ожиданием GPU. false — область вне текстуры или ошибка.
    virtual bool writeTexture(const Texture& texture, const PixelRect& area, std::span<const std::uint8_t> pixels,
                              std::size_t rowPitch) = 0;
    // Номер кадра: растёт с каждым начатым кадром (beginFrame → true). Кадры с номером больше
    // frameNumber() - kMaxFramesInFlight GPU может ещё читать.
    [[nodiscard]] virtual std::uint64_t frameNumber() const = 0;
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
    // Масштаб сетки, к которой привязываются позиции в мире (см. snapToPixels) при масштабе камеры zoom (вид в zoom раз
    // меньше видимой области): в режиме «пиксель-арт» — плотность промежуточной текстуры (pixelArtDensity, M13c), в
    // гладком — viewport().scale × zoom.
    [[nodiscard]] virtual double worldSnapScale(double zoom) const = 0;
    [[nodiscard]] double worldSnapScale() const { return worldSnapScale(1.0); }

    // false — рисовать сейчас некуда (окно свёрнуто, приложение в фоне); кадр нужно пропустить.
    [[nodiscard]] virtual bool beginFrame(Color barColor) = 0;
    [[nodiscard]] virtual const Viewport& viewport() const = 0;

    // Какой прямоугольник логических координат показать в области вывода.
    // По умолчанию в начале кадра: (0, 0, visibleWidth, visibleHeight).
    virtual void setView(const RectF& logicalRect) = 0;
    // Вид мира кадра с дробным положением камеры (шаг M13c, решение 12 плана M13) — вместо setView в проходе мира.
    // Мир идёт через промежуточную текстуру: угол вида — на её сетке (worldSnapScale), дробная часть — сдвиг всей
    // картинки при сведении, камера движется плавно. Мир рисуется сразу на экран (целый масштаб, камера на сетке
    // экрана) — вид округляется до пикселей экрана; если он был дробным или масштаб камеры даёт дробную сетку
    // в «пиксель-арте», следующий кадр идёт через текстуру.
    virtual void setWorldView(const RectF& view) { setView(view); }
    // source — в пикселях текстуры, target — в координатах вида.
    virtual void drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint = {},
                            BlendMode blend = BlendMode::Normal) = 0;
    void drawRect(const RectF& target, Color color, BlendMode blend = BlendMode::Normal) {
        drawSprite(whiteTexture(), {0.0f, 0.0f, 1.0f, 1.0f}, target, color, blend);
    }
    virtual void drawSpriteMesh(const SpriteMesh& mesh, const MeshDrawParams& params) = 0;
    void drawSpriteMesh(const SpriteMesh& mesh) { drawSpriteMesh(mesh, MeshDrawParams{}); }
    // SDF-текст (M13e): спрайт текстуры покрытия (createAlphaTexture) с полем расстояний вместо покрытия. Край — порог
    // edge (0,5 — контур глифа; меньше — шире: обводка), сглаживание — по производной экрана и ещё softness (доля поля:
    // свечение). Спрайты подряд с одной текстурой и теми же порогами — один вызов рисования.
    virtual void drawSdf(const Texture& texture, const RectF& source, const RectF& target, Color tint, float edge,
                         float softness = 0.0f) = 0;

    // Шейдеры плагинов (M13e, shader.hpp). createShader — SPIR-V фрагментного шейдера с обёрткой вида kind: модуль
    // создаётся сейчас, пайплайны — в фоне (кэш пайплайнов M13b). Пустой результат — ошибка (в лог).
    [[nodiscard]] virtual Shader createShader(std::span<const std::uint32_t> spirv, ShaderKind kind) = 0;
    // Ждёт завершения работы GPU (горячая перезагрузка, выход).
    virtual void destroyShader(Shader& shader) = 0;
    // Общая часть блока кадра шейдеров плагинов: время, час, окружение, солнце. Действует до следующего вызова.
    virtual void setShaderFrame(const ShaderFrame& frame) = 0;
    // Спрайт материалом — шейдером вида Material с параметрами params. Спрайты подряд с одной текстурой, тем же
    // шейдером и теми же параметрами — один вызов рисования.
    virtual void drawMaterial(const Texture& texture, const RectF& source, const RectF& target, Color tint,
                              const Shader& shader, const ShaderParams& params) = 0;

    // Треугольники с индексами (интерфейс Dear ImGui в редакторе): вершины и индексы копируются
    // в буферы текущего кадра. Индексы — от первой вершины этой загрузки.
    [[nodiscard]] virtual GeometryRange uploadGeometry(std::span<const Vertex2D> vertices,
                                                       std::span<const std::uint32_t> indices) = 0;
    // Нарисовать indexCount индексов загруженной геометрии, начиная с firstIndex (от начала загрузки),
    // текстурой texture в текущем виде и с текущей обрезкой.
    virtual void drawGeometry(const Texture& texture, const GeometryRange& geometry, std::uint32_t firstIndex,
                              std::uint32_t indexCount, BlendMode blend = BlendMode::Normal) = 0;

    // Цель рендера width × height (M13a). Пустой результат — ошибка (в лог). Содержимое новой цели прозрачное.
    [[nodiscard]] virtual RenderTarget createRenderTarget(int width, int height,
                                                          TargetFormat format = TargetFormat::Rgba8) = 0;
    // Ждёт завершения работы GPU: годится для редких случаев (смена размера, уход со сцены).
    virtual void destroyRenderTarget(RenderTarget& target) = 0;
    // Начать проход в цель: clear — залить цветом, пусто — сохранить прежнее содержимое. Вид — пиксели цели
    // (0, 0, ширина, высота). Вложенных проходов нет: false — уже идёт проход в цель или кадр не начат.
    virtual bool beginPass(const RenderTarget& target, std::optional<Color> clear) = 0;
    // Закончить проход в цель: вид прежний, рисование продолжается в мир или интерфейс.
    virtual void endPass() = 0;
    // Полноэкранный фильтр (filters.hpp): source (часть sourceRect, в пикселях текстуры) с фильтром — на всю область
    // текущего прохода (цель, мир или область вывода). Размытие здесь — один проход по оси filter.blurAxis.
    virtual void drawFilter(const Texture& source, const RectF& sourceRect, const ScreenFilter& filter) = 0;
    // Размыть source (целиком) в dest: два прохода через уменьшенную в downscale раз промежуточную цель. radius — в
    // пикселях dest. Вызывать вне прохода в цель.
    virtual void blurTexture(const Texture& source, const RenderTarget& dest, float radius, int downscale) = 0;

    // Фильтры мира этого кадра — по порядку, в beginUi (решение 3 плана M13: только мир, интерфейс не трогают).
    // Сбрасываются в конце кадра: сцена задаёт их каждый кадр. Мир идёт через промежуточную текстуру, только пока
    // фильтры есть, — кадр, в котором они появились, ещё без них.
    virtual void setWorldFilters(std::span<const ScreenFilter> filters) = 0;
    // Снять мир этого кадра (после фильтров) в target — копией с масштабом в beginUi; целей за кадр может быть
    // несколько (растворение и фон меню). true — снимок будет в этом кадре; false — мир сейчас идёт сразу
    // в swapchain: снимок можно запросить в следующем кадре, мир тогда пойдёт через промежуточную текстуру.
    virtual bool snapshotWorld(const RenderTarget& target) = 0;
    // Фильтры всего кадра (M13e: фильтр плагина с целью «экран» — мир и интерфейс вместе): по порядку, в endFrame. Кадр
    // идёт через промежуточную цель, только пока они есть, — кадр, в котором они появились, ещё без них. Сбрасываются
    // в конце кадра.
    virtual void setScreenFilters(std::span<const ScreenFilter> filters) = 0;
    // Прочитать цель Rgba8 на CPU: копия — в конце кадра, done(картинка) — в начале одного из следующих кадров,
    // когда GPU её закончит (миниатюры сохранений). Пустая картинка — ошибка.
    virtual void readTarget(const RenderTarget& target, std::function<void(Image)> done) = 0;

    // Обрезка в проходе интерфейса: рисуется только внутри rect (физические пиксели области вывода,
    // как координаты прохода UI). Сбрасывается в начале прохода UI и вызовом resetClip().
    // В проходе в цель (доработка M13d: ячейки атласа теней) — пиксели цели, до конца прохода; интерфейсная обрезка при
    // этом не меняется. В проходе мира не действует.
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

    // Отрезок кадра на GPU (M13d): метки времени до и после части кадра — один отрезок на кадр, его время —
    // FrameStats::sectionGpuMs (кадром позже, когда метки готовы). Сцена карты меряет так освещение и тени.
    virtual void beginGpuSection() {}
    virtual void endGpuSection() {}

    [[nodiscard]] virtual std::string deviceName() const = 0;
    // Статистика последнего законченного кадра; GPU-время — последнего кадра, метки которого готовы.
    [[nodiscard]] virtual FrameStats frameStats() const = 0;
};

} // namespace rccfrg::render
