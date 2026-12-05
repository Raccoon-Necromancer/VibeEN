#include <rccfrg/data/save_file.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pak.hpp>

#include "json_reader.hpp"

#include <zstd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace rccfrg::data {

using detail::Json;

namespace {

constexpr std::array<char, 8> kMagic = {'R', 'C', 'C', 'F', 'S', 'A', 'V', 'E'};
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
    out.insert(out.end(), kMagic.begin(), kMagic.end());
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
    using Result = LoadResult<SaveData>;
    const auto fail = [&](const std::string& why) { return Result::failure(std::string(sourceName) + ": " + why); };

    if (bytes.size() < kMagic.size() + 4 || std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
        return fail("это не файл сохранения");
    }
    if (bytes.size() < kMagic.size() + 4 + 4 + 4 + 4 + 4) {
        return fail("файл обрезан");
    }
    // Контрольная сумма — по всему, кроме последних 4 байт.
    const std::span<const std::uint8_t> content = bytes.first(bytes.size() - 4);
    Reader tail(bytes.last(4));
    std::uint32_t stored = 0;
    (void)tail.u32(stored);
    Reader reader(content);
    std::span<const std::uint8_t> skipped;
    (void)reader.take(kMagic.size(), skipped);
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

namespace {

// Число в пределах [low, high] (с допуском на округление при записи).
double numberInRange(const Json& value, const std::string& path, double low, double high, const char* expected) {
    const double number = detail::asNumber(value, path);
    if (number < low - 1e-9 || number > high + 1e-9) {
        detail::fail(path, expected);
    }
    return std::clamp(number, low, high);
}

VirtualGamepadSettings parseVirtualGamepad(const Json& object) {
    using namespace detail;
    const std::string path = "virtualGamepad";
    requireObject(object, path);
    VirtualGamepadSettings pad;
    if (const Json* size = optionalField(object, "size")) {
        pad.size = numberInRange(*size, child(path, "size"), 0.8, 1.4, "ожидалось число от 0.8 до 1.4");
    }
    if (const Json* transparency = optionalField(object, "transparency")) {
        pad.transparency = asIntInRange(*transparency, child(path, "transparency"), 10, 90);
    }
    const Json* elements = optionalField(object, "elements");
    if (elements == nullptr) {
        return pad;
    }
    const std::string elementsPath = child(path, "elements");
    requireObject(*elements, elementsPath);
    for (std::size_t i = 0; i < kPadElementCount; ++i) {
        const Json* element = optionalField(*elements, kPadElementKeys[i]);
        if (element == nullptr) {
            continue;
        }
        const std::string elementPath = child(elementsPath, kPadElementKeys[i]);
        requireObject(*element, elementPath);
        PadPlacement& placement = pad.elements[i];
        const Json* x = optionalField(*element, "x");
        const Json* y = optionalField(*element, "y");
        if ((x == nullptr) != (y == nullptr)) {
            fail(elementPath, "нужны оба поля «x» и «y» или ни одного");
        }
        if (x != nullptr) {
            placement.x = numberInRange(*x, child(elementPath, "x"), 0.0, 1.0, "ожидалось число от 0 до 1");
            placement.y = numberInRange(*y, child(elementPath, "y"), 0.0, 1.0, "ожидалось число от 0 до 1");
        }
        if (const Json* scale = optionalField(*element, "scale")) {
            placement.scale =
                numberInRange(*scale, child(elementPath, "scale"), 0.6, 1.6, "ожидалось число от 0.6 до 1.6");
        }
    }
    return pad;
}

Json serializeVirtualGamepad(const VirtualGamepadSettings& pad) {
    // Деление на целое, а не умножение на долю: 0.9 записывается как 0.9, а не 0.9000000000000001.
    const auto round = [](double value, double perUnit) { return std::round(value * perUnit) / perUnit; };
    Json elements = Json::object();
    for (std::size_t i = 0; i < kPadElementCount; ++i) {
        const PadPlacement& placement = pad.elements[i];
        if (placement == PadPlacement{}) {
            continue;
        }
        Json element = Json::object();
        if (placement.placed()) {
            element["x"] = round(placement.x, 10000.0);
            element["y"] = round(placement.y, 10000.0);
        }
        element["scale"] = round(placement.scale, 100.0);
        elements[std::string(kPadElementKeys[i])] = std::move(element);
    }
    return {{"size", round(pad.size, 100.0)}, {"transparency", pad.transparency}, {"elements", std::move(elements)}};
}

} // namespace

LoadResult<Settings> parseSettings(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using namespace detail;
    return guard<Settings>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.settings");
        Settings settings;
        if (const Json* volume = optionalField(document, "volume")) {
            requireObject(*volume, "volume");
            const auto percent = [&](std::string_view key, int fallback) {
                const Json* value = optionalField(*volume, key);
                return value != nullptr ? asIntInRange(*value, child("volume", key), 0, 100) : fallback;
            };
            settings.masterVolume = percent("master", 100);
            settings.musicVolume = percent("music", 100);
            settings.soundVolume = percent("sound", 100);
        }
        settings.alwaysDash = boolField(document, "alwaysDash", {}, false);
        settings.showDebug = boolField(document, "showDebug", {}, false);
        if (const Json* speed = optionalField(document, "battleSpeed")) {
            settings.battleSpeed = asIntInRange(*speed, "battleSpeed", 1, 3);
        }
        settings.autoBattle = boolField(document, "autoBattle", {}, false);
        if (const Json* scale = optionalField(document, "uiScale")) {
            if (scale->is_string() && scale->get<std::string>() == "auto") {
                settings.uiScale = 0.0;
            } else {
                const double value = asNumber(*scale, "uiScale");
                if (value < 1.0 - 1e-9 || value > 1.5 + 1e-9) {
                    fail("uiScale", "ожидалось \"auto\" или число от 1.0 до 1.5");
                }
                settings.uiScale = value;
            }
        }
        if (const Json* pad = optionalField(document, "virtualGamepad")) {
            settings.virtualGamepad = parseVirtualGamepad(*pad);
        }
        return settings;
    });
}

std::string serializeSettings(const Settings& settings) {
    Json document = {
        {"format", "rccfrg.settings"},
        {"version", 1},
        {"volume",
         {{"master", settings.masterVolume}, {"music", settings.musicVolume}, {"sound", settings.soundVolume}}},
        {"alwaysDash", settings.alwaysDash},
        {"showDebug", settings.showDebug},
        {"battleSpeed", settings.battleSpeed},
        {"autoBattle", settings.autoBattle},
        {"virtualGamepad", serializeVirtualGamepad(settings.virtualGamepad)}};
    if (settings.uiScale > 0.0) {
        document["uiScale"] = std::round(settings.uiScale * 100.0) / 100.0;
    } else {
        document["uiScale"] = "auto";
    }
    return document.dump(2) + "\n";
}

} // namespace rccfrg::data
