// Бэкенд рендера на Vulkan 1.1.
//
// Устройство: один экземпляр, одно устройство, одна очередь (графика + вывод).
// Кадр: два кадра в полёте; у каждого свой пул команд, семафор «образ получен», fence
// и буфер вершин. Семафор «рисование закончено» — свой у каждого образа swapchain:
// так он гарантированно свободен к следующему использованию этого образа.
//
// Особенности Android:
//  * при уходе в фон поверхность окна исчезает: swapchain и VkSurfaceKHR уничтожаются
//    и создаются заново при возврате (onSurfaceLost / onSurfaceRestored);
//  * swapchain создаётся с preTransform = IDENTITY, поворот делает система. Из-за этого
//    vkQueuePresentKHR может постоянно возвращать VK_SUBOPTIMAL_KHR — пересоздаём swapchain
//    только если действительно изменился размер, иначе ушли бы в бесконечное пересоздание.
//    Собственный учёт поворота (pre-rotation) — следующий шаг, после проверки на устройствах.
//
// Проходы кадра (ADR-0002, M13a):
//  * мир — в промежуточную цель, когда она нужна (режим «пиксель-арт» с дробным масштабом, фильтры мира, снимок
//    мира), иначе сразу в swapchain;
//  * в beginUi — фильтры мира по очереди через две цели («пинг-понг»), снимок мира, затем сведение в область
//    вывода линейным фильтром (sharp bilinear) — последний фильтр рисует туда сам;
//  * интерфейс в физических пикселях области вывода.
// Проход открывается при первом рисовании (ensurePass). beginPass(цель) закрывает открытый проход; следующий
// рисунок в мир или интерфейс открывает его снова с загрузкой (LOAD_OP_LOAD) — вариант прохода «загрузка»
// совместим с «очисткой», кадровые буферы и пайплайны у них общие.
// Пайплайн — на тройку «программа (спрайт или фильтр) × смешивание × класс прохода (RGBA8, RGBA16F, swapchain)».
// Раскладка пайплайна у всех одна: текстура и 128 байт констант (PushConstants). Известные заранее пайплайны
// создаются в фоне задачами «фон» (M13b): классы целей — при запуске, swapchain — с его проходом. Кадр, которому
// пайплайн нужен раньше, создаёт его сам (счётчик на F3). Кэш пайплайнов Vulkan потокобезопасен; он читается
// с диска при запуске и пишется обратно (pipeline_cache.hpp) — второй запуск не компилирует шейдеры заново.
// Цели рендера — одна копия на цель, без копии на кадр в полёте: зависимости проходов упорядочивают запись
// следующего кадра после чтения предыдущего (очередь одна).
//
// Шейдеры плагинов (M13e, shader.hpp): свой фрагментный модуль, вершинный — движка (фильтр — fullscreen.vert,
// материал — sprite.vert), своя раскладка пайплайна: набор 0 — текстура (тот же, что у движка), набор 1 — блок кадра
// в буфере констант кадра с динамическим сдвигом, наборы 2 и 3 — свои текстуры; константы вызова — те же 128 байт.
// Раскладки совместимы по набору 0 и константам: смена пайплайна движка и плагина их не сбрасывает. Пайплайны
// шейдера — на пару «смешивание × класс прохода», в фоне. Фильтры с целью «экран» (setScreenFilters): кадр — мир
// и интерфейс — рисуется в промежуточную цель размера области вывода, фильтры сводят её на экран в endFrame.
// SDF-текст — программа движка TextSdf: вершины спрайта, порог края — в константах (params[0]).

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/filters.hpp>
#include <rccfrg/render/pipeline_cache.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/shader.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vk_mem_alloc.h>
#include <volk.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace rccfrg::render {

namespace {

constexpr std::uint32_t kSpriteVertSpirv[] = {
#include "generated/sprite.vert.spv.inc"
};
constexpr std::uint32_t kSpriteFragSpirv[] = {
#include "generated/sprite.frag.spv.inc"
};
constexpr std::uint32_t kFullscreenVertSpirv[] = {
#include "generated/fullscreen.vert.spv.inc"
};
constexpr std::uint32_t kColorFragSpirv[] = {
#include "generated/color.frag.spv.inc"
};
constexpr std::uint32_t kBlurFragSpirv[] = {
#include "generated/blur.frag.spv.inc"
};
constexpr std::uint32_t kWaveFragSpirv[] = {
#include "generated/wave.frag.spv.inc"
};
constexpr std::uint32_t kTextSdfFragSpirv[] = {
#include "generated/text_sdf.frag.spv.inc"
};

// Программа — пара шейдеров. Спрайт и SDF-текст рисуют вершины из буфера, остальные — треугольник на весь проход.
enum class Program : std::uint8_t { Sprite, Color, Blur, Wave, TextSdf };
constexpr int kProgramCount = 5;
// Вершины из буфера спрайтов (иначе — треугольник на весь проход без вершин).
constexpr bool spriteProgram(Program program) noexcept {
    return program == Program::Sprite || program == Program::TextSdf;
}
// Класс прохода — формат цвета: пайплайн годится для любого прохода своего класса.
enum class PassClass : std::uint8_t { Rgba8, Rgba16F, Swapchain };
constexpr int kPassClassCount = 3;
constexpr int kPipelineCount = kProgramCount * kBlendModeCount * kPassClassCount;

// Номер пайплайна программы × смешивания × класса прохода в m_pipelines.
constexpr std::size_t pipelineIndex(int program, int blend, int passClass) noexcept {
    return (static_cast<std::size_t>(program) * kBlendModeCount + static_cast<std::size_t>(blend)) * kPassClassCount +
           static_cast<std::size_t>(passClass);
}

// Пайплайны, известные заранее (создаются в фоне): спрайт — во всех режимах смешивания, фильтры и SDF-текст — в обычном
// (полноэкранный проход фильтра заменяет содержимое).
constexpr bool knownPipeline(int program, int blend) noexcept {
    return program == static_cast<int>(Program::Sprite) || blend == static_cast<int>(BlendMode::Normal);
}

// Кэш пайплайнов на диск — не чаще раза в столько секунд (и при выходе, и при уходе в фон).
constexpr std::chrono::seconds kPipelineCacheSaveInterval{10};

constexpr int kFramesInFlight = kMaxFramesInFlight;
// Меток времени GPU на кадр в полёте: начало и конец кадра, начало и конец отрезка кадра (beginGpuSection).
constexpr int kTimestampsPerFrame = 4;
// Промежуточный буфер записей текстур кадра (writeTexture) — кусками по столько байт (больше — под запись).
constexpr VkDeviceSize kStagingChunkBytes = VkDeviceSize{256} * 1024;
constexpr std::uint32_t kMaxSprites = 16384; // 4 вершины на спрайт — индексы помещаются в uint16
constexpr std::uint32_t kMaxVertices = kMaxSprites * 4;
constexpr std::uint32_t kMaxTextures = 256;
// Буфер блоков кадра шейдеров плагинов (M13e) — на кадр в полёте: блоков на столько байт (с выравниванием сдвига).
constexpr VkDeviceSize kShaderUniformBytes = VkDeviceSize{64} * 1024;
constexpr int kShaderPipelineCount = kBlendModeCount * kPassClassCount;
constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

struct SpriteVertex {
    float x;
    float y;
    float u;
    float v;
    std::uint32_t color; // RGBA8, байты в порядке R, G, B, A
};
static_assert(sizeof(SpriteVertex) == 20);
static_assert(sizeof(SpriteVertex) == sizeof(Vertex2D) && offsetof(SpriteVertex, u) == offsetof(Vertex2D, u) &&
              offsetof(SpriteVertex, color) == offsetof(Vertex2D, color));

// Части буферов произвольной геометрии (uploadGeometry) одного кадра в полёте. Начальный размер
// подходит для интерфейса редактора; не хватает — добавляется ещё часть (нужного размера).
constexpr std::uint32_t kGeometryChunkVertices = 1u << 16;
constexpr std::uint32_t kGeometryChunkIndices = 3u << 16;

// Константы вызова (push constants) — у всех шейдеров движка одни, 128 байт (гарантированный минимум Vulkan).
// Спрайт читает первые 48 байт: перевод вида (ndc = (позиция + offset) · view.xy + view.zw), множитель цвета и сдвиг.
// Фильтр: view — перевод 0…1 области прохода в текстурные координаты источника, params — его параметры.
struct PushConstants {
    std::array<float, 4> view{};
    std::array<float, 4> colorMul{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, 2> offset{};
    std::array<float, 2> reserved{};
    std::array<float, 20> params{};
};
static_assert(sizeof(PushConstants) == 128);
constexpr std::uint32_t kSpriteConstantBytes = 48;
constexpr VkShaderStageFlags kConstantStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

std::uint32_t packColor(const Color& c) noexcept {
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    return channel(c.r) | (channel(c.g) << 8) | (channel(c.b) << 16) | (channel(c.a) << 24);
}

const char* resultName(VkResult result) noexcept {
    switch (result) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_NOT_READY:
        return "VK_NOT_READY";
    case VK_TIMEOUT:
        return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_LAYER_NOT_PRESENT:
        return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR:
        return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    default:
        return "VkResult (другой код)";
    }
}

bool check(VkResult result, const char* what) {
    if (result == VK_SUCCESS) {
        return true;
    }
    RCCFRG_LOG_ERROR("render", "%s: %s (%d)", what, resultName(result), static_cast<int>(result));
    return false;
}

std::string versionText(std::uint32_t version) {
    return std::to_string(VK_API_VERSION_MAJOR(version)) + "." + std::to_string(VK_API_VERSION_MINOR(version)) + "." +
           std::to_string(VK_API_VERSION_PATCH(version));
}

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void* /*user*/) {
    const char* message = data != nullptr && data->pMessage != nullptr ? data->pMessage : "";
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        RCCFRG_LOG_ERROR("vulkan", "%s", message);
    } else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        RCCFRG_LOG_WARN("vulkan", "%s", message);
    }
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};

struct TextureResource {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    int width = 0;
    int height = 0;
    VkDeviceSize bytes = 0; // память GPU (для статистики кадра)
    std::uint32_t texelBytes = 4; // байт на пиксель: RGBA8 — 4, покрытие (createAlphaTexture) — 1
    bool target = false; // изображение цели рендера: удаляет его destroyRenderTarget, а не destroyTexture
};

// Шейдер плагина (M13e): фрагментный модуль и пайплайны «смешивание × класс прохода» (их пишут и фоновые задачи).
struct ShaderResource {
    VkShaderModule fragment = VK_NULL_HANDLE;
    ShaderKind kind = ShaderKind::Filter;
    std::array<std::atomic<VkPipeline>, kShaderPipelineCount> pipelines{};
};

// Что рисует спрайт (pushQuad): программа движка и смешивание или шейдер плагина с блоком кадра; спрайты подряд с тем
// же состоянием — один вызов рисования.
struct SpriteState {
    Program program = Program::Sprite;
    BlendMode blend = BlendMode::Normal;
    std::uint32_t shader = 0; // материал плагина; 0 — программа движка
    VkDeviceSize uniform = 0; // сдвиг блока кадра материала в буфере кадра
    std::array<VkDescriptorSet, kShaderTextureCount> textures{}; // свои текстуры материала
    std::array<float, 2> sdf{}; // TextSdf: порог края и мягкость

    friend bool operator==(const SpriteState&, const SpriteState&) = default;
};

struct MeshResource {
    Buffer vertices; // в памяти GPU, без отображения в память процесса
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    std::uint32_t quads = 0;
};

// Цель рендера: изображение и его набор дескрипторов — в таблице текстур (TargetResource::texture — номер), здесь —
// кадровый буфер и формат.
struct TargetResource {
    std::uint32_t texture = 0; // номер в таблице текстур; 0 — место свободно
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    TargetFormat format = TargetFormat::Rgba8;
    int width = 0;
    int height = 0;
};

// Чтение цели на CPU (readTarget): копия записана в буфер кадра, ждём его забор.
struct PendingReadback {
    std::uint32_t target = 0;
    Buffer buffer;
    int width = 0;
    int height = 0;
    std::function<void(Image)> done;
};

enum class Phase { None, World, Ui };
// Какой проход рендера сейчас открыт в буфере команд кадра.
// Screen — промежуточная цель всего кадра (фильтры с целью «экран», M13e): в неё идёт то, что шло бы в swapchain.
enum class OpenPass { None, World, Swapchain, Target, Screen };

struct GeometryChunk {
    Buffer vertices;
    Buffer indices;
    std::uint32_t vertexCapacity = 0;
    std::uint32_t indexCapacity = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
};

// Кусок промежуточного буфера записей текстур кадра.
struct StagingChunk {
    Buffer buffer;
    VkDeviceSize used = 0;
};

// Запись в текстуру, ждущая отправки кадра (writeTexture в кадре).
struct PendingUpload {
    std::uint32_t texture = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkBufferImageCopy copy{};
};

struct FrameResources {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    // Записи текстур кадра (M13b): отправляются той же отправкой перед commands — до всех проходов кадра.
    VkCommandBuffer uploads = VK_NULL_HANDLE;
    std::vector<StagingChunk> staging; // данные записей; первый кусок живёт всегда, лишние удаляются
    std::vector<PendingUpload> pendingUploads;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkFence inFlight = VK_NULL_HANDLE;
    Buffer vertices;
    std::vector<GeometryChunk> geometry; // заполняются по порядку, сбрасываются в начале кадра
    // Буферы удалённых мешей, которые могли читать кадры до отправки этого: удаляются, когда его забор перейдёт
    // в сигнальное состояние (забор кадра покрывает и всё отправленное в очередь раньше).
    std::vector<Buffer> retired;
    std::vector<PendingReadback> readbacks; // копии целей этого кадра (readTarget)
    // Блоки кадра шейдеров плагинов (M13e): буфер, набор дескрипторов (динамический сдвиг) и занятое место.
    Buffer uniforms;
    VkDescriptorSet uniformSet = VK_NULL_HANDLE;
    VkDeviceSize uniformUsed = 0;
};

struct ScreenshotState {
    bool requested = false;
    bool pending = false; // копия записана в буфер кадра pendingFrame, ждём его fence
    int pendingFrame = -1;
    std::string path; // путь следующего снимка (requestScreenshot)
    std::string pendingPath; // путь снимка, записанного в буфер
    Buffer readback;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
};

