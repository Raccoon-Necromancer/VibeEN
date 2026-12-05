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
// Проходы кадра (ADR-0002):
//  * мир — в режиме «пиксель-арт» в промежуточную текстуру своего кадра в полёте
//    (размер — видимая область × целое увеличение, фильтр «ближайший сосед»), иначе сразу
//    в swapchain;
//  * swapchain — поля, сведение промежуточной текстуры в область вывода линейным
//    фильтром (sharp bilinear), затем интерфейс в физических пикселях.
// Обе цели рисуются одними шейдерами sprite.vert/frag; пайплайнов два, потому что форматы
// у промежуточной текстуры и swapchain разные.

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/render/renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vk_mem_alloc.h>
#include <volk.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <string_view>

namespace rccfrg::render {

namespace {

constexpr std::uint32_t kSpriteVertSpirv[] = {
#include "generated/sprite.vert.spv.inc"
};
constexpr std::uint32_t kSpriteFragSpirv[] = {
#include "generated/sprite.frag.spv.inc"
};

constexpr int kFramesInFlight = 2;
constexpr std::uint32_t kMaxSprites = 16384; // 4 вершины на спрайт — индексы помещаются в uint16
constexpr std::uint32_t kMaxVertices = kMaxSprites * 4;
constexpr std::uint32_t kMaxTextures = 256;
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

struct ViewTransform {
    float scaleX;
    float scaleY;
    float offsetX;
    float offsetY;
};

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
};

struct MeshResource {
    Buffer vertices; // в памяти GPU, без отображения в память процесса
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    std::uint32_t quads = 0;
};

// Промежуточная текстура мира одного кадра в полёте.
struct WorldTargetResource {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkDeviceSize bytes = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
};

enum class Phase { None, World, Ui };

struct GeometryChunk {
    Buffer vertices;
    Buffer indices;
    std::uint32_t vertexCapacity = 0;
    std::uint32_t indexCapacity = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
};

struct FrameResources {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkFence inFlight = VK_NULL_HANDLE;
    Buffer vertices;
    std::vector<GeometryChunk> geometry; // заполняются по порядку, сбрасываются в начале кадра
    // Буферы удалённых мешей, которые могли читать кадры до отправки этого: удаляются, когда его забор перейдёт
    // в сигнальное состояние (забор кадра покрывает и всё отправленное в очередь раньше).
    std::vector<Buffer> retired;
};

struct ScreenshotState {
    bool requested = false;
    bool pending = false; // копия записана в буфер кадра pendingFrame, ждём его fence
    int pendingFrame = -1;
    std::string path;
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
    bool replaceTexture(Texture& texture, const Image& image, TextureFilter filter) override;
    Texture whiteTexture() const override { return m_white; }
    void destroyTexture(Texture& texture) override;

    SpriteMesh createSpriteMesh(const Texture& texture, std::span<const SpriteQuad> quads) override;
    void destroySpriteMesh(SpriteMesh& mesh) override;

    void setWorldScaling(WorldScaling scaling) override;
    WorldScaling worldScaling() const override { return m_worldScaling; }
    double worldSnapScale() const override;

    bool beginFrame(Color barColor) override;
    const Viewport& viewport() const override { return m_viewport; }
    void setView(const RectF& logicalRect) override;
    void drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint) override;
    void drawSpriteMesh(const SpriteMesh& mesh) override;
    GeometryRange uploadGeometry(std::span<const Vertex2D> vertices, std::span<const std::uint32_t> indices) override;
    void drawGeometry(const Texture& texture, const GeometryRange& geometry, std::uint32_t firstIndex,
                      std::uint32_t indexCount) override;
    void setClip(const PixelRect& rect) override;
    void resetClip() override;
    void beginUi() override;
    void endFrame() override;

    void onWindowResized() override { m_swapchainDirty = true; }
    void onSurfaceLost() override;
    void onSurfaceRestored() override;
    void requestScreenshot(const std::string& path) override;
    std::string deviceName() const override { return m_properties.deviceName; }
    FrameStats frameStats() const override;

private:
    bool createInstance(std::string& error);
    bool createSurface(std::string& error);
    bool pickPhysicalDevice(std::string& error);
    bool createDevice(std::string& error);
    bool createAllocator(std::string& error);
    bool createStaticResources(std::string& error);
    bool createRenderPassAndPipeline(VkFormat format);
    void destroyRenderPassAndPipeline();
    bool createPipeline(VkRenderPass renderPass, VkPipeline& out);
    bool createWorldPass();
    bool recreateWorldTargets();
    void destroyWorldTargets();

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
    void writeDescriptor(VkDescriptorSet descriptor, VkImageView view, TextureFilter filter);
    void beginSwapchainPass();
    void pushQuad(VkDescriptorSet descriptor, float textureWidth, float textureHeight, const RectF& source,
                  const RectF& target, Color tint);
    void flushBatch();
    void bindSpriteBuffers();
    void bindDescriptor(VkDescriptorSet descriptor);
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

