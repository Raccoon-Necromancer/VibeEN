#include <rccfrg/render/pipeline_cache.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace rccfrg::render;

namespace {

PipelineCacheIdentity identity() {
    PipelineCacheIdentity id;
    id.engineVersion = "0.13.0";
    id.vendorId = 0x10005;
    id.deviceId = 0x0000;
    id.driverVersion = 0x1801003;
    for (std::size_t i = 0; i < id.cacheUuid.size(); ++i) {
        id.cacheUuid[i] = static_cast<std::uint8_t>(0xa0 + i);
    }
    return id;
}

void putU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

// Данные кэша, как их отдаёт vkGetPipelineCacheData: заголовок версии 1 и «тело» драйвера.
std::vector<std::uint8_t> vulkanData(const PipelineCacheIdentity& id, std::size_t body = 100) {
    std::vector<std::uint8_t> data;
    putU32(data, 32);
    putU32(data, 1);
    putU32(data, id.vendorId);
    putU32(data, id.deviceId);
    data.insert(data.end(), id.cacheUuid.begin(), id.cacheUuid.end());
    for (std::size_t i = 0; i < body; ++i) {
        data.push_back(static_cast<std::uint8_t>(i * 7));
    }
    return data;
}

} // namespace

TEST_CASE("Кэш пайплайнов: свой файл читается как был") {
    const PipelineCacheIdentity id = identity();
    const std::vector<std::uint8_t> data = vulkanData(id);
    const std::vector<std::uint8_t> file = packPipelineCache(id, data);
    CHECK(file.size() == kPipelineCacheHeaderSize + data.size());
    std::string reason;
    const auto unpacked = unpackPipelineCache(id, file, &reason);
    CHECK(reason.empty());
    REQUIRE(unpacked.size() == data.size());
    CHECK(std::vector<std::uint8_t>(unpacked.begin(), unpacked.end()) == data);
}

TEST_CASE("Кэш пайплайнов: чужой файл отбрасывается") {
    const PipelineCacheIdentity id = identity();
    const std::vector<std::uint8_t> file = packPipelineCache(id, vulkanData(id));
    std::string reason;

    PipelineCacheIdentity other = id;
    other.engineVersion = "0.14.0";
    CHECK(unpackPipelineCache(other, file, &reason).empty());
    CHECK(reason == "другая версия движка");

    other = id;
    other.deviceId = 7;
    CHECK(unpackPipelineCache(other, file).empty());
    other = id;
    other.driverVersion += 1;
    CHECK(unpackPipelineCache(other, file).empty());
    other = id;
    other.cacheUuid[15] ^= 1u;
    CHECK(unpackPipelineCache(other, file, &reason).empty());
    CHECK(reason == "другое устройство или драйвер");

    // Заголовок движка свой, а данные Vulkan — от другого устройства.
    PipelineCacheIdentity foreign = id;
    foreign.vendorId = 0x8086;
    CHECK(unpackPipelineCache(id, packPipelineCache(id, vulkanData(foreign)), &reason).empty());
    CHECK(reason == "заголовок данных Vulkan не от этого устройства");
}

TEST_CASE("Кэш пайплайнов: испорченный файл отбрасывается") {
    const PipelineCacheIdentity id = identity();
    const std::vector<std::uint8_t> good = packPipelineCache(id, vulkanData(id));
    std::string reason;

    CHECK(unpackPipelineCache(id, {}, &reason).empty());
    CHECK(reason == "не файл кэша пайплайнов");

    std::vector<std::uint8_t> file = good;
    file.resize(file.size() - 10); // оборвана запись
    CHECK(unpackPipelineCache(id, file, &reason).empty());
    CHECK(reason == "размер данных не совпадает");

    file = good;
    file.back() ^= 0x55u; // испорчен байт данных
    CHECK(unpackPipelineCache(id, file, &reason).empty());
    CHECK(reason == "контрольная сумма не совпадает");

    file = good;
    file[0] = 'X';
    CHECK(unpackPipelineCache(id, file).empty());

    // Данные короче заголовка Vulkan.
    CHECK(unpackPipelineCache(id, packPipelineCache(id, std::vector<std::uint8_t>(8, 0)), &reason).empty());
    CHECK(reason == "заголовок данных Vulkan не от этого устройства");
}
