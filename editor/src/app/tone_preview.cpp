// «Вид → Тон экрана» (шаг M13a): тон команды «Тон экрана» на карте без плейтеста. Пока окно открыто, мир окна карты
// рисуется в цель до прохода интерфейса (renderTonePreview — те же тайлы и события, что и без тона), затем через
// матрицу тона (render::toneMatrix — та же, что у фильтра мира в игре) во вторую цель; колбэк окна карты показывает
// её картинкой. «Скопировать команду» кладёт команду «Тон экрана» с этим тоном в буфер обмена — её вставляют в
// список команд события.

#include "editor_app.hpp"

#include <rccfrg/editor/event_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/render/filters.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace rccfrg::editor {

namespace {

struct TonePreset {
    const char* term;
    int red;
    int green;
    int blue;
    int gray;
};

// Готовые тона — частые случаи; значения правятся ползунками.
constexpr std::array<TonePreset, 5> kPresets{{
    {"tone.normal", 0, 0, 0, 0},
    {"tone.night", -68, -68, 0, 68},
    {"tone.sunset", 68, -34, -34, 0},
    {"tone.sepia", 34, -34, -68, 170},
    {"tone.memory", 0, 0, 0, 255},
}};

void destroyTarget(render::Renderer& renderer, render::RenderTarget& target) {
    if (target.valid()) {
        renderer.destroyRenderTarget(target);
        target = {};
    }
}

} // namespace

bool EditorApp::tonePreviewShown() const noexcept {
    return m_tonePreview.shown && m_tonePreview.ready && m_tonePreview.toned.valid() && m_map.def.has_value();
}

void EditorApp::destroyTonePreview() {
    destroyTarget(m_renderer, m_tonePreview.world);
    destroyTarget(m_renderer, m_tonePreview.toned);
    m_tonePreview.ready = false;
}

void EditorApp::drawTonePanel() {
    TonePreview& t = m_tonePreview;
    if (!t.shown) {
        return;
    }
    defaultWindowRect(0.54f, 0.1f, 0.32f, 0.36f);
    if (!ImGui::Begin(windowTitle("tone.title", "screen-tone").c_str(), &t.shown)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", tr("tone.hint"));
    ImGui::PopTextWrapPos();
    ImGui::SliderInt(tr("field.red"), &t.red, -255, 255);
    ImGui::SliderInt(tr("field.green"), &t.green, -255, 255);
    ImGui::SliderInt(tr("field.blue"), &t.blue, -255, 255);
    ImGui::SliderInt(tr("field.gray"), &t.gray, 0, 255);
    t.red = std::clamp(t.red, -255, 255);
    t.green = std::clamp(t.green, -255, 255);
    t.blue = std::clamp(t.blue, -255, 255);
    t.gray = std::clamp(t.gray, 0, 255);
    for (std::size_t i = 0; i < kPresets.size(); ++i) {
        const TonePreset& preset = kPresets[i];
        if (i > 0) {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(tr(preset.term))) {
            t.red = preset.red;
            t.green = preset.green;
            t.blue = preset.blue;
            t.gray = preset.gray;
        }
    }
    ImGui::Spacing();
    if (ImGui::Button(tr("tone.copy"))) {
        JsonDocument command = JsonDocument::object();
        command["cmd"] = "screen-tone";
        command["red"] = t.red;
        command["green"] = t.green;
        command["blue"] = t.blue;
        command["gray"] = t.gray;
        command["frames"] = 60;
        command["wait"] = false;
        JsonDocument items = JsonDocument::array();
        items.push_back(std::move(command));
        ImGui::SetClipboardText(clipboardText(ClipboardKind::Commands, items).c_str());
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("tone.copyHint"));
    }
    if (!m_map.def) {
        ImGui::TextDisabled("%s", tr("tone.noMap"));
    }
    ImGui::End();
}

void EditorApp::renderTonePreview() {
    TonePreview& t = m_tonePreview;
    t.ready = false;
    if (!t.shown || !m_map.def || m_map.tiles.empty() || m_canvasSize.x < 8.0f || m_canvasSize.y < 8.0f) {
        // Окно закрыто — цели не нужны (создать их снова — дело одного кадра).
        if (!t.shown) {
            destroyTonePreview();
        }
        return;
    }
    // Окно карты в физических пикселях: цель — того же размера, картинка ляжет пиксель в пиксель.
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const int width = std::max(1, static_cast<int>(std::lround(m_canvasSize.x * scale.x)));
    const int height = std::max(1, static_cast<int>(std::lround(m_canvasSize.y * scale.y)));
    if (t.world.valid() && (t.world.width() != width || t.world.height() != height)) {
        destroyTonePreview();
    }
    if (!t.world.valid()) {
        t.world = m_renderer.createRenderTarget(width, height);
        t.toned = m_renderer.createRenderTarget(width, height);
        if (!t.world.valid() || !t.toned.valid()) {
            destroyTonePreview();
            return;
        }
    }
    if (!m_renderer.beginPass(t.world, render::Color::rgba8(36, 37, 42))) {
        return;
    }
    m_renderer.setView({m_scroll.x, m_scroll.y, m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom});
    drawMapWorld(m_renderer, {m_scroll.x, m_scroll.y, m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom});
    m_renderer.endPass();
    if (!m_renderer.beginPass(t.toned, std::nullopt)) {
        return;
    }
    const render::Tone tone{static_cast<float>(t.red), static_cast<float>(t.green), static_cast<float>(t.blue),
                            static_cast<float>(t.gray)};
    m_renderer.drawFilter(t.world.texture, {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                          render::ScreenFilter::colorMatrix(render::toneMatrix(tone)));
    m_renderer.endPass();
    t.ready = true;
}

} // namespace rccfrg::editor
