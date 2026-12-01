#pragma once

// Ресурсы программы Windows (PE): значок и сведения о версии в копии плеера — решение 4 (б) плана M6d,
// любая платформа из любого редактора. Средства Windows (UpdateResource) есть только на Windows,
// поэтому ресурсы правит свой код: дерево ресурсов разбирается, значок (RT_GROUP_ICON и его RT_ICON) и
// RT_VERSION заменяются, остальные ресурсы (манифест и др.) переносятся как есть, и всё пишется новым
// разделом .rsrc в конце файла; прежний раздел остаётся (под именем .rsrcold) и больше не используется.
// Подпись Authenticode (если была) снимается: после правки она всё равно недействительна.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::build {

struct VersionInfo {
    std::string version;     // "1.2.3" — FileVersion и ProductVersion (четвёртое число — 0)
    std::string title;       // FileDescription и ProductName
    std::string author;      // CompanyName и LegalCopyright («© автор»); пусто — без них
    std::string fileName;    // OriginalFilename ("meadow-demo.exe")
    std::string internalName;
};

struct ExeResourcesPatch {
    std::vector<std::uint8_t> ico; // файл .ico (makeIco); пусто — значок не менять
    std::optional<VersionInfo> version;
};

// Новые байты программы. nullopt — не PE или устроен не так, как ожидалось (причина — в error).
[[nodiscard]] std::optional<std::vector<std::uint8_t>> patchExeResources(std::span<const std::uint8_t> exe,
                                                                         const ExeResourcesPatch& patch,
                                                                         std::string& error);

// Что в ресурсах программы (для проверок и тестов).
struct ExeResourcesInfo {
    int iconGroups = 0;
    std::vector<int> iconSizes; // ширины картинок первой группы (256 — 256)
    std::string fileDescription;
    std::string fileVersion;
    std::string companyName;
    bool manifest = false;      // RT_MANIFEST есть
};

[[nodiscard]] std::optional<ExeResourcesInfo> readExeResources(std::span<const std::uint8_t> exe, std::string& error);

} // namespace rccfrg::build