    std::array<VkSampler, 2> m_samplers{};
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;
    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkFormat m_renderPassFormat = VK_FORMAT_UNDEFINED;
    VkRenderPass m_worldPass = VK_NULL_HANDLE;
    VkPipeline m_worldPipeline = VK_NULL_HANDLE;
    VkDescriptorPool m_targetPool = VK_NULL_HANDLE;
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

    Viewport m_viewport;
    WorldScaling m_worldScaling = WorldScaling::PixelArt;
    WorldTarget m_worldTarget; // пусто — мир рисуется сразу в swapchain
    std::array<WorldTargetResource, kFramesInFlight> m_worldTargets{};
    bool m_worldTargetsDirty = true;

    Phase m_phase = Phase::None;
    bool m_worldInTarget = false; // мир текущего кадра рисуется в промежуточную текстуру
    Color m_barColor;
    std::uint32_t m_vertexCount = 0;
    std::uint32_t m_batchStart = 0;
    VkDescriptorSet m_batchDescriptor = VK_NULL_HANDLE;
    bool m_overflowWarned = false;
    // Какие буферы вершин и индексов привязаны: 0 — спрайтов кадра, иначе номер части геометрии.
    std::uint32_t m_boundGeometry = 0;

    ScreenshotState m_screenshot;

    // Статистика кадра (профайлер): счётчики текущего кадра, итог последнего, память, метки времени GPU.
    std::uint32_t m_drawCalls = 0;
    std::uint32_t m_drawVertices = 0;
    FrameStats m_lastStats;
    std::uint64_t m_textureBytes = 0;
    std::uint64_t m_bufferBytes = 0;
    VkQueryPool m_timestamps = VK_NULL_HANDLE; // по две метки на кадр в полёте
    std::array<bool, kFramesInFlight> m_timestampsWritten{};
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

    for (int i = 0; i < 2; ++i) {
        const VkFilter filter = i == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        VkSamplerCreateInfo sampler{};
        sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.magFilter = filter;
        sampler.minFilter = filter;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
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

    // Отдельный пул для промежуточных текстур мира: он целиком сбрасывается при их пересоздании.
    VkDescriptorPoolSize targetPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFramesInFlight};
    VkDescriptorPoolCreateInfo targetPoolInfo{};
    targetPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    targetPoolInfo.maxSets = kFramesInFlight;
    targetPoolInfo.poolSizeCount = 1;
    targetPoolInfo.pPoolSizes = &targetPoolSize;
    if (!check(vkCreateDescriptorPool(m_device, &targetPoolInfo, nullptr, &m_targetPool), "vkCreateDescriptorPool")) {
        return false;
    }

    VkPushConstantRange pushRange{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ViewTransform)};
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

    VkPipelineCacheCreateInfo cacheInfo{};
    cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    if (!check(vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache), "vkCreatePipelineCache")) {
        return false;
    }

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
        alloc.commandBufferCount = 1;
        if (!check(vkAllocateCommandBuffers(m_device, &alloc, &frame.commands), "vkAllocateCommandBuffers")) {
            return false;
        }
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
    }

    // Метки времени GPU (профайлер): начало и конец кадра. Нет — время GPU не считается.
    if (m_timestampBits > 0) {
        VkQueryPoolCreateInfo queries{};
        queries.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queries.queryCount = kFramesInFlight * 2;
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

    if (!createWorldPass()) {
        return false;
    }

    error.clear();
    return true;
}

bool VulkanRenderer::createRenderPassAndPipeline(VkFormat format) {
    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo renderPass{};
    renderPass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPass.attachmentCount = 1;
    renderPass.pAttachments = &color;
    renderPass.subpassCount = 1;
    renderPass.pSubpasses = &subpass;
    renderPass.dependencyCount = 1;
    renderPass.pDependencies = &dependency;
    if (!check(vkCreateRenderPass(m_device, &renderPass, nullptr, &m_renderPass), "vkCreateRenderPass")) {
        return false;
    }

    if (!createPipeline(m_renderPass, m_pipeline)) {
        return false;
    }
    m_renderPassFormat = format;
    return true;
}

