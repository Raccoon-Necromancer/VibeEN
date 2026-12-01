#include "message_preview.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

MessagePreview::MessagePreview(render::Renderer& renderer, const gameplay::GameData& game)
    : m_renderer(renderer), m_game(game) {
    const data::ProjectDef& project = game.project;
    if (project.font.empty()) {
        m_error = "font";
        return;
    }
    std::string fontError;
    std::unique_ptr<render::Font> font;
    if (auto bytes = core::readFile(game.paths.resolve(project.font))) {
        font = render::Font::load(std::move(*bytes), fontError);
    }
    if (!font) {
        m_error = "font";
        RCCFRG_LOG_WARN("editor", "Предпросмотр сообщений: шрифт %s не загрузился %s", project.font.c_str(),
                        fontError.c_str());
        return;
    }
    m_text = std::make_unique<render::TextRenderer>(renderer, std::move(font));
    if (!project.windowSkin.empty()) {
        auto skin = ui::loadWindowSkin(renderer, game.paths, project.windowSkin);
        if (skin) {
            m_skin = std::move(*skin.value);
        } else {
            RCCFRG_LOG_WARN("editor", "Предпросмотр сообщений: %s", skin.error.c_str());
        }
    }
    const ui::WindowSkin* skin = m_skin ? &*m_skin : nullptr;
    m_markup = ui::makeMarkupContext(m_game, m_state, skin, &m_pluginTags);
    m_window = std::make_unique<ui::MessageWindow>(m_input, *m_text, skin, m_markup,
                                                   [this](std::string_view key) { return m_game.text(key); });
    m_window->setPreview(true);
}

MessagePreview::~MessagePreview() {
    m_window.reset();
    m_text.reset();
    if (m_skin) {
        m_renderer.destroyTexture(m_skin->texture);
    }
}

void MessagePreview::draw(ImDrawList& list, float minX, float minY, float maxX, float maxY,
                          const gameplay::MessageRequest& request) {
    list.AddRectFilled(ImVec2(minX, minY), ImVec2(maxX, maxY), IM_COL32(28, 40, 34, 255));
    if (!ready()) {
        return;
    }
    const bool same = m_haveShown && request.speaker == m_shown.speaker && request.text == m_shown.text &&
                      request.choices == m_shown.choices && request.cancelChoice == m_shown.cancelChoice;
    if (!same) {
        m_model.open(request);
        m_shown = request;
        m_haveShown = true;
    }
    m_rect[0] = minX;
    m_rect[1] = minY;
    m_rect[2] = maxX;
    m_rect[3] = maxY;
    list.AddCallback(callback, this);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

std::vector<std::string> MessagePreview::markupWarnings(const std::string& text) const {
    return ui::parseMarkup(text, m_markup).warnings;
}

void MessagePreview::callback(const ImDrawList* /*list*/, const ImDrawCmd* cmd) {
    static_cast<MessagePreview*>(cmd->UserCallbackData)->render(*cmd);
}

void MessagePreview::render(const ImDrawCmd& cmd) {
    render::Renderer& renderer = ImGuiRenderer::current();
    renderer.setClip(ImGuiRenderer::clipRect(cmd));
    renderer.setView(ImGuiRenderer::pixelView());
    // Экран игры — безопасная область 1280×720, вписанная в прямоугольник предпросмотра.
    const render::RectF box = ImGuiRenderer::toPixels(m_rect[0], m_rect[1], m_rect[2], m_rect[3]);
    const float unit = std::min(box.width / 1280.0f, box.height / 720.0f);
    if (unit <= 0.0f) {
        return;
    }
    render::UiArea area;
    area.width = std::round(1280.0f * unit);
    area.height = std::round(720.0f * unit);
    area.x = std::round(box.x + (box.width - area.width) / 2.0f);
    area.y = std::round(box.y + (box.height - area.height) / 2.0f);
    area.unit = unit;
    renderer.drawRect({area.x, area.y, area.width, area.height}, render::Color::rgba8(52, 78, 62));
    m_window->setArea(area);
    m_window->draw(renderer, m_model, 0.0);
}

} // namespace rccfrg::editor