bool hasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
    return std::any_of(list.begin(), list.end(),
                       [name](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
}

class VulkanRenderer final : public Renderer {
public:
    VulkanRenderer() = default;
    ~VulkanRenderer() override;

    bool init(SDL_Window* window, const RendererConfig& config, std::string& error);

    Texture createTexture(const Image& image, TextureFilter filter) override;
    bool updateTexture(const Texture& texture, int x, int y, const Image& region) override;
    Texture createAlphaTexture(int width, int height, TextureFilter filter) override;
    bool writeTexture(const Texture& texture, const PixelRect& area, std::span<const std::uint8_t> pixels,
                      std::size_t rowPitch) override;
    std::uint64_t frameNumber() const override { return m_frameNumber; }
    bool replaceTexture(Texture& texture, const Image& image, TextureFilter filter) override;
    Texture whiteTexture() const override { return m_white; }
    void destroyTexture(Texture& texture) override;

    SpriteMesh createSpriteMesh(const Texture& texture, std::span<const SpriteQuad> quads) override;
    void destroySpriteMesh(SpriteMesh& mesh) override;

    void setWorldScaling(WorldScaling scaling) override;
    WorldScaling worldScaling() const override { return m_worldScaling; }
    using Renderer::worldSnapScale;
    double worldSnapScale(double zoom) const override;

    bool beginFrame(Color barColor) override;
    const Viewport& viewport() const override { return m_viewport; }
    void setView(const RectF& logicalRect) override;
    void setWorldView(const RectF& view) override;
    void drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint,
                    BlendMode blend) override;
    using Renderer::drawSpriteMesh;
    void drawSpriteMesh(const SpriteMesh& mesh, const MeshDrawParams& params) override;
    void drawSdf(const Texture& texture, const RectF& source, const RectF& target, Color tint, float edge,
                 float softness) override;
    Shader createShader(std::span<const std::uint32_t> spirv, ShaderKind kind) override;
    void destroyShader(Shader& shader) override;
    void setShaderFrame(const ShaderFrame& frame) override { m_shaderFrame = frame; }
    void drawMaterial(const Texture& texture, const RectF& source, const RectF& target, Color tint,
                      const Shader& shader, const ShaderParams& params) override;
    GeometryRange uploadGeometry(std::span<const Vertex2D> vertices, std::span<const std::uint32_t> indices) override;
    void drawGeometry(const Texture& texture, const GeometryRange& geometry, std::uint32_t firstIndex,
                      std::uint32_t indexCount, BlendMode blend) override;
    RenderTarget createRenderTarget(int width, int height, TargetFormat format) override;
    void destroyRenderTarget(RenderTarget& target) override;
    bool beginPass(const RenderTarget& target, std::optional<Color> clear) override;
    void endPass() override;
    void drawFilter(const Texture& source, const RectF& sourceRect, const ScreenFilter& filter) override;
    void blurTexture(const Texture& source, const RenderTarget& dest, float radius, int downscale) override;
    void setWorldFilters(std::span<const ScreenFilter> filters) override;
    void setScreenFilters(std::span<const ScreenFilter> filters) override;
    bool snapshotWorld(const RenderTarget& target) override;
    void readTarget(const RenderTarget& target, std::function<void(Image)> done) override;
    void setClip(const PixelRect& rect) override;
    void resetClip() override;
    void beginUi() override;
    void endFrame() override;

    void onWindowResized() override { m_swapchainDirty = true; }
    void onSurfaceLost() override;
    void onSurfaceRestored() override;
    void requestScreenshot(const std::string& path) override;
    void beginGpuSection() override;
    void endGpuSection() override;
    std::string deviceName() const override { return m_properties.deviceName; }
    FrameStats frameStats() const override;

private:
    bool createInstance(std::string& error);
    bool createSurface(std::string& error);
    bool pickPhysicalDevice(std::string& error);
    bool createDevice(std::string& error);
    bool createAllocator(std::string& error);
    bool createStaticResources(std::string& error);
    // Проход с одним цветовым вложением формата format: очистка или загрузка прежнего содержимого.
    VkRenderPass createRenderPass(VkFormat format, bool load, bool swapchain);
    bool createSwapchainPasses(VkFormat format);
    void destroySwapchainPasses();
    // Пайплайн программы × смешивания × класса прохода: готовый (из фона) или созданный сейчас. VK_NULL_HANDLE —
    // ошибка.
    VkPipeline pipeline(Program program, BlendMode blend, PassClass passClass);
    // Создать пайплайн (любой поток). VK_NULL_HANDLE — ошибка (в лог).
    VkPipeline createPipeline(Program program, BlendMode blend, VkRenderPass renderPass);
    // Пайплайн из готовых модулей: vertexInput — вершины спрайта, replace — без смешивания (фильтр заменяет
    // содержимое), specialization — константы фрагментного шейдера.
    VkPipeline buildPipeline(VkShaderModule vertex, VkShaderModule fragment, bool vertexInput, bool replace,
                             BlendMode blend, VkRenderPass renderPass, VkPipelineLayout layout,
                             const VkSpecializationInfo* specialization);
    VkShaderModule createModule(const std::uint32_t* code, std::size_t bytes);
    // Шейдер плагина: ресурс по номеру (nullptr — нет), его пайплайн (готовый или созданный сейчас), фоновые
    // пайплайны вида (смешивание «обычное», RGBA8 и swapchain).
    [[nodiscard]] ShaderResource* shaderResource(const Shader& shader) const;
    VkPipeline shaderPipeline(ShaderResource& shader, BlendMode blend, PassClass passClass);
    VkPipeline createShaderPipeline(const ShaderResource& shader, BlendMode blend, VkRenderPass renderPass);
    void prewarmShader(ShaderResource& shader, PassClass passClass);
    void destroyShaderPipelines(ShaderResource& shader, std::optional<PassClass> passClass);
    // Блок кадра шейдера в буфер текущего кадра: сдвиг или nullopt — места нет (предупреждение — один раз).
    std::optional<VkDeviceSize> writeShaderBlock(const ShaderBlock& block);
    // Наборы 1–3 шейдера плагина: блок кадра со сдвигом uniform, свои текстуры.
    void bindShaderSets(VkDeviceSize uniform, const std::array<VkDescriptorSet, kShaderTextureCount>& textures);
    // Наборы своих текстур параметров (пустая — белая).
    [[nodiscard]] std::array<VkDescriptorSet, kShaderTextureCount> shaderTextureSets(const ShaderParams& params) const;
    // Фильтр шейдера плагина: полноэкранный проход из source. false — шейдера или пайплайна нет (ничего не нарисовано).
    bool drawShaderFilter(VkDescriptorSet source, float sourceWidth, float sourceHeight, const std::array<float, 4>& uv,
                          const ScreenFilter& filter);
    // Фильтр нарисует проход (шейдер плагина — только живой).
    [[nodiscard]] bool filterUsable(const ScreenFilter& filter) const;
    // Положить созданный пайплайн в его место; занято (другой поток успел раньше) — свой удаляется. Возвращает тот,
    // что в месте.
    VkPipeline storePipeline(std::size_t index, VkPipeline created);
    // Известные заранее пайплайны класса — задачами «фон» (M13b).
    void prewarmPipelines(PassClass passClass);
    // Дождаться фоновых задач пайплайнов: до удаления пайплайнов и проходов, которые они читают.
    void waitPrewarm();
    void destroyPipelines(PassClass passClass);
    // Кэш пайплайнов с диска (RendererConfig::pipelineCachePath); пусто — файла нет, он чужой или испорчен.
    [[nodiscard]] std::vector<std::uint8_t> loadPipelineCache();
    // Записать кэш пайплайнов, если появились новые: wait — сейчас (выход, уход в фон), иначе — задачей «фон».
    void savePipelineCache(bool wait);
    [[nodiscard]] PipelineCacheIdentity pipelineCacheIdentity() const;
    bool recreateWorldTargets();
    void destroyWorldTargets();
    // Цель без проверок лимитов вызова (промежуточные цели мира тоже). 0 — ошибка.
    std::uint32_t createTarget(int width, int height, TargetFormat format);
    void destroyTarget(std::uint32_t& id);
    [[nodiscard]] VkFormat vulkanFormat(TargetFormat format) const noexcept;

    // Формат образов swapchain для поверхности; nullopt — поверхность не сообщила форматов.
    [[nodiscard]] std::optional<VkSurfaceFormatKHR> chooseSurfaceFormat() const;
    bool recreateSwapchain();
    void destroySwapchainResources();
    void loseSurface(bool restoreImmediately);
    bool tryRestoreSurface();
    void handlePresentResult(VkResult result);

    // Новые забор (сигнальный) и семафор захвата образа кадра — после неудачной отправки кадра.
    void replaceFrameSync(FrameResources& frame);
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags hostAccess, Buffer& out);
    bool createVertexBuffer(const void* data, VkDeviceSize size, Buffer& out);
    void destroyRetired(std::vector<Buffer>& buffers);
    void destroyBuffer(Buffer& buffer);
    bool immediateSubmit(const std::function<void(VkCommandBuffer)>& record);
    // Изображение в памяти GPU: картинка, вид и память (texture.image, view, allocation, width, height, bytes); набор
    // дескрипторов не трогается. false — ошибка (в лог), ничего не создано.
    bool createImage(const Image& image, TextureResource& texture);
    // То же для формата format (texelBytes байт на пиксель) с перестановкой каналов вида swizzle; pixels — строки
    // изображения подряд.
    bool createImage(int width, int height, VkFormat format, std::uint32_t texelBytes,
                     const VkComponentMapping& swizzle, std::span<const std::uint8_t> pixels, TextureResource& texture);
    // Текстура из готового изображения — в свободное место таблицы. Пустой результат — таблица полна.
    Texture addTexture(TextureResource& texture, TextureFilter filter);
    // Проверить область записи в текстуру: ресурс или nullptr (ошибка — в лог).
    const TextureResource* writableTexture(const Texture& texture, const PixelRect& area,
                                           std::span<const std::uint8_t> pixels, std::size_t rowPitch);
    // Записать область сейчас, с ожиданием GPU.
    bool writeTextureNow(const TextureResource& resource, const PixelRect& area, const std::uint8_t* pixels,
                         std::size_t rowPitch);
    // Место в промежуточном буфере кадра под bytes байт; nullopt — память не выделилась.
    std::optional<std::pair<const Buffer*, VkDeviceSize>> frameStaging(FrameResources& frame, VkDeviceSize bytes);
    // Записи текстур кадра — в буфер frame.uploads. false — записей нет.
    bool recordUploads(FrameResources& frame);
    // Записи в удаляемую или заменяемую текстуру больше не нужны.
    void dropPendingUploads(std::uint32_t texture);
    // Свободное место в таблице текстур (с набором дескрипторов). Пусто — таблица полна.
    std::optional<std::size_t> textureSlot();
    void writeDescriptor(VkDescriptorSet descriptor, VkImageView view, TextureFilter filter);
    [[nodiscard]] const TargetResource* targetResource(const RenderTarget& target) const;
    [[nodiscard]] VkCommandBuffer commands() const { return m_frames[static_cast<std::size_t>(m_frameIndex)].commands; }

    // Проходы кадра.
    void ensurePass();
    void closePass();
    void openWorldPass();
    void openSwapchainPass();
    void openTargetPass(const TargetResource& target, std::optional<Color> clear);
    // После открытия прохода: пайплайн и константы заново.
    void resetPassState(PassClass passClass);
    void bindProgram(Program program, BlendMode blend);
    void pushSpriteConstants();
    // Полноэкранный проход программы program из source (часть uv: scaleU, scaleV, offsetU, offsetV) с параметрами.
    void drawFullscreen(Program program, VkDescriptorSet source, const std::array<float, 4>& uv,
                        const std::array<float, 20>& params);
    void drawFilterFrom(VkDescriptorSet source, float sourceWidth, float sourceHeight, const RectF& sourceRect,
                        const ScreenFilter& filter);
    // Фильтры мира, снимок и сведение мира в область вывода (beginUi).
    void composeWorld();
    // Источник цепочки фильтров: набор текстуры, её размер и использованная часть; scratch — цель пула (вернуть).
    struct ChainSource {
        VkDescriptorSet descriptor = VK_NULL_HANDLE;
        float width = 0.0f;
        float height = 0.0f;
        RectF rect;
        std::uint32_t scratch = 0;
    };
    // Фильтры по очереди через цели пула width × height; последний (если lastToOutput) — в проход вывода openOutput.
    // true — вывод нарисован (источник отпущен); false — нет: дальше — из source (снимки, сведение).
    bool runFilterChain(ChainSource& source, std::span<const ScreenFilter> filters, int width, int height,
                        bool lastToOutput, const std::function<void()>& openOutput);
    // Фильтры кадра (setScreenFilters): промежуточная цель кадра — на экран (endFrame).
    void composeScreen();
    // Промежуточная цель кадра размера области вывода: есть или создана. false — нет (кадр — сразу в swapchain).
    bool ensureScreenTarget();
    void openScreenPass();
    // Область прохода мира в цели — по раскладке m_worldLayout.
    void setWorldPassViewport();
    // Промежуточная цель нужного размера из пула (пинг-понг фильтров, размытие): занята до releaseScratch. Цель,
    // которую читал или писал этот кадр, не удаляется до его конца: вытесняются только давно не нужные.
    std::uint32_t acquireScratch(int width, int height);
    void releaseScratch(std::uint32_t id);
    void trimScratch();

    void pushQuad(VkDescriptorSet descriptor, float textureWidth, float textureHeight, const RectF& source,
                  const RectF& target, Color tint, BlendMode blend) {
        pushQuad(descriptor, textureWidth, textureHeight, source, target, tint, SpriteState{.blend = blend});
    }
    void pushQuad(VkDescriptorSet descriptor, float textureWidth, float textureHeight, const RectF& source,
                  const RectF& target, Color tint, const SpriteState& state);
    // Состояние спрайтов state — в буфер команд (пайплайн, константы SDF, наборы материала).
    void bindSpriteState(const SpriteState& state);
    void flushBatch();
    void bindSpriteBuffers();
    void bindDescriptor(VkDescriptorSet descriptor);
    void recordReadbacks(FrameResources& frame);
    void finishReadbacks(FrameResources& frame);
    void finishScreenshot();
    void countDraw(std::uint32_t vertices) noexcept {
        ++m_drawCalls;
        m_drawVertices += vertices;
    }
    // Метки времени GPU кадра frame (после его fence): время кадра на GPU.
    void readGpuTime(int frame);

    SDL_Window* m_window = nullptr;
    RendererConfig m_config;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties m_properties{};
    std::uint32_t m_queueFamily = 0;
    std::uint32_t m_timestampBits = 0; // значащих бит меток времени очереди; 0 — меток нет
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    VmaAllocator m_allocator = nullptr;
    bool m_halfFloatTargets = false; // RGBA16F годится для цели с смешиванием

    std::array<VkSampler, 4> m_samplers{}; // по TextureFilter: ближайший, линейный, они же с повтором
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    // Шейдеры плагинов (M13e): набор блока кадра, его пул, раскладка пайплайна, сами шейдеры (номер — индекс + 1;
    // nullptr — место свободно), блок кадра.
    VkDescriptorSetLayout m_shaderSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_shaderDescriptorPool = VK_NULL_HANDLE;
    VkPipelineLayout m_shaderPipelineLayout = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<ShaderResource>> m_shaders;
    ShaderFrame m_shaderFrame;
    VkDeviceSize m_uniformAlignment = 256;
    bool m_uniformOverflowWarned = false;
    VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;
    // Проходы: [класс][0 — очистка, 1 — загрузка]. Swapchain — по формату поверхности, пересоздаётся с ним.
    std::array<std::array<VkRenderPass, 2>, kPassClassCount> m_renderPasses{};
    // Готовые пайплайны: их пишут и фоновые задачи (M13b) — атомарно, место заполняется один раз.
    std::array<std::atomic<VkPipeline>, kPipelineCount> m_pipelines{};
    std::vector<core::TaskHandle> m_prewarm; // фоновые задачи пайплайнов
    std::atomic<std::uint32_t> m_pipelinesReady{0};
    std::uint32_t m_framePipelines = 0; // пайплайнов, созданных кадром (фон не успел) — этого кадра
    std::uint32_t m_framePipelinesTotal = 0; // … и с запуска
    std::atomic<bool> m_pipelineCacheDirty{false}; // созданы пайплайны после записи кэша
    std::chrono::steady_clock::time_point m_pipelineCacheSaved; // когда кэш писали последний раз (или запуск)
    std::uint64_t m_pipelineCacheBytes = 0; // размер данных Vulkan, прочитанных или записанных последними
    std::uint32_t m_pipelineCacheCrc = 0; // их контрольная сумма: те же данные заново не пишутся
    std::uint64_t m_pipelineCacheLoaded = 0; // байт кэша, прочитанных при запуске
    core::TaskHandle m_pipelineCacheWrite; // запись файла кэша
    VkFormat m_renderPassFormat = VK_FORMAT_UNDEFINED;
    VkCommandPool m_uploadPool = VK_NULL_HANDLE;
    Buffer m_indexBuffer;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D m_extent{};
    bool m_canCopyFromSwapchain = false;
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_imageViews;
    std::vector<VkFramebuffer> m_framebuffers;
    std::vector<VkSemaphore> m_renderFinished;
    bool m_swapchainDirty = true;
    bool m_surfaceLost = false;
    bool m_restoreRequested = false;

    std::array<FrameResources, kFramesInFlight> m_frames{};
    int m_frameIndex = 0;
    std::uint32_t m_imageIndex = 0;
    bool m_inFrame = false;

    std::vector<TextureResource> m_textures;
    Texture m_white;
    std::vector<MeshResource> m_meshes; // ID меша — индекс + 1; пустой буфер — свободное место
    std::vector<Buffer> m_retiring; // буферы удалённых мешей до отправки следующего кадра (FrameResources::retired)
    std::vector<TargetResource> m_targets; // ID цели — индекс + 1

    Viewport m_viewport;
    WorldScaling m_worldScaling = WorldScaling::PixelArt;
    // Промежуточная цель мира: геометрия (в «пиксель-арте» с дробным масштабом — с увеличением, иначе — размер
    // области вывода) и сама цель; 0 — ещё не создана.
    WorldTarget m_worldTarget;
    std::uint32_t m_worldTargetId = 0;
    bool m_worldTargetsDirty = true;
    bool m_pixelArtTarget = false; // «пиксель-арт» с дробным масштабом: мир всегда идёт через цель
    // Раскладка мира кадра в цели (M13c): плотность (пикселей цели на лп), часть цели под видимой областью, дробный
    // сдвиг при сведении и область прохода. По умолчанию — увеличение цели без сдвига; меняет setWorldView.
    struct WorldLayout {
        double density = 1.0;
        double usedWidth = 0.0;
        double usedHeight = 0.0;
        float shiftX = 0.0f;
        float shiftY = 0.0f;
        double passWidth = 0.0;
        double passHeight = 0.0;
    };
    WorldLayout m_worldLayout;
    // Вид мира был дробным (или масштаб камеры дал дробную сетку в «пиксель-арте»): следующий кадр — через цель.
    bool m_worldShiftWanted = false;
    bool m_worldShiftLastFrame = false;
    // Цели мира не хватило места (масштаб камеры меньше 1 или крупнее): размер для следующего кадра.
    int m_worldTargetGrowWidth = 0;
    int m_worldTargetGrowHeight = 0;
    struct Scratch {
        std::uint32_t id = 0;
        int width = 0;
        int height = 0;
        std::uint64_t usedFrame = 0; // номер кадра (m_frameNumber), когда цель брали последний раз
        bool busy = false;
    };
    std::vector<Scratch> m_scratch; // пул промежуточных целей
    std::uint64_t m_frameNumber = 0;

    // Фильтры мира кадра (сбрасываются в endFrame) и были ли они в прошлом кадре — тогда мир этого кадра идёт
    // через цель; снимок мира — так же.
    std::vector<ScreenFilter> m_worldFilters;
    bool m_filtersLastFrame = false;
    // Фильтры кадра (M13e, цель «экран»): кадр идёт через свою цель размера области вывода, пока они есть.
    std::vector<ScreenFilter> m_screenFilters;
    bool m_screenFiltersLastFrame = false;
    bool m_screenInTarget = false; // кадр рисуется в m_screenTargetId
    bool m_screenPassUsed = false; // проход в цель кадра уже открывался: дальше — с загрузкой
    bool m_composingScreen = false; // фильтры кадра идут на экран: openSwapchainPass — настоящий swapchain
    std::uint32_t m_screenTargetId = 0;
    std::vector<std::uint32_t> m_snapshotTargets; // снимки мира этого кадра (растворение, фон меню — бывают вместе)
    bool m_snapshotWanted = false;

    Phase m_phase = Phase::None;
    OpenPass m_openPass = OpenPass::None;
    bool m_worldInTarget = false; // мир текущего кадра рисуется в промежуточную цель
    bool m_worldPassUsed = false; // проход мира этого кадра уже открывался: дальше — с загрузкой
    bool m_swapchainPassUsed = false;
    PassClass m_passClass = PassClass::Swapchain;
    Color m_barColor;
    RectF m_view; // вид мира или интерфейса
    RectF m_savedView; // вид до beginPass
    int m_targetPassWidth = 0; // размер цели открытого прохода (обрезка в цели, setClip)
    int m_targetPassHeight = 0;
    float m_passWidth = 0.0f; // размер области открытого прохода в пикселях (блок кадра шейдеров: targetSize)
    float m_passHeight = 0.0f;
    PushConstants m_constants;
    VkRect2D m_uiScissor{}; // обрезка интерфейса (setClip), в пикселях swapchain
    bool m_spriteConstants = false; // константы спрайтов (вид) загружены; фильтр их затирает
    std::uint32_t m_vertexCount = 0;
    std::uint32_t m_batchStart = 0;
    VkDescriptorSet m_batchDescriptor = VK_NULL_HANDLE;
    VkPipeline m_boundPipeline = VK_NULL_HANDLE;
    Program m_boundProgram = Program::Sprite;
    BlendMode m_boundBlend = BlendMode::Normal;
    // Состояние спрайтов в буфере команд (M13e: SDF и материалы); valid — false после смены пайплайна или констант
    // не через bindSpriteState (полноэкранный проход, новый проход).
    SpriteState m_spriteState;
    bool m_spriteStateValid = false;
    // Последний блок кадра материала: тот же шейдер и блок — тот же сдвиг (без нового блока и без разрыва пакета).
    std::uint32_t m_materialShader = 0;
    ShaderBlock m_materialBlock;
    VkDeviceSize m_materialUniform = 0;
    bool m_materialBlockValid = false;
    std::uint32_t m_shaderDraws = 0;
    bool m_overflowWarned = false;
    // Какие буферы вершин и индексов привязаны: 0 — спрайтов кадра, иначе номер части геометрии.
    std::uint32_t m_boundGeometry = 0;
    std::vector<PendingReadback> m_readbackRequests; // до конца кадра

    ScreenshotState m_screenshot;

    // Статистика кадра (профайлер): счётчики текущего кадра, итог последнего, память, метки времени GPU.
    std::uint32_t m_drawCalls = 0;
    std::uint32_t m_drawVertices = 0;
    std::uint32_t m_filterPasses = 0;
    std::uint32_t m_renderPassCount = 0;
    FrameStats m_lastStats;
    std::uint64_t m_textureBytes = 0;
    std::uint64_t m_bufferBytes = 0;
    VkQueryPool m_timestamps = VK_NULL_HANDLE; // по четыре метки на кадр в полёте: кадр и отрезок кадра
    std::array<bool, kFramesInFlight> m_timestampsWritten{};
    // Отрезок кадра (beginGpuSection … endGpuSection, M13d): метки 2 и 3 кадра в полёте; 0 — не начат, 1 — начат,
    // 2 — закончен.
    std::array<int, kFramesInFlight> m_sectionState{};
};

// ---------------------------------------------------------------------------------------------
// Инициализация

bool VulkanRenderer::init(SDL_Window* window, const RendererConfig& config, std::string& error) {
    m_window = window;
    m_config = config;
    m_worldScaling = config.worldScaling;
    return createInstance(error) && createSurface(error) && pickPhysicalDevice(error) && createDevice(error) &&
           createAllocator(error) && createStaticResources(error);
}

bool VulkanRenderer::createInstance(std::string& error) {
    auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (getInstanceProcAddr == nullptr) {
        error = std::string("Vulkan не найден в системе: ") + SDL_GetError();
        return false;
    }
    volkInitializeCustom(getInstanceProcAddr);

    std::uint32_t loaderVersion = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion != nullptr) {
        vkEnumerateInstanceVersion(&loaderVersion);
    }
    if (loaderVersion < VK_API_VERSION_1_1) {
        error = "Нужен Vulkan 1.1, а в системе только " + versionText(loaderVersion) + ". Обновите драйвер видеокарты.";
        return false;
    }

    Uint32 sdlExtensionCount = 0;
    const char* const* sdlExtensions = SDL_Vulkan_GetInstanceExtensions(&sdlExtensionCount);
    if (sdlExtensions == nullptr) {
        error = std::string("SDL не смог получить расширения Vulkan: ") + SDL_GetError();
        return false;
    }
    std::vector<const char*> extensions(sdlExtensions, sdlExtensions + sdlExtensionCount);
    std::vector<const char*> layers;

    bool debugUtils = false;
    if (m_config.validation) {
        std::uint32_t layerCount = 0;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
        std::vector<VkLayerProperties> available(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, available.data());
        const bool hasValidation = std::any_of(available.begin(), available.end(), [](const VkLayerProperties& l) {
            return std::strcmp(l.layerName, kValidationLayer) == 0;
        });
        if (hasValidation) {
            layers.push_back(kValidationLayer);
        } else {
            RCCFRG_LOG_WARN("render", "Слой проверки Vulkan не установлен, работаем без него");
        }

        std::uint32_t extensionCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> availableExtensions(extensionCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, availableExtensions.data());
        if (hasExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            debugUtils = true;
        }
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Raccoon RPG Forge Player";
    app.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    app.pEngineName = "Raccoon RPG Forge";
    app.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();

    const VkResult result = vkCreateInstance(&info, nullptr, &m_instance);
    if (result != VK_SUCCESS) {
        error = std::string("Не удалось создать экземпляр Vulkan: ") + resultName(result);
        return false;
    }
    volkLoadInstance(m_instance);

    if (debugUtils) {
        VkDebugUtilsMessengerCreateInfoEXT messenger{};
        messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        messenger.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger.pfnUserCallback = debugCallback;
        check(vkCreateDebugUtilsMessengerEXT(m_instance, &messenger, nullptr, &m_debugMessenger),
              "vkCreateDebugUtilsMessengerEXT");
    }
    RCCFRG_LOG_INFO("render", "Vulkan: загрузчик %s, слой проверки %s", versionText(loaderVersion).c_str(),
                    layers.empty() ? "выключен" : "включён");
    return true;
}

bool VulkanRenderer::createSurface(std::string& error) {
    if (!SDL_Vulkan_CreateSurface(m_window, m_instance, nullptr, &m_surface)) {
        error = std::string("Не удалось создать поверхность Vulkan для окна: ") + SDL_GetError();
        return false;
    }
    return true;
}

bool VulkanRenderer::pickPhysicalDevice(std::string& error) {
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

    int bestScore = -1;
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(device, &props);
        if (props.apiVersion < VK_API_VERSION_1_1) {
            continue;
        }

        std::uint32_t extensionCount = 0;
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> extensions(extensionCount);
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, extensions.data());
        if (!hasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            continue;
        }

        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());

        for (std::uint32_t family = 0; family < familyCount; ++family) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(device, family, m_surface, &present);
            if ((families[family].queueFlags & static_cast<VkQueueFlags>(VK_QUEUE_GRAPHICS_BIT)) == 0 ||
                present != VK_TRUE) {
                continue;
            }
            int score = 0;
            switch (props.deviceType) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                score = 3;
                break;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                score = 2;
                break;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                score = 1;
                break;
            default:
                score = 0; // в том числе программный рендер (lavapipe, SwiftShader)
                break;
            }
            if (score > bestScore) {
                bestScore = score;
                m_physicalDevice = device;
                m_properties = props;
                m_queueFamily = family;
                m_timestampBits = props.limits.timestampPeriod > 0.0f ? families[family].timestampValidBits : 0;
            }
            break;
        }
    }

    if (m_physicalDevice == VK_NULL_HANDLE) {
        error = "Не найдена видеокарта с поддержкой Vulkan 1.1 и вывода в окно.";
        return false;
    }
    RCCFRG_LOG_INFO("render", "GPU: %s, Vulkan %s, драйвер %u", m_properties.deviceName,
                    versionText(m_properties.apiVersion).c_str(), m_properties.driverVersion);
    return true;
}

bool VulkanRenderer::createDevice(std::string& error) {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = m_queueFamily;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;

    const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;

    const VkResult result = vkCreateDevice(m_physicalDevice, &info, nullptr, &m_device);
    if (result != VK_SUCCESS) {
        error = std::string("Не удалось создать устройство Vulkan: ") + resultName(result);
        return false;
    }
    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
    return true;
}

bool VulkanRenderer::createAllocator(std::string& error) {
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.physicalDevice = m_physicalDevice;
    info.device = m_device;
    info.instance = m_instance;
    info.vulkanApiVersion = VK_API_VERSION_1_1;
    info.pVulkanFunctions = &functions;

    const VkResult result = vmaCreateAllocator(&info, &m_allocator);
    if (result != VK_SUCCESS) {
        error = std::string("Не удалось создать распределитель памяти GPU: ") + resultName(result);
        return false;
    }
    return true;
}

