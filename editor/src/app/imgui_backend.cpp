#include "imgui_backend.hpp"

#include <rccfrg/core/log.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rccfrg::editor {

namespace {

static_assert(sizeof(ImDrawVert) == sizeof(render::Vertex2D), "раскладка ImDrawVert должна совпадать с Vertex2D");
static_assert(sizeof(ImDrawIdx) == sizeof(std::uint32_t),
              "ImDrawIdx должен быть 32-битным (CMake: ImDrawIdx=unsigned int)");

render::Renderer* g_current = nullptr;
ImVec2 g_displayPos;
ImVec2 g_displaySize;
ImVec2 g_framebufferScale{1.0f, 1.0f};

void resetRenderStateCallback(const ImDrawList*, const ImDrawCmd*) {
    // Пустая: по адресу этой функции render() узнаёт просьбу восстановить состояние.
}

render::Image toRgba(ImTextureData& texture, int x, int y, int width, int height) {
    render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
    for (int row = 0; row < height; ++row) {
        const auto* source = static_cast<const std::uint8_t*>(texture.GetPixelsAt(x, y + row));
        std::uint8_t* target =
            image.pixels.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4u;
        if (texture.Format == ImTextureFormat_RGBA32) {
            std::memcpy(target, source, static_cast<std::size_t>(width) * 4u);
        } else { // Alpha8: белый цвет и альфа
            for (int col = 0; col < width; ++col) {
                target[col * 4 + 0] = 255;
                target[col * 4 + 1] = 255;
                target[col * 4 + 2] = 255;
                target[col * 4 + 3] = source[col];
            }
        }
    }
    return image;
}

} // namespace

ImGuiRenderer::ImGuiRenderer(render::Renderer& renderer) : m_renderer(renderer) {
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "rccfrg_render";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    platform.DrawCallback_ResetRenderState = resetRenderStateCallback;
    platform.Renderer_TextureMaxWidth = 8192;
    platform.Renderer_TextureMaxHeight = 8192;
}

ImGuiRenderer::~ImGuiRenderer() {
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        if (texture->RefCount == 1 && texture->TexID != ImTextureID_Invalid) {
            render::Texture handle{static_cast<std::uint32_t>(texture->TexID), texture->Width, texture->Height};
            m_renderer.destroyTexture(handle);
            texture->SetTexID(ImTextureID_Invalid);
            texture->SetStatus(ImTextureStatus_Destroyed);
        }
    }
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = nullptr;
    io.BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
}

void ImGuiRenderer::updateTexture(ImTextureData& texture) {
    if (texture.Status == ImTextureStatus_WantCreate) {
        const render::Image image = toRgba(texture, 0, 0, texture.Width, texture.Height);
        const render::Texture created = m_renderer.createTexture(image, render::TextureFilter::Linear);
        if (!created.valid()) {
            RCCFRG_LOG_ERROR("editor", "Не удалось создать текстуру интерфейса %dx%d", texture.Width, texture.Height);
            return;
        }
        texture.SetTexID(static_cast<ImTextureID>(created.id));
        texture.SetStatus(ImTextureStatus_OK);
    } else if (texture.Status == ImTextureStatus_WantUpdates) {
        const render::Texture handle{static_cast<std::uint32_t>(texture.TexID), texture.Width, texture.Height};
        const ImTextureRect& box = texture.UpdateRect;
        m_renderer.updateTexture(handle, box.x, box.y, toRgba(texture, box.x, box.y, box.w, box.h));
        texture.SetStatus(ImTextureStatus_OK);
    } else if (texture.Status == ImTextureStatus_WantDestroy && texture.UnusedFrames > 0) {
        render::Texture handle{static_cast<std::uint32_t>(texture.TexID), texture.Width, texture.Height};
        m_renderer.destroyTexture(handle);
        texture.SetTexID(ImTextureID_Invalid);
        texture.SetStatus(ImTextureStatus_Destroyed);
    }
}

