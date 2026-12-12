#include <rccfrg/data/save_file.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/core/pak.hpp>

#include <rccfrg/data/features.hpp>
#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include "json_reader.hpp"

#include <zstd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace rccfrg::data {

using detail::Json;

namespace {

constexpr std::size_t kMagicSize = 8;
// Больше тело сохранения не бывает: защита от огромного выделения памяти по битому размеру.
constexpr std::uint32_t kMaxBodySize = 64u * 1024u * 1024u;
constexpr int kCompressionLevel = 6;

void putU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

// Читатель с проверкой границ: выход за конец — «файл обрезан».
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

    [[nodiscard]] bool has(std::size_t count) const noexcept { return m_bytes.size() - m_pos >= count; }
    [[nodiscard]] std::size_t position() const noexcept { return m_pos; }

    bool u32(std::uint32_t& value) {
        if (!has(4)) {
            return false;
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            value |= static_cast<std::uint32_t>(m_bytes[m_pos + static_cast<std::size_t>(i)]) << (8 * i);
        }
        m_pos += 4;
        return true;
    }

    bool take(std::size_t count, std::span<const std::uint8_t>& out) {
        if (!has(count)) {
            return false;
        }
        out = m_bytes.subspan(m_pos, count);
        m_pos += count;
        return true;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_pos = 0;
};

} // namespace

std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept {
    return core::crc32(bytes);
}

std::vector<std::uint8_t> encodeSaveFile(std::string_view headerJson, std::string_view bodyJson) {
    Json headerDocument;
    Json bodyDocument;
    try {
        headerDocument = Json::parse(headerJson);
        bodyDocument = Json::parse(bodyJson);
    } catch (const Json::exception& error) {
        RCCFRG_LOG_ERROR("save", "Сохранение: неверный JSON: %s", error.what());
        return {};
    }
    return encodeSaveDocuments(headerDocument, bodyDocument);
}

std::vector<std::uint8_t> encodeSaveDocuments(const Json& headerDocument, const Json& bodyDocument) {
    return encodeContainerDocuments(kSaveContainer, headerDocument, bodyDocument);
}

std::vector<std::uint8_t> encodeContainerDocuments(const ContainerKind& kind, const Json& headerDocument,
                                                   const Json& bodyDocument) {
    std::vector<std::uint8_t> header;
    std::vector<std::uint8_t> body;
    try {
        // Глубже предела decodeSaveFile файл не прочтёт: такое сохранение легло бы поверх хорошего слота.
        // Проверка — до to_cbor: он рекурсивный.
        if (detail::deeperThan(headerDocument, kMaxSaveDepth) || detail::deeperThan(bodyDocument, kMaxSaveDepth)) {
            RCCFRG_LOG_ERROR("save", "Сохранение: вложенность больше %zu уровней — такое не загрузить, не записано",
                             kMaxSaveDepth);
            return {};
        }
        header = Json::to_cbor(headerDocument);
        body = Json::to_cbor(bodyDocument);
    } catch (const Json::exception& error) {
        RCCFRG_LOG_ERROR("save", "Сохранение: неверный JSON: %s", error.what());
        return {};
    }
    if (body.size() > kMaxBodySize) {
        RCCFRG_LOG_ERROR("save", "Сохранение слишком большое: %zu байт", body.size());
        return {};
    }
    std::vector<std::uint8_t> compressed(ZSTD_compressBound(body.size()));
    const std::size_t packed =
        ZSTD_compress(compressed.data(), compressed.size(), body.data(), body.size(), kCompressionLevel);
    if (ZSTD_isError(packed) != 0) {
        RCCFRG_LOG_ERROR("save", "Сохранение: zstd: %s", ZSTD_getErrorName(packed));
        return {};
    }
    compressed.resize(packed);

    std::vector<std::uint8_t> out;
    out.reserve(32 + header.size() + compressed.size());
    out.insert(out.end(), kind.magic.begin(), kind.magic.end());
    putU32(out, kSaveContainerVersion);
    putU32(out, static_cast<std::uint32_t>(header.size()));
    out.insert(out.end(), header.begin(), header.end());
    putU32(out, static_cast<std::uint32_t>(body.size()));
    putU32(out, static_cast<std::uint32_t>(compressed.size()));
    out.insert(out.end(), compressed.begin(), compressed.end());
    putU32(out, crc32(out));
    return out;
}

LoadResult<SaveData> decodeSaveFile(std::span<const std::uint8_t> bytes, std::string_view sourceName, bool withBody) {
    return decodeContainer(kSaveContainer, bytes, sourceName, withBody);
}

