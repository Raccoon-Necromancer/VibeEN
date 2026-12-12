#include "message_preview.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <rccfrg/ui/name_input.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

MessagePreview::MessagePreview(render::Renderer& renderer, core::Resources& resources, const gameplay::GameData& game)
    : m_game(game), m_resources(resources) {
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
        auto skin = ui::loadWindowSkin(resources, game.paths, project.windowSkin);
        if (skin) {
            m_skin = std::move(*skin.value);
        } else {
            RCCFRG_LOG_WARN("editor", "Предпросмотр сообщений: %s", skin.error.c_str());
        }
    }
    const ui::WindowSkin* skin = m_skin ? &*m_skin : nullptr;
    // Значки кнопок (M16e): [key=…] и строка подсказок под окном — как у игрока на клавиатуре, по раскладке проекта;
    // свой лист проекта заменяет значки движка.
    m_actions = gameplay::gameActions(game);
    m_input.setBindings(gameplay::projectBindings(m_actions, project.controls.bindings));
    m_prompts.setActionLookup([this](std::string_view name) { return gameplay::findAction(m_actions, name); });
    usePromptSheet(project.buttonPrompts.image, project.buttonPrompts.cell);
    m_markup = ui::makeMarkupContext(m_game, m_state, skin, &m_pluginTags);
    m_markup.actionExists = [this](std::string_view name) { return m_prompts.findAction(name).has_value(); };
    m_window = std::make_unique<ui::MessageWindow>(m_input, *m_text, skin, m_markup,
                                                   [this](std::string_view key) { return m_game.text(key); });
    m_window->setPreview(true);
    m_window->setPrompts(&m_prompts);
    m_window->setHintLabels(term("hint.next", "Дальше"), term("hint.select", "Выбрать"), term("hint.cancel", "Отмена"));
}

