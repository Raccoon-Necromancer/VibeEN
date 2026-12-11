// Контейнер MP4 файла AAC (M15e): петля в метаданных и задержка кодера. Разбираются только блоки moov — сам звук
// декодирует системный декодер.
//
// Метаданные бывают двух видов: iTunes — блоки "----" (mean "com.apple.iTunes", name "LOOPSTART", data) внутри ilst, и
// QuickTime — ключи блока keys (пространство mdta), а в ilst — блоки с номером ключа. Задержка кодера AAC (обычно 2112
// отсчётов) — в теге iTunSMPB (" 00000000 00000840 000001CA 00000000004E8A76 …": задержка, дополнение, длина — в
// шестнадцатеричном виде) или в списке правок elst дорожки звука (начало — время медиа первой правки).

#include <rccfrg/transcode/transcode.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <string_view>

namespace rccfrg::transcode {

namespace {

using Bytes = std::span<const std::uint8_t>;

std::uint32_t be32(Bytes bytes, std::size_t at) {
    return (static_cast<std::uint32_t>(bytes[at]) << 24) | (static_cast<std::uint32_t>(bytes[at + 1]) << 16) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 8) | static_cast<std::uint32_t>(bytes[at + 3]);
}

std::uint64_t be64(Bytes bytes, std::size_t at) {
    return (std::uint64_t{be32(bytes, at)} << 32) | be32(bytes, at + 4);
}

// Блок MP4: тип и содержимое (без заголовка).
struct Box {
    std::string_view type;
    Bytes body;
};

// Блоки подряд в bytes. Размер 1 — 64-битный размер следом, 0 — до конца. Испорченный размер — конец списка.
std::vector<Box> boxes(Bytes bytes) {
    std::vector<Box> out;
    std::size_t at = 0;
    while (at + 8 <= bytes.size()) {
        std::uint64_t size = be32(bytes, at);
        std::size_t header = 8;
        if (size == 1) {
            if (at + 16 > bytes.size()) {
                break;
            }
            size = be64(bytes, at + 8);
            header = 16;
        } else if (size == 0) {
            size = bytes.size() - at;
        }
        if (size < header || size > bytes.size() - at) {
            break;
        }
        out.push_back({std::string_view(reinterpret_cast<const char*>(bytes.data() + at + 4), 4),
                       bytes.subspan(at + header, static_cast<std::size_t>(size) - header)});
        at += static_cast<std::size_t>(size);
    }
    return out;
}

// Первый блок типа type — копией: блок смотрит в байты файла, а не в список, и список может быть временным.
std::optional<Box> find(const std::vector<Box>& list, std::string_view type) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Box& box) { return box.type == type; });
    return it == list.end() ? std::nullopt : std::optional<Box>(*it);
}

// Содержимое meta: у iTunes — «полный блок» (4 байта версии и флагов), у QuickTime — сразу блоки.
Bytes metaChildren(Bytes body) {
    if (body.size() >= 8 && std::memcmp(body.data() + 4, "hdlr", 4) == 0) {
        return body;
    }
    return body.size() >= 4 ? body.subspan(4) : Bytes{};
}

// Текст блока data (тип 1 — UTF-8): 4 байта типа, 4 байта языка, затем значение.
std::string dataText(Bytes body) {
    for (const Box& box : boxes(body)) {
        if (box.type == "data" && box.body.size() >= 8) {
            return {reinterpret_cast<const char*>(box.body.data() + 8), box.body.size() - 8};
        }
    }
    return {};
}

std::optional<std::uint64_t> decimal(std::string_view text) {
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

// Поля iTunSMPB — шестнадцатеричные числа через пробел.
std::vector<std::uint64_t> hexFields(std::string_view text) {
    std::vector<std::uint64_t> fields;
    std::size_t at = 0;
    while (at < text.size() && fields.size() < 4) {
        while (at < text.size() && text[at] == ' ') {
            ++at;
        }
        std::uint64_t value = 0;
        int digits = 0;
        while (at < text.size() && text[at] != ' ' && digits < 16) {
            const char c = text[at];
            const int digit = c >= '0' && c <= '9'   ? c - '0'
                              : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                     : -1;
            if (digit < 0) {
                return {};
            }
            value = value * 16 + static_cast<std::uint64_t>(digit);
            ++digits;
            ++at;
        }
        if (digits == 0) {
            break;
        }
        fields.push_back(value);
    }
    return fields;
}

bool sameKey(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto up = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
               return up(x) == up(y);
           });
}

