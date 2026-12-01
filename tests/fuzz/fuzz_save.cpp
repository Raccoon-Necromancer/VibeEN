// Фаззинг чтения сохранений (решение 2 плана M7). Чётный первый байт — остальное как файл
// сохранения целиком (подпись, CRC-32, zstd); нечётный — остальное как JSON тела снимка, который
// заворачивается в правильный контейнер: так фаззер доходит до разбора снимка игры, не подбирая CRC.

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

using namespace rccfrg;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::span<const std::uint8_t> rest(data + 1, size - 1);
    if (data[0] % 2 == 0) {
        (void)gameplay::decodeSaveHeader(rest, "fuzz.rccsave");
        (void)gameplay::decodeSave(rest, "fuzz.rccsave");
        return 0;
    }
    const std::string_view body(reinterpret_cast<const char*>(rest.data()), rest.size());
    const std::vector<std::uint8_t> file =
        data::encodeSaveFile(R"({"format":"rccfrg.save-header","version":2,"map":"meadow","title":"fuzz"})", body);
    if (!file.empty()) {
        (void)gameplay::decodeSave(file, "fuzz.rccsave");
    }
    return 0;
}
