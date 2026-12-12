#include <rccfrg/render/pipeline_cache.hpp>

#include <rccfrg/core/pak.hpp>

#include <algorithm>
#include <cstring>
#include <string_view>

namespace rccfrg::render {

namespace {

constexpr std::array<char, 8> kMagic{'R', 'C', 'C', 'F', 'P', 'L', 'C', '1'};
constexpr std::uint32_t kHeaderVersion = 1;
constexpr std::size_t kEngineVersionBytes = 16;
// Заголовок данных Vulkan (VkPipelineCacheHeaderVersionOne): размер заголовка, его версия (1), поставщик,
// устройство, UUID кэша — младший байт первым на любой платформе.
constexpr std::size_t kVulkanHeaderSize = 32;
constexpr std::uint32_t kVulkanHeaderVersionOne = 1;

void putU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

std::uint32_t getU32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
    }
    return value;
}

std::array<char, kEngineVersionBytes> versionField(const std::string& version) noexcept {
    std::array<char, kEngineVersionBytes> field{};
    std::memcpy(field.data(), version.data(), std::min(version.size(), kEngineVersionBytes - 1));
    return field;
}

std::span<const std::uint8_t> reject(std::string* reason, std::string_view why) {
    if (reason != nullptr) {
        *reason = why;
    }
    return {};
}

} // namespace

std::vector<std::uint8_t> packPipelineCache(const PipelineCacheIdentity& identity,
                                            std::span<const std::uint8_t> vulkanData) {
    std::vector<std::uint8_t> out;
    out.reserve(kPipelineCacheHeaderSize + vulkanData.size());
    out.insert(out.end(), kMagic.begin(), kMagic.end());
    putU32(out, kHeaderVersion);
    putU32(out, static_cast<std::uint32_t>(vulkanData.size()));
    putU32(out, core::crc32(vulkanData));
    const std::array<char, kEngineVersionBytes> version = versionField(identity.engineVersion);
    out.insert(out.end(), version.begin(), version.end());
    putU32(out, identity.vendorId);
    putU32(out, identity.deviceId);
    putU32(out, identity.driverVersion);
    out.insert(out.end(), identity.cacheUuid.begin(), identity.cacheUuid.end());
    out.insert(out.end(), vulkanData.begin(), vulkanData.end());
    return out;
}

std::span<const std::uint8_t> unpackPipelineCache(const PipelineCacheIdentity& identity,
                                                  std::span<const std::uint8_t> file, std::string* reason) {
    if (file.size() < kPipelineCacheHeaderSize || !std::equal(kMagic.begin(), kMagic.end(), file.begin())) {
        return reject(reason, "не файл кэша пайплайнов");
    }
    if (getU32(file, 8) != kHeaderVersion) {
        return reject(reason, "другая версия заголовка");
    }
    const std::uint32_t size = getU32(file, 12);
    const std::uint32_t checksum = getU32(file, 16);
    std::size_t at = 20;
    const std::array<char, kEngineVersionBytes> version = versionField(identity.engineVersion);
    if (!std::equal(version.begin(), version.end(), file.begin() + static_cast<std::ptrdiff_t>(at),
                    [](char a, std::uint8_t b) { return static_cast<std::uint8_t>(a) == b; })) {
        return reject(reason, "другая версия движка");
    }
    at += kEngineVersionBytes;
    if (getU32(file, at) != identity.vendorId || getU32(file, at + 4) != identity.deviceId ||
        getU32(file, at + 8) != identity.driverVersion ||
        !std::equal(identity.cacheUuid.begin(), identity.cacheUuid.end(),
                    file.begin() + static_cast<std::ptrdiff_t>(at + 12))) {
        return reject(reason, "другое устройство или драйвер");
    }
    const std::span<const std::uint8_t> data = file.subspan(kPipelineCacheHeaderSize);
    if (data.size() != size) {
        return reject(reason, "размер данных не совпадает");
    }
    if (core::crc32(data) != checksum) {
        return reject(reason, "контрольная сумма не совпадает");
    }
    // Заголовок данных Vulkan — то же устройство и тот же UUID.
    if (data.size() < kVulkanHeaderSize || getU32(data, 0) < kVulkanHeaderSize || getU32(data, 0) > data.size() ||
        getU32(data, 4) != kVulkanHeaderVersionOne || getU32(data, 8) != identity.vendorId ||
        getU32(data, 12) != identity.deviceId ||
        !std::equal(identity.cacheUuid.begin(), identity.cacheUuid.end(), data.begin() + 16)) {
        return reject(reason, "заголовок данных Vulkan не от этого устройства");
    }
    return data;
}

} // namespace rccfrg::render
