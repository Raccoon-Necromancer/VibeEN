#pragma once

// Вход ветки «JSON» цели rccfrg_fuzz_record (fuzz_record.cpp): JSON входа — тело или заголовок записи ввода в
// правильном контейнере (подпись, CRC-32, zstd), вторая часть — движка. Так фаззер доходит до разбора записи
// (decodeRecord), не подбирая CRC. Проверяет тест fuzz_inputs.

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/input_record.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace rccfrg::fuzz {

// Что фаззится: бит 1 первого байта входа (бит 0 — 1, ветка JSON). 0 — тело, 1 — заголовок.
enum class RecordPart : std::uint8_t {
    Body,
    Header,
};

inline RecordPart recordPart(std::uint8_t first) {
    return (first & 2u) == 0 ? RecordPart::Body : RecordPart::Header;
}

inline std::uint8_t recordSeedByte(RecordPart part) {
    return part == RecordPart::Body ? 1 : 3;
}

// Заголовок и тело записи (JSON) — какими их пишет движок для записи из одного старта новой игры.
inline const data::SaveData& engineRecordParts() {
    static const data::SaveData parts = [] {
        gameplay::InputRecord record;
        record.header.engine = "fuzz";
        record.header.platform = "linux";
        record.header.project = "fuzz";
        record.header.window = {1280, 720, 1.0, -1, std::nullopt};
        record.starts.push_back({});
        const std::vector<std::uint8_t> file = gameplay::encodeRecord(record);
        const data::LoadResult<data::SaveData> container =
            data::decodeContainer(data::kRecordContainer, file, "fuzz.rccrec");
        return container ? *container.value : data::SaveData{};
    }();
    return parts;
}

// Файл записи: json — часть part, другая часть — движка; пусто — json не JSON.
inline std::vector<std::uint8_t> recordFile(RecordPart part, std::string_view json) {
    const data::SaveData& engine = engineRecordParts();
    const nlohmann::json document = nlohmann::json::parse(json, nullptr, false);
    if (document.is_discarded()) {
        return {};
    }
    const nlohmann::json other =
        nlohmann::json::parse(part == RecordPart::Body ? engine.header : engine.body, nullptr, false);
    return part == RecordPart::Body ? data::encodeContainerDocuments(data::kRecordContainer, other, document)
                                    : data::encodeContainerDocuments(data::kRecordContainer, document, other);
}

} // namespace rccfrg::fuzz
