#include <rccfrg/data/animation.hpp>

#include <rccfrg/data/database.hpp>

#include "json_reader.hpp"

#include <algorithm>
#include <utility>

namespace rccfrg::data {

using namespace detail;

namespace {

constexpr int kMaxCell = 9999;
constexpr int kMaxOffset = 4096;
constexpr int kMaxSteps = 600;

int intRange(const Json& object, std::string_view key, const std::string& path, int min, int max, int fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asIntInRange(*value, child(path, key), min, max);
}

AnimationCell parseCell(const Json& value, const std::string& path) {
    AnimationCell cell;
    if (value.is_number()) {
        cell.cell = asIntInRange(value, path, 0, kMaxCell);
        return cell;
    }
    requireObject(value, path);
    cell.cell = asIntInRange(field(value, "cell", path), child(path, "cell"), 0, kMaxCell);
    cell.x = intRange(value, "x", path, -kMaxOffset, kMaxOffset, 0);
    cell.y = intRange(value, "y", path, -kMaxOffset, kMaxOffset, 0);
    cell.scale = intRange(value, "scale", path, 1, 1000, 100);
    cell.opacity = intRange(value, "opacity", path, 0, 255, 255);
    if (const Json* blend = optionalField(value, "blend")) {
        const std::string blendPath = child(path, "blend");
        const std::string name = asString(*blend, blendPath);
        if (name == "add") {
            cell.add = true;
        } else if (name != "normal") {
            fail(blendPath, "ожидалось \"normal\" или \"add\"");
        }
    }
    return cell;
}

// Кадр: номер клетки, -1 (пусто) или список ячеек.
std::vector<AnimationCell> parseFrame(const Json& value, const std::string& path) {
    std::vector<AnimationCell> cells;
    if (value.is_number()) {
        if (asIntInRange(value, path, -1, kMaxCell) >= 0) {
            cells.push_back(parseCell(value, path));
        }
        return cells;
    }
    if (!value.is_array()) {
        fail(path, "кадр — номер клетки листа, -1 (пустой кадр) или список ячеек");
    }
    for (std::size_t i = 0; i < value.size(); ++i) {
        cells.push_back(parseCell(value[i], element(path, i)));
    }
    return cells;
}

AnimationEvent parseEvent(const Json& value, const std::string& path, std::size_t frames) {
    requireObject(value, path);
    AnimationEvent event;
    const int maxFrame = std::max(0, static_cast<int>(frames) - 1);
    event.frame = intRange(value, "frame", path, 0, maxFrame, 0);
    const std::string typePath = child(path, "type");
    const std::string type = asString(field(value, "type", path), typePath);
    if (type == "sound") {
        event.type = AnimationEventType::Sound;
        event.file = asNonEmptyString(field(value, "file", path), child(path, "file"));
        event.volume = intRange(value, "volume", path, 0, 100, 100);
        event.pitch = intRange(value, "pitch", path, 50, 200, 100);
    } else if (type == "flash-target" || type == "flash-screen") {
        event.type = type == "flash-target" ? AnimationEventType::FlashTarget : AnimationEventType::FlashScreen;
        if (const Json* color = optionalField(value, "color")) {
            const std::string colorPath = child(path, "color");
            const std::optional<Rgba8> parsed = parseHexColor(asString(*color, colorPath));
            if (!parsed) {
                fail(colorPath, "цвет — \"#rrggbb\" или \"#rrggbbaa\"");
            }
            event.color = *parsed;
        }
        event.steps = intRange(value, "steps", path, 1, kMaxSteps, 8);
    } else if (type == "shake") {
        event.type = AnimationEventType::Shake;
        event.power = intRange(value, "power", path, 1, 64, 5);
        event.steps = intRange(value, "steps", path, 1, kMaxSteps, 12);
    } else {
        fail(typePath, "ожидалось \"sound\", \"flash-target\", \"flash-screen\" или \"shake\"");
    }
    return event;
}

AnimationDef parseAnimation(const Json& object, const std::string& path) {
    AnimationDef def;
    def.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, kMaxRecordId);
    def.name = stringField(object, "name", path, {});
    def.image = stringField(object, "image", path, {});
    def.cellWidth = intRange(object, "cellWidth", path, 1, 4096, 0);
    def.cellHeight = intRange(object, "cellHeight", path, 1, 4096, def.cellWidth);
    def.frameSteps = intRange(object, "frameSteps", path, 1, 120, 4);
    if (const Json* position = optionalField(object, "position")) {
        const std::string positionPath = child(path, "position");
        const std::string name = asString(*position, positionPath);
        if (name == "target") {
            def.position = AnimationPosition::Target;
        } else if (name == "screen") {
            def.position = AnimationPosition::Screen;
        } else {
            fail(positionPath, "ожидалось \"target\" или \"screen\"");
        }
    }
    def.scale = intRange(object, "scale", path, 1, 1000, 100);
    const std::string framesPath = child(path, "frames");
    const Json& frames = requireArray(field(object, "frames", path), framesPath);
    if (frames.empty()) {
        fail(framesPath, "нужен хотя бы один кадр");
    }
    for (std::size_t i = 0; i < frames.size(); ++i) {
        def.frames.push_back(parseFrame(frames[i], element(framesPath, i)));
    }
    def.hit = intRange(object, "hit", path, 0, static_cast<int>(def.frames.size()) - 1, -1);
    if (const Json* events = optionalField(object, "events")) {
        const std::string eventsPath = child(path, "events");
        requireArray(*events, eventsPath);
        for (std::size_t i = 0; i < events->size(); ++i) {
            def.events.push_back(parseEvent((*events)[i], element(eventsPath, i), def.frames.size()));
        }
    }
    return def;
}

} // namespace

int AnimationDef::durationSteps() const noexcept {
    int duration = static_cast<int>(frames.size()) * frameSteps;
    for (const AnimationEvent& event : events) {
        const int start = event.frame * frameSteps;
        const int tail = event.type == AnimationEventType::Sound ? 0 : event.steps;
        duration = std::max(duration, start + tail);
    }
    return duration;
}

LoadResult<std::vector<AnimationDef>> parseAnimations(std::span<const std::uint8_t> bytes,
                                                     std::string_view sourceName) {
    return guard<std::vector<AnimationDef>>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.animations");
        const Json& list = requireArray(field(document, "animations", {}), "animations");
        std::vector<AnimationDef> animations;
        animations.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("animations", i);
            requireObject(list[i], path);
            AnimationDef def = parseAnimation(list[i], path);
            const bool duplicate = std::any_of(animations.begin(), animations.end(),
                                               [&](const AnimationDef& other) { return other.id == def.id; });
            if (duplicate) {
                fail(child(path, "id"), "запись с ID " + std::to_string(def.id) + " уже есть");
            }
            animations.push_back(std::move(def));
        }
        return animations;
    });
}

} // namespace rccfrg::data
