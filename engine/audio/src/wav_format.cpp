// Вид файла WAV по блоку fmt (M15e, решение 13 плана M15): кодек, разрядность, каналы — для «Проверки» (WAV, который
// движок не декодирует, — ошибка) и сводки звука в «Ресурсах». Разбирается только начало файла.

#include <rccfrg/audio/decode.hpp>

#include <cstdio>
#include <cstring>
#include <string_view>

namespace rccfrg::audio {

namespace {

using Bytes = std::span<const std::uint8_t>;

constexpr std::uint16_t kPcm = 0x0001;
constexpr std::uint16_t kMsAdpcm = 0x0002;
constexpr std::uint16_t kFloat = 0x0003;
constexpr std::uint16_t kALaw = 0x0006;
constexpr std::uint16_t kMuLaw = 0x0007;
constexpr std::uint16_t kImaAdpcm = 0x0011;
constexpr std::uint16_t kExtensible = 0xFFFE;

std::uint16_t le16(Bytes bytes, std::size_t at) {
    return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

std::uint32_t le32(Bytes bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

bool startsWith(Bytes bytes, std::size_t at, std::string_view text) {
    return bytes.size() >= at + text.size() && std::memcmp(bytes.data() + at, text.data(), text.size()) == 0;
}

WavCodec codecOf(std::uint16_t tag) {
    switch (tag) {
    case kPcm:
        return WavCodec::Pcm;
    case kFloat:
        return WavCodec::Float;
    case kALaw:
        return WavCodec::ALaw;
    case kMuLaw:
        return WavCodec::MuLaw;
    case kMsAdpcm:
        return WavCodec::MsAdpcm;
    case kImaAdpcm:
        return WavCodec::ImaAdpcm;
    default:
        return WavCodec::Other;
    }
}

} // namespace

bool WavFormat::playable() const noexcept {
    if (channels <= 0 || sampleRate <= 0) {
        return false;
    }
    switch (codec) {
    case WavCodec::Pcm:
        return bits == 8 || bits == 16 || bits == 24 || bits == 32;
    case WavCodec::Float:
        return bits == 32 || bits == 64;
    case WavCodec::ALaw:
    case WavCodec::MuLaw:
        return bits == 8;
    case WavCodec::MsAdpcm:
    case WavCodec::ImaAdpcm:
        return bits == 4;
    case WavCodec::Other:
        return false;
    }
    return false;
}

std::optional<WavFormat> readWavFormat(std::span<const std::uint8_t> head) {
    if (!startsWith(head, 0, "RIFF") || !startsWith(head, 8, "WAVE")) {
        return std::nullopt;
    }
    std::optional<WavFormat> format;
    std::size_t at = 12;
    while (at + 8 <= head.size()) {
        const std::uint32_t size = le32(head, at + 4);
        const std::size_t body = at + 8;
        if (startsWith(head, at, "fmt ")) {
            if (size < 16 || body + 16 > head.size()) {
                return std::nullopt;
            }
            WavFormat wav;
            wav.tag = le16(head, body);
            wav.channels = le16(head, body + 2);
            wav.sampleRate = static_cast<int>(le32(head, body + 4));
            wav.bits = le16(head, body + 14);
            // WAVE_FORMAT_EXTENSIBLE: кодек — первые два байта GUID подформата (cbSize 22, затем 2 + 4 байта).
            if (wav.tag == kExtensible) {
                wav.extensible = true;
                if (size < 40 || body + 26 > head.size()) {
                    return std::nullopt;
                }
                wav.tag = le16(head, body + 24);
            }
            wav.codec = codecOf(wav.tag);
            format = wav;
        } else if (startsWith(head, at, "data")) {
            if (format) {
                format->dataBytes = size;
            }
            break; // дальше — отсчёты: заголовок прочитан
        }
        if (size > head.size() - body) {
            break; // блок длиннее прочитанного начала
        }
        at = body + size + (size & 1); // блоки выровнены на 2 байта
    }
    return format;
}

std::string wavCodecName(const WavFormat& format) {
    switch (format.codec) {
    case WavCodec::Pcm:
        return "PCM";
    case WavCodec::Float:
        return "IEEE float";
    case WavCodec::ALaw:
        return "A-law";
    case WavCodec::MuLaw:
        return "µ-law";
    case WavCodec::MsAdpcm:
        return "MS ADPCM";
    case WavCodec::ImaAdpcm:
        return "IMA ADPCM";
    case WavCodec::Other:
        break;
    }
    // Чужие кодеки, которые встречаются внутри WAV.
    switch (format.tag) {
    case 0x0031:
        return "GSM 6.10";
    case 0x0040:
    case 0x0064:
        return "G.721 ADPCM";
    case 0x0050:
        return "MPEG";
    case 0x0055:
        return "MPEG Layer 3";
    case 0x00FF:
    case 0x1610:
    case 0xA106:
        return "AAC";
    case 0x0161:
    case 0x0162:
    case 0x0163:
        return "Windows Media Audio";
    case 0x2000:
        return "AC-3";
    case 0x0008:
    case 0x2001:
        return "DTS";
    case 0x674F:
    case 0x6750:
    case 0x6751:
        return "Vorbis";
    default:
        break;
    }
    char text[16];
    std::snprintf(text, sizeof text, "0x%04X", static_cast<unsigned>(format.tag));
    return text;
}

} // namespace rccfrg::audio
