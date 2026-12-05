// Фаззинг чтения архива .rccpak (решение 2 плана M7): байты — во временный файл, затем открыть архив
// и прочитать каждый файл из оглавления (распаковка zstd, проверка CRC-32).
// Семя для корпуса: rccfrg_fuzz_pak --make-seed=путь.rccpak — маленький архив из двух файлов
// (как есть и zstd); архив собранного демо (5 МБ) для фаззера слишком велик.

#include <rccfrg/core/pak.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

using namespace rccfrg;

namespace {

bool makeSeed(const std::string& path) {
    const std::string text = R"({"format": "rccfrg.names", "version": 1, "switches": {"1": "door"}})";
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());
    const std::vector<std::uint8_t> zeros(4096, 0);
    core::PakWriter writer;
    const bool ok = writer.open(path) && writer.add("data/names.json", bytes, core::PakCompression::Store) &&
                    writer.add("assets/zeros.bin", zeros, core::PakCompression::Zstd) && writer.finish();
    if (!ok) {
        std::fprintf(stderr, "%s\n", writer.error().c_str());
    }
    return ok;
}

} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    constexpr std::string_view kMakeSeed = "--make-seed=";
    for (int i = 1; i < *argc; ++i) {
        const std::string_view arg = (*argv)[i];
        if (arg.starts_with(kMakeSeed)) {
            std::exit(makeSeed(std::string(arg.substr(kMakeSeed.size()))) ? 0 : 1);
        }
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const std::string path = "/tmp/rccfrg-fuzz-pak-" + std::to_string(getpid()) + ".rccpak";
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return 0;
    }
    if (size > 0) {
        std::fwrite(data, 1, size, file);
    }
    std::fclose(file);
    std::string error;
    const std::unique_ptr<core::PakArchive> archive = core::PakArchive::open(path, error);
    if (archive) {
        for (const core::PakEntry& entry : archive->entries()) {
            (void)archive->read(entry, error);
            (void)archive->find(entry.path);
        }
    }
    return 0;
}