bool VulkanRenderer::createStaticResources(std::string& error) {
    error = "Не удалось подготовить ресурсы рендера (подробности в логе).";

    // Порядок — как у TextureFilter: Nearest, Linear, NearestRepeat, LinearRepeat.
    for (int i = 0; i < 4; ++i) {
        const VkFilter filter = i % 2 == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        const VkSamplerAddressMode address =
            i < 2 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VkSamplerCreateInfo sampler{};
        sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.magFilter = filter;
        sampler.minFilter = filter;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = address;
        sampler.addressModeV = address;
        sampler.addressModeW = address;
        sampler.maxLod = 0.0f;
        if (!check(vkCreateSampler(m_device, &sampler, nullptr, &m_samplers[static_cast<std::size_t>(i)]),
                   "vkCreateSampler")) {
            return false;
        }
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    if (!check(vkCreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &m_setLayout),
               "vkCreateDescriptorSetLayout")) {
        return false;
    }

    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTextures};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = kMaxTextures;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (!check(vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_descriptorPool), "vkCreateDescriptorPool")) {
        return false;
    }

    VkPushConstantRange pushRange{kConstantStages, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pipelineLayout{};
    pipelineLayout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayout.setLayoutCount = 1;
    pipelineLayout.pSetLayouts = &m_setLayout;
    pipelineLayout.pushConstantRangeCount = 1;
    pipelineLayout.pPushConstantRanges = &pushRange;
    if (!check(vkCreatePipelineLayout(m_device, &pipelineLayout, nullptr, &m_pipelineLayout),
               "vkCreatePipelineLayout")) {
        return false;
    }

    // Шейдеры плагинов (M13e): набор 1 — блок кадра (буфер констант кадра с динамическим сдвигом), наборы 0, 2, 3 —
    // текстуры (раскладка движка); константы вызова — те же, что у движка: раскладки совместимы по набору 0.
    VkDescriptorSetLayoutBinding uniformBinding{};
    uniformBinding.binding = 0;
    uniformBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    uniformBinding.descriptorCount = 1;
    uniformBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo uniformLayout{};
    uniformLayout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    uniformLayout.bindingCount = 1;
    uniformLayout.pBindings = &uniformBinding;
    if (!check(vkCreateDescriptorSetLayout(m_device, &uniformLayout, nullptr, &m_shaderSetLayout),
               "vkCreateDescriptorSetLayout")) {
        return false;
    }
    const std::array<VkDescriptorSetLayout, 4> shaderSets{m_setLayout, m_shaderSetLayout, m_setLayout, m_setLayout};
    VkPipelineLayoutCreateInfo shaderLayout = pipelineLayout;
    shaderLayout.setLayoutCount = static_cast<std::uint32_t>(shaderSets.size());
    shaderLayout.pSetLayouts = shaderSets.data();
    if (!check(vkCreatePipelineLayout(m_device, &shaderLayout, nullptr, &m_shaderPipelineLayout),
               "vkCreatePipelineLayout")) {
        return false;
    }
    VkDescriptorPoolSize uniformPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kFramesInFlight};
    VkDescriptorPoolCreateInfo uniformPool{};
    uniformPool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    uniformPool.maxSets = kFramesInFlight;
    uniformPool.poolSizeCount = 1;
    uniformPool.pPoolSizes = &uniformPoolSize;
    if (!check(vkCreateDescriptorPool(m_device, &uniformPool, nullptr, &m_shaderDescriptorPool),
               "vkCreateDescriptorPool")) {
        return false;
    }
    m_uniformAlignment = std::max<VkDeviceSize>(m_properties.limits.minUniformBufferOffsetAlignment, 16);

    // Кэш пайплайнов — с данными прошлого запуска, если файл свой и цел. Драйвер, который их всё же не принял, —
    // пустой кэш.
    const std::vector<std::uint8_t> cacheFile = loadPipelineCache();
    const std::span<const std::uint8_t> cacheData =
        cacheFile.empty() ? std::span<const std::uint8_t>{} : unpackPipelineCache(pipelineCacheIdentity(), cacheFile);
    VkPipelineCacheCreateInfo cacheInfo{};
    cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cacheInfo.initialDataSize = cacheData.size();
    cacheInfo.pInitialData = cacheData.empty() ? nullptr : cacheData.data();
    VkResult cacheResult = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache);
    if (cacheResult != VK_SUCCESS && !cacheData.empty()) {
        RCCFRG_LOG_INFO("render", "Кэш пайплайнов: драйвер не принял данные с диска — кэш пустой");
        cacheInfo.initialDataSize = 0;
        cacheInfo.pInitialData = nullptr;
        m_pipelineCache = VK_NULL_HANDLE;
        cacheResult = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache);
    } else if (cacheResult == VK_SUCCESS && !cacheData.empty()) {
        m_pipelineCacheLoaded = cacheData.size();
        m_pipelineCacheBytes = cacheData.size();
        m_pipelineCacheCrc = core::crc32(cacheData);
        RCCFRG_LOG_INFO("render", "Кэш пайплайнов: загружен %zu байт", cacheData.size());
    }
    if (!check(cacheResult, "vkCreatePipelineCache")) {
        return false;
    }
    m_pipelineCacheSaved = std::chrono::steady_clock::now();

    VkCommandPoolCreateInfo uploadPool{};
    uploadPool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    uploadPool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    uploadPool.queueFamilyIndex = m_queueFamily;
    if (!check(vkCreateCommandPool(m_device, &uploadPool, nullptr, &m_uploadPool), "vkCreateCommandPool")) {
        return false;
    }

    // Индексы квадов: 0-1-2, 2-3-0, затем то же со сдвигом на 4.
    const VkDeviceSize indexBytes = sizeof(std::uint16_t) * kMaxSprites * 6;
    if (!createBuffer(indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, m_indexBuffer)) {
        return false;
    }
    auto* indices = static_cast<std::uint16_t*>(m_indexBuffer.mapped);
    for (std::uint32_t quad = 0; quad < kMaxSprites; ++quad) {
        const auto base = static_cast<std::uint16_t>(quad * 4);
        std::uint16_t* out = indices + std::size_t{6} * quad;
        out[0] = base;
        out[1] = static_cast<std::uint16_t>(base + 1);
        out[2] = static_cast<std::uint16_t>(base + 2);
        out[3] = static_cast<std::uint16_t>(base + 2);
        out[4] = static_cast<std::uint16_t>(base + 3);
        out[5] = base;
    }
    vmaFlushAllocation(m_allocator, m_indexBuffer.allocation, 0, VK_WHOLE_SIZE);

    for (FrameResources& frame : m_frames) {
        // Пул кадра сбрасывается целиком (vkResetCommandPool в beginFrame), а не по буферу: так советуют best
        // practices слоя проверки (M7a) — драйверу не нужно следить за каждым буфером пула отдельно.
        VkCommandPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = m_queueFamily;
        if (!check(vkCreateCommandPool(m_device, &pool, nullptr, &frame.pool), "vkCreateCommandPool")) {
            return false;
        }
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = frame.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 2;
        std::array<VkCommandBuffer, 2> buffers{};
        if (!check(vkAllocateCommandBuffers(m_device, &alloc, buffers.data()), "vkAllocateCommandBuffers")) {
            return false;
        }
        frame.commands = buffers[0];
        frame.uploads = buffers[1];
        VkSemaphoreCreateInfo semaphore{};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (!check(vkCreateSemaphore(m_device, &semaphore, nullptr, &frame.imageAvailable), "vkCreateSemaphore") ||
            !check(vkCreateFence(m_device, &fence, nullptr, &frame.inFlight), "vkCreateFence")) {
            return false;
        }
        if (!createBuffer(sizeof(SpriteVertex) * kMaxVertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                          VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, frame.vertices)) {
            return false;
        }
        // Блоки кадра шейдеров плагинов (M13e).
        if (!createBuffer(kShaderUniformBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, frame.uniforms)) {
            return false;
        }
        VkDescriptorSetAllocateInfo uniformAlloc{};
        uniformAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        uniformAlloc.descriptorPool = m_shaderDescriptorPool;
        uniformAlloc.descriptorSetCount = 1;
        uniformAlloc.pSetLayouts = &m_shaderSetLayout;
        if (!check(vkAllocateDescriptorSets(m_device, &uniformAlloc, &frame.uniformSet), "vkAllocateDescriptorSets")) {
            return false;
        }
        const VkDescriptorBufferInfo uniformInfo{frame.uniforms.buffer, 0, sizeof(ShaderBlock)};
        VkWriteDescriptorSet uniformWrite{};
        uniformWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        uniformWrite.dstSet = frame.uniformSet;
        uniformWrite.dstBinding = 0;
        uniformWrite.descriptorCount = 1;
        uniformWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        uniformWrite.pBufferInfo = &uniformInfo;
        vkUpdateDescriptorSets(m_device, 1, &uniformWrite, 0, nullptr);
    }

    // Метки времени GPU (профайлер): начало и конец кадра. Нет — время GPU не считается.
    if (m_timestampBits > 0) {
        VkQueryPoolCreateInfo queries{};
        queries.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queries.queryCount = kFramesInFlight * kTimestampsPerFrame;
        if (!check(vkCreateQueryPool(m_device, &queries, nullptr, &m_timestamps), "vkCreateQueryPool")) {
            m_timestamps = VK_NULL_HANDLE;
        }
    }
    RCCFRG_LOG_INFO("render", "Метки времени GPU: %s", m_timestamps != VK_NULL_HANDLE ? "есть" : "нет");

    Image white;
    white.width = 1;
    white.height = 1;
    white.pixels = {255, 255, 255, 255};
    m_white = createTexture(white, TextureFilter::Nearest);
    if (!m_white.valid()) {
        return false;
    }

    VkFormatProperties halfFloat{};
    vkGetPhysicalDeviceFormatProperties(m_physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &halfFloat);
    const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    m_halfFloatTargets = (halfFloat.optimalTilingFeatures & needed) == needed;

    for (int load = 0; load < 2; ++load) {
        for (const PassClass passClass : {PassClass::Rgba8, PassClass::Rgba16F}) {
            const VkFormat format = passClass == PassClass::Rgba8 || !m_halfFloatTargets
                                        ? VK_FORMAT_R8G8B8A8_UNORM
                                        : VK_FORMAT_R16G16B16A16_SFLOAT;
            VkRenderPass& pass = m_renderPasses[static_cast<std::size_t>(passClass)][static_cast<std::size_t>(load)];
            pass = createRenderPass(format, load != 0, false);
            if (pass == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    // Пайплайны — в фоне, пока игра грузит данные: проходы swapchain — уже сейчас, по формату поверхности (первый
    // кадр их не пересоздаёт), цели RGBA16F — только где формат есть (иначе цели RGBA8).
    if (const std::optional<VkSurfaceFormatKHR> surfaceFormat = chooseSurfaceFormat()) {
        (void)createSwapchainPasses(surfaceFormat->format);
    }
    prewarmPipelines(PassClass::Rgba8);
    if (m_halfFloatTargets) {
        prewarmPipelines(PassClass::Rgba16F);
    }

    error.clear();
    return true;
}

// Проход с одним цветовым вложением. Цель: после прохода — чтение в шейдере (SHADER_READ_ONLY), загрузка — из него
// же. Swapchain: после прохода — вывод (PRESENT_SRC), загрузка — из него же. Варианты «очистка» и «загрузка» одного
// формата совместимы: кадровые буферы и пайплайны у них общие.
VkRenderPass VulkanRenderer::createRenderPass(VkFormat format, bool load, bool swapchain) {
    const VkImageLayout ready = swapchain ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = load ? ready : VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = ready;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    std::array<VkSubpassDependency, 2> dependencies{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    std::uint32_t dependencyCount = 1;
    if (swapchain) {
        // Образ получен (семафор ждёт этой стадии); с загрузкой — после записи прежнего прохода в него. Зависимости
        // у вариантов одинаковые: иначе проходы несовместимы (кадровые буферы и пайплайны общие).
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    } else {
        // Прежнее чтение цели (шейдер, копия на CPU) — до новой записи; прежняя запись — до загрузки.
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        // Запись цели — до чтения в шейдере следующих проходов и до копии на CPU.
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        dependencyCount = 2;
    }

    VkRenderPassCreateInfo renderPass{};
    renderPass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPass.attachmentCount = 1;
    renderPass.pAttachments = &color;
    renderPass.subpassCount = 1;
    renderPass.pSubpasses = &subpass;
    renderPass.dependencyCount = dependencyCount;
    renderPass.pDependencies = dependencies.data();
    VkRenderPass handle = VK_NULL_HANDLE;
    if (!check(vkCreateRenderPass(m_device, &renderPass, nullptr, &handle), "vkCreateRenderPass")) {
        return VK_NULL_HANDLE;
    }
    return handle;
}

bool VulkanRenderer::createSwapchainPasses(VkFormat format) {
    auto& passes = m_renderPasses[static_cast<std::size_t>(PassClass::Swapchain)];
    passes[0] = createRenderPass(format, false, true);
    passes[1] = createRenderPass(format, true, true);
    if (passes[0] == VK_NULL_HANDLE || passes[1] == VK_NULL_HANDLE) {
        destroySwapchainPasses();
        return false;
    }
    m_renderPassFormat = format;
    prewarmPipelines(PassClass::Swapchain);
    for (const std::unique_ptr<ShaderResource>& shader : m_shaders) {
        if (shader != nullptr) {
            prewarmShader(*shader, PassClass::Swapchain);
        }
    }
    return true;
}

void VulkanRenderer::destroySwapchainPasses() {
    destroyPipelines(PassClass::Swapchain);
    for (VkRenderPass& pass : m_renderPasses[static_cast<std::size_t>(PassClass::Swapchain)]) {
        if (pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(m_device, pass, nullptr);
            pass = VK_NULL_HANDLE;
        }
    }
    m_renderPassFormat = VK_FORMAT_UNDEFINED;
}

void VulkanRenderer::destroyPipelines(PassClass passClass) {
    waitPrewarm();
    for (const std::unique_ptr<ShaderResource>& shader : m_shaders) {
        if (shader != nullptr) {
            destroyShaderPipelines(*shader, passClass);
        }
    }
    for (int program = 0; program < kProgramCount; ++program) {
        for (int blend = 0; blend < kBlendModeCount; ++blend) {
            std::atomic<VkPipeline>& slot = m_pipelines[pipelineIndex(program, blend, static_cast<int>(passClass))];
            if (const VkPipeline handle = slot.exchange(VK_NULL_HANDLE); handle != VK_NULL_HANDLE) {
                vkDestroyPipeline(m_device, handle, nullptr);
                m_pipelinesReady.fetch_sub(1);
            }
        }
    }
}

VkPipeline VulkanRenderer::storePipeline(std::size_t index, VkPipeline created) {
    if (created == VK_NULL_HANDLE) {
        return m_pipelines[index].load(std::memory_order_acquire);
    }
    VkPipeline expected = VK_NULL_HANDLE;
    if (m_pipelines[index].compare_exchange_strong(expected, created, std::memory_order_acq_rel)) {
        m_pipelinesReady.fetch_add(1);
        m_pipelineCacheDirty.store(true);
        return created;
    }
    vkDestroyPipeline(m_device, created, nullptr); // другой поток успел раньше
    return expected;
}

VkPipeline VulkanRenderer::pipeline(Program program, BlendMode blend, PassClass passClass) {
    const std::size_t index =
        pipelineIndex(static_cast<int>(program), static_cast<int>(blend), static_cast<int>(passClass));
    if (const VkPipeline ready = m_pipelines[index].load(std::memory_order_acquire); ready != VK_NULL_HANDLE) {
        return ready;
    }
    const VkRenderPass renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][0];
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    // Фон не успел (или пайплайн не из известных заранее): кадр создаёт его сам.
    ++m_framePipelines;
    ++m_framePipelinesTotal;
    return storePipeline(index, createPipeline(program, blend, renderPass));
}

void VulkanRenderer::prewarmPipelines(PassClass passClass) {
    const VkRenderPass renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][0];
    if (!m_config.prewarmPipelines || renderPass == VK_NULL_HANDLE) {
        return;
    }
    for (int program = 0; program < kProgramCount; ++program) {
        for (int blend = 0; blend < kBlendModeCount; ++blend) {
            if (!knownPipeline(program, blend)) {
                continue;
            }
            const std::size_t index = pipelineIndex(program, blend, static_cast<int>(passClass));
            // Проход — значением: главный поток удаляет его только после waitPrewarm.
            m_prewarm.push_back(core::jobs().schedule(
                [this, index, program, blend, renderPass] {
                    if (m_pipelines[index].load(std::memory_order_acquire) == VK_NULL_HANDLE) {
                        (void)storePipeline(index, createPipeline(static_cast<Program>(program),
                                                                  static_cast<BlendMode>(blend), renderPass));
                    }
                },
                {}, core::JobPriority::Background));
        }
    }
}

void VulkanRenderer::waitPrewarm() {
    core::jobs().waitAll(m_prewarm);
    m_prewarm.clear();
}

PipelineCacheIdentity VulkanRenderer::pipelineCacheIdentity() const {
    PipelineCacheIdentity identity;
    identity.engineVersion = core::versionString();
    identity.vendorId = m_properties.vendorID;
    identity.deviceId = m_properties.deviceID;
    identity.driverVersion = m_properties.driverVersion;
    std::copy(std::begin(m_properties.pipelineCacheUUID), std::end(m_properties.pipelineCacheUUID),
              identity.cacheUuid.begin());
    return identity;
}

std::vector<std::uint8_t> VulkanRenderer::loadPipelineCache() {
    const std::string& path = m_config.pipelineCachePath;
    if (path.empty() || !core::fileExists(path)) {
        return {};
    }
    std::string error;
    std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path, error);
    if (!bytes) {
        return {};
    }
    std::string reason;
    if (unpackPipelineCache(pipelineCacheIdentity(), *bytes, &reason).empty()) {
        // Чужой или испорченный файл — молча: пайплайны создадутся заново, файл перепишется.
        RCCFRG_LOG_INFO("render", "Кэш пайплайнов на диске не подходит (%s) — создаётся заново", reason.c_str());
        return {};
    }
    return std::move(*bytes);
}

void VulkanRenderer::savePipelineCache(bool wait) {
    const std::string& path = m_config.pipelineCachePath;
    if (path.empty() || m_pipelineCache == VK_NULL_HANDLE || !m_pipelineCacheDirty.load()) {
        return;
    }
    if (!wait && !m_pipelineCacheWrite.done()) {
        return; // прошлая запись ещё идёт — в следующий раз
    }
    m_pipelineCacheDirty.store(false);
    m_pipelineCacheSaved = std::chrono::steady_clock::now();
    std::size_t size = 0;
    if (vkGetPipelineCacheData(m_device, m_pipelineCache, &size, nullptr) != VK_SUCCESS || size == 0) {
        return;
    }
    std::vector<std::uint8_t> data(size);
    if (vkGetPipelineCacheData(m_device, m_pipelineCache, &size, data.data()) != VK_SUCCESS) {
        return;
    }
    data.resize(size);
    const std::uint32_t crc = core::crc32(data);
    if (data.size() == m_pipelineCacheBytes && crc == m_pipelineCacheCrc) {
        return; // все пайплайны нашлись в кэше — на диске то же самое
    }
    m_pipelineCacheBytes = data.size();
    m_pipelineCacheCrc = crc;
    auto write = [path, file = packPipelineCache(pipelineCacheIdentity(), data), bytes = data.size()] {
        (void)core::createDirectories(core::parentPath(path));
        if (core::writeFileAtomic(path, file)) {
            RCCFRG_LOG_INFO("render", "Кэш пайплайнов: записан %zu байт", bytes);
        }
    };
    core::jobs().wait(m_pipelineCacheWrite);
    if (wait) {
        write();
    } else {
        m_pipelineCacheWrite = core::jobs().schedule(std::move(write), {}, core::JobPriority::Background);
    }
}

VkShaderModule VulkanRenderer::createModule(const std::uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    check(vkCreateShaderModule(m_device, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

VkPipeline VulkanRenderer::createPipeline(Program program, BlendMode blend, VkRenderPass renderPass) {
    const bool sprite = spriteProgram(program);
    VkShaderModule vertex = sprite ? createModule(kSpriteVertSpirv, sizeof(kSpriteVertSpirv))
                                   : createModule(kFullscreenVertSpirv, sizeof(kFullscreenVertSpirv));
    VkShaderModule fragment = VK_NULL_HANDLE;
    switch (program) {
    case Program::Sprite:
        fragment = createModule(kSpriteFragSpirv, sizeof(kSpriteFragSpirv));
        break;
    case Program::Color:
        fragment = createModule(kColorFragSpirv, sizeof(kColorFragSpirv));
        break;
    case Program::Blur:
        fragment = createModule(kBlurFragSpirv, sizeof(kBlurFragSpirv));
        break;
    case Program::Wave:
        fragment = createModule(kWaveFragSpirv, sizeof(kWaveFragSpirv));
        break;
    case Program::TextSdf:
        fragment = createModule(kTextSdfFragSpirv, sizeof(kTextSdfFragSpirv));
        break;
    }
    // Умножение и экран — с цветом, умноженным на прозрачность (sprite.frag, kPremultiply).
    const VkBool32 premultiply = blend == BlendMode::Multiply || blend == BlendMode::Screen ? VK_TRUE : VK_FALSE;
    const VkSpecializationMapEntry specializationEntry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo specialization{};
    specialization.mapEntryCount = 1;
    specialization.pMapEntries = &specializationEntry;
    specialization.dataSize = sizeof(premultiply);
    specialization.pData = &premultiply;
    // Фильтр в обычном режиме пишет результат как есть: он заменяет содержимое прохода, а не ложится поверх.
    VkPipeline out = VK_NULL_HANDLE;
    if (vertex != VK_NULL_HANDLE && fragment != VK_NULL_HANDLE) {
        out = buildPipeline(vertex, fragment, sprite, !sprite && blend == BlendMode::Normal, blend, renderPass,
                            m_pipelineLayout, program == Program::Sprite ? &specialization : nullptr);
    }
    vkDestroyShaderModule(m_device, vertex, nullptr);
    vkDestroyShaderModule(m_device, fragment, nullptr);
    return out;
}

VkPipeline VulkanRenderer::buildPipeline(VkShaderModule vertex, VkShaderModule fragment, bool vertexInput, bool replace,
                                         BlendMode blend, VkRenderPass renderPass, VkPipelineLayout layout,
                                         const VkSpecializationInfo* specialization) {
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = specialization;

    VkVertexInputBindingDescription vertexBinding{0, sizeof(SpriteVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> attributes{{
        {0, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(SpriteVertex, x))},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(SpriteVertex, u))},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, static_cast<std::uint32_t>(offsetof(SpriteVertex, color))},
    }};
    VkPipelineVertexInputStateCreateInfo vertexState{};
    vertexState.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    if (vertexInput) {
        vertexState.vertexBindingDescriptionCount = 1;
        vertexState.pVertexBindingDescriptions = &vertexBinding;
        vertexState.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
        vertexState.pVertexAttributeDescriptions = attributes.data();
    }

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Прозрачность цели (альфа) копится одинаково во всех режимах, кроме «максимума»: снимок мира с полупрозрачным
    // слоем остаётся непрозрачным там, где мир был непрозрачен.
    VkPipelineColorBlendAttachmentState blendState{};
    blendState.blendEnable = replace ? VK_FALSE : VK_TRUE;
    blendState.colorBlendOp = VK_BLEND_OP_ADD;
    blendState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendState.alphaBlendOp = VK_BLEND_OP_ADD;
    switch (blend) {
    case BlendMode::Normal:
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    case BlendMode::Add:
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case BlendMode::Multiply:
        // dst · (src · a + (1 − a)) — цвет уже умножен на a: полупрозрачный край умножает слабее.
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case BlendMode::Screen:
        // src · a · (1 − dst) + dst — цвет уже умножен на a.
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case BlendMode::Max:
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendState.colorBlendOp = VK_BLEND_OP_MAX;
        blendState.alphaBlendOp = VK_BLEND_OP_MAX;
        break;
    case BlendMode::Light:
        // src · dst + dst · src: карта освещения (половина света) умножается на мир вдвое.
        blendState.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        blendState.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
        blendState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    }
    blendState.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendState;

    const std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertexState;
    info.pInputAssemblyState = &inputAssembly;
    info.pViewportState = &viewportState;
    info.pRasterizationState = &rasterization;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    info.renderPass = renderPass;
    info.subpass = 0;

    VkPipeline out = VK_NULL_HANDLE;
    if (!check(vkCreateGraphicsPipelines(m_device, m_pipelineCache, 1, &info, nullptr, &out),
               "vkCreateGraphicsPipelines") &&
        out != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, out, nullptr);
        out = VK_NULL_HANDLE;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Шейдеры плагинов (M13e)

ShaderResource* VulkanRenderer::shaderResource(const Shader& shader) const {
    if (!shader.valid() || shader.id > m_shaders.size()) {
        return nullptr;
    }
    return m_shaders[shader.id - 1].get();
}

VkPipeline VulkanRenderer::createShaderPipeline(const ShaderResource& shader, BlendMode blend,
                                                VkRenderPass renderPass) {
    const bool material = shader.kind == ShaderKind::Material;
    VkShaderModule vertex = material ? createModule(kSpriteVertSpirv, sizeof(kSpriteVertSpirv))
                                     : createModule(kFullscreenVertSpirv, sizeof(kFullscreenVertSpirv));
    VkPipeline out = VK_NULL_HANDLE;
    if (vertex != VK_NULL_HANDLE) {
        out = buildPipeline(vertex, shader.fragment, material, !material && blend == BlendMode::Normal, blend,
                            renderPass, m_shaderPipelineLayout, nullptr);
    }
    vkDestroyShaderModule(m_device, vertex, nullptr);
    return out;
}

VkPipeline VulkanRenderer::shaderPipeline(ShaderResource& shader, BlendMode blend, PassClass passClass) {
    std::atomic<VkPipeline>& slot =
        shader.pipelines[static_cast<std::size_t>(blend) * kPassClassCount + static_cast<std::size_t>(passClass)];
    if (const VkPipeline ready = slot.load(std::memory_order_acquire); ready != VK_NULL_HANDLE) {
        return ready;
    }
    const VkRenderPass renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][0];
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    ++m_framePipelines;
    ++m_framePipelinesTotal;
    const VkPipeline created = createShaderPipeline(shader, blend, renderPass);
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    VkPipeline expected = VK_NULL_HANDLE;
    if (slot.compare_exchange_strong(expected, created, std::memory_order_acq_rel)) {
        m_pipelinesReady.fetch_add(1);
        m_pipelineCacheDirty.store(true);
        return created;
    }
    vkDestroyPipeline(m_device, created, nullptr);
    return expected;
}

void VulkanRenderer::prewarmShader(ShaderResource& shader, PassClass passClass) {
    const VkRenderPass renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][0];
    if (!m_config.prewarmPipelines || renderPass == VK_NULL_HANDLE) {
        return;
    }
    // Фильтр и материал рисуются в обычном режиме: в цель мира (RGBA8) и на экран.
    std::atomic<VkPipeline>& slot = shader.pipelines[static_cast<std::size_t>(BlendMode::Normal) * kPassClassCount +
                                                     static_cast<std::size_t>(passClass)];
    ShaderResource* target = &shader; // ресурс не двигается (unique_ptr); удаление ждёт фоновые задачи
    m_prewarm.push_back(core::jobs().schedule(
        [this, target, &slot, renderPass] {
            if (slot.load(std::memory_order_acquire) != VK_NULL_HANDLE) {
                return;
            }
            const VkPipeline created = createShaderPipeline(*target, BlendMode::Normal, renderPass);
            VkPipeline expected = VK_NULL_HANDLE;
            if (created == VK_NULL_HANDLE) {
                return;
            }
            if (slot.compare_exchange_strong(expected, created, std::memory_order_acq_rel)) {
                m_pipelinesReady.fetch_add(1);
                m_pipelineCacheDirty.store(true);
            } else {
                vkDestroyPipeline(m_device, created, nullptr);
            }
        },
        {}, core::JobPriority::Background));
}