void ImGuiRenderer::updateTextures(ImDrawData* drawData) {
    if (drawData == nullptr || drawData->Textures == nullptr) {
        return;
    }
    for (ImTextureData* texture : *drawData->Textures) {
        if (texture->Status != ImTextureStatus_OK) {
            updateTexture(*texture);
        }
    }
}

render::Renderer& ImGuiRenderer::current() {
    return *g_current;
}

render::RectF ImGuiRenderer::uiView() {
    // Область вывода редактора — всё окно (ViewportSettings::fillWindow), её размер в точках ImGui —
    // DisplaySize.
    return {g_displayPos.x, g_displayPos.y, g_displaySize.x, g_displaySize.y};
}

render::PixelRect ImGuiRenderer::clipRect(const ImDrawCmd& cmd) {
    const float left = (cmd.ClipRect.x - g_displayPos.x) * g_framebufferScale.x;
    const float top = (cmd.ClipRect.y - g_displayPos.y) * g_framebufferScale.y;
    const float right = (cmd.ClipRect.z - g_displayPos.x) * g_framebufferScale.x;
    const float bottom = (cmd.ClipRect.w - g_displayPos.y) * g_framebufferScale.y;
    const int x0 = static_cast<int>(std::floor(left));
    const int y0 = static_cast<int>(std::floor(top));
    return {x0, y0, std::max(0, static_cast<int>(std::ceil(right)) - x0),
            std::max(0, static_cast<int>(std::ceil(bottom)) - y0)};
}

render::RectF ImGuiRenderer::pixelView() {
    return {0.0f, 0.0f, g_displaySize.x * g_framebufferScale.x, g_displaySize.y * g_framebufferScale.y};
}

render::RectF ImGuiRenderer::toPixels(float minX, float minY, float maxX, float maxY) {
    const float x0 = std::round((minX - g_displayPos.x) * g_framebufferScale.x);
    const float y0 = std::round((minY - g_displayPos.y) * g_framebufferScale.y);
    const float x1 = std::round((maxX - g_displayPos.x) * g_framebufferScale.x);
    const float y1 = std::round((maxY - g_displayPos.y) * g_framebufferScale.y);
    return {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
}

void ImGuiRenderer::setupState(ImDrawData* drawData) {
    g_displayPos = drawData->DisplayPos;
    g_displaySize = drawData->DisplaySize;
    g_framebufferScale = drawData->FramebufferScale;
    m_renderer.setView(uiView());
}

void ImGuiRenderer::render(ImDrawData* drawData) {
    if (drawData == nullptr || drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f) {
        return;
    }
    g_current = &m_renderer;
    setupState(drawData);
    for (const ImDrawList* list : drawData->CmdLists) {
        if (list->VtxBuffer.Size == 0 || list->IdxBuffer.Size == 0) {
            continue;
        }
        const render::GeometryRange geometry =
            m_renderer.uploadGeometry({reinterpret_cast<const render::Vertex2D*>(list->VtxBuffer.Data),
                                       static_cast<std::size_t>(list->VtxBuffer.Size)},
                                      {reinterpret_cast<const std::uint32_t*>(list->IdxBuffer.Data),
                                       static_cast<std::size_t>(list->IdxBuffer.Size)});
        if (!geometry.valid()) {
            continue;
        }
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback != nullptr) {
                if (cmd.UserCallback != resetRenderStateCallback) {
                    cmd.UserCallback(list, &cmd);
                }
                setupState(drawData);
                m_renderer.resetClip();
                continue;
            }
            const render::PixelRect clip = clipRect(cmd);
            if (clip.width <= 0 || clip.height <= 0 || cmd.ElemCount == 0) {
                continue;
            }
            m_renderer.setClip(clip);
            const render::Texture texture{static_cast<std::uint32_t>(cmd.GetTexID()), 0, 0};
            m_renderer.drawGeometry(texture, geometry, cmd.IdxOffset, cmd.ElemCount);
        }
    }
    m_renderer.resetClip();
    g_current = nullptr;
}

} // namespace rccfrg::editor
