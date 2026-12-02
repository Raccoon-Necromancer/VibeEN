#pragma once

// Вход ветки снимка цели rccfrg_fuzz_save (fuzz_save.cpp): JSON входа — тело снимка или заголовок слота
// в правильном контейнере сохранения, вторая часть — движка. Так фаззер доходит до разбора снимка
// (decodeSave) и заголовка слота (его читают и decodeSave, и список слотов — decodeSaveHeader), не подбирая
// CRC. Проверяет тест fuzz_inputs.

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace rccfrg::fuzz {

// Что из файла сохранения фаззится: бит 1 первого байта входа (бит 0 — 1, ветка снимка). Бит 1 — 0 у тела,
// так что семена из байта 1 и тела снимка остаются телом.
enum class SnapshotPart : std::uint8_t {
    Body,
    Header,
};

inline SnapshotPart snapshotPart(std::uint8_t first) {
    return (first & 2u) == 0 ? SnapshotPart::Body : SnapshotPart::Header;
}

// Первый байт семени ветки снимка для этой части.
inline std::uint8_t seedByte(SnapshotPart part) {
    return part == SnapshotPart::Body ? 1 : 3;
}

// Заголовок слота и тело снимка (JSON) — какими их пишет движок для пустого снимка, а не строками здесь:
// заголовок с чужими полями ("map", "title" вместо "mapName", "playFrames"…) не разбирался, и decodeSave до
// тела снимка не доходил.
inline const data::SaveData& engineParts() {
    static const data::SaveData parts = [] {
        const gameplay::GameSnapshot snapshot;
        const std::vector<std::uint8_t> file =
            gameplay::encodeSave(gameplay::makeSaveHeader(snapshot, "fuzz", 0), snapshot);
        const data::LoadResult<data::SaveData> container = data::decodeSaveFile(file, "fuzz.rccsave");
        return container ? *container.value : data::SaveData{};
    }();
    return parts;
}

// Файл сохранения: json — часть part, другая часть — движка; пусто — json не JSON.
inline std::vector<std::uint8_t> snapshotFile(SnapshotPart part, std::string_view json) {
    const data::SaveData& engine = engineParts();
    return part == SnapshotPart::Body ? data::encodeSaveFile(engine.header, json)
                                      : data::encodeSaveFile(json, engine.body);
}

} // namespace rccfrg::fuzz
