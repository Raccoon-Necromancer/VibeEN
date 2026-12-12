#include <rccfrg/data/sound_meta.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <limits>

namespace rccfrg::data {

using namespace detail;

LoadResult<SoundMeta> parseSoundMeta(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<SoundMeta>(sourceName, [&] {
        const Json document = parseDocument(bytes, kSoundMetaFormat, kSoundMetaVersion);
        SoundMeta meta;
        if (const Json* loop = optionalField(document, "loop"); loop != nullptr && !loop->is_null()) {
            requireObject(*loop, "loop");
            constexpr int kMax = std::numeric_limits<int>::max();
            SoundLoop& value = meta.loop.emplace();
            value.start = asIntInRange(field(*loop, "start", "loop"), "loop.start", 0, kMax);
            value.length = asIntInRange(field(*loop, "length", "loop"), "loop.length", 1, kMax);
            if (value.end() > kMaxSoundFrames) {
                fail("loop.length",
                     core::msg("sound.loopTooLong", "петля кончается дальше {0} отсчётов", kMaxSoundFrames));
            }
        }
        meta.volume = intRange(document, "volume", {}, 0, 100, 100);
        return meta;
    });
}

JsonDocument soundMetaDocument(const SoundMeta& meta) {
    JsonDocument document = JsonDocument::object();
    document["format"] = kSoundMetaFormat;
    document["version"] = kSoundMetaVersion;
    if (meta.loop) {
        JsonDocument loop = JsonDocument::object();
        loop["start"] = meta.loop->start;
        loop["length"] = meta.loop->length;
        document["loop"] = std::move(loop);
    }
    if (meta.volume != 100) {
        document["volume"] = meta.volume;
    }
    return document;
}

std::string soundMetaPath(std::string_view soundPath) {
    const std::size_t slash = soundPath.find_last_of("/\\");
    const std::size_t dot = soundPath.rfind('.');
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash + 1)) {
        soundPath = soundPath.substr(0, dot);
    }
    return std::string(soundPath) + ".meta.json";
}

std::string validateSoundLoop(const SoundLoop& loop, std::uint64_t frames, bool ticks) {
    if (loop.start < 0 || loop.length <= 0) {
        return core::msg("sound.loopEmpty", "петля пустая: начало {0}, длина {1}", loop.start, loop.length);
    }
    if (ticks && frames > 0 && static_cast<std::uint64_t>(loop.end()) > frames) {
        return core::msg("sound.loopOutsideTicks", "петля {0}–{1} выходит за конец мелодии ({2} тиков)", loop.start,
                         loop.end(), frames);
    }
    if (frames > 0 && static_cast<std::uint64_t>(loop.end()) > frames) {
        return core::msg("sound.loopOutside", "петля {0}–{1} выходит за конец звука ({2} отсчётов)", loop.start,
                         loop.end(), frames);
    }
    return {};
}

} // namespace rccfrg::data
