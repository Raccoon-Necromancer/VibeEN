// Фаззинг чтения записи ввода .rccrec (M16c, план M16: «разборщик .rccrec — под фаззером»). Чётный первый байт —
// остальное как файл записи целиком (подпись, CRC-32, zstd); нечётный — остальное как JSON, который заворачивается в
// правильный контейнер (fuzz_record_input.hpp): бит 1 первого байта — 0, JSON — тело записи (заголовок — движка), 1 —
// заголовок (тело — движка). Так фаззер доходит до разбора записи, не подбирая CRC.
// Семена: rccfrg_fuzz_record --make-seed=СЕМЯ ЗАПИСЬ.rccrec — байт 1 и тело записи, --make-header-seed=СЕМЯ
// ЗАПИСЬ.rccrec — байт 3 и заголовок.

#include "fuzz_record_input.hpp"

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/input_record.hpp>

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

bool makeSeed(const std::string& seedPath, const char* recordPath, fuzz::RecordPart part) {
    const data::LoadResult<data::SaveData> record =
        data::decodeContainer(data::kRecordContainer, readAll(recordPath), recordPath);
    if (!record) {
        std::fprintf(stderr, "%s\n", record.error.c_str());
        return false;
    }
    std::FILE* file = std::fopen(seedPath.c_str(), "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "%s: не удалось открыть для записи\n", seedPath.c_str());
        return false;
    }
    const std::string& json = part == fuzz::RecordPart::Body ? record.value->body : record.value->header;
    const bool ok = std::fputc(fuzz::recordSeedByte(part), file) != EOF &&
                    std::fwrite(json.data(), 1, json.size(), file) == json.size();
    return std::fclose(file) == 0 && ok;
}

} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    struct Option {
        std::string_view prefix;
        fuzz::RecordPart part;
    };
    constexpr Option kOptions[] = {{"--make-seed=", fuzz::RecordPart::Body},
                                   {"--make-header-seed=", fuzz::RecordPart::Header}};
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
        (void)gameplay::decodeRecordHeader(rest, "fuzz.rccrec");
        (void)gameplay::decodeRecord(rest, "fuzz.rccrec");
        return 0;
    }
    const fuzz::RecordPart part = fuzz::recordPart(data[0]);
    const std::string_view json(reinterpret_cast<const char*>(rest.data()), rest.size());
    const std::vector<std::uint8_t> file = fuzz::recordFile(part, json);
    if (file.empty()) {
        return 0;
    }
    if (part == fuzz::RecordPart::Header) {
        (void)gameplay::decodeRecordHeader(file, "fuzz.rccrec");
    }
    const data::LoadResult<gameplay::InputRecord> record = gameplay::decodeRecord(file, "fuzz.rccrec");
    if (record) {
        // Прочитанное пишется и читается снова так же (запись от воспроизведения не меняется).
        const std::vector<std::uint8_t> again = gameplay::encodeRecord(*record.value);
        const data::LoadResult<gameplay::InputRecord> back = gameplay::decodeRecord(again, "fuzz.rccrec");
        if (!back || !(*back.value == *record.value)) {
            std::abort();
        }
    }
    return 0;
}
