#include <rccfrg/core/pak.hpp>

#include <rccfrg/core/log.hpp>

#include <SDL3/SDL.h>
#include <zstd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace rccfrg::core {

namespace {

constexpr std::array<char, 8> kMagic = {'R', 'C', 'C', 'F', 'R', 'P', 'A', 'K'};
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kHeaderSize = 32;
constexpr int kCompressionLevel = 19;
// Больше файла в архиве не бывает: защита от огромного выделения памяти по битому оглавлению.
constexpr std::uint64_t kMaxFileSize = 1ull << 31;
constexpr std::uint64_t kMaxTocSize = 64ull << 20;

std::array<std::uint32_t, 256> makeCrcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    return table;
}

void putU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void putU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

void putU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

// Читатель оглавления с проверкой границ.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

    template <typename T> bool get(T& value) {
        if (m_bytes.size() - m_pos < sizeof(T)) {
            return false;
        }
        std::uint64_t result = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            result |= static_cast<std::uint64_t>(m_bytes[m_pos + i]) << (8 * i);
        }
        value = static_cast<T>(result);
        m_pos += sizeof(T);
        return true;
    }

    bool text(std::size_t count, std::string& out) {
        if (m_bytes.size() - m_pos < count) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_bytes.data() + m_pos), count);
        m_pos += count;
        return true;
    }

    [[nodiscard]] std::size_t position() const noexcept { return m_pos; }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_pos = 0;
};

bool alreadyCompressed(std::string_view path) {
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    std::string ext(path.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(SDL_tolower(c)); });
    return ext == "png" || ext == "ogg" || ext == "mp3" || ext == "flac" || ext == "jpg" || ext == "jpeg" ||
           ext == "zip" || ext == "rccpak";
}

bool readAt(SDL_IOStream* stream, std::uint64_t offset, void* out, std::size_t size) {
    if (SDL_SeekIO(stream, static_cast<Sint64>(offset), SDL_IO_SEEK_SET) < 0) {
        return false;
    }
    return SDL_ReadIO(stream, out, size) == size;
}

} // namespace

