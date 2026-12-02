// Фаззинг чтения сохранений (решение 2 плана M7). Чётный первый байт — остальное как файл
// сохранения целиком (подпись, CRC-32, zstd); нечётный — остальное как JSON, который заворачивается в
// правильный контейнер (fuzz_save_input.hpp): бит 1 первого байта — 0, JSON — тело снимка (заголовок
// слота — движка), 1 — заголовок слота (тело — движка). Так фаззер доходит до разбора снимка игры и
// заголовка слота, не подбирая CRC.
// Семена ветки снимка: rccfrg_fuzz_save --make-seed=СЕМЯ СОХРАНЕНИЕ.rccsave — байт 1 и тело снимка из
// сохранения, --make-header-seed=СЕМЯ СОХРАНЕНИЕ.rccsave — байт 3 и заголовок слота (случайные правки
// целого файла почти всегда ломают CRC или zstd).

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

bool makeSeed(const std::string& seedPath, const char* savePath, fuzz::SnapshotPart part) {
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
    const std::string& json = part == fuzz::SnapshotPart::Body ? save.value->body : save.value->header;
    const bool ok =
        std::fputc(fuzz::seedByte(part), file) != EOF && std::fwrite(json.data(), 1, json.size(), file) == json.size();
    return std::fclose(file) == 0 && ok;
}

} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    struct Option {
        std::string_view prefix;
        fuzz::SnapshotPart part;
    };
    constexpr Option kOptions[] = {{"--make-seed=", fuzz::SnapshotPart::Body},
                                   {"--make-header-seed=", fuzz::SnapshotPart::Header}};
    for (int i = 1; i < *argc; ++i) {
        const std::string_view arg = (*argv)[i];
        for (const Option& option : kOptions) {
            if (arg.starts_with(option.prefix)) {
                const bool ok = i + 1 < *argc &&
                                makeSeed(std::string(arg.substr(option.prefix.size())), (*argv)[i + 1], option.part);
                std::exit(ok ? 0 : 1);
            }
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
    const fuzz::SnapshotPart part = fuzz::snapshotPart(data[0]);
    const std::string_view json(reinterpret_cast<const char*>(rest.data()), rest.size());
    const std::vector<std::uint8_t> file = fuzz::snapshotFile(part, json);
    if (file.empty()) {
        return 0;
    }
    if (part == fuzz::SnapshotPart::Header) {
        (void)gameplay::decodeSaveHeader(file, "fuzz.rccsave");
    }
    (void)gameplay::decodeSave(file, "fuzz.rccsave");
    return 0;
}