void VulkanRenderer::destroyShaderPipelines(ShaderResource& shader, std::optional<PassClass> passClass) {
    for (int blend = 0; blend < kBlendModeCount; ++blend) {
        for (int pass = 0; pass < kPassClassCount; ++pass) {
            if (passClass && static_cast<int>(*passClass) != pass) {
                continue;
            }
            std::atomic<VkPipeline>& slot =
                shader.pipelines[static_cast<std::size_t>(blend) * kPassClassCount + static_cast<std::size_t>(pass)];
            if (const VkPipeline handle = slot.exchange(VK_NULL_HANDLE); handle != VK_NULL_HANDLE) {
                vkDestroyPipeline(m_device, handle, nullptr);
                m_pipelinesReady.fetch_sub(1);
            }
        }
    }
}

Shader VulkanRenderer::createShader(std::span<const std::uint32_t> spirv, ShaderKind kind) {
    if (spirv.size() < 5 || spirv[0] != kSpirvMagic) {
        RCCFRG_LOG_ERROR("render", "Шейдер плагина: не SPIR-V");
        return {};
    }
    auto resource = std::make_unique<ShaderResource>();
    resource->kind = kind;
    resource->fragment = createModule(spirv.data(), spirv.size_bytes());
    if (resource->fragment == VK_NULL_HANDLE) {
        return {};
    }
    std::size_t slot = 0;
    while (slot < m_shaders.size() && m_shaders[slot] != nullptr) {
        ++slot;
    }
    if (slot == m_shaders.size()) {
        m_shaders.emplace_back();
    }
    ShaderResource& created = *resource;
    m_shaders[slot] = std::move(resource);
    prewarmShader(created, PassClass::Rgba8);
    prewarmShader(created, PassClass::Swapchain);
    return {static_cast<std::uint32_t>(slot + 1), kind};
}

void VulkanRenderer::destroyShader(Shader& shader) {
    ShaderResource* resource = shaderResource(shader);
    shader = {};
    if (resource == nullptr) {
        return;
    }
    waitPrewarm();
    vkDeviceWaitIdle(m_device);
    destroyShaderPipelines(*resource, std::nullopt);
    vkDestroyShaderModule(m_device, resource->fragment, nullptr);
    for (std::unique_ptr<ShaderResource>& entry : m_shaders) {
        if (entry.get() == resource) {
            entry.reset();
        }
    }
    m_boundPipeline = VK_NULL_HANDLE;
    m_spriteStateValid = false;
    m_materialBlockValid = false;
}

std::optional<VkDeviceSize> VulkanRenderer::writeShaderBlock(const ShaderBlock& block) {
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    const VkDeviceSize offset = (frame.uniformUsed + m_uniformAlignment - 1) / m_uniformAlignment * m_uniformAlignment;
    if (offset + sizeof(ShaderBlock) > kShaderUniformBytes || frame.uniforms.mapped == nullptr) {
        if (!m_uniformOverflowWarned) {
            RCCFRG_LOG_WARN("render", "Больше %llu вызовов шейдеров плагинов за кадр — лишние рисуются без шейдера",
                            static_cast<unsigned long long>(kShaderUniformBytes / m_uniformAlignment));
            m_uniformOverflowWarned = true;
        }
        return std::nullopt;
    }
    std::memcpy(static_cast<std::uint8_t*>(frame.uniforms.mapped) + offset, &block, sizeof(block));
    frame.uniformUsed = offset + sizeof(ShaderBlock);
    return offset;
}

std::array<VkDescriptorSet, kShaderTextureCount> VulkanRenderer::shaderTextureSets(const ShaderParams& params) const {
    std::array<VkDescriptorSet, kShaderTextureCount> sets{};
    for (std::size_t i = 0; i < sets.size(); ++i) {
        const Texture& texture = params.textures[i];
        const bool alive =
            texture.valid() && texture.id <= m_textures.size() && m_textures[texture.id - 1].image != VK_NULL_HANDLE;
        sets[i] = m_textures[(alive ? texture.id : m_white.id) - 1].descriptor;
    }
    return sets;
}

void VulkanRenderer::bindShaderSets(VkDeviceSize uniform,
                                    const std::array<VkDescriptorSet, kShaderTextureCount>& textures) {
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    const std::array<VkDescriptorSet, 3> sets{frame.uniformSet, textures[0], textures[1]};
    const auto offset = static_cast<std::uint32_t>(uniform);
    vkCmdBindDescriptorSets(commands(), VK_PIPELINE_BIND_POINT_GRAPHICS, m_shaderPipelineLayout, 1,
                            static_cast<std::uint32_t>(sets.size()), sets.data(), 1, &offset);
}

bool VulkanRenderer::filterUsable(const ScreenFilter& filter) const {
    if (filter.kind != FilterKind::Shader) {
        return true;
    }
    const ShaderResource* resource = shaderResource(filter.shader);
    return resource != nullptr && resource->kind == ShaderKind::Filter;
}

// ---------------------------------------------------------------------------------------------
// Swapchain и поверхность

std::optional<VkSurfaceFormatKHR> VulkanRenderer::chooseSurfaceFormat() const {
    std::uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, formats.data());
    if (formats.empty()) {
        RCCFRG_LOG_ERROR("render", "Поверхность не сообщила ни одного формата");
        return std::nullopt;
    }
    // UNORM, а не SRGB: цвета пиксель-арта задаются в sRGB и смешиваются так же, как в редакторах графики.
    VkSurfaceFormatKHR surfaceFormat = formats.front();
    for (const VkSurfaceFormatKHR& candidate : formats) {
        if ((candidate.format == VK_FORMAT_B8G8R8A8_UNORM || candidate.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            surfaceFormat = candidate;
            break;
        }
    }
    if (surfaceFormat.format == VK_FORMAT_UNDEFINED) {
        surfaceFormat.format = VK_FORMAT_B8G8R8A8_UNORM;
    }
    return surfaceFormat;
}

bool VulkanRenderer::recreateSwapchain() {
    if (m_surfaceLost || m_surface == VK_NULL_HANDLE) {
        return false;
    }

    VkSurfaceCapabilitiesKHR caps{};
    const VkResult capsResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &caps);
    if (capsResult == VK_ERROR_SURFACE_LOST_KHR) {
        loseSurface(/*restoreImmediately=*/true);
        return false;
    }
    if (!check(capsResult, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) {
        return false;
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        int width = 0;
        int height = 0;
        SDL_GetWindowSizeInPixels(m_window, &width, &height);
        extent.width = std::clamp(static_cast<std::uint32_t>(std::max(width, 0)), caps.minImageExtent.width,
                                  caps.maxImageExtent.width);
        extent.height = std::clamp(static_cast<std::uint32_t>(std::max(height, 0)), caps.minImageExtent.height,
                                   caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        return false; // окно свёрнуто
    }

    const std::optional<VkSurfaceFormatKHR> chosenFormat = chooseSurfaceFormat();
    if (!chosenFormat) {
        return false;
    }
    const VkSurfaceFormatKHR surfaceFormat = *chosenFormat;

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR; // всегда поддерживается, вертикальная синхронизация
    if (!m_config.vsync) {
        std::uint32_t modeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &modeCount, nullptr);
        std::vector<VkPresentModeKHR> modes(modeCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &modeCount, modes.data());
        for (VkPresentModeKHR preferred : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
            if (std::find(modes.begin(), modes.end(), preferred) != modes.end()) {
                presentMode = preferred;
                break;
            }
        }
    }

    std::uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) {
        imageCount = std::min(imageCount, caps.maxImageCount);
    }

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR candidate :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
          VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
        if ((caps.supportedCompositeAlpha & static_cast<VkCompositeAlphaFlagsKHR>(candidate)) != 0) {
            compositeAlpha = candidate;
            break;
        }
    }

    const VkSurfaceTransformFlagBitsKHR preTransform =
        (caps.supportedTransforms & static_cast<VkSurfaceTransformFlagsKHR>(VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)) != 0
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
            : caps.currentTransform;

    m_canCopyFromSwapchain =
        (caps.supportedUsageFlags & static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) != 0;
    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (m_canCopyFromSwapchain) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }

    vkDeviceWaitIdle(m_device);
    if (m_screenshot.pending) {
        finishScreenshot();
    }

    VkSwapchainKHR oldSwapchain = m_swapchain;
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = m_surface;
    info.minImageCount = imageCount;
    info.imageFormat = surfaceFormat.format;
    info.imageColorSpace = surfaceFormat.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = usage;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = preTransform;
    info.compositeAlpha = compositeAlpha;
    info.presentMode = presentMode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = oldSwapchain;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    const VkResult result = vkCreateSwapchainKHR(m_device, &info, nullptr, &swapchain);

    destroySwapchainResources();
    if (oldSwapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device, oldSwapchain, nullptr);
    }
    m_swapchain = VK_NULL_HANDLE;

    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        loseSurface(/*restoreImmediately=*/true);
        return false;
    }
    if (!check(result, "vkCreateSwapchainKHR")) {
        return false;
    }
    m_swapchain = swapchain;
    m_swapchainFormat = surfaceFormat.format;
    m_extent = extent;

    if (m_renderPassFormat != m_swapchainFormat) {
        destroySwapchainPasses();
        if (!createSwapchainPasses(m_swapchainFormat)) {
            return false;
        }
    }

    std::uint32_t count = 0;
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, nullptr);
    m_images.resize(count);
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, m_images.data());

    for (VkImage image : m_images) {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = m_swapchainFormat;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView imageView = VK_NULL_HANDLE;
        if (!check(vkCreateImageView(m_device, &view, nullptr, &imageView), "vkCreateImageView")) {
            return false;
        }
        m_imageViews.push_back(imageView);

        VkFramebufferCreateInfo framebuffer{};
        framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebuffer.renderPass = m_renderPasses[static_cast<std::size_t>(PassClass::Swapchain)][0];
        framebuffer.attachmentCount = 1;
        framebuffer.pAttachments = &imageView;
        framebuffer.width = m_extent.width;
        framebuffer.height = m_extent.height;
        framebuffer.layers = 1;
        VkFramebuffer handle = VK_NULL_HANDLE;
        if (!check(vkCreateFramebuffer(m_device, &framebuffer, nullptr, &handle), "vkCreateFramebuffer")) {
            return false;
        }
        m_framebuffers.push_back(handle);

        VkSemaphoreCreateInfo semaphore{};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore finished = VK_NULL_HANDLE;
        if (!check(vkCreateSemaphore(m_device, &semaphore, nullptr, &finished), "vkCreateSemaphore")) {
            return false;
        }
        m_renderFinished.push_back(finished);
    }

    m_viewport =
        computeViewport(static_cast<int>(m_extent.width), static_cast<int>(m_extent.height), m_config.viewport);
    m_swapchainDirty = false;
    m_worldTargetsDirty = true;
    RCCFRG_LOG_INFO("render",
                    "Swapchain %ux%u, %u образов, формат %d, поворот экрана 0x%x, видимая область %.0fx%.0f лп",
                    m_extent.width, m_extent.height, count, static_cast<int>(m_swapchainFormat),
                    static_cast<unsigned>(caps.currentTransform), m_viewport.visibleWidth, m_viewport.visibleHeight);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Промежуточные текстуры мира

void VulkanRenderer::setWorldScaling(WorldScaling scaling) {
    if (scaling != m_worldScaling) {
        m_worldScaling = scaling;
        m_worldTargetsDirty = true;
    }
}

double VulkanRenderer::worldSnapScale(double zoom) const {
    if (zoom <= 0.0) {
        zoom = 1.0;
    }
    if (m_worldScaling == WorldScaling::PixelArt && !m_worldTarget.isEmpty()) {
        int density = pixelArtDensity(m_viewport.scale, zoom, m_worldTarget.prescale);
        // Цель с этой плотностью должна поместиться в пределы GPU (с запасом под сдвиг).
        const double maxSide = static_cast<double>(m_properties.limits.maxImageDimension2D) - 2.0;
        while (density > 1 && (m_viewport.visibleWidth / zoom * density > maxSide ||
                               m_viewport.visibleHeight / zoom * density > maxSide)) {
            --density;
        }
        return density;
    }
    return m_viewport.scale * zoom;
}

void VulkanRenderer::destroyWorldTargets() {
    destroyTarget(m_worldTargetId);
    for (Scratch& scratch : m_scratch) {
        destroyTarget(scratch.id);
    }
    m_scratch.clear();
    m_worldTarget = {};
    m_pixelArtTarget = false;
    m_worldTargetGrowWidth = 0;
    m_worldTargetGrowHeight = 0;
}

// Геометрия промежуточной цели мира. Сама цель создаётся, когда понадобится (beginFrame): без фильтров и снимков
// при целом масштабе и в гладком режиме её нет вовсе.
bool VulkanRenderer::recreateWorldTargets() {
    vkDeviceWaitIdle(m_device);
    destroyWorldTargets();
    m_worldTargetsDirty = false;
    if (m_viewport.isEmpty()) {
        return true;
    }
    const PixelRect& out = m_viewport.output;
    // Запас в 2 пикселя — под дробный сдвиг вида при сведении (M13c).
    const auto outputTarget = [&](int prescale) {
        WorldTarget target;
        target.width = out.width + 2;
        target.height = out.height + 2;
        target.prescale = prescale;
        target.usedWidth = out.width;
        target.usedHeight = out.height;
        return target;
    };
    if (m_worldScaling == WorldScaling::Smooth) {
        m_worldTarget = outputTarget(1);
        return true;
    }
    // Масштаб целый (720p, 1440p, 4K): ближайший сосед сразу в области вывода даёт ту же картинку — цель нужна
    // только фильтрам, размер — область вывода.
    if (std::abs(m_viewport.scale - std::round(m_viewport.scale)) < 1e-6 && m_viewport.scale >= 1.0) {
        m_worldTarget = outputTarget(static_cast<int>(std::lround(m_viewport.scale)));
        return true;
    }

    const WorldTarget target = pixelArtTarget(m_viewport, static_cast<int>(m_properties.limits.maxImageDimension2D));
    if (target.isEmpty()) {
        RCCFRG_LOG_WARN("render", "Промежуточная текстура мира не помещается в пределы GPU, мир рисуется напрямую");
        m_worldTarget = outputTarget(1);
        return true;
    }
    if (target.prescale < m_viewport.pixelArtPrescale) {
        RCCFRG_LOG_WARN("render", "Увеличение мира снижено до ×%d: пределы GPU", target.prescale);
    }
    m_worldTarget = target;
    const int maxSide = static_cast<int>(m_properties.limits.maxImageDimension2D);
    m_worldTarget.width = std::min(target.width + 2, maxSide);
    m_worldTarget.height = std::min(target.height + 2, maxSide);
    m_pixelArtTarget = true;
    RCCFRG_LOG_INFO("render", "Пиксель-арт: промежуточная текстура %dx%d, увеличение ×%d", target.width, target.height,
                    target.prescale);
    return true;
}

VkFormat VulkanRenderer::vulkanFormat(TargetFormat format) const noexcept {
    return format == TargetFormat::Rgba16F && m_halfFloatTargets ? VK_FORMAT_R16G16B16A16_SFLOAT
                                                                 : VK_FORMAT_R8G8B8A8_UNORM;
}

std::uint32_t VulkanRenderer::createTarget(int width, int height, TargetFormat format) {
    const std::uint32_t maxSide = m_properties.limits.maxImageDimension2D;
    if (width <= 0 || height <= 0 || static_cast<std::uint32_t>(width) > maxSide ||
        static_cast<std::uint32_t>(height) > maxSide) {
        RCCFRG_LOG_ERROR("render", "Цель рендера %dx%d: недопустимый размер (предел GPU %u)", width, height, maxSide);
        return 0;
    }
    if (format == TargetFormat::Rgba16F && !m_halfFloatTargets) {
        format = TargetFormat::Rgba8;
    }
    const std::optional<std::size_t> slot = textureSlot();
    if (!slot) {
        return 0;
    }
    const VkFormat vkFormat = vulkanFormat(format);
    TextureResource texture;
    texture.target = true;
    texture.width = width;
    texture.height = height;
    texture.descriptor = m_textures[*slot].descriptor;

    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = vkFormat;
    info.extent = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo details{};
    if (!check(vmaCreateImage(m_allocator, &info, &allocation, &texture.image, &texture.allocation, &details),
               "vmaCreateImage")) {
        return 0;
    }
    texture.bytes = details.size;

    TargetResource target;
    target.format = format;
    target.width = width;
    target.height = height;
    const auto fail = [&] {
        if (target.framebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(m_device, target.framebuffer, nullptr);
        }
        if (texture.view != VK_NULL_HANDLE) {
            vkDestroyImageView(m_device, texture.view, nullptr);
        }
        vmaDestroyImage(m_allocator, texture.image, texture.allocation);
        return 0u;
    };

    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = texture.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = vkFormat;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!check(vkCreateImageView(m_device, &view, nullptr, &texture.view), "vkCreateImageView")) {
        return fail();
    }
    const PassClass passClass = format == TargetFormat::Rgba16F ? PassClass::Rgba16F : PassClass::Rgba8;
    VkFramebufferCreateInfo framebuffer{};
    framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebuffer.renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][0];
    framebuffer.attachmentCount = 1;
    framebuffer.pAttachments = &texture.view;
    framebuffer.width = info.extent.width;
    framebuffer.height = info.extent.height;
    framebuffer.layers = 1;
    if (!check(vkCreateFramebuffer(m_device, &framebuffer, nullptr, &target.framebuffer), "vkCreateFramebuffer")) {
        return fail();
    }
    // Новая цель прозрачна и сразу готова к чтению в шейдере (проход с загрузкой ждёт этот же вид).
    const bool cleared = immediateSubmit([&](VkCommandBuffer commands) {
        VkImageMemoryBarrier toTransfer{};
        toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image = texture.image;
        toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &toTransfer);
        const VkClearColorValue transparent{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(commands, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &transparent, 1, &range);
        VkImageMemoryBarrier toShader = toTransfer;
        toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toShader);
    });
    if (!cleared) {
        return fail();
    }
    writeDescriptor(texture.descriptor, texture.view, TextureFilter::Linear);
    m_textures[*slot] = texture;
    m_textureBytes += texture.bytes;
    target.texture = static_cast<std::uint32_t>(*slot + 1);

    auto place =
        std::find_if(m_targets.begin(), m_targets.end(), [](const TargetResource& t) { return t.texture == 0; });
    if (place == m_targets.end()) {
        m_targets.push_back(target);
        place = m_targets.end() - 1;
    } else {
        *place = target;
    }
    return static_cast<std::uint32_t>(place - m_targets.begin()) + 1;
}

void VulkanRenderer::destroyTarget(std::uint32_t& id) {
    if (id == 0 || id > m_targets.size() || m_targets[id - 1].texture == 0) {
        id = 0;
        return;
    }
    vkDeviceWaitIdle(m_device);
    TargetResource& target = m_targets[id - 1];
    TextureResource& texture = m_textures[target.texture - 1];
    vkDestroyFramebuffer(m_device, target.framebuffer, nullptr);
    vkDestroyImageView(m_device, texture.view, nullptr);
    vmaDestroyImage(m_allocator, texture.image, texture.allocation);
    m_textureBytes -= std::min<std::uint64_t>(m_textureBytes, texture.bytes);
    const VkDescriptorSet descriptor = texture.descriptor;
    texture = {};
    texture.descriptor = descriptor;
    if (m_batchDescriptor == descriptor) {
        m_batchDescriptor = VK_NULL_HANDLE;
    }
    std::erase(m_snapshotTargets, id);
    target = {};
    id = 0;
}

RenderTarget VulkanRenderer::createRenderTarget(int width, int height, TargetFormat format) {
    const std::uint32_t id = createTarget(width, height, format);
    if (id == 0) {
        return {};
    }
    const TargetResource& target = m_targets[id - 1];
    return {id, {target.texture, width, height}, target.format};
}

void VulkanRenderer::destroyRenderTarget(RenderTarget& target) {
    if (m_inFrame && m_openPass == OpenPass::Target) {
        RCCFRG_LOG_ERROR("render", "destroyRenderTarget во время прохода в цель");
        return;
    }
    std::uint32_t id = target.id;
    // Цели мира (промежуточная, пинг-понг) вызывающему не принадлежат.
    if (id != 0 && (id == m_worldTargetId || std::any_of(m_scratch.begin(), m_scratch.end(),
                                                         [id](const Scratch& scratch) { return scratch.id == id; }))) {
        target = {};
        return;
    }
    destroyTarget(id);
    target = {};
}

const TargetResource* VulkanRenderer::targetResource(const RenderTarget& target) const {
    if (!target.valid() || target.id > m_targets.size() || m_targets[target.id - 1].texture == 0 ||
        m_targets[target.id - 1].texture != target.texture.id) {
        return nullptr;
    }
    return &m_targets[target.id - 1];
}

std::uint32_t VulkanRenderer::acquireScratch(int width, int height) {
    for (Scratch& scratch : m_scratch) {
        if (!scratch.busy && scratch.width == width && scratch.height == height) {
            scratch.busy = true;
            scratch.usedFrame = m_frameNumber;
            return scratch.id;
        }
    }
    Scratch scratch;
    scratch.id = createTarget(width, height, TargetFormat::Rgba8);
    if (scratch.id == 0) {
        return 0;
    }
    scratch.width = width;
    scratch.height = height;
    scratch.usedFrame = m_frameNumber;
    scratch.busy = true;
    m_scratch.push_back(scratch);
    return scratch.id;
}

