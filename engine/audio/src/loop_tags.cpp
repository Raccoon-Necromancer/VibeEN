// Петля из тегов файла звука (M15b): комментарии Vorbis (Ogg Vorbis, FLAC) и блок smpl (WAV). Разбираются только
// заголовки — файл не декодируется, поэтому разбор годится и для импорта в редакторе, и для «Проверки».

#include <rccfrg/audio/decode.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::audio {

namespace {

using Bytes = std::span<const std::uint8_t>;

std::uint32_t le32(Bytes bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

bool startsWith(Bytes bytes, std::size_t at, std::string_view text) {
    return bytes.size() >= at + text.size() && std::memcmp(bytes.data() + at, text.data(), text.size()) == 0;
}

// Число без знака из текста тега ("12345"); пробелы по краям допускаются. nullopt — не число.
std::optional<std::uint64_t> number(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\0')) {
        text.remove_suffix(1);
    }
    if (text.empty() || text.size() > 18) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
}

bool sameKey(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto up = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
               return up(x) == up(y);
           });
}

// Комментарии Vorbis (без заголовка пакета): длина и строка производителя, число комментариев, "КЛЮЧ=значение".
std::optional<LoopPoints> vorbisComments(Bytes block) {
    if (block.size() < 8) {
        return std::nullopt;
    }
    std::size_t at = 4 + std::size_t{le32(block, 0)};
    if (at + 4 > block.size()) {
        return std::nullopt;
    }
    const std::uint32_t count = le32(block, at);
    at += 4;
    std::optional<std::uint64_t> start;
    std::optional<std::uint64_t> length;
    std::optional<std::uint64_t> end;
    for (std::uint32_t i = 0; i < count && at + 4 <= block.size(); ++i) {
        const std::size_t size = le32(block, at);
        at += 4;
        if (size > block.size() - at) {
            break;
        }
        const std::string_view comment(reinterpret_cast<const char*>(block.data() + at), size);
        at += size;
        const std::size_t equal = comment.find('=');
        if (equal == std::string_view::npos) {
            continue;
        }
        const std::string_view key = comment.substr(0, equal);
        const std::string_view value = comment.substr(equal + 1);
        if (sameKey(key, "LOOPSTART")) {
            start = number(value);
        } else if (sameKey(key, "LOOPLENGTH")) {
            length = number(value);
        } else if (sameKey(key, "LOOPEND")) {
            end = number(value);
        }
    }
    if (!start) {
        return std::nullopt;
    }
    if (!length && end && *end > *start) {
        length = *end - *start;
    }
    if (!length || *length == 0) {
        return std::nullopt;
    }
    return LoopPoints{*start, *length};
}

// Ogg: второй пакет первого логического потока — комментарии Vorbis ("\x03vorbis"). Пакет собирается из сегментов
// страниц (сегмент 255 байт — пакет продолжается).
std::optional<LoopPoints> oggTags(Bytes bytes) {
    std::vector<std::uint8_t> packet;
    int packetIndex = 0;
    std::uint32_t serial = 0;
    bool haveSerial = false;
    std::size_t at = 0;
    while (startsWith(bytes, at, "OggS") && at + 27 <= bytes.size()) {
        const std::uint32_t pageSerial = le32(bytes, at + 14);
        const std::size_t segments = bytes[at + 26];
        std::size_t body = at + 27 + segments;
        if (body > bytes.size()) {
            return std::nullopt;
        }
        std::size_t pageSize = 0;
        for (std::size_t i = 0; i < segments; ++i) {
            pageSize += bytes[at + 27 + i];
        }
        if (body + pageSize > bytes.size()) {
            return std::nullopt;
        }
        if (!haveSerial) {
            serial = pageSerial;
            haveSerial = true;
        }
        if (pageSerial == serial) {
            for (std::size_t i = 0; i < segments; ++i) {
                const std::size_t size = bytes[at + 27 + i];
                if (packetIndex == 1) {
                    packet.insert(packet.end(), bytes.begin() + static_cast<std::ptrdiff_t>(body),
                                  bytes.begin() + static_cast<std::ptrdiff_t>(body + size));
                }
                body += size;
                if (size < 255) {
                    if (packetIndex == 1) {
                        if (!startsWith(packet, 0, "\x03vorbis")) {
                            return std::nullopt;
                        }
                        return vorbisComments(Bytes(packet).subspan(7));
                    }
                    ++packetIndex;
                }
            }
        }
        at = at + 27 + segments + pageSize;
    }
    return std::nullopt;
}

// FLAC: блоки метаданных после "fLaC"; тип 4 — комментарии Vorbis.
std::optional<LoopPoints> flacTags(Bytes bytes) {
    std::size_t at = 4;
    while (at + 4 <= bytes.size()) {
        const std::uint8_t header = bytes[at];
        const std::size_t size = (std::size_t{bytes[at + 1]} << 16) | (std::size_t{bytes[at + 2]} << 8) | bytes[at + 3];
        at += 4;
        if (size > bytes.size() - at) {
            return std::nullopt;
        }
        if ((header & 0x7f) == 4) {
            return vorbisComments(bytes.subspan(at, size));
        }
        if ((header & 0x80) != 0) {
            break; // последний блок метаданных
        }
        at += size;
    }
    return std::nullopt;
}

// WAV: блок smpl — 36 байт заголовка, число петель, петли по 24 байта (начало и конец — включительно).
std::optional<LoopPoints> wavTags(Bytes bytes) {
    std::size_t at = 12;
    while (at + 8 <= bytes.size()) {
        const std::size_t size = le32(bytes, at + 4);
        const std::size_t body = at + 8;
        if (size > bytes.size() - body) {
            return std::nullopt;
        }
        if (startsWith(bytes, at, "smpl") && size >= 36 + 24) {
            const std::uint32_t loops = le32(bytes, body + 28);
            if (loops == 0) {
                return std::nullopt;
            }
            const std::uint32_t start = le32(bytes, body + 36 + 8);
            const std::uint32_t end = le32(bytes, body + 36 + 12);
            if (end < start) {
                return std::nullopt;
            }
            return LoopPoints{start, std::uint64_t{end} - start + 1};
        }
        at = body + size + (size & 1); // блоки выровнены на 2 байта
    }
    return std::nullopt;
}

} // namespace

std::optional<LoopPoints> readLoopTags(std::span<const std::uint8_t> bytes) {
    if (startsWith(bytes, 0, "OggS")) {
        return oggTags(bytes);
    }
    if (startsWith(bytes, 0, "fLaC")) {
        return flacTags(bytes);
    }
    if (startsWith(bytes, 0, "RIFF") && startsWith(bytes, 8, "WAVE")) {
        return wavTags(bytes);
    }
    return std::nullopt;
}

} // namespace rccfrg::audio
