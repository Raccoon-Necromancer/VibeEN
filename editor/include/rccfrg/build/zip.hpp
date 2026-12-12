#pragma once

// ZIP для APK (решение 5 плана M6d): чтение шаблона и запись нового APK. Файлы шаблона копируются
// как есть (сжатые — без пересжатия), новые кладутся без сжатия; несжатые выравниваются, как требует
// Android: библиотеки .so — по 16 КБ (страница памяти), прочие — по 4 байта (как zipalign -p).
// ZIP64 не поддерживается (APK меньше 4 ГБ).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::build {

struct ZipEntry {
    std::string name;
    std::uint16_t method = 0; // 0 — без сжатия, 8 — deflate
    std::uint32_t crc = 0;
    std::uint64_t compressedSize = 0;
    std::uint64_t size = 0;
    std::uint16_t time = 0;
    std::uint16_t date = 0;
    std::uint16_t versionMadeBy = 20;
    std::uint32_t externalAttributes = 0;
    std::vector<std::uint8_t> data; // как лежит в архиве (сжатое — сжатым)
};

// Прочитать ZIP целиком. nullopt — не ZIP или повреждён (причина — в error).
[[nodiscard]] std::optional<std::vector<ZipEntry>> readZip(std::span<const std::uint8_t> bytes, std::string& error);

// Новый файл без сжатия.
[[nodiscard]] ZipEntry storedEntry(std::string name, std::vector<std::uint8_t> data);

// Выравнивание данных несжатого файла: .so — 16384, прочие — 4.
[[nodiscard]] std::uint32_t zipAlignment(std::string_view name) noexcept;

// Записать ZIP: локальные заголовки без дескрипторов данных, несжатые — выровнены (поле extra 0xD935,
// как у zipalign), затем центральный каталог. Пусто — не помещается в ZIP без zip64 (записей больше
// 65535, файл или весь архив от 4 ГБ): раньше размеры молча обрезались до 32 бит, и APK был битым.
[[nodiscard]] std::vector<std::uint8_t> writeZip(const std::vector<ZipEntry>& entries);

// Выровнены ли данные всех несжатых файлов (проверка, как zipalign -c -p).
[[nodiscard]] bool zipAligned(std::span<const std::uint8_t> bytes, std::string& error);

} // namespace rccfrg::build