void VulkanRenderer::releaseScratch(std::uint32_t id) {
    for (Scratch& scratch : m_scratch) {
        if (scratch.id == id) {
            scratch.busy = false;
        }
    }
}

void VulkanRenderer::trimScratch() {
    // Две секунды без нужды — цель освобождается (фильтр кончился, размер окна сменился). Удаление ждёт GPU, но
    // случается редко; этот кадр её не использовал (кадр ещё не начат).
    constexpr std::uint64_t kIdleFrames = 120;
    for (Scratch& scratch : m_scratch) {
        if (!scratch.busy && m_frameNumber - scratch.usedFrame > kIdleFrames) {
            destroyTarget(scratch.id);
        }
    }
    std::erase_if(m_scratch, [](const Scratch& scratch) { return scratch.id == 0; });
}

void VulkanRenderer::destroySwapchainResources() {
    for (VkFramebuffer framebuffer : m_framebuffers) {
        vkDestroyFramebuffer(m_device, framebuffer, nullptr);
    }
    for (VkImageView view : m_imageViews) {
        vkDestroyImageView(m_device, view, nullptr);
    }
    for (VkSemaphore semaphore : m_renderFinished) {
        vkDestroySemaphore(m_device, semaphore, nullptr);
    }
    m_framebuffers.clear();
    m_imageViews.clear();
    m_renderFinished.clear();
    m_images.clear();
}

void VulkanRenderer::loseSurface(bool restoreImmediately) {
    if (m_surfaceLost) {
        return;
    }
    vkDeviceWaitIdle(m_device);
    if (m_screenshot.pending) {
        finishScreenshot();
    }
    destroySwapchainResources();
    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    m_surfaceLost = true;
    m_restoreRequested = restoreImmediately;
    RCCFRG_LOG_INFO("render", "Поверхность окна освобождена");
}

bool VulkanRenderer::tryRestoreSurface() {
    if (!SDL_Vulkan_CreateSurface(m_window, m_instance, nullptr, &m_surface)) {
        RCCFRG_LOG_WARN("render", "Поверхность пока недоступна: %s", SDL_GetError());
        m_surface = VK_NULL_HANDLE;
        return false;
    }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(m_physicalDevice, m_queueFamily, m_surface, &supported);
    if (supported != VK_TRUE) {
        RCCFRG_LOG_ERROR("render", "Новая поверхность не поддерживает вывод через выбранную очередь");
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
        return false;
    }
    m_surfaceLost = false;
    m_restoreRequested = false;
    m_swapchainDirty = true;
    RCCFRG_LOG_INFO("render", "Поверхность окна восстановлена");
    return true;
}

void VulkanRenderer::onSurfaceLost() {
    // Android может убить процесс в фоне без выхода: новые пайплайны — на диск сейчас.
    savePipelineCache(true);
    loseSurface(/*restoreImmediately=*/false);
}

void VulkanRenderer::onSurfaceRestored() {
    if (m_surfaceLost) {
        m_restoreRequested = true;
        tryRestoreSurface();
    }
}

void VulkanRenderer::handlePresentResult(VkResult result) {
    switch (result) {
    case VK_SUCCESS:
        break;
    case VK_SUBOPTIMAL_KHR: {
        // На Android приходит постоянно при preTransform = IDENTITY. Пересоздаём только при смене размера.
        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &caps) == VK_SUCCESS &&
            caps.currentExtent.width != UINT32_MAX &&
            (caps.currentExtent.width != m_extent.width || caps.currentExtent.height != m_extent.height)) {
            m_swapchainDirty = true;
        }
        break;
    }
    case VK_ERROR_OUT_OF_DATE_KHR:
        m_swapchainDirty = true;
        break;
    case VK_ERROR_SURFACE_LOST_KHR:
        loseSurface(/*restoreImmediately=*/true);
        break;
    default:
        check(result, "vkQueuePresentKHR");
        m_swapchainDirty = true;
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// Ресурсы

bool VulkanRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags hostAccess,
                                  Buffer& out) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    allocation.flags = hostAccess | VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VmaAllocationInfo details{};
    if (!check(vmaCreateBuffer(m_allocator, &info, &allocation, &out.buffer, &out.allocation, &details),
               "vmaCreateBuffer")) {
        return false;
    }
    out.mapped = details.pMappedData;
    out.size = size;
    m_bufferBytes += size;
    return out.mapped != nullptr;
}

// Буфер вершин с данными. Память видна процессору (телефоны и встроенные GPU — память общая; программный
// llvmpipe) — данные пишутся в него напрямую; иначе (дискретная видеокарта) — через промежуточный буфер и
// копию на GPU. Раньше копия шла всегда: на каждый чанк тайлов — отправка и vkQueueWaitIdle, а у карты 256×256
// в трёх слоях чанков полторы тысячи (M7b).
bool VulkanRenderer::createVertexBuffer(const void* data, VkDeviceSize size, Buffer& out) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                       VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo details{};
    if (!check(vmaCreateBuffer(m_allocator, &info, &allocation, &out.buffer, &out.allocation, &details),
               "vmaCreateBuffer")) {
        out = {};
        return false;
    }
    out.mapped = nullptr; // буфер меша не пишется после создания
    out.size = size;
    m_bufferBytes += size;

    VkMemoryPropertyFlags properties = 0;
    vmaGetAllocationMemoryProperties(m_allocator, out.allocation, &properties);
    if ((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0 && details.pMappedData != nullptr) {
        std::memcpy(details.pMappedData, data, size);
        // Запись видна GPU с отправки кадра (vkQueueSubmit — операция домена хоста), барьер не нужен.
        if (!check(vmaFlushAllocation(m_allocator, out.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation")) {
            destroyBuffer(out);
            return false;
        }
        return true;
    }

    Buffer staging;
    if (!createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      staging)) {
        destroyBuffer(staging);
        destroyBuffer(out);
        return false;
    }
    std::memcpy(staging.mapped, data, size);
    vmaFlushAllocation(m_allocator, staging.allocation, 0, VK_WHOLE_SIZE);
    const bool uploaded = immediateSubmit([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(commands, staging.buffer, out.buffer, 1, &copy);
        VkBufferMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = out.buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0,
                             nullptr, 1, &barrier, 0, nullptr);
    });
    destroyBuffer(staging);
    if (!uploaded) {
        destroyBuffer(out);
        return false;
    }
    return true;
}

void VulkanRenderer::destroyRetired(std::vector<Buffer>& buffers) {
    for (Buffer& buffer : buffers) {
        destroyBuffer(buffer);
    }
    buffers.clear();
}

void VulkanRenderer::destroyBuffer(Buffer& buffer) {
    if (buffer.buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_allocator, buffer.buffer, buffer.allocation);
        m_bufferBytes -= std::min<std::uint64_t>(m_bufferBytes, buffer.size);
    }
    buffer = {};
}

bool VulkanRenderer::immediateSubmit(const std::function<void(VkCommandBuffer)>& record) {
    VkCommandBufferAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = m_uploadPool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    if (!check(vkAllocateCommandBuffers(m_device, &alloc, &commands), "vkAllocateCommandBuffers")) {
        return false;
    }
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
    record(commands);
    vkEndCommandBuffer(commands);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    const bool ok = check(vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit") &&
                    check(vkQueueWaitIdle(m_queue), "vkQueueWaitIdle");
    vkFreeCommandBuffers(m_device, m_uploadPool, 1, &commands);
    return ok;
}

bool VulkanRenderer::createImage(const Image& image, TextureResource& texture) {
    const std::size_t bytes =
        static_cast<std::size_t>(std::max(image.width, 0)) * static_cast<std::size_t>(std::max(image.height, 0)) * 4u;
    if (image.width <= 0 || image.height <= 0 || image.pixels.size() != bytes) {
        RCCFRG_LOG_ERROR("render", "Некорректное изображение %dx%d", image.width, image.height);
        return false;
    }
    return createImage(image.width, image.height, VK_FORMAT_R8G8B8A8_UNORM, 4, {}, image.pixels, texture);
}

bool VulkanRenderer::createImage(int width, int height, VkFormat format, std::uint32_t texelBytes,
                                 const VkComponentMapping& swizzle, std::span<const std::uint8_t> pixels,
                                 TextureResource& texture) {
    const std::size_t bytes =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * static_cast<std::size_t>(texelBytes);
    // Больше предела GPU (на телефонах бывает 4096 или 8192) — недопустимый вызов Vulkan: драйвер мог бы
    // вернуть ошибку, мусор или упасть. Понятная ошибка — лучше.
    const std::uint32_t maxSide = m_properties.limits.maxImageDimension2D;
    if (static_cast<std::uint32_t>(width) > maxSide || static_cast<std::uint32_t>(height) > maxSide) {
        RCCFRG_LOG_ERROR("render", "Изображение %dx%d больше, чем позволяет GPU (%u по стороне)", width, height,
                         maxSide);
        return false;
    }

    Buffer staging;
    if (!createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      staging)) {
        return false;
    }
    std::memcpy(staging.mapped, pixels.data(), bytes);
    vmaFlushAllocation(m_allocator, staging.allocation, 0, VK_WHOLE_SIZE);

    texture.width = width;
    texture.height = height;
    texture.texelBytes = texelBytes;
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo details{};
    if (!check(vmaCreateImage(m_allocator, &info, &allocation, &texture.image, &texture.allocation, &details),
               "vmaCreateImage")) {
        destroyBuffer(staging);
        return false;
    }
    texture.bytes = details.size;

    const bool uploaded = immediateSubmit([&](VkCommandBuffer commands) {
        VkImageMemoryBarrier toTransfer{};
        toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toTransfer.srcAccessMask = 0;
        toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image = texture.image;
        toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &toTransfer);

        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = info.extent;
        vkCmdCopyBufferToImage(commands, staging.buffer, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        VkImageMemoryBarrier toShader = toTransfer;
        toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toShader);
    });
    destroyBuffer(staging);

    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = texture.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.components = swizzle;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    if (!uploaded || !check(vkCreateImageView(m_device, &view, nullptr, &texture.view), "vkCreateImageView")) {
        vmaDestroyImage(m_allocator, texture.image, texture.allocation);
        texture.image = VK_NULL_HANDLE;
        texture.allocation = nullptr;
        texture.view = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

void VulkanRenderer::writeDescriptor(VkDescriptorSet descriptor, VkImageView view, TextureFilter filter) {
    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler = m_samplers[std::min(static_cast<std::size_t>(filter), m_samplers.size() - 1)];
    imageInfo.imageView = view;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = descriptor;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
}

std::optional<std::size_t> VulkanRenderer::textureSlot() {
    // Свободное место после destroyTexture: его набор дескрипторов используется снова.
    const auto freeSlot = std::find_if(m_textures.begin(), m_textures.end(),
                                       [](const TextureResource& t) { return t.image == VK_NULL_HANDLE; });
    if (freeSlot != m_textures.end()) {
        return static_cast<std::size_t>(freeSlot - m_textures.begin());
    }
    if (m_textures.size() >= kMaxTextures) {
        RCCFRG_LOG_ERROR("render", "Превышен лимит текстур (%u)", kMaxTextures);
        return std::nullopt;
    }
    TextureResource fresh;
    VkDescriptorSetAllocateInfo setAlloc{};
    setAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    setAlloc.descriptorPool = m_descriptorPool;
    setAlloc.descriptorSetCount = 1;
    setAlloc.pSetLayouts = &m_setLayout;
    if (!check(vkAllocateDescriptorSets(m_device, &setAlloc, &fresh.descriptor), "vkAllocateDescriptorSets")) {
        return std::nullopt;
    }
    m_textures.push_back(fresh);
    return m_textures.size() - 1;
}

Texture VulkanRenderer::createTexture(const Image& image, TextureFilter filter) {
    TextureResource texture;
    if (!createImage(image, texture)) {
        return {};
    }
    return addTexture(texture, filter);
}

Texture VulkanRenderer::addTexture(TextureResource& texture, TextureFilter filter) {
    const std::optional<std::size_t> slot = textureSlot();
    if (!slot) {
        vkDestroyImageView(m_device, texture.view, nullptr);
        vmaDestroyImage(m_allocator, texture.image, texture.allocation);
        return {};
    }
    texture.descriptor = m_textures[*slot].descriptor;
    writeDescriptor(texture.descriptor, texture.view, filter);
    m_textures[*slot] = texture;
    m_textureBytes += texture.bytes;
    return {static_cast<std::uint32_t>(*slot + 1), texture.width, texture.height};
}

Texture VulkanRenderer::createAlphaTexture(int width, int height, TextureFilter filter) {
    if (width <= 0 || height <= 0) {
        RCCFRG_LOG_ERROR("render", "Некорректный размер текстуры покрытия %dx%d", width, height);
        return {};
    }
    // R8 — обязательный формат выборки Vulkan. Вид отдаёт (1, 1, 1, R): белый цвет с прозрачностью из канала, и
    // шейдер спрайтов тот же, что у RGBA-текстур.
    const VkComponentMapping swizzle{VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE,
                                     VK_COMPONENT_SWIZZLE_R};
    const std::vector<std::uint8_t> zeros(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
    TextureResource texture;
    if (!createImage(width, height, VK_FORMAT_R8_UNORM, 1, swizzle, zeros, texture)) {
        return {};
    }
    return addTexture(texture, filter);
}

const TextureResource* VulkanRenderer::writableTexture(const Texture& texture, const PixelRect& area,
                                                       std::span<const std::uint8_t> pixels, std::size_t rowPitch) {
    if (!texture.valid() || texture.id > m_textures.size()) {
        return nullptr;
    }
    const TextureResource& resource = m_textures[texture.id - 1];
    const std::size_t rowBytes = static_cast<std::size_t>(std::max(area.width, 0)) * resource.texelBytes;
    if (resource.image == VK_NULL_HANDLE || resource.target || area.width <= 0 || area.height <= 0 || area.x < 0 ||
        area.y < 0 || area.x + area.width > resource.width || area.y + area.height > resource.height ||
        rowPitch < rowBytes || pixels.size() < (static_cast<std::size_t>(area.height) - 1u) * rowPitch + rowBytes) {
        RCCFRG_LOG_ERROR("render", "Некорректная область %dx%d в (%d, %d) для текстуры %dx%d", area.width, area.height,
                         area.x, area.y, resource.width, resource.height);
        return nullptr;
    }
    return &resource;
}

bool VulkanRenderer::writeTexture(const Texture& texture, const PixelRect& area, std::span<const std::uint8_t> pixels,
                                  std::size_t rowPitch) {
    const TextureResource* resource = writableTexture(texture, area, pixels, rowPitch);
    if (resource == nullptr) {
        return false;
    }
    if (!m_inFrame) {
        return writeTextureNow(*resource, area, pixels.data(), rowPitch);
    }
    // В кадре — в промежуточный буфер кадра; копия в текстуру — командами перед проходами кадра (recordUploads).
    const std::size_t rowBytes = static_cast<std::size_t>(area.width) * resource->texelBytes;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(rowBytes) * static_cast<VkDeviceSize>(area.height);
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    const auto staging = frameStaging(frame, bytes);
    if (!staging) {
        return false;
    }
    auto* target = static_cast<std::uint8_t*>(staging->first->mapped) + staging->second;
    for (int row = 0; row < area.height; ++row) {
        std::memcpy(target + static_cast<std::size_t>(row) * rowBytes,
                    pixels.data() + static_cast<std::size_t>(row) * rowPitch, rowBytes);
    }
    PendingUpload upload;
    upload.texture = texture.id;
    upload.buffer = staging->first->buffer;
    upload.copy.bufferOffset = staging->second;
    upload.copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    upload.copy.imageOffset = {area.x, area.y, 0};
    upload.copy.imageExtent = {static_cast<std::uint32_t>(area.width), static_cast<std::uint32_t>(area.height), 1};
    frame.pendingUploads.push_back(upload);
    return true;
}

std::optional<std::pair<const Buffer*, VkDeviceSize>> VulkanRenderer::frameStaging(FrameResources& frame,
                                                                                   VkDeviceSize bytes) {
    // Смещение копии буфер → изображение кратно размеру пикселя и 4; 16 — с запасом и под строку кэша.
    constexpr VkDeviceSize kAlign = 16;
    for (StagingChunk& chunk : frame.staging) {
        const VkDeviceSize offset = (chunk.used + kAlign - 1) / kAlign * kAlign;
        if (offset + bytes <= chunk.buffer.size) {
            chunk.used = offset + bytes;
            return std::pair{&chunk.buffer, offset};
        }
    }
    StagingChunk chunk;
    if (!createBuffer(std::max(kStagingChunkBytes, (bytes + kAlign - 1) / kAlign * kAlign),
                      VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      chunk.buffer)) {
        destroyBuffer(chunk.buffer);
        return std::nullopt;
    }
    chunk.used = bytes;
    frame.staging.push_back(chunk);
    return std::pair{&frame.staging.back().buffer, VkDeviceSize{0}};
}

bool VulkanRenderer::recordUploads(FrameResources& frame) {
    if (frame.pendingUploads.empty()) {
        return false;
    }
    for (const StagingChunk& chunk : frame.staging) {
        if (chunk.used > 0) {
            vmaFlushAllocation(m_allocator, chunk.buffer.allocation, 0, chunk.used);
        }
    }
    // Изображения записей: из чтения шейдером — в приёмник копии. Первый барьер ждёт чтения кадров, отправленных
    // раньше (кадры в полёте дочитывают прежнее содержимое), второй открывает новое проходам этого кадра.
    std::vector<VkImageMemoryBarrier> barriers;
    for (const PendingUpload& upload : frame.pendingUploads) {
        const VkImage image = m_textures[upload.texture - 1].image;
        if (std::any_of(barriers.begin(), barriers.end(),
                        [image](const VkImageMemoryBarrier& barrier) { return barrier.image == image; })) {
            continue;
        }
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barriers.push_back(barrier);
    }
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.uploads, &begin);
    vkCmdPipelineBarrier(frame.uploads, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, static_cast<std::uint32_t>(barriers.size()), barriers.data());
    for (const PendingUpload& upload : frame.pendingUploads) {
        vkCmdCopyBufferToImage(frame.uploads, upload.buffer, m_textures[upload.texture - 1].image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &upload.copy);
    }
    for (VkImageMemoryBarrier& barrier : barriers) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    vkCmdPipelineBarrier(frame.uploads, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                         nullptr, 0, nullptr, static_cast<std::uint32_t>(barriers.size()), barriers.data());
    vkEndCommandBuffer(frame.uploads);
    frame.pendingUploads.clear();
    return true;
}

void VulkanRenderer::dropPendingUploads(std::uint32_t texture) {
    if (m_inFrame) {
        std::erase_if(m_frames[static_cast<std::size_t>(m_frameIndex)].pendingUploads,
                      [texture](const PendingUpload& upload) { return upload.texture == texture; });
    }
}

bool VulkanRenderer::replaceTexture(Texture& texture, const Image& image, TextureFilter filter) {
    if (!texture.valid() || texture.id > m_textures.size() || texture.id == m_white.id ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE || m_textures[texture.id - 1].target) {
        return false;
    }
    TextureResource fresh;
    if (!createImage(image, fresh)) {
        return false;
    }
    // Набор дескрипторов прежний (его держат меши): новое изображение — в него, когда кадры в полёте его не читают.
    vkDeviceWaitIdle(m_device);
    dropPendingUploads(texture.id);
    TextureResource& resource = m_textures[texture.id - 1];
    fresh.descriptor = resource.descriptor;
    writeDescriptor(fresh.descriptor, fresh.view, filter);
    vkDestroyImageView(m_device, resource.view, nullptr);
    vmaDestroyImage(m_allocator, resource.image, resource.allocation);
    m_textureBytes -= std::min<std::uint64_t>(m_textureBytes, resource.bytes);
    m_textureBytes += fresh.bytes;
    resource = fresh;
    texture.width = image.width;
    texture.height = image.height;
    return true;
}

void VulkanRenderer::replaceFrameSync(FrameResources& frame) {
    vkDeviceWaitIdle(m_device);
    vkDestroySemaphore(m_device, frame.imageAvailable, nullptr);
    vkDestroyFence(m_device, frame.inFlight, nullptr);
    frame.imageAvailable = VK_NULL_HANDLE;
    frame.inFlight = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo semaphore{};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    (void)check(vkCreateSemaphore(m_device, &semaphore, nullptr, &frame.imageAvailable), "vkCreateSemaphore");
    (void)check(vkCreateFence(m_device, &fence, nullptr, &frame.inFlight), "vkCreateFence");
}

void VulkanRenderer::destroyTexture(Texture& texture) {
    if (texture.valid() && texture.id <= m_textures.size() && texture.id != m_white.id) {
        TextureResource& resource = m_textures[texture.id - 1];
        if (resource.target) {
            RCCFRG_LOG_ERROR("render", "destroyTexture для текстуры цели рендера: удаляется через destroyRenderTarget");
        } else if (resource.image != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(m_device);
            dropPendingUploads(texture.id);
            vkDestroyImageView(m_device, resource.view, nullptr);
            vmaDestroyImage(m_allocator, resource.image, resource.allocation);
            m_textureBytes -= std::min<std::uint64_t>(m_textureBytes, resource.bytes);
            const VkDescriptorSet descriptor = resource.descriptor; // пул без освобождения — набор переиспользуется
            resource = {};
            resource.descriptor = descriptor;
            if (m_batchDescriptor == descriptor) {
                m_batchDescriptor = VK_NULL_HANDLE;
            }
        }
    }
    texture = {};
}

bool VulkanRenderer::updateTexture(const Texture& texture, int x, int y, const Image& region) {
    const PixelRect area{x, y, region.width, region.height};
    const std::size_t rowPitch = static_cast<std::size_t>(std::max(region.width, 0)) * 4u;
    if (region.pixels.size() != rowPitch * static_cast<std::size_t>(std::max(region.height, 0))) {
        RCCFRG_LOG_ERROR("render", "Некорректное изображение %dx%d", region.width, region.height);
        return false;
    }
    const TextureResource* resource = writableTexture(texture, area, region.pixels, rowPitch);
    if (resource == nullptr) {
        return false;
    }
    if (resource->texelBytes != 4) {
        RCCFRG_LOG_ERROR("render", "updateTexture — только для текстур RGBA8");
        return false;
    }
    return writeTextureNow(*resource, area, region.pixels.data(), rowPitch);
}

bool VulkanRenderer::writeTextureNow(const TextureResource& resource, const PixelRect& area, const std::uint8_t* pixels,
                                     std::size_t rowPitch) {
    const std::size_t rowBytes = static_cast<std::size_t>(area.width) * resource.texelBytes;
    const std::size_t bytes = rowBytes * static_cast<std::size_t>(area.height);
    Buffer staging;
    if (!createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      staging)) {
        destroyBuffer(staging);
        return false;
    }
    for (int row = 0; row < area.height; ++row) {
        std::memcpy(static_cast<std::uint8_t*>(staging.mapped) + static_cast<std::size_t>(row) * rowBytes,
                    pixels + static_cast<std::size_t>(row) * rowPitch, rowBytes);
    }
    vmaFlushAllocation(m_allocator, staging.allocation, 0, VK_WHOLE_SIZE);

    const bool ok = immediateSubmit([&](VkCommandBuffer commands) {
        VkImageMemoryBarrier toTransfer{};
        toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toTransfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toTransfer.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image = resource.image;
        toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toTransfer);

        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageOffset = {area.x, area.y, 0};
        copy.imageExtent = {static_cast<std::uint32_t>(area.width), static_cast<std::uint32_t>(area.height), 1};
        vkCmdCopyBufferToImage(commands, staging.buffer, resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &copy);

        VkImageMemoryBarrier toShader = toTransfer;
        toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toShader);
    });
    destroyBuffer(staging);
    return ok;
}