std::uint32_t crc32(std::span<const std::uint8_t> bytes, std::uint32_t previous) noexcept {
    static const std::array<std::uint32_t, 256> table = makeCrcTable();
    std::uint32_t crc = previous ^ 0xFFFFFFFFu;
    for (const std::uint8_t byte : bytes) {
        crc = table[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

// --- запись ---------------------------------------------------------------------------------------

PakWriter::~PakWriter() {
    if (m_stream != nullptr) {
        SDL_CloseIO(m_stream);
        SDL_RemovePath(m_path.c_str());
    }
}

bool PakWriter::fail(std::string message) {
    m_error = m_path + ": " + std::move(message);
    return false;
}

bool PakWriter::write(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) {
        return true;
    }
    if (SDL_WriteIO(m_stream, bytes.data(), bytes.size()) != bytes.size()) {
        return fail(std::string("не удалось записать: ") + SDL_GetError());
    }
    m_offset += bytes.size();
    return true;
}

bool PakWriter::open(const std::string& path) {
    m_path = path;
    m_entries.clear();
    m_offset = 0;
    m_stream = SDL_IOFromFile(path.c_str(), "wb");
    if (m_stream == nullptr) {
        return fail(std::string("не удалось создать файл: ") + SDL_GetError());
    }
    const std::vector<std::uint8_t> placeholder(kHeaderSize, 0);
    return write(placeholder);
}

namespace {

// Сжать bytes (zstd), если это нужно и помогает: true — packed и есть данные файла в архиве.
bool compress(std::string_view path, std::span<const std::uint8_t> bytes, PakCompression mode,
              std::vector<std::uint8_t>& packed, std::string& error) {
    const bool tryZstd = mode == PakCompression::Zstd || (mode == PakCompression::Auto && !alreadyCompressed(path));
    if (!tryZstd || bytes.empty()) {
        return false;
    }
    packed.resize(ZSTD_compressBound(bytes.size()));
    const std::size_t result =
        ZSTD_compress(packed.data(), packed.size(), bytes.data(), bytes.size(), kCompressionLevel);
    if (ZSTD_isError(result) != 0) {
        error = std::string("zstd: ") + ZSTD_getErrorName(result);
        packed.clear();
        return false;
    }
    packed.resize(result);
    // Auto: сжатие должно дать хотя бы 10 %.
    if (mode == PakCompression::Zstd || packed.size() * 10 <= bytes.size() * 9) {
        return true;
    }
    packed.clear();
    packed.shrink_to_fit();
    return false;
}

} // namespace

PakPreparedFile PakWriter::prepare(std::string path, std::vector<std::uint8_t> bytes, PakCompression mode) {
    PakPreparedFile file;
    file.crc = crc32(bytes);
    if (compress(path, bytes, mode, file.packed, file.error)) {
        file.method = PakMethod::Zstd;
    }
    file.path = std::move(path);
    file.bytes = std::move(bytes);
    return file;
}

bool PakWriter::accept(std::string_view path, std::uint64_t size) {
    if (m_stream == nullptr) {
        return fail("архив не открыт");
    }
    if (path.empty() || path.size() > std::numeric_limits<std::uint16_t>::max()) {
        return fail("неверный путь файла");
    }
    if (std::any_of(m_entries.begin(), m_entries.end(), [&](const PakEntry& e) { return e.path == path; })) {
        return fail("файл \"" + std::string(path) + "\" уже есть в архиве");
    }
    if (size > kMaxFileSize) {
        return fail("файл \"" + std::string(path) + "\" больше 2 ГБ");
    }
    return true;
}

bool PakWriter::add(std::string_view path, std::span<const std::uint8_t> bytes, PakCompression mode) {
    if (!accept(path, bytes.size())) {
        return false;
    }
    PakEntry entry;
    entry.path = std::string(path);
    entry.offset = m_offset;
    entry.size = bytes.size();
    entry.crc = crc32(bytes);
    std::vector<std::uint8_t> packed;
    std::string error;
    if (compress(path, bytes, mode, packed, error)) {
        entry.method = PakMethod::Zstd;
    } else if (!error.empty()) {
        return fail(error);
    }
    const std::span<const std::uint8_t> data =
        entry.method == PakMethod::Zstd ? std::span<const std::uint8_t>(packed) : bytes;
    entry.packedSize = data.size();
    if (!write(data)) {
        return false;
    }
    m_entries.push_back(std::move(entry));
    return true;
}

bool PakWriter::add(const PakPreparedFile& file) {
    if (!file.error.empty()) {
        return fail(file.error);
    }
    if (!accept(file.path, file.bytes.size())) {
        return false;
    }
    PakEntry entry;
    entry.path = file.path;
    entry.offset = m_offset;
    entry.size = file.bytes.size();
    entry.crc = file.crc;
    entry.method = file.method;
    const std::span<const std::uint8_t> data =
        file.method == PakMethod::Zstd ? std::span<const std::uint8_t>(file.packed) : file.bytes;
    entry.packedSize = data.size();
    if (!write(data)) {
        return false;
    }
    m_entries.push_back(std::move(entry));
    return true;
}

bool PakWriter::finish() {
    if (m_stream == nullptr) {
        return fail("архив не открыт");
    }
    std::vector<std::uint8_t> toc;
    putU32(toc, static_cast<std::uint32_t>(m_entries.size()));
    for (const PakEntry& entry : m_entries) {
        putU16(toc, static_cast<std::uint16_t>(entry.path.size()));
        toc.insert(toc.end(), entry.path.begin(), entry.path.end());
        toc.push_back(static_cast<std::uint8_t>(entry.method));
        putU64(toc, entry.offset);
        putU64(toc, entry.packedSize);
        putU64(toc, entry.size);
        putU32(toc, entry.crc);
    }
    putU32(toc, crc32(toc));
    const std::uint64_t tocOffset = m_offset;
    if (!write(toc)) {
        return false;
    }
    std::vector<std::uint8_t> header(kMagic.begin(), kMagic.end());
    putU32(header, kVersion);
    putU32(header, 0); // флаги
    putU64(header, tocOffset);
    putU64(header, toc.size());
    if (SDL_SeekIO(m_stream, 0, SDL_IO_SEEK_SET) < 0 ||
        SDL_WriteIO(m_stream, header.data(), header.size()) != header.size()) {
        return fail(std::string("не удалось записать заголовок: ") + SDL_GetError());
    }
    const bool closed = SDL_CloseIO(m_stream);
    m_stream = nullptr;
    if (!closed) {
        return fail(std::string("не удалось закрыть файл: ") + SDL_GetError());
    }
    return true;
}

// --- чтение ---------------------------------------------------------------------------------------

PakArchive::~PakArchive() {
    if (m_stream != nullptr) {
        SDL_CloseIO(m_stream);
    }
}

std::unique_ptr<PakArchive> PakArchive::open(const std::string& path, std::string& error) {
    std::unique_ptr<PakArchive> archive(new PakArchive());
    archive->m_path = path;
    archive->m_stream = SDL_IOFromFile(path.c_str(), "rb");
    if (archive->m_stream == nullptr) {
        error = path + ": не удалось открыть: " + SDL_GetError();
        return nullptr;
    }
    std::array<std::uint8_t, kHeaderSize> header{};
    if (!readAt(archive->m_stream, 0, header.data(), header.size()) ||
        std::memcmp(header.data(), kMagic.data(), kMagic.size()) != 0) {
        error = path + ": это не архив игры .rccpak";
        return nullptr;
    }
    Reader head(header);
    std::uint64_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t flags = 0;
    std::uint64_t tocOffset = 0;
    std::uint64_t tocSize = 0;
    head.get(magic);
    head.get(version);
    head.get(flags);
    head.get(tocOffset);
    head.get(tocSize);
    if (version != kVersion) {
        error = path + ": версия архива " + std::to_string(version) + " (плеер читает версию " +
                std::to_string(kVersion) + ") — нужен плеер новее";
        return nullptr;
    }
    if (flags != 0) {
        error = path + ": архив с флагами, которых этот плеер не знает";
        return nullptr;
    }
    const Sint64 fileSize = SDL_GetIOSize(archive->m_stream);
    if (tocSize < 8 || tocSize > kMaxTocSize || fileSize < 0 ||
        tocOffset + tocSize > static_cast<std::uint64_t>(fileSize) || tocOffset < kHeaderSize) {
        error = path + ": архив повреждён (оглавление за концом файла)";
        return nullptr;
    }
    std::vector<std::uint8_t> toc(static_cast<std::size_t>(tocSize));
    if (!readAt(archive->m_stream, tocOffset, toc.data(), toc.size())) {
        error = path + ": не удалось прочитать оглавление";
        return nullptr;
    }
    const std::span<const std::uint8_t> body(toc.data(), toc.size() - 4);
    Reader tail(std::span<const std::uint8_t>(toc).subspan(toc.size() - 4));
    std::uint32_t storedCrc = 0;
    tail.get(storedCrc);
    if (crc32(body) != storedCrc) {
        error = path + ": архив повреждён (контрольная сумма оглавления)";
        return nullptr;
    }
    Reader reader(body);
    std::uint32_t count = 0;
    bool ok = reader.get(count);
    for (std::uint32_t i = 0; ok && i < count; ++i) {
        PakEntry entry;
        std::uint16_t length = 0;
        std::uint8_t method = 0;
        ok = reader.get(length) && reader.text(length, entry.path) && reader.get(method) && reader.get(entry.offset) &&
             reader.get(entry.packedSize) && reader.get(entry.size) && reader.get(entry.crc);
        if (!ok) {
            break;
        }
        if (method > static_cast<std::uint8_t>(PakMethod::Zstd) || entry.size > kMaxFileSize ||
            entry.packedSize > kMaxFileSize || entry.offset + entry.packedSize > tocOffset) {
            ok = false;
            break;
        }
        entry.method = static_cast<PakMethod>(method);
        archive->m_entries.push_back(std::move(entry));
    }
    if (!ok || reader.position() != body.size()) {
        error = path + ": архив повреждён (оглавление)";
        return nullptr;
    }
    std::sort(archive->m_entries.begin(), archive->m_entries.end(),
              [](const PakEntry& a, const PakEntry& b) { return a.path < b.path; });
    return archive;
}

const PakEntry* PakArchive::find(std::string_view path) const {
    const auto it = std::lower_bound(m_entries.begin(), m_entries.end(), path,
                                     [](const PakEntry& entry, std::string_view key) { return entry.path < key; });
    return it != m_entries.end() && it->path == path ? &*it : nullptr;
}

std::optional<std::vector<std::uint8_t>> PakArchive::read(const PakEntry& entry, std::string& error) const {
    std::vector<std::uint8_t> packed(static_cast<std::size_t>(entry.packedSize));
    {
        const std::lock_guard lock(m_mutex);
        if (!packed.empty() && !readAt(m_stream, entry.offset, packed.data(), packed.size())) {
            error = m_path + "/" + entry.path + ": не удалось прочитать из архива";
            return std::nullopt;
        }
    }
    std::vector<std::uint8_t> bytes;
    if (entry.method == PakMethod::Zstd) {
        bytes.resize(static_cast<std::size_t>(entry.size));
        const std::size_t result = ZSTD_decompress(bytes.data(), bytes.size(), packed.data(), packed.size());
        if (ZSTD_isError(result) != 0 || result != bytes.size()) {
            error = m_path + "/" + entry.path + ": архив повреждён (не распаковывается)";
            return std::nullopt;
        }
    } else {
        bytes = std::move(packed);
    }
    if (crc32(bytes) != entry.crc) {
        error = m_path + "/" + entry.path + ": архив повреждён (контрольная сумма)";
        return std::nullopt;
    }
    return bytes;
}

} // namespace rccfrg::core