// Теги meta: имя — значение (iTunes "----" и QuickTime mdta).
void readTags(Bytes metaBody, std::map<std::string, std::string, std::less<>>& tags) {
    const std::vector<Box> children = boxes(metaChildren(metaBody));
    const auto ilst = find(children, "ilst");
    if (!ilst) {
        return;
    }
    // Ключи QuickTime: версия и флаги, число ключей, ключи (размер, пространство, имя).
    std::vector<std::string> keys;
    if (const auto keysBox = find(children, "keys"); keysBox && keysBox->body.size() >= 8) {
        const std::uint32_t count = be32(keysBox->body, 4);
        std::size_t at = 8;
        for (std::uint32_t i = 0; i < count && at + 8 <= keysBox->body.size(); ++i) {
            const std::uint32_t size = be32(keysBox->body, at);
            if (size < 8 || size > keysBox->body.size() - at) {
                break;
            }
            keys.emplace_back(reinterpret_cast<const char*>(keysBox->body.data() + at + 8), size - 8);
            at += size;
        }
    }
    for (const Box& item : boxes(ilst->body)) {
        if (item.type == "----") {
            std::string name;
            for (const Box& part : boxes(item.body)) {
                if (part.type == "name" && part.body.size() >= 4) {
                    name.assign(reinterpret_cast<const char*>(part.body.data() + 4), part.body.size() - 4);
                }
            }
            if (!name.empty()) {
                tags.emplace(std::move(name), dataText(item.body));
            }
            continue;
        }
        // Номер ключа QuickTime — тип блока (с единицы).
        const std::uint32_t index = be32(Bytes(reinterpret_cast<const std::uint8_t*>(item.type.data()), 4), 0);
        if (index >= 1 && index <= keys.size()) {
            tags.emplace(keys[index - 1], dataText(item.body));
        }
    }
}

const std::string* tag(const std::map<std::string, std::string, std::less<>>& tags, std::string_view name) {
    for (const auto& [key, value] : tags) {
        // Ключи бывают с пространством: "com.apple.iTunes:LOOPSTART" у некоторых программ.
        const std::size_t colon = key.rfind(':');
        if (sameKey(colon == std::string::npos ? key : std::string_view(key).substr(colon + 1), name)) {
            return &value;
        }
    }
    return nullptr;
}

// Дорожка звука: handler "soun" в mdia/hdlr; timescale и длительность — mdhd, первая правка — elst.
struct Track {
    bool sound = false;
    std::uint32_t timescale = 0;
    std::uint64_t duration = 0;
    std::uint64_t samples = 0; // весь поток по таблице stts (кадров × отсчётов в кадре): с задержкой и дополнением
    std::optional<std::uint64_t> editStart; // время медиа первой правки (задержка кодера)
    std::optional<std::uint64_t> editLength; // её длительность, в единицах фильма (mvhd)
};

Track readTrack(Bytes trak) {
    Track track;
    const std::vector<Box> parts = boxes(trak);
    if (const auto mdia = find(parts, "mdia")) {
        const std::vector<Box> media = boxes(mdia->body);
        if (const auto hdlr = find(media, "hdlr"); hdlr && hdlr->body.size() >= 12) {
            track.sound = std::memcmp(hdlr->body.data() + 8, "soun", 4) == 0;
        }
        // Таблица stts — весь поток: кадров AAC × отсчётов в кадре (наибольшая длительность записи — у ffmpeg последний
        // кадр в stts короче, а декодер отдаёт его целиком; длительность mdhd у ffmpeg тоже без дополнения).
        if (const auto minf = find(media, "minf")) {
            if (const auto stbl = find(boxes(minf->body), "stbl")) {
                if (const auto stts = find(boxes(stbl->body), "stts"); stts && stts->body.size() >= 8) {
                    const std::uint32_t count = be32(stts->body, 4);
                    std::uint64_t frames = 0;
                    std::uint32_t frameSize = 0;
                    for (std::uint32_t i = 0; i < count && 8 + (std::size_t{i} + 1) * 8 <= stts->body.size(); ++i) {
                        const std::size_t at = 8 + std::size_t{i} * 8;
                        frames += be32(stts->body, at);
                        frameSize = std::max(frameSize, be32(stts->body, at + 4));
                    }
                    track.samples = frames * frameSize;
                }
            }
        }
        if (const auto mdhd = find(media, "mdhd"); mdhd && !mdhd->body.empty()) {
            const Bytes body = mdhd->body;
            if (body[0] == 1 && body.size() >= 32) {
                track.timescale = be32(body, 20);
                track.duration = be64(body, 24);
            } else if (body[0] == 0 && body.size() >= 20) {
                track.timescale = be32(body, 12);
                track.duration = be32(body, 16);
            }
        }
    }
    if (const auto edts = find(parts, "edts")) {
        if (const auto elst = find(boxes(edts->body), "elst"); elst && elst->body.size() >= 8) {
            const Bytes body = elst->body;
            const bool wide = body[0] == 1;
            const std::size_t entry = wide ? 20 : 12;
            const std::uint32_t count = be32(body, 4);
            for (std::uint32_t i = 0; i < count && 8 + (i + 1) * entry <= body.size(); ++i) {
                const std::size_t at = 8 + i * entry;
                const std::uint64_t length = wide ? be64(body, at) : be32(body, at);
                const auto start = wide ? static_cast<std::int64_t>(be64(body, at + 8))
                                        : static_cast<std::int64_t>(static_cast<std::int32_t>(be32(body, at + 4)));
                if (start >= 0) { // −1 — пустая правка (пауза перед звуком)
                    track.editStart = static_cast<std::uint64_t>(start);
                    track.editLength = length;
                    break;
                }
            }
        }
    }
    return track;
}

} // namespace