// ---------------------------------------------------------------------------------------------
// Статичные меши

SpriteMesh VulkanRenderer::createSpriteMesh(const Texture& texture, std::span<const SpriteQuad> quads) {
    if (!texture.valid() || texture.id > m_textures.size() || m_textures[texture.id - 1].image == VK_NULL_HANDLE ||
        quads.empty()) {
        return {};
    }
    if (quads.size() > kMaxSprites) {
        RCCFRG_LOG_ERROR("render", "Меш из %zu прямоугольников: больше %u не поддерживается", quads.size(),
                         kMaxSprites);
        return {};
    }

    const auto width = static_cast<float>(texture.width);
    const auto height = static_cast<float>(texture.height);
    std::vector<SpriteVertex> vertices;
    vertices.reserve(quads.size() * 4);
    for (const SpriteQuad& quad : quads) {
        const float u0 = quad.source.x / width;
        const float v0 = quad.source.y / height;
        const float u1 = (quad.source.x + quad.source.width) / width;
        const float v1 = (quad.source.y + quad.source.height) / height;
        const float x0 = quad.target.x;
        const float y0 = quad.target.y;
        const float x1 = quad.target.x + quad.target.width;
        const float y1 = quad.target.y + quad.target.height;
        const std::uint32_t color = packColor(quad.tint);
        vertices.push_back({x0, y0, u0, v0, color});
        vertices.push_back({x1, y0, u1, v0, color});
        vertices.push_back({x1, y1, u1, v1, color});
        vertices.push_back({x0, y1, u0, v1, color});
    }
    const VkDeviceSize bytes = sizeof(SpriteVertex) * vertices.size();

    MeshResource mesh;
    mesh.descriptor = m_textures[texture.id - 1].descriptor;
    mesh.quads = static_cast<std::uint32_t>(quads.size());
    if (!createVertexBuffer(vertices.data(), bytes, mesh.vertices)) {
        return {};
    }

    auto slot = std::find_if(m_meshes.begin(), m_meshes.end(),
                             [](const MeshResource& m) { return m.vertices.buffer == VK_NULL_HANDLE; });
    if (slot == m_meshes.end()) {
        m_meshes.push_back(mesh);
        slot = m_meshes.end() - 1;
    } else {
        *slot = mesh;
    }
    return {static_cast<std::uint32_t>(slot - m_meshes.begin()) + 1, mesh.quads};
}

void VulkanRenderer::destroySpriteMesh(SpriteMesh& mesh) {
    if (mesh.valid() && mesh.id <= m_meshes.size()) {
        MeshResource& resource = m_meshes[mesh.id - 1];
        if (resource.vertices.buffer != VK_NULL_HANDLE) {
            // Буфер могут читать кадры в полёте: удаляется после них (раньше — vkDeviceWaitIdle на каждый меш,
            // при уходе с большой карты — на каждый из тысячи чанков, M7b).
            m_retiring.push_back(resource.vertices);
            resource = {};
        }
    }
    mesh = {};
}

// ---------------------------------------------------------------------------------------------
// Кадр

bool VulkanRenderer::beginFrame(Color barColor) {
    if (m_inFrame) {
        RCCFRG_LOG_ERROR("render", "beginFrame без endFrame");
        return false;
    }
    if (m_surfaceLost && (!m_restoreRequested || !tryRestoreSurface())) {
        return false;
    }
    if ((m_swapchainDirty || m_swapchain == VK_NULL_HANDLE) && !recreateSwapchain()) {
        return false;
    }
    if (m_worldTargetsDirty && !recreateWorldTargets()) {
        RCCFRG_LOG_WARN("render", "Промежуточная текстура мира не создана, мир рисуется напрямую");
    }

    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    vkWaitForFences(m_device, 1, &frame.inFlight, VK_TRUE, UINT64_MAX);
    destroyRetired(frame.retired);
    finishReadbacks(frame);
    // Промежуточные буферы записей текстур: GPU их прочитал. Лишние куски (не понадобились этому месту кадра
    // в прошлый раз) — удаляются, первый остаётся.
    for (std::size_t i = frame.staging.size(); i > 1; --i) {
        if (frame.staging[i - 1].used == 0) {
            destroyBuffer(frame.staging[i - 1].buffer);
            frame.staging.erase(frame.staging.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }
    for (StagingChunk& chunk : frame.staging) {
        chunk.used = 0;
    }
    frame.uniformUsed = 0;
    if (m_screenshot.pending && m_screenshot.pendingFrame == m_frameIndex) {
        finishScreenshot();
    }
    readGpuTime(m_frameIndex);

    const VkResult acquired =
        vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, frame.imageAvailable, VK_NULL_HANDLE, &m_imageIndex);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        m_swapchainDirty = true;
        return false;
    }
    if (acquired == VK_ERROR_SURFACE_LOST_KHR) {
        loseSurface(/*restoreImmediately=*/true);
        return false;
    }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
        check(acquired, "vkAcquireNextImageKHR");
        m_swapchainDirty = true;
        return false;
    }

    ++m_frameNumber;
    trimScratch();
    // Новые пайплайны — в файл кэша не чаще раза в 10 с (запись — задачей «фон»).
    if (m_pipelineCacheDirty.load(std::memory_order_relaxed) &&
        std::chrono::steady_clock::now() - m_pipelineCacheSaved >= kPipelineCacheSaveInterval) {
        savePipelineCache(false);
    }
    m_framePipelines = 0;
    // Мир идёт через промежуточную цель: «пиксель-арт» с дробным масштабом — всегда; фильтры — если они были в
    // прошлом кадре; снимок мира — если его просили. Цель создаётся при первой нужде (это ждёт GPU, но один раз).
    // С M13c — и если вид мира в прошлом кадре был дробным (плавная прокрутка) или масштаб камеры дал дробную сетку.
    const bool wantTarget = m_pixelArtTarget || m_filtersLastFrame || m_snapshotWanted || m_worldShiftLastFrame;
    m_snapshotWanted = false;
    m_worldInTarget = false;
    if (wantTarget && !m_worldTarget.isEmpty()) {
        // Цели не хватило места в прошлом кадре — она пересоздаётся больше (ждёт GPU, но редко: смена масштаба камеры).
        if (m_worldTargetGrowWidth > m_worldTarget.width || m_worldTargetGrowHeight > m_worldTarget.height) {
            destroyTarget(m_worldTargetId);
            const int maxSide = static_cast<int>(m_properties.limits.maxImageDimension2D);
            m_worldTarget.width = std::min(maxSide, std::max(m_worldTarget.width, m_worldTargetGrowWidth));
            m_worldTarget.height = std::min(maxSide, std::max(m_worldTarget.height, m_worldTargetGrowHeight));
            RCCFRG_LOG_INFO("render", "Текстура мира увеличена до %dx%d (масштаб камеры)", m_worldTarget.width,
                            m_worldTarget.height);
        }
        m_worldTargetGrowWidth = 0;
        m_worldTargetGrowHeight = 0;
        if (m_worldTargetId == 0) {
            m_worldTargetId = createTarget(m_worldTarget.width, m_worldTarget.height, TargetFormat::Rgba8);
        }
        m_worldInTarget = m_worldTargetId != 0;
    }
    // Фильтры кадра (M13e) были в прошлом кадре — кадр идёт через свою цель.
    m_screenInTarget = m_screenFiltersLastFrame && ensureScreenTarget();
    m_screenPassUsed = false;
    m_composingScreen = false;

    vkResetFences(m_device, 1, &frame.inFlight);
    vkResetCommandPool(m_device, frame.pool, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commands, &begin);
    if (m_timestamps != VK_NULL_HANDLE) {
        const auto first = static_cast<std::uint32_t>(m_frameIndex * kTimestampsPerFrame);
        vkCmdResetQueryPool(frame.commands, m_timestamps, first, kTimestampsPerFrame);
        m_sectionState[static_cast<std::size_t>(m_frameIndex)] = 0;
        // Начало — на стадии вывода цвета: её держит ожидание образа свопчейна (семафор захвата). На
        // TOP_OF_PIPE метка ставилась раньше, и при вертикальной синхронизации (Android) время GPU в
        // профайлере включало ожидание образа — почти весь период кадра.
        vkCmdWriteTimestamp(frame.commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, m_timestamps, first);
    }
    m_drawCalls = 0;
    m_drawVertices = 0;
    m_filterPasses = 0;
    m_renderPassCount = 0;
    m_shaderDraws = 0;
    m_materialBlockValid = false;

    m_barColor = barColor;
    m_vertexCount = 0;
    m_batchStart = 0;
    m_batchDescriptor = VK_NULL_HANDLE;
    m_boundPipeline = VK_NULL_HANDLE;
    for (GeometryChunk& chunk : frame.geometry) {
        chunk.vertexCount = 0;
        chunk.indexCount = 0;
    }
    m_inFrame = true;
    m_openPass = OpenPass::None;
    m_worldPassUsed = false;
    m_swapchainPassUsed = false;
    m_snapshotTargets.clear();
    m_phase = Phase::World;

    vkCmdBindIndexBuffer(frame.commands, m_indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    const VkDeviceSize vertexOffset = 0;
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &frame.vertices.buffer, &vertexOffset);
    m_boundGeometry = 0;
    m_view = {0.0f, 0.0f, static_cast<float>(m_viewport.visibleWidth), static_cast<float>(m_viewport.visibleHeight)};
    // Раскладка мира по умолчанию: вся видимая область с увеличением цели, без сдвига.
    m_worldLayout = {};
    m_worldLayout.usedWidth = m_worldTarget.usedWidth;
    m_worldLayout.usedHeight = m_worldTarget.usedHeight;
    m_worldLayout.passWidth = m_worldTarget.usedWidth;
    m_worldLayout.passHeight = m_worldTarget.usedHeight;
    m_worldLayout.density = m_viewport.visibleWidth > 0.0 ? m_worldTarget.usedWidth / m_viewport.visibleWidth : 1.0;
    m_worldShiftWanted = false;
    return true;
}

void VulkanRenderer::ensurePass() {
    if (m_openPass != OpenPass::None) {
        return;
    }
    if (m_phase == Phase::World && m_worldInTarget) {
        openWorldPass();
    } else {
        openSwapchainPass();
    }
}

void VulkanRenderer::closePass() {
    if (m_openPass == OpenPass::None) {
        return;
    }
    flushBatch();
    vkCmdEndRenderPass(commands());
    m_openPass = OpenPass::None;
}

void VulkanRenderer::openWorldPass() {
    const TargetResource& target = m_targets[m_worldTargetId - 1];
    VkClearValue clear{};
    clear.color = {{m_barColor.r, m_barColor.g, m_barColor.b, m_barColor.a}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = m_renderPasses[static_cast<std::size_t>(PassClass::Rgba8)][m_worldPassUsed ? 1 : 0];
    pass.framebuffer = target.framebuffer;
    pass.renderArea = {{0, 0}, {static_cast<std::uint32_t>(target.width), static_cast<std::uint32_t>(target.height)}};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands(), &pass, VK_SUBPASS_CONTENTS_INLINE);
    m_worldPassUsed = true;
    m_openPass = OpenPass::World;
    ++m_renderPassCount;

    // Вид прохода занимает в текстуре passWidth × passHeight пикселей (WorldLayout; дробная часть — край).
    setWorldPassViewport();
    m_passWidth = static_cast<float>(m_worldLayout.passWidth);
    m_passHeight = static_cast<float>(m_worldLayout.passHeight);
    vkCmdSetScissor(commands(), 0, 1, &pass.renderArea);
    resetPassState(PassClass::Rgba8);
}

void VulkanRenderer::setWorldPassViewport() {
    const VkViewport viewport{
        0.0f, 0.0f, static_cast<float>(m_worldLayout.passWidth), static_cast<float>(m_worldLayout.passHeight),
        0.0f, 1.0f};
    vkCmdSetViewport(commands(), 0, 1, &viewport);
}

void VulkanRenderer::openSwapchainPass() {
    if (m_screenInTarget && !m_composingScreen) {
        openScreenPass(); // кадр с фильтрами кадра (M13e) — в свою цель
        return;
    }
    VkClearValue clear{};
    clear.color = {{m_barColor.r, m_barColor.g, m_barColor.b, m_barColor.a}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = m_renderPasses[static_cast<std::size_t>(PassClass::Swapchain)][m_swapchainPassUsed ? 1 : 0];
    pass.framebuffer = m_framebuffers[m_imageIndex];
    pass.renderArea = {{0, 0}, m_extent};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands(), &pass, VK_SUBPASS_CONTENTS_INLINE);
    m_swapchainPassUsed = true;
    m_openPass = OpenPass::Swapchain;
    ++m_renderPassCount;

    const PixelRect& out = m_viewport.output;
    const VkViewport outputViewport{static_cast<float>(out.x),
                                    static_cast<float>(out.y),
                                    static_cast<float>(out.width),
                                    static_cast<float>(out.height),
                                    0.0f,
                                    1.0f};
    vkCmdSetViewport(commands(), 0, 1, &outputViewport);
    const VkRect2D whole{{out.x, out.y},
                         {static_cast<std::uint32_t>(out.width), static_cast<std::uint32_t>(out.height)}};
    vkCmdSetScissor(commands(), 0, 1, m_phase == Phase::Ui ? &m_uiScissor : &whole);
    m_passWidth = static_cast<float>(out.width);
    m_passHeight = static_cast<float>(out.height);
    resetPassState(PassClass::Swapchain);
}

void VulkanRenderer::openScreenPass() {
    const TargetResource& target = m_targets[m_screenTargetId - 1];
    VkClearValue clear{};
    clear.color = {{m_barColor.r, m_barColor.g, m_barColor.b, m_barColor.a}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = m_renderPasses[static_cast<std::size_t>(PassClass::Rgba8)][m_screenPassUsed ? 1 : 0];
    pass.framebuffer = target.framebuffer;
    pass.renderArea = {{0, 0}, {static_cast<std::uint32_t>(target.width), static_cast<std::uint32_t>(target.height)}};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands(), &pass, VK_SUBPASS_CONTENTS_INLINE);
    m_screenPassUsed = true;
    m_openPass = OpenPass::Screen;
    ++m_renderPassCount;
    // Цель — область вывода без полос: координаты те же, что у swapchain, без её сдвига.
    const PixelRect& out = m_viewport.output;
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height), 0.0f, 1.0f};
    vkCmdSetViewport(commands(), 0, 1, &viewport);
    VkRect2D scissor = pass.renderArea;
    if (m_phase == Phase::Ui) {
        scissor = m_uiScissor;
        scissor.offset.x -= out.x;
        scissor.offset.y -= out.y;
    }
    vkCmdSetScissor(commands(), 0, 1, &scissor);
    m_passWidth = static_cast<float>(out.width);
    m_passHeight = static_cast<float>(out.height);
    resetPassState(PassClass::Rgba8);
}

bool VulkanRenderer::ensureScreenTarget() {
    const PixelRect& out = m_viewport.output;
    if (out.width <= 0 || out.height <= 0) {
        return false;
    }
    if (m_screenTargetId != 0) {
        const TargetResource& target = m_targets[m_screenTargetId - 1];
        if (target.width == out.width && target.height == out.height) {
            return true;
        }
        destroyTarget(m_screenTargetId); // размер окна сменился (ждёт GPU, но редко)
    }
    m_screenTargetId = createTarget(out.width, out.height, TargetFormat::Rgba8);
    return m_screenTargetId != 0;
}

void VulkanRenderer::openTargetPass(const TargetResource& target, std::optional<Color> clear) {
    const PassClass passClass = target.format == TargetFormat::Rgba16F ? PassClass::Rgba16F : PassClass::Rgba8;
    VkClearValue clearValue{};
    if (clear) {
        clearValue.color = {{clear->r, clear->g, clear->b, clear->a}};
    }
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = m_renderPasses[static_cast<std::size_t>(passClass)][clear ? 0 : 1];
    pass.framebuffer = target.framebuffer;
    pass.renderArea = {{0, 0}, {static_cast<std::uint32_t>(target.width), static_cast<std::uint32_t>(target.height)}};
    pass.clearValueCount = 1;
    pass.pClearValues = &clearValue;
    vkCmdBeginRenderPass(commands(), &pass, VK_SUBPASS_CONTENTS_INLINE);
    m_openPass = OpenPass::Target;
    ++m_renderPassCount;
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(target.width), static_cast<float>(target.height),
                              0.0f, 1.0f};
    vkCmdSetViewport(commands(), 0, 1, &viewport);
    vkCmdSetScissor(commands(), 0, 1, &pass.renderArea);
    m_passWidth = static_cast<float>(target.width);
    m_passHeight = static_cast<float>(target.height);
    resetPassState(passClass);
}

void VulkanRenderer::resetPassState(PassClass passClass) {
    m_passClass = passClass;
    m_boundPipeline = VK_NULL_HANDLE;
    m_batchDescriptor = VK_NULL_HANDLE;
    bindProgram(Program::Sprite, BlendMode::Normal);
    pushSpriteConstants();
    m_spriteState = {};
    m_spriteStateValid = true;
}

void VulkanRenderer::bindProgram(Program program, BlendMode blend) {
    const VkPipeline handle = pipeline(program, blend, m_passClass);
    m_boundProgram = program;
    m_boundBlend = blend;
    m_spriteStateValid = false; // состояние спрайтов задаёт bindSpriteState
    if (handle != m_boundPipeline && handle != VK_NULL_HANDLE) {
        vkCmdBindPipeline(commands(), VK_PIPELINE_BIND_POINT_GRAPHICS, handle);
        m_boundPipeline = handle;
    }
}

void VulkanRenderer::bindSpriteState(const SpriteState& state) {
    if (state.shader != 0) {
        ShaderResource* resource = state.shader <= m_shaders.size() ? m_shaders[state.shader - 1].get() : nullptr;
        const VkPipeline handle =
            resource != nullptr ? shaderPipeline(*resource, state.blend, m_passClass) : VK_NULL_HANDLE;
        if (handle != VK_NULL_HANDLE && handle != m_boundPipeline) {
            vkCmdBindPipeline(commands(), VK_PIPELINE_BIND_POINT_GRAPHICS, handle);
            m_boundPipeline = handle;
        }
        bindShaderSets(state.uniform, state.textures);
    } else {
        bindProgram(state.program, state.blend);
        if (state.program == Program::TextSdf) {
            // Порог края и мягкость — params[0] констант (после 48 байт вида, множителя цвета и сдвига).
            m_constants.params[0] = state.sdf[0];
            m_constants.params[1] = state.sdf[1];
            vkCmdPushConstants(commands(), m_pipelineLayout, kConstantStages, kSpriteConstantBytes, 16,
                               m_constants.params.data());
        }
    }
    m_spriteState = state;
    m_spriteStateValid = true;
}

void VulkanRenderer::pushSpriteConstants() {
    flushBatch();
    const RectF& rect = m_view;
    m_constants.view = {2.0f / rect.width, 2.0f / rect.height, -1.0f - rect.x * 2.0f / rect.width,
                        -1.0f - rect.y * 2.0f / rect.height};
    m_constants.colorMul = {1.0f, 1.0f, 1.0f, 1.0f};
    m_constants.offset = {0.0f, 0.0f};
    vkCmdPushConstants(commands(), m_pipelineLayout, kConstantStages, 0, kSpriteConstantBytes, &m_constants);
    m_spriteConstants = true;
}

void VulkanRenderer::setView(const RectF& rect) {
    if (!m_inFrame || rect.width <= 0.0f || rect.height <= 0.0f) {
        return;
    }
    flushBatch();
    m_view = rect;
    if (m_openPass != OpenPass::None) {
        pushSpriteConstants();
    }
}

void VulkanRenderer::setWorldView(const RectF& view) {
    if (!m_inFrame || m_phase != Phase::World || view.width <= 0.0f || view.height <= 0.0f ||
        m_viewport.visibleWidth <= 0.0) {
        setView(view);
        return;
    }
    const double zoom = m_viewport.visibleWidth / static_cast<double>(view.width);
    const bool pixelArt = m_worldScaling == WorldScaling::PixelArt;
    if (!m_worldInTarget) {
        // Сразу на экран: вид — на сетке пикселей экрана. Дробный вид или дробная сетка «пиксель-арта» — следующий
        // кадр через цель.
        const double grid = m_viewport.scale * zoom;
        const RectF snapped{snapToPixels(view.x, grid), snapToPixels(view.y, grid), view.width, view.height};
        if (pixelArt) {
            const auto fractional = [](double value) { return std::abs(value - std::round(value)) > 1e-3; };
            m_worldShiftWanted = fractional(static_cast<double>(view.x) * grid) ||
                                 fractional(static_cast<double>(view.y) * grid) ||
                                 std::abs(grid - std::round(grid)) > 1e-6;
        }
        setView(snapped);
        return;
    }
    double density = worldSnapScale(zoom);
    // Запас в пиксель под сдвиг; не хватает места — плотность меньше на этот кадр, цель вырастет к следующему.
    const double needWidth = static_cast<double>(view.width) * density + 1.0;
    const double needHeight = static_cast<double>(view.height) * density + 1.0;
    if (needWidth > m_worldTarget.width || needHeight > m_worldTarget.height) {
        m_worldTargetGrowWidth = std::max(m_worldTargetGrowWidth, static_cast<int>(std::ceil(needWidth)) + 64);
        m_worldTargetGrowHeight = std::max(m_worldTargetGrowHeight, static_cast<int>(std::ceil(needHeight)) + 64);
        density = std::min((m_worldTarget.width - 1.0) / static_cast<double>(view.width),
                           (m_worldTarget.height - 1.0) / static_cast<double>(view.height));
    }
    const WorldViewLayout layout = worldViewLayout(view, density);
    m_worldLayout = {density,       layout.usedWidth,       layout.usedHeight,      layout.shiftX,
                     layout.shiftY, layout.usedWidth + 1.0, layout.usedHeight + 1.0};
    // Цель нужна и следующему кадру, пока картинка сдвинута или сетка дробная; в гладком режиме — только фильтрам.
    if (pixelArt) {
        m_worldShiftWanted = layout.shiftX > 1e-3f || layout.shiftY > 1e-3f ||
                             std::abs(m_viewport.scale * zoom - std::round(m_viewport.scale * zoom)) > 1e-6;
    }
    flushBatch();
    m_view = layout.view;
    if (m_openPass == OpenPass::World) {
        setWorldPassViewport();
    }
    if (m_openPass != OpenPass::None) {
        pushSpriteConstants();
    }
}

void VulkanRenderer::drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint,
                                BlendMode blend) {
    if (!m_inFrame || !texture.valid() || texture.id > m_textures.size() ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE) {
        return;
    }
    pushQuad(m_textures[texture.id - 1].descriptor, static_cast<float>(texture.width),
             static_cast<float>(texture.height), source, target, tint, blend);
}

