// Фаззинг чтения архива .rccpak (решение 2 плана M7): байты — во временный файл, затем открыть архив
// и прочитать каждый файл из оглавления (распаковка zstd, проверка CRC-32).

#include <rccfrg/core/pak.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unistd.h>

using namespace rccfrg;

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
