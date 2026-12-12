// Значки строк меню редактора: атлас editor/icons/menu.png (см. menu_icons.hpp).

#include "menu_icons.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/core/file.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace rccfrg::editor {

namespace {

constexpr int kCell = kMenuIconSizes[std::size(kMenuIconSizes) - 1] + 2 * kMenuIconBorder;

// Высота атласа: строки всех размеров с рамками.
constexpr int atlasHeight() {
    int height = 0;
    for (const int size : kMenuIconSizes) {
        height += size + 2 * kMenuIconBorder;
    }
    return height;
}

} // namespace

int menuIconSize(float pixels) noexcept {
    for (const int size : kMenuIconSizes) {
        if (static_cast<float>(size) >= pixels - 0.5f) {
            return size;
        }
    }
    return kMenuIconSizes[std::size(kMenuIconSizes) - 1];
}

bool MenuIcons::load(render::Renderer& renderer, const std::string& path, std::string& error) {
    destroy(renderer);
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    if (!bytes) {
        error = "нет файла";
        return false;
    }
    const std::optional<render::Image> image = render::decodePng(*bytes);
    if (!image) {
        error = "не удалось декодировать PNG";
        return false;
    }
    if (image->width != kCell * kMenuIconCount || image->height != atlasHeight()) {
        error = "размер " + std::to_string(image->width) + "×" + std::to_string(image->height) + ", нужен " +
                std::to_string(kCell * kMenuIconCount) + "×" + std::to_string(atlasHeight());
        return false;
    }
    m_texture = renderer.createTexture(*image, render::TextureFilter::Linear);
    if (!m_texture.valid()) {
        error = "не удалось создать текстуру";
        return false;
    }
    return true;
}

void MenuIcons::destroy(render::Renderer& renderer) {
    if (m_texture.valid()) {
        renderer.destroyTexture(m_texture);
        m_texture = {};
    }
}

void MenuIcons::draw(ImDrawList& list, MenuIcon icon, ImVec2 min, ImVec2 max, float pixels, float alpha) const {
    if (!m_texture.valid()) {
        return;
    }
    const int size = menuIconSize(pixels);
    int top = 0;
    for (const int row : kMenuIconSizes) {
        if (row == size) {
            break;
        }
        top += row + 2 * kMenuIconBorder;
    }
    const float width = static_cast<float>(m_texture.width);
    const float height = static_cast<float>(m_texture.height);
    const float x = static_cast<float>(static_cast<int>(icon) * kCell + kMenuIconBorder);
    const float y = static_cast<float>(top + kMenuIconBorder);
    const auto side = static_cast<float>(size);
    const auto opacity = static_cast<ImU32>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
    const ImU32 tint = IM_COL32(255, 255, 255, opacity);
    list.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(m_texture))), min, max,
                  ImVec2(x / width, y / height), ImVec2((x + side) / width, (y + side) / height), tint);
}

} // namespace rccfrg::editor
