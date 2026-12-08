#include <rccfrg/data/window_skin.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

namespace rccfrg::data {

using namespace detail;

std::optional<Rgba8> parseHexColor(std::string_view text) noexcept {
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#') {
        return std::nullopt;
    }
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    std::uint8_t channels[4] = {0, 0, 0, 255};
    for (std::size_t i = 0; i * 2 + 1 < text.size(); ++i) {
        const int high = hex(text[1 + i * 2]);
        const int low = hex(text[2 + i * 2]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        channels[i] = static_cast<std::uint8_t>(high * 16 + low);
    }
    return Rgba8{channels[0], channels[1], channels[2], channels[3]};
}

Rgba8 WindowSkinDef::color(std::string_view name, Rgba8 fallback) const {
    const auto it = colors.find(name);
    return it == colors.end() ? fallback : it->second;
}

namespace {

constexpr int kMaxImageSide = 4096;

SkinRect parseRect(const Json& object, const std::string& path) {
    requireObject(object, path);
    SkinRect rect;
    rect.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, kMaxImageSide);
    rect.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, kMaxImageSide);
    rect.width = asIntInRange(field(object, "width", path), child(path, "width"), 1, kMaxImageSide);
    rect.height = asIntInRange(field(object, "height", path), child(path, "height"), 1, kMaxImageSide);
    return rect;
}

NineSlice parseNineSlice(const Json& object, const std::string& path) {
    NineSlice slice;
    slice.rect = parseRect(object, path);
    const std::string borderPath = child(path, "border");
    const Json& border = requireArray(field(object, "border", path), borderPath);
    if (border.size() != 4) {
        fail(borderPath, core::msg("skin.border", "ожидалось 4 числа: слева, сверху, справа, снизу"));
    }
    slice.left = asIntInRange(border[0], element(borderPath, 0), 0, slice.rect.width);
    slice.top = asIntInRange(border[1], element(borderPath, 1), 0, slice.rect.height);
    slice.right = asIntInRange(border[2], element(borderPath, 2), 0, slice.rect.width);
    slice.bottom = asIntInRange(border[3], element(borderPath, 3), 0, slice.rect.height);
    if (slice.left + slice.right > slice.rect.width || slice.top + slice.bottom > slice.rect.height) {
        fail(borderPath, core::msg("skin.borderWide", "края шире самой части скина"));
    }
    return slice;
}

} // namespace

LoadResult<WindowSkinDef> parseWindowSkin(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<WindowSkinDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.window-skin");
        WindowSkinDef skin;
        skin.image = asNonEmptyString(field(document, "image", {}), "image");
        if (const Json* scale = optionalField(document, "scale")) {
            skin.scale = asIntInRange(*scale, "scale", 1, 4);
        }
        skin.frame = parseNineSlice(field(document, "frame", {}), "frame");
        skin.cursor = parseNineSlice(field(document, "cursor", {}), "cursor");
        skin.nextArrow = parseRect(field(document, "nextArrow", {}), "nextArrow");
        if (const Json* padding = optionalField(document, "padding")) {
            requireObject(*padding, "padding");
            skin.paddingX = asIntInRange(field(*padding, "x", "padding"), "padding.x", 0, 200);
            skin.paddingY = asIntInRange(field(*padding, "y", "padding"), "padding.y", 0, 200);
        }
        if (const Json* colors = optionalField(document, "colors")) {
            requireObject(*colors, "colors");
            for (const auto& [name, value] : colors->items()) {
                const std::string path = child("colors", name);
                const std::string text = asString(value, path);
                const std::optional<Rgba8> color = parseHexColor(text);
                if (!color) {
                    fail(path, core::msg("skin.color", "ожидался цвет \"#rrggbb\" или \"#rrggbbaa\""));
                }
                skin.colors.emplace(name, *color);
            }
        }
        if (const Json* outline = optionalField(document, "outline")) {
            requireObject(*outline, "outline");
            if (const Json* color = optionalField(*outline, "color")) {
                const std::optional<Rgba8> parsed = parseHexColor(asString(*color, "outline.color"));
                if (!parsed) {
                    fail("outline.color", core::msg("skin.color", "ожидался цвет \"#rrggbb\" или \"#rrggbbaa\""));
                }
                skin.outlineColor = *parsed;
            }
            if (const Json* width = optionalField(*outline, "width")) {
                const double value = asNumber(*width, "outline.width");
                if (!(value >= 0.0 && value <= 4.0)) {
                    fail("outline.width", core::msg("skin.outlineWidth", "толщина обводки — от 0 до 4"));
                }
                skin.outlineWidth = static_cast<float>(value);
            }
            if (const Json* speaker = optionalField(*outline, "speaker")) {
                skin.outlineSpeaker = asBool(*speaker, "outline.speaker");
            }
        }
        return skin;
    });
}

} // namespace rccfrg::data
