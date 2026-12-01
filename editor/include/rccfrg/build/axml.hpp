#pragma once

// Двоичный манифест Android (AndroidManifest.xml внутри APK — формат AXML, его пишет aapt2): сборщик
// меняет в манифесте шаблона ID пакета, название, versionCode и versionName (решение 5 плана M6d).
//
// Строки манифеста лежат в общем пуле, атрибуты ссылаются на них номерами. Новые строки дописываются
// в конец пула (номера прежних не меняются), атрибут переводится на новую строку. Название — строкой
// и у <application>, и у <activity>: ссылка на ресурс (@string/app_name) заменяется строкой.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::build {

struct ManifestPatch {
    std::string package;     // пусто — не менять
    std::string label;       // пусто — не менять
    std::string versionName; // пусто — не менять
    int versionCode = 0;     // 0 — не менять
};

// Что сейчас в манифесте (для проверок и тестов).
struct ManifestInfo {
    std::string package;
    std::string versionName;
    int versionCode = 0;
    std::vector<std::string> labels; // android:label у элементов по порядку; ссылка на ресурс — "@0x7f…"
};

[[nodiscard]] std::optional<ManifestInfo> readManifest(std::span<const std::uint8_t> axml, std::string& error);
[[nodiscard]] std::optional<std::vector<std::uint8_t>> patchManifest(std::span<const std::uint8_t> axml,
                                                                     const ManifestPatch& patch, std::string& error);

} // namespace rccfrg::build