LoadResult<SaveData> decodeContainer(const ContainerKind& kind, std::span<const std::uint8_t> bytes,
                                     std::string_view sourceName, bool withBody) {
    using Result = LoadResult<SaveData>;
    const auto fail = [&](const std::string& why) { return Result::failure(std::string(sourceName) + ": " + why); };

    if (bytes.size() < kMagicSize + 4 || std::memcmp(bytes.data(), kind.magic.data(), kMagicSize) != 0) {
        return fail("это не " + std::string(kind.what));
    }
    if (bytes.size() < kMagicSize + 4 + 4 + 4 + 4 + 4) {
        return fail("файл обрезан");
    }
    // Контрольная сумма — по всему, кроме последних 4 байт.
    const std::span<const std::uint8_t> content = bytes.first(bytes.size() - 4);
    Reader tail(bytes.last(4));
    std::uint32_t stored = 0;
    (void)tail.u32(stored);
    Reader reader(content);
    std::span<const std::uint8_t> skipped;
    (void)reader.take(kMagicSize, skipped);
    std::uint32_t version = 0;
    (void)reader.u32(version);
    if (version > kSaveContainerVersion) {
        return fail("сохранение сделано более новой версией (" + std::to_string(version) + ")");
    }
    if (crc32(content) != stored) {
        return fail("файл повреждён (не сходится контрольная сумма) или обрезан");
    }

    std::uint32_t headerSize = 0;
    std::span<const std::uint8_t> header;
    std::uint32_t bodySize = 0;
    std::uint32_t packedSize = 0;
    std::span<const std::uint8_t> packed;
    if (!reader.u32(headerSize) || !reader.take(headerSize, header) || !reader.u32(bodySize) ||
        !reader.u32(packedSize) || !reader.take(packedSize, packed) || reader.has(1)) {
        return fail("файл повреждён (неверные размеры частей)");
    }

    SaveData data;
    if (detail::cborDeeperThan(header, kMaxSaveDepth)) {
        return fail("заголовок повреждён");
    }
    try {
        data.header = Json::from_cbor(header).dump();
    } catch (const Json::exception&) {
        return fail("заголовок повреждён");
    }
    if (!withBody) {
        return Result::success(std::move(data));
    }
    if (bodySize > kMaxBodySize) {
        return fail("файл повреждён (тело больше допустимого)");
    }
    std::vector<std::uint8_t> body(bodySize);
    const std::size_t unpacked = ZSTD_decompress(body.data(), body.size(), packed.data(), packed.size());
    if (ZSTD_isError(unpacked) != 0 || unpacked != bodySize) {
        return fail("тело не распаковывается (zstd)");
    }
    if (detail::cborDeeperThan(body, kMaxSaveDepth)) {
        return fail("тело повреждено (CBOR)");
    }
    try {
        data.body = Json::from_cbor(body).dump();
    } catch (const Json::exception&) {
        return fail("тело повреждено (CBOR)");
    }
    return Result::success(std::move(data));
}

std::string rccfrgValidate(const PadPlacement& placement) {
    if ((placement.x < 0.0) != (placement.y < 0.0)) {
        return core::msg("data.padPlacement", "нужны оба поля «x» и «y» или ни одного");
    }
    return {};
}

LoadResult<Settings> parseSettings(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using namespace detail;
    return guard<Settings>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.settings");
        Settings settings;
        readJson(document, settings);
        return settings;
    });
}

std::string serializeSettings(const Settings& settings) {
    Json document = toJson(settings);
    document["format"] = "rccfrg.settings";
    document["version"] = 1;
    return document.dump(2) + "\n";
}

EffectsQuality resolveEffectsQuality(EffectsQuality quality, bool phone) noexcept {
    if (quality == EffectsQuality::Auto) {
        return phone ? EffectsQuality::Medium : EffectsQuality::High;
    }
    return quality;
}

double particleDensity(EffectsQuality quality) noexcept {
    switch (quality) {
    case EffectsQuality::Medium:
        return 0.6;
    case EffectsQuality::Low:
        return 0.3;
    case EffectsQuality::Auto:
    case EffectsQuality::High:
        break;
    }
    return 1.0;
}

void registerTypes() {
    core::types().add<Settings>();
    core::types().add<Features>();
    core::types().add<VirtualGamepadSettings>();
    core::types().add<PadPlacement>();
    core::types().add<ActionBinding>();
    registerParticleTypes();
}

} // namespace rccfrg::data
