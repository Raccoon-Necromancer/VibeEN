#include <rccfrg/ui/window_skin.hpp>

#include <rccfrg/core/file.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui {

data::LoadResult<WindowSkin> loadWindowSkin(render::Renderer& renderer, const data::ProjectPaths& paths,
                                            const std::string& metaPath) {
    using Result = data::LoadResult<WindowSkin>;
    auto def = data::loadFile(paths.resolve(metaPath), data::parseWindowSkin);
    if (!def) {
        return Result::failure(def.error);
    }
    const std::string imagePath = paths.resolve(def.value->image);
    const auto bytes = core::readFile(imagePath);
    if (!bytes) {
        return Result::failure(imagePath + ": не удалось прочитать файл");
    }
    const auto image = render::decodePng(*bytes);
    if (!image) {
        return Result::failure(imagePath + ": не удалось разобрать PNG");
    }
    const auto fits = [&](const data::SkinRect& rect) {
        return rect.x + rect.width <= image->width && rect.y + rect.height <= image->height;
    };
    if (!fits(def.value->frame.rect) || !fits(def.value->cursor.rect) || !fits(def.value->nextArrow)) {
        return Result::failure(paths.resolve(metaPath) + ": части скина выходят за изображение " +
                               std::to_string(image->width) + "×" + std::to_string(image->height));
    }
    const render::Texture texture = renderer.createTexture(*image, render::TextureFilter::Linear);
    if (!texture.valid()) {
        return Result::failure(imagePath + ": не удалось создать текстуру");
    }
    return Result::success({std::move(*def.value), texture});
}

render::Color toColor(data::Rgba8 color) noexcept {
    return render::Color::rgba8(color.r, color.g, color.b, color.a);
}

void drawNineSlice(render::Renderer& renderer, const render::Texture& texture, const data::NineSlice& slice,
                   const render::RectF& target, float pixelScale, render::Color tint) {
    const data::SkinRect& rect = slice.rect;
    // Края в целых физических пикселях: швы между частями не «плывут».
    float left = std::round(static_cast<float>(slice.left) * pixelScale);
    float right = std::round(static_cast<float>(slice.right) * pixelScale);
    float top = std::round(static_cast<float>(slice.top) * pixelScale);
    float bottom = std::round(static_cast<float>(slice.bottom) * pixelScale);
    if (left + right > target.width && left + right > 0.0f) {
        const float k = target.width / (left + right);
        left *= k;
        right *= k;
    }
    if (top + bottom > target.height && top + bottom > 0.0f) {
        const float k = target.height / (top + bottom);
        top *= k;
        bottom *= k;
    }

    const auto sx = static_cast<float>(rect.x);
    const auto sy = static_cast<float>(rect.y);
    const float srcX[4] = {sx, sx + static_cast<float>(slice.left), sx + static_cast<float>(rect.width - slice.right),
                           sx + static_cast<float>(rect.width)};
    const float srcY[4] = {sy, sy + static_cast<float>(slice.top), sy + static_cast<float>(rect.height - slice.bottom),
                           sy + static_cast<float>(rect.height)};
    const float dstX[4] = {target.x, target.x + left, target.x + target.width - right, target.x + target.width};
    const float dstY[4] = {target.y, target.y + top, target.y + target.height - bottom, target.y + target.height};

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const float sw = srcX[col + 1] - srcX[col];
            const float sh = srcY[row + 1] - srcY[row];
            const float dw = dstX[col + 1] - dstX[col];
            const float dh = dstY[row + 1] - dstY[row];
            if (sw <= 0.0f || sh <= 0.0f || dw <= 0.0f || dh <= 0.0f) {
                continue;
            }
            renderer.drawSprite(texture, {srcX[col], srcY[row], sw, sh}, {dstX[col], dstY[row], dw, dh}, tint);
        }
    }
}

} // namespace rccfrg::ui
