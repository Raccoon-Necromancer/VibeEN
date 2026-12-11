#pragma once

// Предпросмотр сообщения в форме команды (решение 4 плана M5b): настоящее окно сообщений игры
// (ui::MessageWindow — скин, имя говорящего, разметка, выбор) рисуется в области формы колбэком
// отрисовки ImGui, как карта. Экран — безопасная область 1280×720, вписанная в эту область.
// Тем же шрифтом и скином — экран «Ввод имени» в форме команды "name-input" (M16a, ui::drawNameInput), а с сеткой букв
// — в «Технологиях → Управление» (M16b).

#include <rccfrg/data/controls.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/message.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/ui/letter_grid.hpp>
#include <rccfrg/ui/message_window.hpp>
#include <rccfrg/ui/text_field.hpp>
#include <rccfrg/ui/window_skin.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

struct ImDrawList;
struct ImDrawCmd;

namespace rccfrg::editor {

class MessagePreview {
public:
    // game и resources должны жить дольше предпросмотра (данные проекта и реестр ресурсов редактора). Шрифт и скин —
    // из проекта, картинка скина — из реестра.
    MessagePreview(render::Renderer& renderer, core::Resources& resources, const gameplay::GameData& game);
    ~MessagePreview();
    MessagePreview(const MessagePreview&) = delete;
    MessagePreview& operator=(const MessagePreview&) = delete;

    // Нет шрифта проекта — предпросмотр невозможен (текст причины — error()).
    [[nodiscard]] bool ready() const noexcept { return m_window != nullptr; }
    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

    // Нарисовать запрос request в прямоугольнике [min, max] (точки ImGui) списка list.
    // Тексты request — уже раскрытые (без ключей "str:"), с разметкой.
    void draw(ImDrawList& list, float minX, float minY, float maxX, float maxY,
              const gameplay::MessageRequest& request);
    // Экран «Ввод имени» (M16a) в прямоугольнике [min, max]: имя в поле, предел длины, портрет (nullptr — подложка).
    // Портрет — копия описания текстуры реестра редактора: живёт до конца кадра ImGui. grid — страницы сетки букв
    // (M16b; nullptr — набор с клавиатуры), gridPage — показанная страница.
    void drawNameInput(ImDrawList& list, float minX, float minY, float maxX, float maxY, const std::string& name,
                       int maxLength, const render::Texture* portrait,
                       const std::vector<data::LetterPage>* grid = nullptr, int gridPage = 0);
    // Ошибки разметки текста (незакрытый тег, неизвестный цвет) — для подсказки в форме.
    [[nodiscard]] std::vector<std::string> markupWarnings(const std::string& text) const;

private:
    // Плагины в редакторе не запущены: тег {p:имя} показывается заглушкой «‹имя›» без предупреждения.
    struct PluginTags final : gameplay::PluginHost {
        std::optional<std::string> runCommand(const std::string&, const std::string&,
                                              const gameplay::PluginCallContext&) override {
            return std::nullopt;
        }
        void runScript(const std::string&, const gameplay::PluginCallContext&) override {}
        std::optional<std::string> markupTag(std::string_view name, std::string_view) override {
            return "‹" + std::string(name) + "›";
        }
    };

    static void callback(const ImDrawList* list, const ImDrawCmd* cmd);
    void render(const ImDrawCmd& cmd);
    void renderNameInput(render::Renderer& renderer, const render::UiArea& area);
    // Текст строки проекта по ключу (как ScreenScene::term) или запасной.
    [[nodiscard]] std::string term(std::string_view key, std::string_view fallback) const;

    const gameplay::GameData& m_game;
    input::Input m_input;
    std::unique_ptr<render::TextRenderer> m_text;
    std::optional<ui::WindowSkin> m_skin;
    gameplay::GameState m_state;
    PluginTags m_pluginTags;
    gameplay::MessageModel m_model;
    ui::MarkupContext m_markup;
    std::unique_ptr<ui::MessageWindow> m_window;
    std::string m_error;
    gameplay::MessageRequest m_shown;
    bool m_haveShown = false;
    bool m_nameInput = false; // что рисовать в кадре: экран «Ввод имени», а не сообщение
    ui::TextField m_nameField;
    std::vector<data::LetterPage> m_gridPages; // пусто — без сетки
    ui::LetterGrid m_grid;
    std::optional<render::Texture> m_portrait;
    float m_rect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

} // namespace rccfrg::editor