bool VulkanRenderer::createPipeline(VkRenderPass renderPass, VkPipeline& out) {
    const auto createModule = [this](const std::uint32_t* code, std::size_t bytes) {
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = bytes;
        info.pCode = code;
        VkShaderModule module = VK_NULL_HANDLE;
        check(vkCreateShaderModule(m_device, &info, nullptr, &module), "vkCreateShaderModule");
        return module;
    };
    VkShaderModule vertex = createModule(kSpriteVertSpirv, sizeof(kSpriteVertSpirv));
    VkShaderModule fragment = createModule(kSpriteFragSpirv, sizeof(kSpriteFragSpirv));

    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vertexBinding{0, sizeof(SpriteVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> attributes{{
        {0, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(SpriteVertex, x))},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(SpriteVertex, u))},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, static_cast<std::uint32_t>(offsetof(SpriteVertex, color))},
    }};
    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &vertexBinding;
    vertexInput.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
    vertexInput.pVertexAttributeDescriptions = attributes.data();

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

    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blend;

    const std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo pipeline{};
    pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline.stageCount = static_cast<std::uint32_t>(stages.size());
    pipeline.pStages = stages.data();
    pipeline.pVertexInputState = &vertexInput;
    pipeline.pInputAssemblyState = &inputAssembly;
    pipeline.pViewportState = &viewportState;
    pipeline.pRasterizationState = &rasterization;
    pipeline.pMultisampleState = &multisample;
    pipeline.pColorBlendState = &colorBlend;
    pipeline.pDynamicState = &dynamic;
    pipeline.layout = m_pipelineLayout;
    pipeline.renderPass = renderPass;
    pipeline.subpass = 0;

    const bool ok = vertex != VK_NULL_HANDLE && fragment != VK_NULL_HANDLE &&
                    check(vkCreateGraphicsPipelines(m_device, m_pipelineCache, 1, &pipeline, nullptr, &out),
                          "vkCreateGraphicsPipelines");
    vkDestroyShaderModule(m_device, vertex, nullptr);
    vkDestroyShaderModule(m_device, fragment, nullptr);
    if (!ok && out != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, out, nullptr);
        out = VK_NULL_HANDLE;
    }
    return ok;
}

// Проход мира в промежуточную текстуру: после него текстура готова к чтению в шейдере.
bool VulkanRenderer::createWorldPass() {
    VkAttachmentDescription color{};
    color.format = VK_FORMAT_R8G8B8A8_UNORM;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    std::array<VkSubpassDependency, 2> dependencies{};
    // Предыдущее чтение текстуры при сведении должно закончиться до новой записи.
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].srcAccessMask = 0;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    // Запись мира должна закончиться до чтения в проходе swapchain.
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo renderPass{};
    renderPass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPass.attachmentCount = 1;
    renderPass.pAttachments = &color;
    renderPass.subpassCount = 1;
    renderPass.pSubpasses = &subpass;
    renderPass.dependencyCount = static_cast<std::uint32_t>(dependencies.size());
    renderPass.pDependencies = dependencies.data();
    if (!check(vkCreateRenderPass(m_device, &renderPass, nullptr, &m_worldPass), "vkCreateRenderPass")) {
        return false;
    }
    return createPipeline(m_worldPass, m_worldPipeline);
}

void VulkanRenderer::destroyRenderPassAndPipeline() {
    if (m_pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, m_pipeline, nullptr);
        m_pipeline = VK_NULL_HANDLE;
    }
    if (m_renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(m_device, m_renderPass, nullptr);
        m_renderPass = VK_NULL_HANDLE;
    }
    m_renderPassFormat = VK_FORMAT_UNDEFINED;
}

