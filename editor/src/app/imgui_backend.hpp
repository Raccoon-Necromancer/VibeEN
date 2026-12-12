#pragma once

// Отрисовка Dear ImGui модулем рендера движка (решение 1 плана M5): треугольники интерфейса —
// Renderer::uploadGeometry/drawGeometry с обрезкой setClip, текстуры шрифтов — createTexture,
// updateTexture и destroyTexture. Редактор Vulkan не касается.
//
// Своя отрисовка внутри окна ImGui (карта) — колбэк списка команд:
//   drawList->AddCallback(drawMyThing, userData);
//   drawList->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
// В колбэке ImGuiRenderer::current() — рендерер, ImGuiRenderer::clipRect(cmd) — обрезка команды.
// После колбэка вид и обрезка интерфейса восстанавливаются сами.

#include <rccfrg/render/renderer.hpp>

struct ImDrawData;
struct ImDrawCmd;
struct ImTextureData;

namespace rccfrg::editor {

class ImGuiRenderer {
public:
    // Контекст ImGui должен быть создан. Рендерер должен жить дольше этого объекта.
    explicit ImGuiRenderer(render::Renderer& renderer);
    ~ImGuiRenderer();
    ImGuiRenderer(const ImGuiRenderer&) = delete;
    ImGuiRenderer& operator=(const ImGuiRenderer&) = delete;

    // Обновить текстуры, которые просит ImGui (шрифты). Вызывать каждый кадр после ImGui::Render(),
    // в том числе когда кадр не рисуется (окно свёрнуто).
    void updateTextures(ImDrawData* drawData);
    // Нарисовать интерфейс в проходе UI текущего кадра (после Renderer::beginUi()).
    void render(ImDrawData* drawData);

    // Внутри колбэка отрисовки.
    [[nodiscard]] static render::Renderer& current();
    // Вид, в котором координаты — те же, что у ImGui (точки окна).
    [[nodiscard]] static render::RectF uiView();
    // Обрезка команды в физических пикселях области вывода.
    [[nodiscard]] static render::PixelRect clipRect(const ImDrawCmd& cmd);
    // Вид, в котором координаты — физические пиксели области вывода (как в проходе UI игры).
    [[nodiscard]] static render::RectF pixelView();
    // Прямоугольник в точках ImGui → физические пиксели области вывода.
    [[nodiscard]] static render::RectF toPixels(float minX, float minY, float maxX, float maxY);

    // ImTextureID для текстуры рендера (ImGui::Image, ImDrawList::AddImage).
    [[nodiscard]] static unsigned long long textureId(const render::Texture& texture) noexcept { return texture.id; }

private:
    void updateTexture(ImTextureData& texture);
    void setupState(ImDrawData* drawData);

    render::Renderer& m_renderer;
};

} // namespace rccfrg::editor
