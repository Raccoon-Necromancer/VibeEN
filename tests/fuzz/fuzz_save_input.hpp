#pragma once

// Вход ветки снимка цели rccfrg_fuzz_save (fuzz_save.cpp): тело снимка (JSON) в правильном контейнере
// сохранения — так фаззер доходит до разбора снимка, не подбирая CRC. Проверяет тест fuzz_inputs.

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::fuzz {

// Заголовок слота (JSON) — каким его пишет движок, а не строкой здесь: заголовок с чужими полями
// ("map", "title" вместо "mapName", "playFrames"…) не разбирался, и decodeSave до тела снимка не доходил.
inline const std::string& snapshotHeader() {
    static const std::string header = [] {
        const gameplay::GameSnapshot snapshot;
        const std::vector<std::uint8_t> file =
            gameplay::encodeSave(gameplay::makeSaveHeader(snapshot, "fuzz", 0), snapshot);
        const data::LoadResult<data::SaveData> container = data::decodeSaveFile(file, "fuzz.rccsave", false);
        return container ? container.value->header : std::string();
    }();
    return header;
}

// Файл сохранения с заголовком движка и телом body; пусто — body не JSON.
inline std::vector<std::uint8_t> snapshotFile(std::string_view body) {
    return data::encodeSaveFile(snapshotHeader(), body);
}

} // namespace rccfrg::fuzz