void VulkanRenderer::drawSdf(const Texture& texture, const RectF& source, const RectF& target, Color tint, float edge,
                             float softness) {
    if (!m_inFrame || !texture.valid() || texture.id > m_textures.size() ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE) {
        return;
    }
    SpriteState state;
    state.program = Program::TextSdf;
    state.sdf = {std::clamp(edge, 0.0f, 1.0f), std::max(softness, 0.0f)};
    pushQuad(m_textures[texture.id - 1].descriptor, static_cast<float>(texture.width),
             static_cast<float>(texture.height), source, target, tint, state);
}

void VulkanRenderer::drawMaterial(const Texture& texture, const RectF& source, const RectF& target, Color tint,
                                  const Shader& shader, const ShaderParams& params) {
    if (!m_inFrame || !texture.valid() || texture.id > m_textures.size() ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE) {
        return;
    }
    ShaderResource* resource = shaderResource(shader);
    ensurePass();
    // Шейдера нет, он не материал или его пайплайн не создался — спрайт рисуется как обычно.
    if (resource == nullptr || resource->kind != ShaderKind::Material ||
        shaderPipeline(*resource, BlendMode::Normal, m_passClass) == VK_NULL_HANDLE) {
        drawSprite(texture, source, target, tint, BlendMode::Normal);
        return;
    }
    const ShaderBlock block = makeShaderBlock(m_shaderFrame, params, m_passWidth, m_passHeight,
                                              static_cast<float>(texture.width), static_cast<float>(texture.height));
    // Тот же шейдер с тем же блоком — тот же сдвиг: персонажи с одним материалом — один вызов рисования.
    if (!m_materialBlockValid || m_materialShader != shader.id ||
        std::memcmp(&block, &m_materialBlock, sizeof(block)) != 0) {
        const std::optional<VkDeviceSize> offset = writeShaderBlock(block);
        if (!offset) {
            drawSprite(texture, source, target, tint, BlendMode::Normal);
            return;
        }
        m_materialShader = shader.id;
        m_materialBlock = block;
        m_materialUniform = *offset;
        m_materialBlockValid = true;
    }
    SpriteState state;
    state.shader = shader.id;
    state.uniform = m_materialUniform;
    state.textures = shaderTextureSets(params);
    if (!m_spriteStateValid || !(state == m_spriteState) ||
        m_batchDescriptor != m_textures[texture.id - 1].descriptor) {
        ++m_shaderDraws;
    }
    pushQuad(m_textures[texture.id - 1].descriptor, static_cast<float>(texture.width),
             static_cast<float>(texture.height), source, target, tint, state);
}

void VulkanRenderer::pushQuad(VkDescriptorSet descriptor, float textureWidth, float textureHeight, const RectF& source,
                              const RectF& target, Color tint, const SpriteState& state) {
    if (m_vertexCount + 4 > kMaxVertices) {
        if (!m_overflowWarned) {
            RCCFRG_LOG_WARN("render", "Больше %u спрайтов за кадр — лишние не рисуются", kMaxSprites);
            m_overflowWarned = true;
        }
        return;
    }
    ensurePass();
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (m_boundGeometry != 0) {
        bindSpriteBuffers();
    }
    if (!m_spriteConstants) {
        pushSpriteConstants();
    }
    if (!m_spriteStateValid || !(state == m_spriteState)) {
        flushBatch();
        bindSpriteState(state);
    }
    if (descriptor != m_batchDescriptor) {
        flushBatch();
        bindDescriptor(descriptor);
    }

    const float u0 = source.x / textureWidth;
    const float v0 = source.y / textureHeight;
    const float u1 = (source.x + source.width) / textureWidth;
    const float v1 = (source.y + source.height) / textureHeight;
    const float x0 = target.x;
    const float y0 = target.y;
    const float x1 = target.x + target.width;
    const float y1 = target.y + target.height;
    const std::uint32_t color = packColor(tint);

    auto* vertices = static_cast<SpriteVertex*>(frame.vertices.mapped) + m_vertexCount;
    vertices[0] = {x0, y0, u0, v0, color};
    vertices[1] = {x1, y0, u1, v0, color};
    vertices[2] = {x1, y1, u1, v1, color};
    vertices[3] = {x0, y1, u0, v1, color};
    m_vertexCount += 4;
}

void VulkanRenderer::drawSpriteMesh(const SpriteMesh& mesh, const MeshDrawParams& params) {
    if (!m_inFrame || !mesh.valid() || mesh.id > m_meshes.size()) {
        return;
    }
    const MeshResource& resource = m_meshes[mesh.id - 1];
    if (resource.vertices.buffer == VK_NULL_HANDLE) {
        return;
    }
    ensurePass();
    flushBatch();
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (m_boundGeometry != 0) {
        bindSpriteBuffers();
    }
    if (!m_spriteConstants) {
        pushSpriteConstants();
    }
    bindProgram(Program::Sprite, params.blend);
    if (resource.descriptor != m_batchDescriptor) {
        bindDescriptor(resource.descriptor);
    }
    const Color& mul = params.colorMul;
    const bool custom = mul.r != 1.0f || mul.g != 1.0f || mul.b != 1.0f || mul.a != 1.0f || params.offsetX != 0.0f ||
                        params.offsetY != 0.0f;
    if (custom) {
        m_constants.colorMul = {mul.r, mul.g, mul.b, mul.a};
        m_constants.offset = {params.offsetX, params.offsetY};
        vkCmdPushConstants(frame.commands, m_pipelineLayout, kConstantStages, 16, 32, &m_constants.colorMul);
    }
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &resource.vertices.buffer, &offset);
    vkCmdDrawIndexed(frame.commands, resource.quads * 6, 1, 0, 0, 0);
    countDraw(resource.quads * 4);
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &frame.vertices.buffer, &offset);
    if (custom) {
        m_constants.colorMul = {1.0f, 1.0f, 1.0f, 1.0f};
        m_constants.offset = {0.0f, 0.0f};
        vkCmdPushConstants(frame.commands, m_pipelineLayout, kConstantStages, 16, 32, &m_constants.colorMul);
    }
}

void VulkanRenderer::drawFullscreen(Program program, VkDescriptorSet source, const std::array<float, 4>& uv,
                                    const std::array<float, 20>& params) {
    ensurePass();
    flushBatch();
    bindProgram(program, BlendMode::Normal);
    if (source != m_batchDescriptor) {
        bindDescriptor(source);
    }
    PushConstants constants;
    constants.view = uv;
    constants.params = params;
    vkCmdPushConstants(commands(), m_pipelineLayout, kConstantStages, 0, sizeof(constants), &constants);
    m_spriteConstants = false; // перевод вида спрайтов затёрт: следующий спрайт загрузит его снова
    m_spriteStateValid = false; // и порог SDF
    vkCmdDraw(commands(), 3, 1, 0, 0);
    countDraw(3);
    ++m_filterPasses;
}

void VulkanRenderer::drawFilterFrom(VkDescriptorSet source, float sourceWidth, float sourceHeight,
                                    const RectF& sourceRect, const ScreenFilter& filter) {
    const std::array<float, 4> uv{sourceRect.width / sourceWidth, sourceRect.height / sourceHeight,
                                  sourceRect.x / sourceWidth, sourceRect.y / sourceHeight};
    if (filter.kind == FilterKind::Shader) {
        if (drawShaderFilter(source, sourceWidth, sourceHeight, uv, filter)) {
            return;
        }
        // Шейдера или пайплайна нет: проход всё равно заполняется — копией источника (тождественная матрица).
        drawFullscreen(Program::Color, source, uv, [] {
            std::array<float, 20> identity{};
            identity[0] = identity[5] = identity[10] = identity[15] = 1.0f;
            return identity;
        }());
        return;
    }
    std::array<float, 20> params{};
    Program program = Program::Color;
    switch (filter.kind) {
    case FilterKind::Color:
        for (std::size_t row = 0; row < 4; ++row) {
            for (std::size_t column = 0; column < 4; ++column) {
                params[row * 4 + column] = filter.color.m[row * 5 + column];
            }
            params[16 + row] = filter.color.m[row * 5 + 4];
        }
        break;
    case FilterKind::Blur: {
        program = Program::Blur;
        // Шаг между выборками — четверть радиуса (выборок по 4 в каждую сторону), в текстурных координатах
        // источника: радиус задан в пикселях области прохода, а она покрывает sourceRect.
        const float step = filter.strength / 4.0f;
        if (filter.blurAxis == 0) {
            params[0] = step / sourceWidth * (sourceRect.width / std::max(1.0f, sourceRect.width));
        } else {
            params[1] = step / sourceHeight * (sourceRect.height / std::max(1.0f, sourceRect.height));
        }
        break;
    }
    case FilterKind::Wave:
        program = Program::Wave;
        params[0] = filter.strength / sourceWidth;
        params[1] = filter.frequency;
        params[2] = filter.phase;
        break;
    case FilterKind::Shader:
        break;
    }
    drawFullscreen(program, source, uv, params);
}

bool VulkanRenderer::drawShaderFilter(VkDescriptorSet source, float sourceWidth, float sourceHeight,
                                      const std::array<float, 4>& uv, const ScreenFilter& filter) {
    ShaderResource* resource = shaderResource(filter.shader);
    if (resource == nullptr || resource->kind != ShaderKind::Filter) {
        return false;
    }
    ensurePass();
    flushBatch();
    const VkPipeline handle = shaderPipeline(*resource, BlendMode::Normal, m_passClass);
    if (handle == VK_NULL_HANDLE) {
        return false;
    }
    const std::optional<VkDeviceSize> offset = writeShaderBlock(
        makeShaderBlock(m_shaderFrame, filter.shaderParams, m_passWidth, m_passHeight, sourceWidth, sourceHeight));
    if (!offset) {
        return false;
    }
    if (handle != m_boundPipeline) {
        vkCmdBindPipeline(commands(), VK_PIPELINE_BIND_POINT_GRAPHICS, handle);
        m_boundPipeline = handle;
    }
    m_spriteStateValid = false;
    if (source != m_batchDescriptor) {
        bindDescriptor(source);
    }
    bindShaderSets(*offset, shaderTextureSets(filter.shaderParams));
    PushConstants constants;
    constants.view = uv;
    vkCmdPushConstants(commands(), m_pipelineLayout, kConstantStages, 0, sizeof(constants), &constants);
    m_spriteConstants = false;
    vkCmdDraw(commands(), 3, 1, 0, 0);
    countDraw(3);
    ++m_filterPasses;
    ++m_shaderDraws;
    return true;
}

void VulkanRenderer::drawFilter(const Texture& source, const RectF& sourceRect, const ScreenFilter& filter) {
    if (!m_inFrame || !source.valid() || source.id > m_textures.size() ||
        m_textures[source.id - 1].image == VK_NULL_HANDLE || source.width <= 0 || source.height <= 0) {
        return;
    }
    drawFilterFrom(m_textures[source.id - 1].descriptor, static_cast<float>(source.width),
                   static_cast<float>(source.height), sourceRect, filter);
}

void VulkanRenderer::blurTexture(const Texture& source, const RenderTarget& dest, float radius, int downscale) {
    const TargetResource* destination = targetResource(dest);
    if (!m_inFrame || destination == nullptr || m_openPass == OpenPass::Target || !source.valid() ||
        source.id > m_textures.size() || m_textures[source.id - 1].image == VK_NULL_HANDLE) {
        RCCFRG_LOG_ERROR("render", "blurTexture: нет кадра, цели или источника, либо идёт проход в цель");
        return;
    }
    const int scale = std::clamp(downscale, 1, 8);
    const int width = std::max(1, destination->width / scale);
    const int height = std::max(1, destination->height / scale);
    const TargetResource destinationCopy = *destination; // acquireScratch может сдвинуть m_targets
    const std::uint32_t temp = acquireScratch(width, height);
    if (temp == 0) {
        return;
    }
    const RectF savedView = m_view;
    closePass();
    const TextureResource& sourceTexture = m_textures[source.id - 1];
    ScreenFilter horizontal =
        ScreenFilter::blur(radius * static_cast<float>(source.width) / static_cast<float>(destinationCopy.width));
    openTargetPass(m_targets[temp - 1], Color{0.0f, 0.0f, 0.0f, 0.0f});
    drawFilterFrom(sourceTexture.descriptor, static_cast<float>(source.width), static_cast<float>(source.height),
                   {0.0f, 0.0f, static_cast<float>(source.width), static_cast<float>(source.height)}, horizontal);
    closePass();
    ScreenFilter vertical = ScreenFilter::blur(radius / static_cast<float>(scale));
    vertical.blurAxis = 1;
    openTargetPass(destinationCopy, Color{0.0f, 0.0f, 0.0f, 0.0f});
    const TextureResource& tempTexture = m_textures[m_targets[temp - 1].texture - 1];
    drawFilterFrom(tempTexture.descriptor, static_cast<float>(width), static_cast<float>(height),
                   {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)}, vertical);
    closePass();
    releaseScratch(temp);
    m_view = savedView;
}

bool VulkanRenderer::beginPass(const RenderTarget& target, std::optional<Color> clear) {
    const TargetResource* resource = targetResource(target);
    if (!m_inFrame || resource == nullptr) {
        return false;
    }
    if (m_openPass == OpenPass::Target) {
        RCCFRG_LOG_ERROR("render", "beginPass внутри прохода в цель: вложенных проходов нет");
        return false;
    }
    closePass();
    m_savedView = m_view;
    m_view = {0.0f, 0.0f, static_cast<float>(resource->width), static_cast<float>(resource->height)};
    m_targetPassWidth = resource->width;
    m_targetPassHeight = resource->height;
    openTargetPass(*resource, clear);
    return true;
}

void VulkanRenderer::endPass() {
    if (!m_inFrame || m_openPass != OpenPass::Target) {
        return;
    }
    closePass();
    m_view = m_savedView;
}

void VulkanRenderer::setWorldFilters(std::span<const ScreenFilter> filters) {
    m_worldFilters.assign(filters.begin(), filters.end());
}

void VulkanRenderer::setScreenFilters(std::span<const ScreenFilter> filters) {
    m_screenFilters.assign(filters.begin(), filters.end());
}

bool VulkanRenderer::snapshotWorld(const RenderTarget& target) {
    if (targetResource(target) == nullptr) {
        return false;
    }
    if (m_inFrame && m_phase == Phase::World && m_worldInTarget) {
        if (std::find(m_snapshotTargets.begin(), m_snapshotTargets.end(), target.id) == m_snapshotTargets.end()) {
            m_snapshotTargets.push_back(target.id);
        }
        return true;
    }
    m_snapshotWanted = true;
    return false;
}

void VulkanRenderer::readTarget(const RenderTarget& target, std::function<void(Image)> done) {
    const TargetResource* resource = targetResource(target);
    if (resource == nullptr || resource->format != TargetFormat::Rgba8) {
        RCCFRG_LOG_ERROR("render", "readTarget: нет цели или она не RGBA8");
        if (done) {
            done({});
        }
        return;
    }
    PendingReadback request;
    request.target = target.id;
    request.width = resource->width;
    request.height = resource->height;
    request.done = std::move(done);
    m_readbackRequests.push_back(std::move(request));
}

void VulkanRenderer::recordReadbacks(FrameResources& frame) {
    for (PendingReadback& request : m_readbackRequests) {
        const bool alive = request.target != 0 && request.target <= m_targets.size() &&
                           m_targets[request.target - 1].texture != 0 &&
                           m_targets[request.target - 1].width == request.width &&
                           m_targets[request.target - 1].height == request.height;
        const VkDeviceSize bytes =
            static_cast<VkDeviceSize>(request.width) * static_cast<VkDeviceSize>(request.height) * 4u;
        if (!alive || !createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, request.buffer)) {
            destroyBuffer(request.buffer);
            if (request.done) {
                request.done({});
            }
            continue;
        }
        const VkImage image = m_textures[m_targets[request.target - 1].texture - 1].image;
        VkImageMemoryBarrier toCopy{};
        toCopy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        toCopy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toCopy.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toCopy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy.image = image;
        toCopy.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(frame.commands,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toCopy);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {static_cast<std::uint32_t>(request.width), static_cast<std::uint32_t>(request.height), 1};
        vkCmdCopyImageToBuffer(frame.commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, request.buffer.buffer, 1,
                               &copy);
        VkImageMemoryBarrier back = toCopy;
        back.srcAccessMask = 0;
        back.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(frame.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &back);
        // Запись в буфер видна процессору после забора кадра (барьер на хост — в vkWaitForFences не нужен для
        // памяти HOST_COHERENT; для прочей — vmaInvalidateAllocation в finishReadbacks).
        VkBufferMemoryBarrier toHost{};
        toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.buffer = request.buffer.buffer;
        toHost.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(frame.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                             1, &toHost, 0, nullptr);
        frame.readbacks.push_back(std::move(request));
    }
    m_readbackRequests.clear();
}

void VulkanRenderer::finishReadbacks(FrameResources& frame) {
    // Колбэки могут запросить новые чтения: список кадра забирается целиком до вызовов.
    std::vector<PendingReadback> done = std::move(frame.readbacks);
    frame.readbacks.clear();
    for (PendingReadback& readback : done) {
        Image image;
        if (readback.buffer.mapped != nullptr) {
            vmaInvalidateAllocation(m_allocator, readback.buffer.allocation, 0, VK_WHOLE_SIZE);
            image.width = readback.width;
            image.height = readback.height;
            const auto* bytes = static_cast<const std::uint8_t*>(readback.buffer.mapped);
            image.pixels.assign(bytes, bytes + static_cast<std::size_t>(readback.width) *
                                                   static_cast<std::size_t>(readback.height) * 4u);
        }
        destroyBuffer(readback.buffer);
        if (readback.done) {
            readback.done(std::move(image));
        }
    }
}

bool VulkanRenderer::runFilterChain(ChainSource& source, std::span<const ScreenFilter> filters, int width, int height,
                                    bool lastToOutput, const std::function<void()>& openOutput) {
    // Фильтры, которые нарисуют проход: размытие с силой и живые шейдеры плагинов.
    std::size_t lastUsable = filters.size();
    for (std::size_t i = 0; i < filters.size(); ++i) {
        const ScreenFilter& filter = filters[i];
        if ((filter.kind != FilterKind::Blur || filter.strength > 0.0f) && filterUsable(filter)) {
            lastUsable = i;
        }
    }
    for (std::size_t i = 0; i < filters.size(); ++i) {
        ScreenFilter filter = filters[i];
        if (!filterUsable(filter)) {
            continue;
        }
        if (filter.kind == FilterKind::Blur) {
            if (filter.strength <= 0.0f) {
                continue;
            }
            // Первый проход размытия — в уменьшенную цель, по горизонтали.
            const int scale = std::clamp(filter.downscale, 1, 8);
            const int blurWidth = std::max(1, width / scale);
            const int blurHeight = std::max(1, height / scale);
            const std::uint32_t temp = acquireScratch(blurWidth, blurHeight);
            if (temp == 0) {
                continue;
            }
            openTargetPass(m_targets[temp - 1], Color{0.0f, 0.0f, 0.0f, 0.0f});
            filter.blurAxis = 0;
            drawFilterFrom(source.descriptor, source.width, source.height, source.rect, filter);
            closePass();
            releaseScratch(source.scratch);
            source = {m_textures[m_targets[temp - 1].texture - 1].descriptor, static_cast<float>(blurWidth),
                      static_cast<float>(blurHeight),
                      RectF{0.0f, 0.0f, static_cast<float>(blurWidth), static_cast<float>(blurHeight)}, temp};
            filter.blurAxis = 1;
            filter.strength /= static_cast<float>(scale);
        }
        if (lastToOutput && i == lastUsable) {
            openOutput();
            drawFilterFrom(source.descriptor, source.width, source.height, source.rect, filter);
            releaseScratch(source.scratch);
            source.scratch = 0;
            return true;
        }
        const std::uint32_t dest = acquireScratch(width, height);
        if (dest == 0) {
            continue;
        }
        openTargetPass(m_targets[dest - 1], Color{0.0f, 0.0f, 0.0f, 1.0f});
        drawFilterFrom(source.descriptor, source.width, source.height, source.rect, filter);
        closePass();
        releaseScratch(source.scratch);
        source = {m_textures[m_targets[dest - 1].texture - 1].descriptor, static_cast<float>(width),
                  static_cast<float>(height), RectF{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                  dest};
    }
    return false;
}

void VulkanRenderer::composeWorld() {
    const TargetResource world = m_targets[m_worldTargetId - 1];
    // Часть цели под видимой областью — со сдвигом на дробную часть положения камеры (M13c).
    ChainSource source{m_textures[world.texture - 1].descriptor, static_cast<float>(world.width),
                       static_cast<float>(world.height),
                       RectF{m_worldLayout.shiftX, m_worldLayout.shiftY, static_cast<float>(m_worldLayout.usedWidth),
                             static_cast<float>(m_worldLayout.usedHeight)},
                       0};
    const PixelRect& out = m_viewport.output;
    const RectF physical{0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height)};
    const bool snapshot = !m_snapshotTargets.empty();

    if (runFilterChain(source, m_worldFilters, world.width, world.height, !snapshot, [this] { openSwapchainPass(); })) {
        m_view = physical;
        pushSpriteConstants();
        return;
    }

    for (const std::uint32_t id : std::exchange(m_snapshotTargets, {})) {
        if (id == 0 || id > m_targets.size() || m_targets[id - 1].texture == 0) {
            continue;
        }
        const TargetResource target = m_targets[id - 1];
        m_view = {0.0f, 0.0f, static_cast<float>(target.width), static_cast<float>(target.height)};
        openTargetPass(target, Color{0.0f, 0.0f, 0.0f, 1.0f});
        pushQuad(source.descriptor, source.width, source.height, source.rect, m_view, {}, BlendMode::Normal);
        closePass();
    }
    // Сведение мира: использованная часть цели → вся область вывода, линейным фильтром.
    m_view = physical;
    openSwapchainPass();
    pushQuad(source.descriptor, source.width, source.height, source.rect, physical, {}, BlendMode::Normal);
    // Цель прочитают команды этого кадра: в пул она возвращается сейчас, а удалить её trimScratch сможет не раньше
    // следующего кадра.
    releaseScratch(source.scratch);
}

void VulkanRenderer::composeScreen() {
    const TargetResource screen = m_targets[m_screenTargetId - 1];
    const PixelRect& out = m_viewport.output;
    const RectF physical{0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height)};
    ChainSource source{m_textures[screen.texture - 1].descriptor, static_cast<float>(screen.width),
                       static_cast<float>(screen.height), physical, 0};
    m_composingScreen = true;
    const RectF savedView = m_view;
    m_view = physical;
    if (!runFilterChain(source, m_screenFilters, screen.width, screen.height, true, [this] { openSwapchainPass(); })) {
        // Ни один фильтр не нарисовал проход (шейдеры пропали): кадр — на экран как есть.
        openSwapchainPass();
        pushQuad(source.descriptor, source.width, source.height, source.rect, physical, {}, BlendMode::Normal);
        releaseScratch(source.scratch);
    }
    m_view = savedView;
}

