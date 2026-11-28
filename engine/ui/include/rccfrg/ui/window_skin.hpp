#pragma once

#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/render/renderer.hpp>

#include <string>

namespace rccfrg::ui {

// Скин окна: метаданные и текстура (docs/architecture/11-ui.md, 11.1).
struct WindowSkin {
    data::WindowSkinDef def;
    render::Texture texture;
};

// Загрузить скин по пути к метаданным от корня проекта. Текстура фильтруется линейно:
// скин рисуется в физических пикселях с дробным масштабом.
[[nodiscard]] data::LoadResult<WindowSkin> loadWindowSkin(render::Renderer& renderer, const data::ProjectPaths& paths,
                                                          const std::string& metaPath);

[[nodiscard]] render::Color toColor(data::Rgba8 color) noexcept;

// Нарисовать часть скина по правилу 9-slice в прямоугольник target (координаты прохода UI).
// pixelScale — сколько физических пикселей приходится на пиксель изображения скина.
// Если target меньше суммы краёв, края пропорционально сжимаются.
void drawNineSlice(render::Renderer& renderer, const render::Texture& texture, const data::NineSlice& slice,
                   const render::RectF& target, float pixelScale, render::Color tint = {});

} // namespace rccfrg::ui
