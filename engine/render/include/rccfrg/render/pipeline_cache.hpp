#pragma once

// Файл кэша пайплайнов на диске (шаг M13b, подсистема 3 плана M13): user://cache/pipelines.bin.
//
// Пайплайн на телефоне создаётся десятки миллисекунд: шейдеры компилирует драйвер. Кэш Vulkan
// (vkGetPipelineCacheData) хранит результат, и при втором запуске пайплайн из кэша создаётся за доли
// миллисекунды. Файл — заголовок движка и данные Vulkan как есть:
//
//   "RCCFPLC1"                          — 8 байт подписи;
//   версия заголовка (1), размер данных, CRC-32 данных — по 4 байта (младший байт первым);
//   версия движка — 16 байт, строка с нулями в конце;
//   поставщик, устройство, версия драйвера — по 4 байта; UUID кэша устройства — 16 байт;
//   данные vkGetPipelineCacheData.
//
// Чужой файл (другая версия движка, другое устройство или драйвер) или испорченный (размер, контрольная сумма,
// заголовок Vulkan внутри данных не тот) отбрасывается молча: пайплайны создаются заново, файл перепишется. Драйвер
// проверяет заголовок данных и сам, но не каждый одинаково надёжно — испорченный кэш у некоторых роняет процесс.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::render {

// Чей кэш: движок и устройство (VkPhysicalDeviceProperties).
struct PipelineCacheIdentity {
    std::string engineVersion; // до 15 байт (длиннее — обрезается)
    std::uint32_t vendorId = 0;
    std::uint32_t deviceId = 0;
    std::uint32_t driverVersion = 0;
    std::array<std::uint8_t, 16> cacheUuid{};
};

inline constexpr std::size_t kPipelineCacheHeaderSize = 8 + 12 + 16 + 12 + 16;

// Файл кэша: заголовок и данные Vulkan.
[[nodiscard]] std::vector<std::uint8_t> packPipelineCache(const PipelineCacheIdentity& identity,
                                                          std::span<const std::uint8_t> vulkanData);

// Данные Vulkan из файла, если файл свой и цел; пусто — файл чужой или испорчен (reason — почему, для лога).
[[nodiscard]] std::span<const std::uint8_t> unpackPipelineCache(const PipelineCacheIdentity& identity,
                                                                std::span<const std::uint8_t> file,
                                                                std::string* reason = nullptr);

} // namespace rccfrg::render
