#pragma once

// Шейдеры плагинов (шаг M13e, решение 15 плана M13): фильтр мира или всего экрана и материал персонажа.
//
// Автор пишет один фрагментный шейдер — функцию `vec4 effect(vec2 uv)`. Начало и конец файла добавляет движок
// (wrapShaderSource): `#version 450`, привязки и блок кадра в начале, `main` с записью цвета — в конце. Шейдер
// получает:
//   rccfrg_source            — текстура сцены (фильтр: мир или весь кадр) или кадра персонажа (материал);
//   rccfrg_texture0, …1      — до двух своих текстур из папки плагина (нет — белая);
//   rccfrg.time              — секунды игры;
//   rccfrg.hour              — час суток 0–24 (дробный, M13d);
//   rccfrg.fade              — доля эффекта 0–1 (плавное появление: конец файла смешивает с исходным цветом);
//   rccfrg.sunHeight         — высота солнца 0–1 (0 — у горизонта или ночь);
//   rccfrg.ambient           — цвет окружения (M13d), без освещения карты — белый;
//   rccfrg.sunDirection      — направление солнца на экране (единичный вектор, куда падают тени);
//   rccfrg.targetSize        — размер цели прохода в пикселях;
//   rccfrg.texelSize         — размер пикселя rccfrg_source в текстурных координатах;
//   rccfrg.params[8]         — свои параметры (манифест, команда, API): число — x, цвет — xyzw;
//   rccfrg_screenUv          — фильтр: 0…1 по области прохода;
//   rccfrg_color             — материал: цвет вершины (оттенок и прозрачность спрайта).
//
// Компилируют шейдер редактор и rccfrg-build (glslang, только они); в игру уходит файл .spv — заголовок движка
// и SPIR-V (packShaderBinary). Плеер компилятора не содержит: он проверяет заголовок и версию обёртки и строит
// пайплайны. Шейдер с ошибкой компиляции — тот же файл без кода, с текстом ошибки: игра идёт без него.
//
// Раскладка привязок (её проверяет компилятор редактора): набор 0 — rccfrg_source, набор 1 — блок кадра (буфер
// констант с динамическим сдвигом), наборы 2 и 3 — свои текстуры; констант вызова (push constants) у шейдера нет.

#include <rccfrg/render/renderer.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::render {

enum class ShaderKind : std::uint8_t {
    Filter, // полноэкранный: мир или весь кадр (после фильтров движка)
    Material // кадр персонажа или тайла события
};

// Версия обёртки: растёт с каждым изменением начала или конца файла (блок кадра, привязки, входы). Файл .spv другой
// версии плеер не берёт, редактор компилирует заново.
inline constexpr std::uint32_t kShaderWrapperVersion = 1;
inline constexpr int kShaderParamCount = 8;
inline constexpr int kShaderTextureCount = 2;

// Начало файла: строки до текста автора (`#line 1 1` в конце — номера строк ошибок — его). Конец: `#line 1 2`
// и main. Номер исходника в сообщениях glslang: 0 — начало, 1 — текст автора, 2 — конец.
[[nodiscard]] std::string_view shaderPrologue(ShaderKind kind) noexcept;
[[nodiscard]] std::string_view shaderEpilogue(ShaderKind kind) noexcept;
[[nodiscard]] std::string wrapShaderSource(ShaderKind kind, std::string_view source);

// Хэш исходника (FNV-1a, 64 бита): одинаковый на всех платформах. Редактор пересобирает .spv, когда он другой.
[[nodiscard]] std::uint64_t shaderSourceHash(std::string_view source) noexcept;

// Файл .spv шейдера плагина:
//   "RCSH" — 4 байта подписи; версия файла (1), версия обёртки, вид (0 — фильтр, 1 — материал) — по 4 байта;
//   хэш исходника — 8 байт; размер SPIR-V и размер текста ошибки — по 4 байта (младший байт первым);
//   SPIR-V (слова, начинается с магического числа 0x07230203); текст ошибки (UTF-8).
// Без SPIR-V — шейдер с ошибкой компиляции: текст ошибки обязателен.
struct ShaderBinary {
    ShaderKind kind = ShaderKind::Filter;
    std::uint32_t wrapperVersion = kShaderWrapperVersion;
    std::uint64_t sourceHash = 0;
    std::vector<std::uint32_t> code; // пусто — ошибка компиляции
    std::string error;

    [[nodiscard]] bool compiled() const noexcept { return !code.empty(); }
};

inline constexpr std::size_t kShaderBinaryHeaderSize = 4 + 12 + 8 + 8;
inline constexpr std::uint32_t kSpirvMagic = 0x07230203u;

[[nodiscard]] std::vector<std::uint8_t> packShaderBinary(const ShaderBinary& binary);
// Только заголовок (вид, версия обёртки, хэш) — редактор сверяет его с исходником, не читая SPIR-V. nullopt — не файл
// шейдера или обрезан (reason — почему).
[[nodiscard]] std::optional<ShaderBinary> readShaderHeader(std::span<const std::uint8_t> bytes,
                                                           std::string* reason = nullptr);
// Файл целиком. nullopt — не файл шейдера, обрезан, SPIR-V без магического числа или другая версия обёртки (reason —
// почему, для лога).
[[nodiscard]] std::optional<ShaderBinary> unpackShaderBinary(std::span<const std::uint8_t> bytes,
                                                             std::string* reason = nullptr);

// Шейдер в рендере (Renderer::createShader). Номер 0 — нет.
struct Shader {
    std::uint32_t id = 0;
    ShaderKind kind = ShaderKind::Filter;

    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// Значение параметра: число — x, цвет — RGBA.
using ShaderValue = std::array<float, 4>;

// Параметры вызова шейдера плагина: свои значения, свои текстуры (пустая — белая) и доля эффекта.
struct ShaderParams {
    std::array<ShaderValue, kShaderParamCount> values{};
    std::array<Texture, kShaderTextureCount> textures{};
    float fade = 1.0f;

    friend bool operator==(const ShaderParams&, const ShaderParams&) = default;
};

// Блок кадра — общая часть (Renderer::setShaderFrame): время, часы и солнце. Размеры цели и текселя рендер
// подставляет сам для каждого вызова.
struct ShaderFrame {
    float time = 0.0f; // секунды игры
    float hour = 12.0f; // 0–24
    Color ambient; // окружение; без освещения — белый
    float sunX = 0.0f; // направление солнца на экране
    float sunY = 1.0f;
    float sunHeight = 1.0f; // 0–1
};

// Блок кадра в памяти GPU (std140, 192 байта): порядок полей — как в shaderPrologue.
struct ShaderBlock {
    float time = 0.0f;
    float hour = 0.0f;
    float fade = 1.0f;
    float sunHeight = 0.0f;
    std::array<float, 4> ambient{};
    std::array<float, 2> sunDirection{};
    std::array<float, 2> targetSize{};
    std::array<float, 2> texelSize{};
    std::array<float, 2> reserved{};
    std::array<ShaderValue, kShaderParamCount> params{};

    // По значениям полей (не по байтам: у float два нуля): тот же блок — тот же сдвиг в буфере кадра.
    friend bool operator==(const ShaderBlock&, const ShaderBlock&) = default;
};
static_assert(sizeof(ShaderBlock) == 192);

[[nodiscard]] ShaderBlock makeShaderBlock(const ShaderFrame& frame, const ShaderParams& params, float targetWidth,
                                          float targetHeight, float sourceWidth, float sourceHeight) noexcept;

} // namespace rccfrg::render
