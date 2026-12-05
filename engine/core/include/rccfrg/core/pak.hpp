#pragma once

// Архив собранной игры .rccpak (решение 5 плана M6, решение 1 плана M6d) и его монтирование в
// файловую систему ядра.
//
// Формат (все числа — little-endian):
//   заголовок, 32 байта: "RCCFRPAK", версия u32 (1), флаги u32 (0; шифрования нет — место на будущее),
//                        смещение оглавления u64, размер оглавления u64;
//   данные файлов подряд;
//   оглавление: число файлов u32, затем на файл — длина пути u16, путь (UTF-8, "/" между папками,
//               от корня проекта), способ u8 (0 — как есть, 1 — zstd), смещение u64, размер в архиве u64,
//               исходный размер u64, CRC-32 исходных байт u32; в конце — CRC-32 оглавления u32.
//
// Монтирование — схемой виртуальной файловой системы (vfs.hpp, шаг M12b): mountArchive("project", "…/game.rccpak")
// — после него readFile и fileExists (file.hpp) читают пути "project://…" из архива.

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_IOStream;

namespace rccfrg::core {

// CRC-32 (IEEE 802.3, как в zip и PNG). previous — CRC начала данных, чтобы считать частями.
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes, std::uint32_t previous = 0) noexcept;

enum class PakMethod : std::uint8_t { Store = 0, Zstd = 1 };

struct PakEntry {
    std::string path;
    PakMethod method = PakMethod::Store;
    std::uint64_t offset = 0;
    std::uint64_t packedSize = 0;
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
};

// Как класть файл: Auto — zstd, если он уменьшает файл хотя бы на 10 % (PNG и OGG и так сжаты —
// их Auto кладёт как есть, не пробуя).
enum class PakCompression : std::uint8_t { Auto, Store, Zstd };

// Файл, подготовленный к записи в архив: CRC и сжатие посчитаны без архива — подготовку файлов можно делать
// задачами параллельно (сборка игры, M12d), а записывать по порядку.
struct PakPreparedFile {
    std::string path;
    std::vector<std::uint8_t> bytes; // исходные (лежат в архиве, если сжатие не помогло)
    std::vector<std::uint8_t> packed; // сжатые — у method == Zstd
    PakMethod method = PakMethod::Store;
    std::uint32_t crc = 0;
    std::string error; // сжатие не удалось
};

// Запись архива: open → add … → finish. Ошибка — false и текст в error().
class PakWriter {
public:
    // CRC и сжатие файла — без архива и без общего состояния (из любого потока).
    [[nodiscard]] static PakPreparedFile prepare(std::string path, std::vector<std::uint8_t> bytes,
                                                 PakCompression mode = PakCompression::Auto);

    PakWriter() = default;
    ~PakWriter();
    PakWriter(const PakWriter&) = delete;
    PakWriter& operator=(const PakWriter&) = delete;

    bool open(const std::string& path);
    // path — путь внутри архива ("data/maps/meadow.json"); повтор пути — ошибка.
    bool add(std::string_view path, std::span<const std::uint8_t> bytes, PakCompression mode = PakCompression::Auto);
    // Записать подготовленный файл (prepare).
    bool add(const PakPreparedFile& file);
    bool finish();

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }
    [[nodiscard]] const std::vector<PakEntry>& entries() const noexcept { return m_entries; }
    // Размер архива после finish().
    [[nodiscard]] std::uint64_t size() const noexcept { return m_offset; }

private:
    // Проверить путь и размер нового файла.
    bool accept(std::string_view path, std::uint64_t size);
    bool write(std::span<const std::uint8_t> bytes);
    bool fail(std::string message);

    SDL_IOStream* m_stream = nullptr;
    std::string m_path;
    std::string m_error;
    std::vector<PakEntry> m_entries;
    std::uint64_t m_offset = 0;
};

// Чтение архива. Файл держится открытым; чтение потокобезопасно.
class PakArchive {
public:
    ~PakArchive();
    PakArchive(const PakArchive&) = delete;
    PakArchive& operator=(const PakArchive&) = delete;

    // nullptr — не архив или он повреждён (причина — в error).
    [[nodiscard]] static std::unique_ptr<PakArchive> open(const std::string& path, std::string& error);

    [[nodiscard]] const std::vector<PakEntry>& entries() const noexcept { return m_entries; }
    // Путь сравнивается точно (с регистром букв).
    [[nodiscard]] const PakEntry* find(std::string_view path) const;
    // Содержимое файла (распакованное, CRC проверен). nullopt — ошибка (текст в error).
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> read(const PakEntry& entry, std::string& error) const;

private:
    PakArchive() = default;

    SDL_IOStream* m_stream = nullptr;
    std::string m_path;
    std::vector<PakEntry> m_entries; // по пути (для поиска делением пополам)
    mutable std::mutex m_mutex;
};

} // namespace rccfrg::core
