#include <rccfrg/data/character_sheet.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <charconv>

namespace rccfrg::data {

using namespace detail;

namespace {

LoopMode parseLoop(const Json& object, const std::string& path) {
    const Json* value = optionalField(object, "loop");
    if (value == nullptr) {
        return LoopMode::Loop;
    }
    const std::string loopPath = child(path, "loop");
    if (value->is_boolean()) {
        return value->get<bool>() ? LoopMode::Loop : LoopMode::Once;
    }
    if (value->is_string() && value->get<std::string>() == "pingpong") {
        return LoopMode::PingPong;
    }
    fail(loopPath, core::msg("sheet.loop", "ожидалось true, false или \"pingpong\""));
}

ClipDef parseClip(const Json& object, const std::string& path, int maxFrame) {
    requireObject(object, path);
    ClipDef clip;
    const std::string framesPath = child(path, "frames");
    const Json& frames = requireArray(field(object, "frames", path), framesPath);
    if (frames.empty()) {
        fail(framesPath, core::msg("sheet.clipEmpty", "в клипе должен быть хотя бы один кадр"));
    }
    for (std::size_t i = 0; i < frames.size(); ++i) {
        clip.frames.push_back(asIntInRange(frames[i], element(framesPath, i), 0, maxFrame));
    }
    clip.frameTime = 1;
    if (const Json* frameTime = optionalField(object, "frameTime")) {
        clip.frameTime = asIntInRange(*frameTime, child(path, "frameTime"), 1, 6000);
    }
    clip.loop = parseLoop(object, path);
    if (const Json* events = optionalField(object, "events")) {
        const std::string eventsPath = child(path, "events");
        requireObject(*events, eventsPath);
        for (const auto& [key, value] : events->items()) {
            const std::string eventPath = child(eventsPath, key);
            const std::optional<int> number = numberKey(key);
            const int index = number.value_or(-1);
            if (index < 0 || static_cast<std::size_t>(index) >= clip.frames.size()) {
                fail(eventPath, core::msg("sheet.eventKey", "ключ должен быть позицией кадра в клипе (0…{0})",
                                          clip.frames.size() - 1));
            }
            clip.events.emplace(index, asNonEmptyString(value, eventPath));
        }
    }
    return clip;
}

} // namespace

int CharacterSheetDef::rowFor(Direction direction) const noexcept {
    for (std::size_t i = 0; i < directions.size(); ++i) {
        if (directions[i] == direction) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

const ClipDef* CharacterSheetDef::clip(std::string_view name) const noexcept {
    const auto it = clips.find(name);
    return it == clips.end() ? nullptr : &it->second;
}

LoadResult<CharacterSheetDef> parseCharacterSheet(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<CharacterSheetDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.character");
        CharacterSheetDef sheet;
        const Json& frame = requireObject(field(document, "frame", {}), "frame");
        sheet.frameWidth = asIntInRange(field(frame, "width", "frame"), "frame.width", 1, kMaxFrameSide);
        sheet.frameHeight = asIntInRange(field(frame, "height", "frame"), "frame.height", 1, kMaxFrameSide);
        sheet.anchorX = sheet.frameWidth / 2;
        sheet.anchorY = sheet.frameHeight;
        if (const Json* anchor = optionalField(document, "anchor")) {
            requireObject(*anchor, "anchor");
            sheet.anchorX = asIntInRange(field(*anchor, "x", "anchor"), "anchor.x", 0, sheet.frameWidth);
            sheet.anchorY = asIntInRange(field(*anchor, "y", "anchor"), "anchor.y", 0, sheet.frameHeight);
        }

        if (const Json* directions = optionalField(document, "directions")) {
            requireArray(*directions, "directions");
            for (std::size_t i = 0; i < directions->size(); ++i) {
                const Direction direction = asDirection((*directions)[i], element("directions", i));
                for (const Direction existing : sheet.directions) {
                    if (existing == direction) {
                        fail(element("directions", i), core::msg("sheet.directionRepeat", "направление повторяется"));
                    }
                }
                sheet.directions.push_back(direction);
            }
            if (sheet.directions.empty()) {
                fail("directions", core::msg("sheet.noDirections", "нужно хотя бы одно направление"));
            }
        } else {
            sheet.directions = {Direction::Down, Direction::Left, Direction::Right, Direction::Up};
        }

        const Json& clips = requireObject(field(document, "clips", {}), "clips");
        for (const auto& [name, value] : clips.items()) {
            sheet.clips.emplace(name, parseClip(value, child("clips", name), 255));
        }
        if (sheet.clips.empty()) {
            fail("clips", core::msg("sheet.noClips", "нужен хотя бы один клип"));
        }
        return sheet;
    });
}

} // namespace rccfrg::data