// ---------------------------------------------------------------------------------------------
// Swapchain и поверхность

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

    std::uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, formats.data());
    if (formats.empty()) {
        RCCFRG_LOG_ERROR("render", "Поверхность не сообщила ни одного формата");
        return false;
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

    if (m_renderPass == VK_NULL_HANDLE || m_renderPassFormat != m_swapchainFormat) {
        destroyRenderPassAndPipeline();
        if (!createRenderPassAndPipeline(m_swapchainFormat)) {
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
        framebuffer.renderPass = m_renderPass;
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

double VulkanRenderer::worldSnapScale() const {
    if (m_worldScaling == WorldScaling::PixelArt && !m_worldTarget.isEmpty()) {
        return m_worldTarget.prescale;
    }
    return m_viewport.scale;
}

void VulkanRenderer::destroyWorldTargets() {
    for (WorldTargetResource& target : m_worldTargets) {
        if (target.framebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(m_device, target.framebuffer, nullptr);
        }
        if (target.view != VK_NULL_HANDLE) {
            vkDestroyImageView(m_device, target.view, nullptr);
        }
        if (target.image != VK_NULL_HANDLE) {
            vmaDestroyImage(m_allocator, target.image, target.allocation);
            m_textureBytes -= std::min<std::uint64_t>(m_textureBytes, target.bytes);
        }
        target = {};
    }
    if (m_targetPool != VK_NULL_HANDLE) {
        vkResetDescriptorPool(m_device, m_targetPool, 0);
    }
    m_worldTarget = {};
}

bool VulkanRenderer::recreateWorldTargets() {
    vkDeviceWaitIdle(m_device);
    destroyWorldTargets();
    m_worldTargetsDirty = false;
    if (m_worldScaling != WorldScaling::PixelArt || m_viewport.isEmpty()) {
        return true;
    }
    // Масштаб целый (720p, 1440p, 4K): ближайший сосед сразу в области вывода даёт ту же
    // картинку, промежуточная текстура не нужна.
    if (std::abs(m_viewport.scale - std::round(m_viewport.scale)) < 1e-6 && m_viewport.scale >= 1.0) {
        return true;
    }

    const WorldTarget target = pixelArtTarget(m_viewport, static_cast<int>(m_properties.limits.maxImageDimension2D));
    if (target.isEmpty()) {
        RCCFRG_LOG_WARN("render", "Промежуточная текстура мира не помещается в пределы GPU, мир рисуется напрямую");
        return true;
    }
    if (target.prescale < m_viewport.pixelArtPrescale) {
        RCCFRG_LOG_WARN("render", "Увеличение мира снижено до ×%d: пределы GPU", target.prescale);
    }

    for (WorldTargetResource& resource : m_worldTargets) {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = {static_cast<std::uint32_t>(target.width), static_cast<std::uint32_t>(target.height), 1};
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VmaAllocationInfo details{};
        if (!check(vmaCreateImage(m_allocator, &info, &allocation, &resource.image, &resource.allocation, &details),
                   "vmaCreateImage")) {
            destroyWorldTargets();
            return false;
        }
        resource.bytes = details.size;
        m_textureBytes += details.size;

        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = resource.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = VK_FORMAT_R8G8B8A8_UNORM;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!check(vkCreateImageView(m_device, &view, nullptr, &resource.view), "vkCreateImageView")) {
            destroyWorldTargets();
            return false;
        }

        VkFramebufferCreateInfo framebuffer{};
        framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebuffer.renderPass = m_worldPass;
        framebuffer.attachmentCount = 1;
        framebuffer.pAttachments = &resource.view;
        framebuffer.width = info.extent.width;
        framebuffer.height = info.extent.height;
        framebuffer.layers = 1;
        if (!check(vkCreateFramebuffer(m_device, &framebuffer, nullptr, &resource.framebuffer),
                   "vkCreateFramebuffer")) {
            destroyWorldTargets();
            return false;
        }

        VkDescriptorSetAllocateInfo setAlloc{};
        setAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        setAlloc.descriptorPool = m_targetPool;
        setAlloc.descriptorSetCount = 1;
        setAlloc.pSetLayouts = &m_setLayout;
        if (!check(vkAllocateDescriptorSets(m_device, &setAlloc, &resource.descriptor), "vkAllocateDescriptorSets")) {
            destroyWorldTargets();
            return false;
        }
        // Сведение к размеру экрана — линейным фильтром: это и есть sharp bilinear.
        VkDescriptorImageInfo imageInfo{};
        imageInfo.sampler = m_samplers[1];
        imageInfo.imageView = resource.view;
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = resource.descriptor;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
    }

    m_worldTarget = target;
    RCCFRG_LOG_INFO("render", "Пиксель-арт: промежуточная текстура %dx%d, увеличение ×%d", target.width, target.height,
                    target.prescale);
    return true;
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
    const std::size_t bytes = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u;
    if (image.width <= 0 || image.height <= 0 || image.pixels.size() != bytes) {
        RCCFRG_LOG_ERROR("render", "Некорректное изображение %dx%d", image.width, image.height);
        return false;
    }
    // Больше предела GPU (на телефонах бывает 4096 или 8192) — недопустимый вызов Vulkan: драйвер мог бы
    // вернуть ошибку, мусор или упасть. Понятная ошибка — лучше.
    const std::uint32_t maxSide = m_properties.limits.maxImageDimension2D;
    if (static_cast<std::uint32_t>(image.width) > maxSide || static_cast<std::uint32_t>(image.height) > maxSide) {
        RCCFRG_LOG_ERROR("render", "Изображение %dx%d больше, чем позволяет GPU (%u по стороне)", image.width,
                         image.height, maxSide);
        return false;
    }

    Buffer staging;
    if (!createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      staging)) {
        return false;
    }
    std::memcpy(staging.mapped, image.pixels.data(), bytes);
    vmaFlushAllocation(m_allocator, staging.allocation, 0, VK_WHOLE_SIZE);

    texture.width = image.width;
    texture.height = image.height;
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {static_cast<std::uint32_t>(image.width), static_cast<std::uint32_t>(image.height), 1};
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
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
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
    imageInfo.sampler = m_samplers[filter == TextureFilter::Nearest ? 0 : 1];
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

Texture VulkanRenderer::createTexture(const Image& image, TextureFilter filter) {
    // Свободное место после destroyTexture: его набор дескрипторов используется снова.
    const auto freeSlot = std::find_if(m_textures.begin(), m_textures.end(),
                                       [](const TextureResource& t) { return t.image == VK_NULL_HANDLE; });
    if (freeSlot == m_textures.end() && m_textures.size() >= kMaxTextures) {
        RCCFRG_LOG_ERROR("render", "Превышен лимит текстур (%u)", kMaxTextures);
        return {};
    }
    const std::size_t slot =
        freeSlot == m_textures.end() ? m_textures.size() : static_cast<std::size_t>(freeSlot - m_textures.begin());

    TextureResource texture;
    if (!createImage(image, texture)) {
        return {};
    }
    if (slot < m_textures.size()) {
        texture.descriptor = m_textures[slot].descriptor;
    }
    VkDescriptorSetAllocateInfo setAlloc{};
    setAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    setAlloc.descriptorPool = m_descriptorPool;
    setAlloc.descriptorSetCount = 1;
    setAlloc.pSetLayouts = &m_setLayout;
    if (texture.descriptor == VK_NULL_HANDLE &&
        !check(vkAllocateDescriptorSets(m_device, &setAlloc, &texture.descriptor), "vkAllocateDescriptorSets")) {
        vkDestroyImageView(m_device, texture.view, nullptr);
        vmaDestroyImage(m_allocator, texture.image, texture.allocation);
        return {};
    }
    writeDescriptor(texture.descriptor, texture.view, filter);

    if (slot < m_textures.size()) {
        m_textures[slot] = texture;
    } else {
        m_textures.push_back(texture);
    }
    m_textureBytes += texture.bytes;
    return {static_cast<std::uint32_t>(slot + 1), image.width, image.height};
}

bool VulkanRenderer::replaceTexture(Texture& texture, const Image& image, TextureFilter filter) {
    if (!texture.valid() || texture.id > m_textures.size() || texture.id == m_white.id ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE) {
        return false;
    }
    TextureResource fresh;
    if (!createImage(image, fresh)) {
        return false;
    }
    // Набор дескрипторов прежний (его держат меши): новое изображение — в него, когда кадры в полёте его не читают.
    vkDeviceWaitIdle(m_device);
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
        if (resource.image != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(m_device);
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
    if (!texture.valid() || texture.id > m_textures.size()) {
        return false;
    }
    const TextureResource& resource = m_textures[texture.id - 1];
    const std::size_t bytes = static_cast<std::size_t>(region.width) * static_cast<std::size_t>(region.height) * 4u;
    if (resource.image == VK_NULL_HANDLE || region.width <= 0 || region.height <= 0 || region.pixels.size() != bytes ||
        x < 0 || y < 0 || x + region.width > resource.width || y + region.height > resource.height) {
        RCCFRG_LOG_ERROR("render", "Некорректная область %dx%d в (%d, %d) для текстуры %dx%d", region.width,
                         region.height, x, y, resource.width, resource.height);
        return false;
    }

    Buffer staging;
    if (!createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                      staging)) {
        return false;
    }
    std::memcpy(staging.mapped, region.pixels.data(), bytes);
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
        copy.imageOffset = {x, y, 0};
        copy.imageExtent = {static_cast<std::uint32_t>(region.width), static_cast<std::uint32_t>(region.height), 1};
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

    vkResetFences(m_device, 1, &frame.inFlight);
    vkResetCommandPool(m_device, frame.pool, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commands, &begin);
    if (m_timestamps != VK_NULL_HANDLE) {
        const auto first = static_cast<std::uint32_t>(m_frameIndex * 2);
        vkCmdResetQueryPool(frame.commands, m_timestamps, first, 2);
        // Начало — на стадии вывода цвета: её держит ожидание образа свопчейна (семафор захвата). На
        // TOP_OF_PIPE метка ставилась раньше, и при вертикальной синхронизации (Android) время GPU в
        // профайлере включало ожидание образа — почти весь период кадра.
        vkCmdWriteTimestamp(frame.commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, m_timestamps, first);
    }
    m_drawCalls = 0;
    m_drawVertices = 0;

    m_barColor = barColor;
    m_vertexCount = 0;
    m_batchStart = 0;
    m_batchDescriptor = VK_NULL_HANDLE;
    m_boundGeometry = 0;
    for (GeometryChunk& chunk : frame.geometry) {
        chunk.vertexCount = 0;
        chunk.indexCount = 0;
    }
    m_inFrame = true;
    m_worldInTarget = m_worldScaling == WorldScaling::PixelArt && !m_worldTarget.isEmpty();

    if (m_worldInTarget) {
        const WorldTargetResource& target = m_worldTargets[static_cast<std::size_t>(m_frameIndex)];
        VkClearValue clear{};
        clear.color = {{barColor.r, barColor.g, barColor.b, barColor.a}};
        VkRenderPassBeginInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = m_worldPass;
        pass.framebuffer = target.framebuffer;
        pass.renderArea = {
            {0, 0},
            {static_cast<std::uint32_t>(m_worldTarget.width), static_cast<std::uint32_t>(m_worldTarget.height)}};
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        vkCmdBeginRenderPass(frame.commands, &pass, VK_SUBPASS_CONTENTS_INLINE);

        // Видимая область занимает в текстуре visible × prescale пикселей (дробная часть — край).
        const VkViewport worldViewport{
            0.0f, 0.0f, static_cast<float>(m_worldTarget.usedWidth), static_cast<float>(m_worldTarget.usedHeight),
            0.0f, 1.0f};
        vkCmdSetViewport(frame.commands, 0, 1, &worldViewport);
        vkCmdSetScissor(frame.commands, 0, 1, &pass.renderArea);
        vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_worldPipeline);
    } else {
        beginSwapchainPass();
    }
    vkCmdBindIndexBuffer(frame.commands, m_indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    const VkDeviceSize vertexOffset = 0;
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &frame.vertices.buffer, &vertexOffset);

    m_phase = Phase::World;
    setView({0.0f, 0.0f, static_cast<float>(m_viewport.visibleWidth), static_cast<float>(m_viewport.visibleHeight)});
    return true;
}

void VulkanRenderer::beginSwapchainPass() {
    const VkCommandBuffer commands = m_frames[static_cast<std::size_t>(m_frameIndex)].commands;
    VkClearValue clear{};
    clear.color = {{m_barColor.r, m_barColor.g, m_barColor.b, m_barColor.a}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = m_renderPass;
    pass.framebuffer = m_framebuffers[m_imageIndex];
    pass.renderArea = {{0, 0}, m_extent};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands, &pass, VK_SUBPASS_CONTENTS_INLINE);

    const PixelRect& out = m_viewport.output;
    const VkViewport outputViewport{static_cast<float>(out.x),
                                    static_cast<float>(out.y),
                                    static_cast<float>(out.width),
                                    static_cast<float>(out.height),
                                    0.0f,
                                    1.0f};
    const VkRect2D scissor{{out.x, out.y},
                           {static_cast<std::uint32_t>(out.width), static_cast<std::uint32_t>(out.height)}};
    vkCmdSetViewport(commands, 0, 1, &outputViewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
    m_batchDescriptor = VK_NULL_HANDLE;
}

void VulkanRenderer::setView(const RectF& rect) {
    if (!m_inFrame || rect.width <= 0.0f || rect.height <= 0.0f) {
        return;
    }
    flushBatch();
    const ViewTransform transform{2.0f / rect.width, 2.0f / rect.height, -1.0f - rect.x * 2.0f / rect.width,
                                  -1.0f - rect.y * 2.0f / rect.height};
    vkCmdPushConstants(m_frames[static_cast<std::size_t>(m_frameIndex)].commands, m_pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(transform), &transform);
}

void VulkanRenderer::drawSprite(const Texture& texture, const RectF& source, const RectF& target, Color tint) {
    if (!m_inFrame || !texture.valid() || texture.id > m_textures.size() ||
        m_textures[texture.id - 1].image == VK_NULL_HANDLE) {
        return;
    }
    pushQuad(m_textures[texture.id - 1].descriptor, static_cast<float>(texture.width),
             static_cast<float>(texture.height), source, target, tint);
}

void VulkanRenderer::pushQuad(VkDescriptorSet descriptor, float textureWidth, float textureHeight, const RectF& source,
                              const RectF& target, Color tint) {
    if (m_vertexCount + 4 > kMaxVertices) {
        if (!m_overflowWarned) {
            RCCFRG_LOG_WARN("render", "Больше %u спрайтов за кадр — лишние не рисуются", kMaxSprites);
            m_overflowWarned = true;
        }
        return;
    }

    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (m_boundGeometry != 0) {
        bindSpriteBuffers();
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

void VulkanRenderer::drawSpriteMesh(const SpriteMesh& mesh) {
    if (!m_inFrame || !mesh.valid() || mesh.id > m_meshes.size()) {
        return;
    }
    const MeshResource& resource = m_meshes[mesh.id - 1];
    if (resource.vertices.buffer == VK_NULL_HANDLE) {
        return;
    }
    flushBatch();
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (m_boundGeometry != 0) {
        bindSpriteBuffers();
    }
    if (resource.descriptor != m_batchDescriptor) {
        bindDescriptor(resource.descriptor);
    }
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &resource.vertices.buffer, &offset);
    vkCmdDrawIndexed(frame.commands, resource.quads * 6, 1, 0, 0, 0);
    countDraw(resource.quads * 4);
    vkCmdBindVertexBuffers(frame.commands, 0, 1, &frame.vertices.buffer, &offset);
}

void VulkanRenderer::beginUi() {
    if (!m_inFrame || m_phase != Phase::World) {
        return;
    }
    flushBatch();
    const PixelRect& out = m_viewport.output;
    const RectF physical{0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height)};
    if (m_worldInTarget) {
        vkCmdEndRenderPass(m_frames[static_cast<std::size_t>(m_frameIndex)].commands);
        beginSwapchainPass();
        // Сведение мира: использованная часть промежуточной текстуры → вся область вывода.
        setView(physical);
        const WorldTargetResource& target = m_worldTargets[static_cast<std::size_t>(m_frameIndex)];
        pushQuad(
            target.descriptor, static_cast<float>(m_worldTarget.width), static_cast<float>(m_worldTarget.height),
            {0.0f, 0.0f, static_cast<float>(m_worldTarget.usedWidth), static_cast<float>(m_worldTarget.usedHeight)},
            physical, {});
    }
    m_phase = Phase::Ui;
    setView(physical);
    resetClip();
}

void VulkanRenderer::bindDescriptor(VkDescriptorSet descriptor) {
    m_batchDescriptor = descriptor;
    vkCmdBindDescriptorSets(m_frames[static_cast<std::size_t>(m_frameIndex)].commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            m_pipelineLayout, 0, 1, &descriptor, 0, nullptr);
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
                                  std::uint32_t indexCount) {
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    if (!m_inFrame || !geometry.valid() || geometry.chunk > frame.geometry.size() || !texture.valid() ||
        texture.id > m_textures.size() || m_textures[texture.id - 1].image == VK_NULL_HANDLE || indexCount == 0 ||
        firstIndex > geometry.indexCount || indexCount > geometry.indexCount - firstIndex) {
        return;
    }
    flushBatch();
    if (m_boundGeometry != geometry.chunk) {
        const GeometryChunk& chunk = frame.geometry[geometry.chunk - 1];
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(frame.commands, 0, 1, &chunk.vertices.buffer, &offset);
        vkCmdBindIndexBuffer(frame.commands, chunk.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        m_boundGeometry = geometry.chunk;
    }
    const VkDescriptorSet descriptor = m_textures[texture.id - 1].descriptor;
    if (descriptor != m_batchDescriptor) {
        bindDescriptor(descriptor);
    }
    vkCmdDrawIndexed(frame.commands, indexCount, 1, geometry.firstIndex + firstIndex,
                     static_cast<std::int32_t>(geometry.firstVertex), 0);
    countDraw(indexCount);
}

void VulkanRenderer::setClip(const PixelRect& rect) {
    if (!m_inFrame || m_phase != Phase::Ui) {
        return;
    }
    flushBatch();
    const PixelRect& out = m_viewport.output;
    const int left = std::clamp(rect.x, 0, out.width);
    const int top = std::clamp(rect.y, 0, out.height);
    const int right = std::clamp(rect.x + std::max(rect.width, 0), left, out.width);
    const int bottom = std::clamp(rect.y + std::max(rect.height, 0), top, out.height);
    const VkRect2D scissor{{out.x + left, out.y + top},
                           {static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top)}};
    vkCmdSetScissor(m_frames[static_cast<std::size_t>(m_frameIndex)].commands, 0, 1, &scissor);
}

void VulkanRenderer::resetClip() {
    const PixelRect& out = m_viewport.output;
    setClip({0, 0, out.width, out.height});
}

void VulkanRenderer::flushBatch() {
    const std::uint32_t vertices = m_vertexCount - m_batchStart;
    if (vertices == 0) {
        return;
    }
    vkCmdDrawIndexed(m_frames[static_cast<std::size_t>(m_frameIndex)].commands, vertices / 4 * 6, 1, 0,
                     static_cast<std::int32_t>(m_batchStart), 0);
    countDraw(vertices);
    m_batchStart = m_vertexCount;
}

void VulkanRenderer::endFrame() {
    if (!m_inFrame) {
        return;
    }
    beginUi();
    FrameResources& frame = m_frames[static_cast<std::size_t>(m_frameIndex)];
    flushBatch();
    vkCmdEndRenderPass(frame.commands);
    m_phase = Phase::None;

    if (m_screenshot.requested) {
        m_screenshot.requested = false;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(m_extent.width) * m_extent.height * 4u;
        const bool supportedFormat =
            m_swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM || m_swapchainFormat == VK_FORMAT_R8G8B8A8_UNORM ||
            m_swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || m_swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB;
        if (!m_canCopyFromSwapchain || !supportedFormat) {
            RCCFRG_LOG_WARN("render", "Снимок кадра не поддерживается этой поверхностью");
        } else {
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
                m_screenshot.extent = m_extent;
                m_screenshot.format = m_swapchainFormat;
            }
        }
    }

    if (m_timestamps != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(frame.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_timestamps,
                            static_cast<std::uint32_t>(m_frameIndex * 2 + 1));
        m_timestampsWritten[static_cast<std::size_t>(m_frameIndex)] = true;
    }
    vkEndCommandBuffer(frame.commands);
    m_lastStats.drawCalls = m_drawCalls;
    m_lastStats.vertices = m_drawVertices;
    vmaFlushAllocation(m_allocator, frame.vertices.allocation, 0, sizeof(SpriteVertex) * m_vertexCount);
    for (const GeometryChunk& chunk : frame.geometry) {
        if (chunk.vertexCount > 0) {
            vmaFlushAllocation(m_allocator, chunk.vertices.allocation, 0, sizeof(SpriteVertex) * chunk.vertexCount);
            vmaFlushAllocation(m_allocator, chunk.indices.allocation, 0, sizeof(std::uint32_t) * chunk.indexCount);
        }
    }

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.imageAvailable;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame.commands;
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
    stats.textures = static_cast<std::uint32_t>(std::count_if(
        m_textures.begin(), m_textures.end(), [](const TextureResource& t) { return t.image != VK_NULL_HANDLE; }));
    stats.textureBytes = m_textureBytes;
    stats.bufferBytes = m_bufferBytes;
    return stats;
}

void VulkanRenderer::readGpuTime(int frame) {
    if (m_timestamps == VK_NULL_HANDLE || !m_timestampsWritten[static_cast<std::size_t>(frame)]) {
        return;
    }
    m_timestampsWritten[static_cast<std::size_t>(frame)] = false;
    std::array<std::uint64_t, 2> ticks{};
    const VkResult result =
        vkGetQueryPoolResults(m_device, m_timestamps, static_cast<std::uint32_t>(frame * 2), 2, sizeof(ticks),
                              ticks.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) {
        return; // кадр не дошёл до GPU (ошибка отправки) — время не меняется
    }
    const std::uint64_t mask = m_timestampBits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << m_timestampBits) - 1;
    const std::uint64_t begin = ticks[0] & mask;
    const std::uint64_t end = ticks[1] & mask;
    const std::uint64_t elapsed = end >= begin ? end - begin : end + (mask - begin) + 1;
    m_lastStats.gpuMs = static_cast<double>(elapsed) * static_cast<double>(m_properties.limits.timestampPeriod) / 1.0e6;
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
    if (!png.empty() && core::writeFile(m_screenshot.path, png)) {
        RCCFRG_LOG_INFO("render", "Снимок кадра сохранён: %s", m_screenshot.path.c_str());
    }
}

// ---------------------------------------------------------------------------------------------
// Завершение

VulkanRenderer::~VulkanRenderer() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
        if (m_screenshot.pending) {
            finishScreenshot();
        }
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
        destroyWorldTargets();
        if (m_worldPipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(m_device, m_worldPipeline, nullptr);
        }
        if (m_worldPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(m_device, m_worldPass, nullptr);
        }
        if (m_targetPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_targetPool, nullptr);
        }
        for (FrameResources& frame : m_frames) {
            destroyBuffer(frame.vertices);
            destroyRetired(frame.retired);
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
        destroyRenderPassAndPipeline();
        if (m_uploadPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, m_uploadPool, nullptr);
        }
        if (m_pipelineCache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(m_device, m_pipelineCache, nullptr);
        }
        if (m_pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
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