MessagePreview::~MessagePreview() {
    m_window.reset();
    m_text.reset();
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
    m_mode = Mode::Message;
    m_rect[0] = minX;
    m_rect[1] = minY;
    m_rect[2] = maxX;
    m_rect[3] = maxY;
    list.AddCallback(callback, this);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

void MessagePreview::drawNameInput(ImDrawList& list, float minX, float minY, float maxX, float maxY,
                                   const std::string& name, int maxLength, const render::Texture* portrait,
                                   const std::vector<data::LetterPage>* grid, int gridPage) {
    list.AddRectFilled(ImVec2(minX, minY), ImVec2(maxX, maxY), IM_COL32(28, 40, 34, 255));
    if (!ready()) {
        return;
    }
    m_mode = Mode::NameInput;
    m_nameField.setMaxLength(maxLength);
    m_nameField.setText(name);
    m_portrait = portrait != nullptr ? std::optional(*portrait) : std::nullopt;
    if (grid == nullptr || grid->empty()) {
        m_gridPages.clear();
    } else {
        if (*grid != m_gridPages) {
            m_gridPages = *grid;
            m_grid.setPages(m_gridPages);
            // Команды — как у экрана игры на компьютере (без «Клавиатуры»).
            constexpr ui::GridCommand kCommands[] = {ui::GridCommand::Space, ui::GridCommand::Erase,
                                                     ui::GridCommand::Page, ui::GridCommand::Reset,
                                                     ui::GridCommand::Done};
            m_grid.setCommands(kCommands);
        }
        m_grid.setPage(gridPage);
    }
    m_rect[0] = minX;
    m_rect[1] = minY;
    m_rect[2] = maxX;
    m_rect[3] = maxY;
    list.AddCallback(callback, this);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

std::string MessagePreview::term(std::string_view key, std::string_view fallback) const {
    if (m_game.strings.has(key)) {
        return m_game.text(std::string(data::kStringKeyPrefix) + std::string(key));
    }
    return std::string(fallback);
}

void MessagePreview::renderNameInput(render::Renderer& renderer, const render::UiArea& area) {
    const ui::UiContext context{.input = m_input,
                                .text = m_text.get(),
                                .skin = m_skin ? &*m_skin : nullptr,
                                .audio = nullptr,
                                .metrics = nullptr,
                                .icons = nullptr,
                                .sounds = {}};
    const ui::UiPainter painter(renderer, context, area);
    ui::NameInputView view;
    view.portrait = m_portrait ? &*m_portrait : nullptr;
    // Те же тексты, что у экрана игры (ui/name_input_scene.cpp).
    view.title = term("menu.nameInput.title", "Введите имя");
    view.done = term("menu.nameInput.done", "Готово");
    view.reset = term("menu.nameInput.reset", "По умолчанию");
    view.field = &m_nameField;
    view.pulse = 0.5f;
    if (!m_gridPages.empty()) {
        view.grid = &m_grid;
        // Те же подписи команд, что у экрана игры.
        const auto at = [&view](ui::GridCommand command) -> std::string& {
            return view.gridLabels.commands[static_cast<std::size_t>(command)];
        };
        at(ui::GridCommand::Space) = term("menu.nameInput.space", "Пробел");
        at(ui::GridCommand::Erase) = term("menu.nameInput.erase", "Стереть");
        at(ui::GridCommand::Page) = term("menu.nameInput.page", "Страница");
        at(ui::GridCommand::Keyboard) = term("menu.nameInput.keyboard", "Клавиатура");
        at(ui::GridCommand::Reset) = view.reset;
        at(ui::GridCommand::Done) = view.done;
    }
    (void)ui::drawNameInput(painter, view);
}

void MessagePreview::usePromptSheet(const std::string& image, int cell) {
    if (m_promptSheetFile == std::make_pair(image, cell)) {
        return;
    }
    m_promptSheetFile = {image, cell};
    m_promptSheet = image.empty() ? ui::PromptSheet{} : ui::loadPromptSheet(m_resources, m_game.paths, image, cell);
    if (!m_promptSheet.error.empty()) {
        RCCFRG_LOG_WARN("editor", "Предпросмотр: лист значков кнопок: %s", m_promptSheet.error.c_str());
    }
    ui::setPromptSheet(m_prompts, m_promptSheet);
}

void MessagePreview::drawPrompts(ImDrawList& list, std::span<const std::array<float, 4>> rows, const std::string& image,
                                 int cell) {
    if (!ready() || rows.empty()) {
        return;
    }
    usePromptSheet(image, cell);
    m_promptRows.assign(rows.begin(), rows.end());
    list.AddCallback(promptsCallback, this);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

void MessagePreview::renderPrompts(render::Renderer& renderer) {
    for (std::size_t row = 0; row < m_promptRows.size() && row < std::size(kPreviewPromptStyles); ++row) {
        const std::array<float, 4>& r = m_promptRows[row];
        const render::RectF box = ImGuiRenderer::toPixels(r[0], r[1], r[2], r[3]);
        std::vector<ui::PromptIcon> icons = ui::promptSheetIcons(kPreviewPromptStyles[row]);
        for (ui::PromptIcon& icon : icons) {
            icon = m_prompts.withSheet(std::move(icon));
        }
        // Значки строками по ширине ряда: число строк (до kPromptLines) — то, при котором значки крупнее всего.
        constexpr int kPromptLines = 3;
        const float lineGap = 0.25f;
        const auto fits = [&](float height, int lines) {
            float x = 0.0f;
            int line = 1;
            for (const ui::PromptIcon& icon : icons) {
                const float width = m_prompts.width(icon, height, m_text.get());
                if (x > 0.0f && x + width > box.width) {
                    ++line;
                    x = 0.0f;
                }
                x += width + std::round(height * lineGap);
            }
            return line <= lines;
        };
        float height = 0.0f;
        for (int lines = 1; lines <= kPromptLines; ++lines) {
            float candidate = std::floor(box.height / static_cast<float>(lines) * 0.8f);
            while (candidate >= 4.0f && !fits(candidate, lines)) {
                candidate -= 1.0f;
            }
            height = std::max(height, candidate);
        }
        if (height < 4.0f) {
            continue;
        }
        const float lineHeight = std::round(height / 0.8f);
        float x = box.x;
        float y = box.y + std::round((lineHeight - height) / 2.0f);
        for (const ui::PromptIcon& icon : icons) {
            const float width = m_prompts.width(icon, height, m_text.get());
            if (x > box.x && x + width > box.x + box.width) {
                x = box.x;
                y += lineHeight;
            }
            m_prompts.draw(renderer, m_text.get(), icon, {x, y, width, height});
            x += width + std::round(height * lineGap);
        }
    }
}

std::vector<std::string> MessagePreview::markupWarnings(const std::string& text) const {
    return ui::parseMarkup(text, m_markup).warnings;
}

void MessagePreview::callback(const ImDrawList* /*list*/, const ImDrawCmd* cmd) {
    static_cast<MessagePreview*>(cmd->UserCallbackData)->render(*cmd);
}

void MessagePreview::promptsCallback(const ImDrawList* /*list*/, const ImDrawCmd* cmd) {
    render::Renderer& renderer = ImGuiRenderer::current();
    renderer.setClip(ImGuiRenderer::clipRect(*cmd));
    renderer.setView(ImGuiRenderer::pixelView());
    static_cast<MessagePreview*>(cmd->UserCallbackData)->renderPrompts(renderer);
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
    if (m_mode == Mode::NameInput) {
        renderNameInput(renderer, area);
        return;
    }
    m_window->setArea(area);
    m_window->draw(renderer, m_model, 0.0);
}

} // namespace rccfrg::editor