void VulkanRenderer::beginUi() {
    if (!m_inFrame || m_phase != Phase::World) {
        return;
    }
    if (m_openPass == OpenPass::Target) {
        RCCFRG_LOG_ERROR("render", "beginUi во время прохода в цель: проход закрыт");
        endPass();
    }
    const PixelRect& out = m_viewport.output;
    const RectF physical{0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height)};
    if (m_worldInTarget) {
        ensurePass(); // мир этого кадра мог быть пустым: цель всё равно очищается
        closePass();
        composeWorld();
    }
    m_phase = Phase::Ui;
    setView(physical);
    resetClip();
}

void VulkanRenderer::bindDescriptor(VkDescriptorSet descriptor) {
    m_batchDescriptor = descriptor;
    vkCmdBindDescriptorSets(commands(), VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1, &descriptor, 0,
                            nullptr);
}

void VulkanRenderer::bindSpriteBuffers() {
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &frame.vertices.buffer, &offset);
    vkCmdBindIndexBuffer(frame.commands, m_indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    m_boundGeometry = 0;
}

GeometryRange VulkanRenderer::uploadGeometry(std::span<const Vertex2D> vertices,
                                             std::span<const std::uint32_t> indices) {
    if (!m_inFrame || vertices.empty() || indices.empty() || vertices.size() > UINT32_MAX / 2 ||
        indices.size() > UINT32_MAX / 2) {
        return {};
    }
    const auto vertexCount = static_cast<std::uint32_t>(vertices.size());
    const auto indexCount = static_cast<std::uint32_t>(indices.size());
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    std::size_t chunkIndex = 0;
    for (; chunkIndex < frame.geometry.size(); ++chunkIndex) {
        const GeometryChunk& chunk = frame.geometry[chunkIndex];
        if (chunk.vertexCapacity - chunk.vertexCount >= vertexCount &&
            chunk.indexCapacity - chunk.indexCount >= indexCount) {
            break;
        }
    }
    if (chunkIndex == frame.geometry.size()) {
        GeometryChunk chunk;
        chunk.vertexCapacity = std::max(kGeometryChunkVertices, vertexCount);
        chunk.indexCapacity = std::max(kGeometryChunkIndices, indexCount);
        if (!createBuffer(sizeof(SpriteVertex) * chunk.vertexCapacity, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                          VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, chunk.vertices) ||
            !createBuffer(sizeof(std::uint32_t) * chunk.indexCapacity, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                          VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, chunk.indices)) {
            destroyBuffer(chunk.vertices);
            destroyBuffer(chunk.indices);
            return {};
        }
        RCCFRG_LOG_INFO("render", "Буфер геометрии кадра %d: часть %zu на %u вершин", m_frameIndex, chunkIndex + 1,
                        chunk.vertexCapacity);
        frame.geometry.push_back(chunk);
    }
    GeometryChunk& chunk = frame.geometry[chunkIndex];
    std::memcpy(static_cast<SpriteVertex*>(chunk.vertices.mapped) + chunk.vertexCount, vertices.data(),
                vertices.size_bytes());
    std::memcpy(static_cast<std::uint32_t*>(chunk.indices.mapped) + chunk.indexCount, indices.data(),
                indices.size_bytes());
    const GeometryRange range{static_cast<std::uint32_t>(chunkIndex + 1), chunk.vertexCount, chunk.indexCount,
                              indexCount};
    chunk.vertexCount += vertexCount;
    chunk.indexCount += indexCount;
    return range;
}

void VulkanRenderer::drawGeometry(const Texture& texture, const GeometryRange& geometry, std::uint32_t firstIndex,
                                  std::uint32_t indexCount, BlendMode blend) {
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (!m_inFrame || !geometry.valid() || geometry.chunk > frame.geometry.size() || !texture.valid() ||
        texture.id > m_textures.size() || m_textures[texture.id - 1].image == VK_NULL_HANDLE || indexCount == 0 ||
        firstIndex > geometry.indexCount || indexCount > geometry.indexCount - firstIndex) {
        return;
    }
    ensurePass();
    flushBatch();
    if (!m_spriteConstants) {
        pushSpriteConstants();
    }
    if (m_boundGeometry != geometry.chunk) {
        const GeometryChunk& chunk = frame.geometry[geometry.chunk - 1];
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(frame.commands, 0, 1, &chunk.vertices.buffer, &offset);
        vkCmdBindIndexBuffer(frame.commands, chunk.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        m_boundGeometry = geometry.chunk;
    }
    bindProgram(Program::Sprite, blend);
    const VkDescriptorSet descriptor = m_textures[texture.id - 1].descriptor;
    if (descriptor != m_batchDescriptor) {
        bindDescriptor(descriptor);
    }
    vkCmdDrawIndexed(frame.commands, indexCount, 1, geometry.firstIndex + firstIndex,
                     static_cast<std::int32_t>(geometry.firstVertex), 0);
    countDraw(indexCount);
}

void VulkanRenderer::setClip(const PixelRect& rect) {
    if (m_inFrame && m_openPass == OpenPass::Target) {
        // Проход в цель (доработка M13d): пиксели цели, до конца прохода (следующий проход ставит свою обрезку).
        flushBatch();
        const int left = std::clamp(rect.x, 0, m_targetPassWidth);
        const int top = std::clamp(rect.y, 0, m_targetPassHeight);
        const int right = std::clamp(rect.x + std::max(rect.width, 0), left, m_targetPassWidth);
        const int bottom = std::clamp(rect.y + std::max(rect.height, 0), top, m_targetPassHeight);
        const VkRect2D scissor{{left, top},
                               {static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top)}};
        vkCmdSetScissor(commands(), 0, 1, &scissor);
        return;
    }
    if (!m_inFrame || m_phase != Phase::Ui) {
        return;
    }
    flushBatch();
    const PixelRect& out = m_viewport.output;
    const int left = std::clamp(rect.x, 0, out.width);
    const int top = std::clamp(rect.y, 0, out.height);
    const int right = std::clamp(rect.x + std::max(rect.width, 0), left, out.width);
    const int bottom = std::clamp(rect.y + std::max(rect.height, 0), top, out.height);
    m_uiScissor = {{out.x + left, out.y + top},
                   {static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top)}};
    if (m_openPass == OpenPass::Swapchain) {
        vkCmdSetScissor(commands(), 0, 1, &m_uiScissor);
    } else if (m_openPass == OpenPass::Screen) {
        // Цель кадра (M13e) — область вывода без сдвига.
        const VkRect2D scissor{{left, top}, m_uiScissor.extent};
        vkCmdSetScissor(commands(), 0, 1, &scissor);
    }
}

void VulkanRenderer::resetClip() {
    if (m_inFrame && m_openPass == OpenPass::Target) {
        setClip({0, 0, m_targetPassWidth, m_targetPassHeight});
        return;
    }
    const PixelRect& out = m_viewport.output;
    setClip({0, 0, out.width, out.height});
}

void VulkanRenderer::flushBatch() {
    const std::uint32_t vertices = m_vertexCount - m_batchStart;
    if (vertices == 0) {
        return;
    }
    vkCmdDrawIndexed(commands(), vertices / 4 * 6, 1, 0, static_cast<std::int32_t>(m_batchStart), 0);
    countDraw(vertices);
    m_batchStart = m_vertexCount;
}

void VulkanRenderer::endFrame() {
    if (!m_inFrame) {
        return;
    }
    if (m_openPass == OpenPass::Target) {
        RCCFRG_LOG_ERROR("render", "endFrame во время прохода в цель: проход закрыт");
        endPass();
    }
    beginUi();
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    ensurePass(); // образ swapchain очищается и переходит к выводу, даже если в кадре ничего не нарисовано
    closePass();
    m_phase = Phase::None;
    if (m_screenInTarget) {
        composeScreen(); // фильтры кадра (M13e): цель кадра — на экран, без обрезки интерфейса
        closePass();
    }
    recordReadbacks(frame);
    m_filtersLastFrame = !m_worldFilters.empty();
    m_screenFiltersLastFrame = std::any_of(m_screenFilters.begin(), m_screenFilters.end(),
                                           [this](const ScreenFilter& filter) { return filterUsable(filter); });
    m_worldShiftLastFrame = m_worldShiftWanted;
    m_worldFilters.clear();
    m_screenFilters.clear();
    m_snapshotTargets.clear();

    if (m_screenshot.requested) {
        m_screenshot.requested = false;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(m_extent.width) * m_extent.height * 4u;
        const bool supportedFormat =
            m_swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM || m_swapchainFormat == VK_FORMAT_R8G8B8A8_UNORM ||
            m_swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || m_swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB;
        if (!m_canCopyFromSwapchain || !supportedFormat) {
            RCCFRG_LOG_WARN("render", "Снимок кадра не поддерживается этой поверхностью");
        } else {
            if (m_screenshot.pending) {
                // Прошлый снимок ещё в пути (серия снимков подряд, --screenshot-series плеера): буфер один —
                // дождаться кадра прошлого снимка и записать его.
                vkWaitForFences(m_device, 1, &m_frames[static_cast<std::size_t>(m_screenshot.pendingFrame)].inFlight,
                                VK_TRUE, UINT64_MAX);
                finishScreenshot();
            }
            if (m_screenshot.readback.size < bytes) {
                destroyBuffer(m_screenshot.readback);
                createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                             m_screenshot.readback);
            }
            if (m_screenshot.readback.buffer != VK_NULL_HANDLE) {
                VkImageMemoryBarrier toCopy{};
                toCopy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                toCopy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                toCopy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                toCopy.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                toCopy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toCopy.image = m_images[m_imageIndex];
                toCopy.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdPipelineBarrier(frame.commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toCopy);

                VkBufferImageCopy copy{};
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageExtent = {m_extent.width, m_extent.height, 1};
                vkCmdCopyImageToBuffer(frame.commands, m_images[m_imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       m_screenshot.readback.buffer, 1, &copy);

                VkImageMemoryBarrier toPresent = toCopy;
                toPresent.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                toPresent.dstAccessMask = 0;
                toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                vkCmdPipelineBarrier(frame.commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &toPresent);

                m_screenshot.pending = true;
                m_screenshot.pendingFrame = m_frameIndex;
                m_screenshot.pendingPath = m_screenshot.path;
                m_screenshot.extent = m_extent;
                m_screenshot.format = m_swapchainFormat;
            }
        }
    }

    if (m_timestamps != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(frame.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_timestamps,
                            static_cast<std::uint32_t>(m_frameIndex * kTimestampsPerFrame + 1));
        m_timestampsWritten[static_cast<std::size_t>(m_frameIndex)] = true;
    }
    vkEndCommandBuffer(frame.commands);
    m_lastStats.drawCalls = m_drawCalls;
    m_lastStats.vertices = m_drawVertices;
    m_lastStats.filterPasses = m_filterPasses;
    m_lastStats.renderPasses = m_renderPassCount;
    m_lastStats.pipelinesCreatedInFrame = m_framePipelines;
    m_lastStats.shaderDraws = m_shaderDraws;
    vmaFlushAllocation(m_allocator, frame.vertices.allocation, 0, sizeof(SpriteVertex) * m_vertexCount);
    if (frame.uniformUsed > 0) {
        vmaFlushAllocation(m_allocator, frame.uniforms.allocation, 0, frame.uniformUsed);
    }
    for (const GeometryChunk& chunk : frame.geometry) {
        if (chunk.vertexCount > 0) {
            vmaFlushAllocation(m_allocator, chunk.vertices.allocation, 0, sizeof(SpriteVertex) * chunk.vertexCount);
            vmaFlushAllocation(m_allocator, chunk.indices.allocation, 0, sizeof(std::uint32_t) * chunk.indexCount);
        }
    }

    // Записи текстур кадра — первым буфером той же отправки: копии идут до проходов кадра (барьеры — в буфере).
    // Ожидание образа swapchain касается только вывода цвета, копий оно не держит.
    const std::array<VkCommandBuffer, 2> buffers{frame.uploads, frame.commands};
    const bool uploads = recordUploads(frame);
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.imageAvailable;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = uploads ? 2 : 1;
    submit.pCommandBuffers = uploads ? buffers.data() : &frame.commands;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &m_renderFinished[m_imageIndex];
    const bool submitted = check(vkQueueSubmit(m_queue, 1, &submit, frame.inFlight), "vkQueueSubmit");
    // Удалённые до отправки буферы — до сигнала забора этого кадра (после неудачной отправки replaceFrameSync ждёт
    // простоя устройства, и забор новый, сигнальный — тоже верно).
    frame.retired.insert(frame.retired.end(), m_retiring.begin(), m_retiring.end());
    m_retiring.clear();
    if (!submitted) {
        // Забор кадра сброшен ещё в beginFrame, и его уже никто не переведёт в сигнальное состояние, а
        // семафор захвата образа в нём и никем не ждётся: следующий beginFrame ждал бы забор вечно (игра
        // зависла бы), а захват с таким семафором — недопустимый вызов. Оба — заново, забор — сигнальным.
        replaceFrameSync(frame);
        m_inFrame = false;
        m_swapchainDirty = true;
        return;
    }

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &m_renderFinished[m_imageIndex];
    present.swapchainCount = 1;
    present.pSwapchains = &m_swapchain;
    present.pImageIndices = &m_imageIndex;
    handlePresentResult(vkQueuePresentKHR(m_queue, &present));

    m_frameIndex = (m_frameIndex + 1) % kFramesInFlight;
    m_inFrame = false;
}

FrameStats VulkanRenderer::frameStats() const {
    FrameStats stats = m_lastStats;
    stats.renderTargets = 0;
    stats.renderTargetBytes = 0;
    for (const TargetResource& target : m_targets) {
        if (target.texture != 0) {
            ++stats.renderTargets;
            stats.renderTargetBytes += m_textures[target.texture - 1].bytes;
        }
    }
    stats.textures = static_cast<std::uint32_t>(std::count_if(
        m_textures.begin(), m_textures.end(), [](const TextureResource& t) { return t.image != VK_NULL_HANDLE; }));
    stats.textureBytes = m_textureBytes;
    stats.bufferBytes = m_bufferBytes;
    stats.pipelines = m_pipelinesReady.load(std::memory_order_relaxed);
    stats.pipelinesCreatedInFrames = m_framePipelinesTotal;
    stats.pipelineCacheLoaded = m_pipelineCacheLoaded;
    stats.shaders = static_cast<std::uint32_t>(
        std::count_if(m_shaders.begin(), m_shaders.end(), [](const auto& shader) { return shader != nullptr; }));
    return stats;
}

void VulkanRenderer::readGpuTime(int frame) {
    if (m_timestamps == VK_NULL_HANDLE || !m_timestampsWritten[static_cast<std::size_t>(frame)]) {
        return;
    }
    m_timestampsWritten[static_cast<std::size_t>(frame)] = false;
    const bool section = m_sectionState[static_cast<std::size_t>(frame)] == 2;
    m_sectionState[static_cast<std::size_t>(frame)] = 0;
    std::array<std::uint64_t, kTimestampsPerFrame> ticks{};
    const auto count = static_cast<std::uint32_t>(section ? kTimestampsPerFrame : 2);
    const VkResult result = vkGetQueryPoolResults(
        m_device, m_timestamps, static_cast<std::uint32_t>(frame * kTimestampsPerFrame), count,
        sizeof(std::uint64_t) * count, ticks.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) {
        return; // кадр не дошёл до GPU (ошибка отправки) — время не меняется
    }
    const std::uint64_t mask = m_timestampBits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << m_timestampBits) - 1;
    const auto elapsedMs = [&](std::uint64_t first, std::uint64_t second) {
        const std::uint64_t begin = first & mask;
        const std::uint64_t end = second & mask;
        const std::uint64_t elapsed = end >= begin ? end - begin : end + (mask - begin) + 1;
        return static_cast<double>(elapsed) * static_cast<double>(m_properties.limits.timestampPeriod) / 1.0e6;
    };
    m_lastStats.gpuMs = elapsedMs(ticks[0], ticks[1]);
    m_lastStats.sectionGpuMs = section ? elapsedMs(ticks[2], ticks[3]) : -1.0;
}

void VulkanRenderer::beginGpuSection() {
    if (!m_inFrame || m_timestamps == VK_NULL_HANDLE || m_sectionState[static_cast<std::size_t>(m_frameIndex)] != 0) {
        return;
    }
    flushBatch();
    vkCmdWriteTimestamp(commands(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_timestamps,
                        static_cast<std::uint32_t>(m_frameIndex * kTimestampsPerFrame + 2));
    m_sectionState[static_cast<std::size_t>(m_frameIndex)] = 1;
}

void VulkanRenderer::endGpuSection() {
    if (!m_inFrame || m_timestamps == VK_NULL_HANDLE || m_sectionState[static_cast<std::size_t>(m_frameIndex)] != 1) {
        return;
    }
    flushBatch();
    vkCmdWriteTimestamp(commands(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_timestamps,
                        static_cast<std::uint32_t>(m_frameIndex * kTimestampsPerFrame + 3));
    m_sectionState[static_cast<std::size_t>(m_frameIndex)] = 2;
}

void VulkanRenderer::requestScreenshot(const std::string& path) {
    m_screenshot.requested = true;
    m_screenshot.path = path;
}

void VulkanRenderer::finishScreenshot() {
    m_screenshot.pending = false;
    if (m_screenshot.readback.allocation == nullptr) {
        return;
    }
    vmaInvalidateAllocation(m_allocator, m_screenshot.readback.allocation, 0, VK_WHOLE_SIZE);

    Image image;
    image.width = static_cast<int>(m_screenshot.extent.width);
    image.height = static_cast<int>(m_screenshot.extent.height);
    const std::size_t bytes = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u;
    const auto* source = static_cast<const std::uint8_t*>(m_screenshot.readback.mapped);
    if (source == nullptr) {
        RCCFRG_LOG_ERROR("render", "Снимок кадра: буфер чтения не отображён в память");
        return;
    }
    image.pixels.assign(source, source + bytes);

    const bool bgra = m_screenshot.format == VK_FORMAT_B8G8R8A8_UNORM || m_screenshot.format == VK_FORMAT_B8G8R8A8_SRGB;
    for (std::size_t i = 0; i < bytes; i += 4) {
        if (bgra) {
            std::swap(image.pixels[i], image.pixels[i + 2]);
        }
        image.pixels[i + 3] = 255;
    }

    const std::vector<std::uint8_t> png = encodePng(image);
    if (!png.empty() && core::writeFile(m_screenshot.pendingPath, png)) {
        RCCFRG_LOG_INFO("render", "Снимок кадра сохранён: %s", m_screenshot.pendingPath.c_str());
    }
}

// ---------------------------------------------------------------------------------------------
// Завершение

VulkanRenderer::~VulkanRenderer() {
    if (m_device != VK_NULL_HANDLE) {
        // Фоновые пайплайны читают проходы и кэш: дождаться их. Кэш — на диск (запись, которую остановленные задачи
        // не успели, — заново).
        waitPrewarm();
        RCCFRG_LOG_INFO("render", "Пайплайнов: %u, из них создано кадрами (фон не успел): %u", m_pipelinesReady.load(),
                        m_framePipelinesTotal);
        core::jobs().wait(m_pipelineCacheWrite);
        if (!m_pipelineCacheWrite.done()) {
            m_pipelineCacheDirty.store(true);
            m_pipelineCacheBytes = 0;
        }
        savePipelineCache(true);
        vkDeviceWaitIdle(m_device);
        if (m_screenshot.pending) {
            finishScreenshot();
        }
        for (TargetResource& target : m_targets) {
            if (target.framebuffer != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(m_device, target.framebuffer, nullptr);
            }
        }
        m_targets.clear();
        for (TextureResource& texture : m_textures) {
            if (texture.image != VK_NULL_HANDLE) {
                vkDestroyImageView(m_device, texture.view, nullptr);
                vmaDestroyImage(m_allocator, texture.image, texture.allocation);
            }
        }
        m_textures.clear();
        for (MeshResource& mesh : m_meshes) {
            destroyBuffer(mesh.vertices);
        }
        m_meshes.clear();
        destroyRetired(m_retiring);
        for (PendingReadback& request : m_readbackRequests) {
            destroyBuffer(request.buffer);
        }
        m_readbackRequests.clear();
        for (FrameResources& frame : m_frames) {
            destroyBuffer(frame.vertices);
            destroyBuffer(frame.uniforms);
            destroyRetired(frame.retired);
            for (StagingChunk& chunk : frame.staging) {
                destroyBuffer(chunk.buffer);
            }
            for (PendingReadback& readback : frame.readbacks) {
                destroyBuffer(readback.buffer);
            }
            for (GeometryChunk& chunk : frame.geometry) {
                destroyBuffer(chunk.vertices);
                destroyBuffer(chunk.indices);
            }
            if (frame.imageAvailable != VK_NULL_HANDLE) {
                vkDestroySemaphore(m_device, frame.imageAvailable, nullptr);
            }
            if (frame.inFlight != VK_NULL_HANDLE) {
                vkDestroyFence(m_device, frame.inFlight, nullptr);
            }
            if (frame.pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(m_device, frame.pool, nullptr);
            }
        }
        destroyBuffer(m_indexBuffer);
        destroyBuffer(m_screenshot.readback);
        if (m_timestamps != VK_NULL_HANDLE) {
            vkDestroyQueryPool(m_device, m_timestamps, nullptr);
        }
        destroySwapchainResources();
        if (m_swapchain != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        }
        destroySwapchainPasses();
        for (std::unique_ptr<ShaderResource>& shader : m_shaders) {
            if (shader != nullptr) {
                destroyShaderPipelines(*shader, std::nullopt);
                vkDestroyShaderModule(m_device, shader->fragment, nullptr);
            }
        }
        m_shaders.clear();
        for (int passClass = 0; passClass < kPassClassCount; ++passClass) {
            destroyPipelines(static_cast<PassClass>(passClass));
            for (VkRenderPass pass : m_renderPasses[static_cast<std::size_t>(passClass)]) {
                if (pass != VK_NULL_HANDLE) {
                    vkDestroyRenderPass(m_device, pass, nullptr);
                }
            }
        }
        if (m_uploadPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, m_uploadPool, nullptr);
        }
        if (m_pipelineCache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(m_device, m_pipelineCache, nullptr);
        }
        if (m_pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
        }
        if (m_shaderPipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_device, m_shaderPipelineLayout, nullptr);
        }
        if (m_shaderDescriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_shaderDescriptorPool, nullptr);
        }
        if (m_shaderSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(m_device, m_shaderSetLayout, nullptr);
        }
        if (m_descriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_descriptorPool, nullptr);
        }
        if (m_setLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
        }
        for (VkSampler sampler : m_samplers) {
            if (sampler != VK_NULL_HANDLE) {
                vkDestroySampler(m_device, sampler, nullptr);
            }
        }
        if (m_allocator != nullptr) {
            vmaDestroyAllocator(m_allocator);
        }
        vkDestroyDevice(m_device, nullptr);
    }
    if (m_instance != VK_NULL_HANDLE) {
        if (m_surface != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        }
        if (m_debugMessenger != VK_NULL_HANDLE) {
            vkDestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        }
        vkDestroyInstance(m_instance, nullptr);
    }
}

} // namespace

std::unique_ptr<Renderer> Renderer::create(SDL_Window* window, const RendererConfig& config, std::string& error) {
    auto renderer = std::make_unique<VulkanRenderer>();
    if (!renderer->init(window, config, error)) {
        RCCFRG_LOG_ERROR("render", "%s", error.c_str());
        return nullptr;
    }
    return renderer;
}

} // namespace rccfrg::render
