// Фаззинг чтения сохранений (решение 2 плана M7). Чётный первый байт — остальное как файл
// сохранения целиком (подпись, CRC-32, zstd); нечётный — остальное как JSON тела снимка, который
// заворачивается в правильный контейнер с заголовком движка (fuzz_save_input.hpp): так фаззер доходит
// до разбора снимка игры, не подбирая CRC.
// Семя ветки снимка: rccfrg_fuzz_save --make-seed=СЕМЯ СОХРАНЕНИЕ.rccsave — байт 1 и тело снимка из
// сохранения (случайные правки целого файла почти всегда ломают CRC или zstd).

#include "fuzz_save_input.hpp"

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg;

namespace {

std::vector<std::uint8_t> readAll(const char* path) {
    std::vector<std::uint8_t> bytes;
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        return bytes;
    }
    std::uint8_t buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        bytes.insert(bytes.end(), buffer, buffer + read);
    }
    std::fclose(file);
    return bytes;
}

bool makeSeed(const std::string& seedPath, const char* savePath) {
    const data::LoadResult<data::SaveData> save = data::decodeSaveFile(readAll(savePath), savePath);
    if (!save) {
        std::fprintf(stderr, "%s\n", save.error.c_str());
        return false;
    }
    std::FILE* file = std::fopen(seedPath.c_str(), "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "%s: не удалось открыть для записи\n", seedPath.c_str());
        return false;
    }
    const std::string& body = save.value->body;
    const bool ok = std::fputc(1, file) != EOF && std::fwrite(body.data(), 1, body.size(), file) == body.size();
    return std::fclose(file) == 0 && ok;
}

} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    constexpr std::string_view kMakeSeed = "--make-seed=";
    for (int i = 1; i < *argc; ++i) {
        const std::string_view arg = (*argv)[i];
        if (arg.starts_with(kMakeSeed)) {
            const bool ok = i + 1 < *argc && makeSeed(std::string(arg.substr(kMakeSeed.size())), (*argv)[i + 1]);
            std::exit(ok ? 0 : 1);
        }
    }
    return 0;
}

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
    const std::vector<std::uint8_t> file = fuzz::snapshotFile(body);
    if (!file.empty()) {
        (void)gameplay::decodeSave(file, "fuzz.rccsave");
    }
    return 0;
}