Mp4Info readMp4Info(std::span<const std::uint8_t> bytes) {
    Mp4Info info;
    const std::vector<Box> top = boxes(bytes);
    if (top.empty() || top.front().type != "ftyp") {
        return info;
    }
    info.mp4 = true;
    const auto moov = find(top, "moov");
    if (!moov) {
        return info;
    }
    const std::vector<Box> movie = boxes(moov->body);
    std::uint32_t movieScale = 0;
    if (const auto mvhd = find(movie, "mvhd"); mvhd && !mvhd->body.empty()) {
        movieScale = mvhd->body[0] == 1 && mvhd->body.size() >= 24 ? be32(mvhd->body, 20)
                     : mvhd->body.size() >= 16                     ? be32(mvhd->body, 12)
                                                                   : 0;
    }
    // Теги: moov/udta/meta (iTunes) и moov/meta (QuickTime, ffmpeg).
    std::map<std::string, std::string, std::less<>> tags;
    if (const auto udta = find(movie, "udta")) {
        if (const auto meta = find(boxes(udta->body), "meta")) {
            readTags(meta->body, tags);
        }
    }
    if (const auto meta = find(movie, "meta")) {
        readTags(meta->body, tags);
    }
    Track sound;
    for (const Box& box : movie) {
        if (box.type == "trak") {
            if (Track track = readTrack(box.body); track.sound) {
                sound = track;
                break;
            }
        }
    }
    info.timescale = sound.timescale;
    info.mediaLength = sound.samples > 0 ? sound.samples : sound.duration;

    // Петля.
    const std::string* start = tag(tags, "LOOPSTART");
    const std::string* length = tag(tags, "LOOPLENGTH");
    const std::string* end = tag(tags, "LOOPEND");
    if (const std::optional<std::uint64_t> from = start ? decimal(*start) : std::nullopt) {
        std::optional<std::uint64_t> size = length ? decimal(*length) : std::nullopt;
        if (!size && end) {
            if (const std::optional<std::uint64_t> to = decimal(*end); to && *to > *from) {
                size = *to - *from;
            }
        }
        if (size && *size > 0) {
            info.loop = audio::LoopPoints{*from, *size};
        }
    }

    // Задержка кодера: iTunSMPB важнее (его пишет iTunes, у него и дополнение), иначе — первая правка elst.
    if (const std::string* smpb = tag(tags, "iTunSMPB")) {
        const std::vector<std::uint64_t> fields = hexFields(*smpb);
        if (fields.size() >= 4 && fields[3] > 0) {
            info.delay = fields[1];
            info.padding = fields[2];
            info.length = fields[3];
            info.smpb = true;
            if (info.mediaLength == 0) {
                info.mediaLength = info.delay + *info.length + info.padding;
            }
            return info;
        }
    }
    if (sound.editStart && sound.timescale > 0) {
        info.delay = *sound.editStart;
        if (movieScale > 0 && sound.editLength && *sound.editLength > 0) {
            // Длительность правки — в единицах фильма: в единицы дорожки.
            info.length = *sound.editLength * sound.timescale / movieScale;
            if (info.mediaLength > info.delay + *info.length) {
                info.padding = info.mediaLength - info.delay - *info.length;
            }
        }
    }
    return info;
}

std::uint64_t trimEncoderDelay(audio::DecodedSound& sound, const Mp4Info& info) {
    const int channels = sound.info.channels;
    if (!info.length || info.timescale == 0 || channels <= 0 || sound.info.sampleRate <= 0) {
        return 0;
    }
    // Единицы контейнера — в отсчёты декодера (у HE-AAC частота вывода бывает вдвое выше частоты дорожки).
    const auto scale = [&](std::uint64_t value) {
        return value * static_cast<std::uint64_t>(sound.info.sampleRate) / info.timescale;
    };
    const std::uint64_t delay = scale(info.delay);
    const std::uint64_t length = scale(*info.length);
    const std::uint64_t padding = scale(info.padding);
    const std::uint64_t decoded = sound.info.frames;
    const auto distance = [&](std::uint64_t expected) {
        return decoded > expected ? decoded - expected : expected - decoded;
    };
    // Задержка осталась, если длина ближе к «задержка + звук (+ дополнение)», чем к «звук (+ дополнение)».
    const std::uint64_t withDelay = std::min(distance(delay + length), distance(delay + length + padding));
    const std::uint64_t withoutDelay = std::min(distance(length), distance(length + padding));
    std::uint64_t trimmed = 0;
    if (delay > 0 && withDelay < withoutDelay && decoded > delay) {
        trimmed = delay;
        const auto ch = static_cast<std::size_t>(channels);
        sound.samples.erase(sound.samples.begin(),
                            sound.samples.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(delay) * ch));
        sound.info.frames -= delay;
    }
    if (sound.info.frames > length) {
        sound.samples.resize(static_cast<std::size_t>(length) * static_cast<std::size_t>(channels));
        sound.info.frames = length;
    }
    return trimmed;
}

} // namespace rccfrg::transcode
