// «Настройки → Управление» (M16d, решение 10 плана M16): раскладка игрока — действие, две клавиши и кнопка геймпада.
//
// Курсор — по ячейкам: ↑/↓ — действие, ←/→ — столбец. «Действие» на ячейке — «Нажмите клавишу…»: включается захват
// (input::Input::setCapturing), нажатая и отпущенная клавиша (в столбце геймпада — кнопка) встаёт в ячейку; занятая —
// меняется местами с ячейкой, где была (input::Bindings::setKey, setButton). Захват кончается сам через 5 секунд, от
// Esc и от удержания «отмены» (долгое нажатие) — без изменений. Отпускание, а не нажатие, — потому что клавиша
// отмены (X, Backspace, правая кнопка геймпада) тоже назначается: короткое нажатие назначает её, долгое — выходит.
// Системные клавиши и кнопки (стрелки, Enter, Esc, крестовина, Start) не назначаются — звук ошибки. Внизу — «Сбросить»:
// раскладка проекта. Раскладка игрока — разница с раскладкой проекта (gameplay::bindingLayer) в settings.json.

#include "screen_base.hpp"

#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/input/bindings.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::ui::detail {

namespace {

using render::Color;
using render::RectF;

constexpr int kCaptureSteps = 5 * 60; // захват ждёт 5 секунд
constexpr int kColumns = 3; // клавиша 1, клавиша 2, кнопка геймпада

// Подпись встроенного действия: ключ строки "controls.action.<id>" или запасная.
std::string builtinLabel(const ScreenScene& screen, input::Action action) {
    switch (action) {
    case input::Action::Up:
        return screen.term("options.controls.action.up", "Вверх");
    case input::Action::Down:
        return screen.term("options.controls.action.down", "Вниз");
    case input::Action::Left:
        return screen.term("options.controls.action.left", "Влево");
    case input::Action::Right:
        return screen.term("options.controls.action.right", "Вправо");
    case input::Action::Ok:
        return screen.term("options.controls.action.ok", "Действие");
    case input::Action::Cancel:
        return screen.term("options.controls.action.cancel", "Отмена");
    case input::Action::Menu:
        return screen.term("options.controls.action.menu", "Меню");
    case input::Action::Dash:
        return screen.term("options.controls.action.dash", "Бег");
    case input::Action::PageUp:
        return screen.term("options.controls.action.pageUp", "Листать назад");
    case input::Action::PageDown:
        return screen.term("options.controls.action.pageDown", "Листать вперёд");
    default:
        return {};
    }
}

class ControlsPage final : public Page {
public:
    ControlsPage() = default;
    ControlsPage(const ControlsPage&) = delete;
    ControlsPage& operator=(const ControlsPage&) = delete;
    ~ControlsPage() override {
        // Экран могли закрыть целиком: захват кончается вместе со страницей.
        if (m_input != nullptr) {
            m_input->setCapturing(false);
        }
    }

    [[nodiscard]] bool blocksMenu() const override { return m_capturing; }

    // Поверх была «Сбросить?»: раскладка могла смениться.
    void resume(ScreenScene& screen) override { refresh(screen); }

    void update(ScreenScene& screen) override {
        GameFlow* flow = screen.env().flow;
        if (flow == nullptr) {
            screen.popPage();
            return;
        }
        prepare(screen);
        layout(screen);
        if (m_capturing) {
            capture(screen);
            return;
        }
        const input::Input& in = screen.input();
        const ListResult result = m_rows.update(screen, true);
        const bool reset = m_rows.index() == static_cast<int>(m_rowActions.size());
        if (!reset && (in.isRepeated(input::Action::Left) || in.isRepeated(input::Action::Right))) {
            m_column = (m_column + (in.isRepeated(input::Action::Right) ? 1 : kColumns - 1)) % kColumns;
            screen.playCursor();
        } else if (result.event == ListEvent::Ok) {
            if (reset) {
                askReset(screen);
            } else if (editable(m_rowActions[static_cast<std::size_t>(m_rows.index())], m_column)) {
                screen.playOk();
                startCapture(screen);
            } else {
                screen.playError();
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            flow->storeSettings();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        if (screen.env().flow == nullptr) {
            return;
        }
        prepare(screen);
        layout(screen);
        screen.drawHelp(painter, m_help, help(screen), 2);
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        const input::Bindings& bindings = m_bindings;

        // Заголовки столбцов.
        const RectF header = painter.toPixels(m_header);
        const std::array<std::string, kColumns> titles = {screen.term("options.controls.key1", "Клавиша 1"),
                                                          screen.term("options.controls.key2", "Клавиша 2"),
                                                          screen.term("options.controls.gamepad", "Геймпад")};
        const RectF headerContent = painter.toPixels(m_rows.content(screen));
        for (int column = 0; column < kColumns; ++column) {
            const RectF cell = cellRect(headerContent, column);
            painter.textIn(titles[static_cast<std::size_t>(column)], {cell.x, header.y, cell.width, header.height},
                           kSmallFont, muted, render::TextAlign::Center);
        }

        m_rows.draw(
            painter, screen, true,
            [&](int index, const RectF& rect) {
                const float inset = painter.px(12.0f);
                if (index == static_cast<int>(m_rowActions.size())) {
                    if (index == m_rows.index()) {
                        painter.cursor(rect, screen.pulse());
                    }
                    painter.textIn(screen.term("options.controls.reset", "Сбросить"), rect, kFont, text,
                                   render::TextAlign::Center);
                    return;
                }
                const input::ActionId action = m_rowActions[static_cast<std::size_t>(index)];
                painter.textIn(label(screen, action), {rect.x + inset, rect.y, rect.width * 0.4f - inset, rect.height},
                               kFont, text);
                for (int column = 0; column < kColumns; ++column) {
                    const RectF cell = cellRect(rect, column);
                    const bool selected = index == m_rows.index() && column == m_column;
                    if (selected) {
                        painter.cursor(cell, screen.pulse(), false);
                    }
                    std::string value;
                    Color color = text;
                    if (selected && m_capturing) {
                        // Ждём клавишу: мигающее «…».
                        value = (m_captureSteps / 20) % 2 == 0 ? "…" : "";
                        color = accent;
                    } else if (!editable(action, column)) {
                        value = column == 2 && action <= input::actionId(input::Action::Right)
                                    ? screen.term("options.controls.dpad", "Крестовина")
                                    : std::string("—");
                        color = muted;
                    } else {
                        value = cellText(bindings, action, column);
                        if (value.empty()) {
                            value = "—";
                            color = muted;
                        }
                    }
                    painter.textIn(value, cell, kFont, color, render::TextAlign::Center);
                }
            },
            false);
    }

private:
    // Действия и раскладка проекта — один раз (данные игры на время экрана не меняются).
    void prepare(ScreenScene& screen) {
        if (m_prepared) {
            return;
        }
        m_prepared = true;
        m_input = &screen.ui().input;
        const gameplay::GameData& game = screen.env().game;
        m_actions = gameplay::gameActions(game);
        m_project = gameplay::projectBindings(m_actions, game.project.controls.bindings);
        for (const gameplay::GameAction& action : m_actions) {
            if (!input::remappable(action.index) ||
                (action.index == input::actionId(input::Action::Dash) && !game.project.features.dash)) {
                continue;
            }
            m_rowActions.push_back(action.index);
        }
        refresh(screen);
    }

    // Раскладка игрока — по настройкам (а не по вводу: так же и при воспроизведении записи).
    void refresh(const ScreenScene& screen) {
        m_bindings = gameplay::gameBindings(screen.env().game, m_actions, screen.env().flow->settings().controls);
    }

    [[nodiscard]] static bool editable(input::ActionId action, int column) noexcept {
        return column < 2 ? input::remappable(action) : input::buttonRemappable(action);
    }

    [[nodiscard]] static std::string cellText(const input::Bindings& bindings, input::ActionId action, int column) {
        if (action >= bindings.actionCount()) {
            return {};
        }
        if (column < 2) {
            const SDL_Scancode key = bindings.keys(action)[static_cast<std::size_t>(column)];
            return key == SDL_SCANCODE_UNKNOWN ? std::string() : input::keyLabel(key);
        }
        const input::PadButton button = bindings.button(action);
        return button == input::kNoButton ? std::string() : std::string(input::buttonLabel(button));
    }

    [[nodiscard]] std::string label(const ScreenScene& screen, input::ActionId action) const {
        if (action < input::kActionCount) {
            return builtinLabel(screen, static_cast<input::Action>(action));
        }
        const gameplay::GameAction& def = m_actions[action];
        return def.label.empty() ? def.id : screen.text(def.label);
    }

    [[nodiscard]] std::string help(const ScreenScene& screen) const {
        if (m_capturing) {
            return m_column < 2
                       ? screen.term("options.controls.pressKey",
                                     "Нажмите клавишу… Esc или удержание «отмены» — выйти без изменений.")
                       : screen.term("options.controls.pressButton", "Нажмите кнопку геймпада… Удержание «отмены» — "
                                                                     "выйти без изменений.");
        }
        if (!m_message.empty()) {
            return m_message;
        }
        if (m_rows.index() == static_cast<int>(m_rowActions.size())) {
            return screen.term("options.controls.resetHelp", "Вернуть клавиши и кнопки, как задумал автор игры.");
        }
        // Системные клавиши и кнопки действия — их не переназначить.
        const input::ActionId action = m_rowActions[static_cast<std::size_t>(std::max(0, m_rows.index()))];
        std::string system;
        if (action < input::kActionCount) {
            for (const SDL_Scancode key : input::systemKeys(static_cast<input::Action>(action))) {
                system += (system.empty() ? "" : ", ") + input::keyLabel(key);
            }
            std::string buttons;
            for (const input::PadButton button : input::systemButtons(static_cast<input::Action>(action))) {
                buttons += (buttons.empty() ? "" : ", ") + std::string(input::buttonLabel(button));
            }
            if (!buttons.empty()) {
                system += (system.empty() ? "" : " · ") + buttons;
            }
        }
        std::string text =
            screen.term("options.controls.help", "«Действие» — назначить; занятая клавиша поменяется местами.");
        if (!system.empty()) {
            text += " " + screen.term("options.controls.system", "Всегда:") + " " + system + ".";
        }
        return text;
    }

    void startCapture(ScreenScene& screen) {
        m_capturing = true;
        m_captureSteps = 0;
        m_pending.reset();
        m_message.clear();
        screen.ui().input.setCapturing(true);
    }

    void stopCapture(ScreenScene& screen) {
        m_capturing = false;
        m_pending.reset();
        screen.ui().input.setCapturing(false);
    }

    void capture(ScreenScene& screen) {
        const input::Input& in = screen.input();
        ++m_captureSteps;
        if (m_captureSteps > kCaptureSteps || in.isLongPressed(input::Action::Cancel)) {
            screen.playCancel();
            stopCapture(screen);
            return;
        }
        const bool keys = m_column < 2;
        for (const input::CaptureEvent& event : in.captured()) {
            if (!event.button && event.down && event.code == SDL_SCANCODE_ESCAPE) {
                screen.playCancel();
                stopCapture(screen);
                return;
            }
            if (event.button != !keys) {
                continue; // в столбце клавиш — только клавиши, в столбце геймпада — только кнопки
            }
            if (event.down) {
                const bool assignable =
                    keys ? !input::keyName(static_cast<SDL_Scancode>(event.code)).empty() &&
                               !input::systemKey(static_cast<SDL_Scancode>(event.code))
                         : !input::systemButton(event.code) && !input::buttonName(event.code).empty();
                if (assignable) {
                    m_pending = event.code;
                } else {
                    screen.playError();
                }
            } else if (m_pending && *m_pending == event.code) {
                assign(screen, event.code);
                return;
            }
        }
    }

    void assign(ScreenScene& screen, std::int16_t code) {
        GameFlow& flow = *screen.env().flow;
        const input::ActionId action = m_rowActions[static_cast<std::size_t>(m_rows.index())];
        input::Bindings bindings = m_bindings;
        bool done = false;
        if (m_column < 2) {
            done = bindings.setKey(action, static_cast<std::size_t>(m_column), static_cast<SDL_Scancode>(code));
        } else {
            input::ActionId taken = 0;
            done = bindings.setButton(action, code, &taken);
            if (!done && taken < m_actions.size()) {
                m_message =
                    screen.term("options.controls.buttonTaken", "Эта кнопка — у действия «{0}», а у этого действия "
                                                                "своей кнопки нет: поменяться нечем.");
                const std::size_t at = m_message.find("{0}");
                if (at != std::string::npos) {
                    m_message.replace(at, 3, label(screen, taken));
                }
            }
        }
        stopCapture(screen);
        if (!done) {
            screen.playError();
            return;
        }
        flow.settings().controls = gameplay::bindingLayer(bindings, m_project, m_actions);
        flow.applySettings();
        m_bindings = bindings;
        screen.playOk();
    }

    void askReset(ScreenScene& screen) {
        screen.playOk();
        screen.pushPage(makeConfirmPage(screen.term("options.controls.resetAsk", "Вернуть раскладку по умолчанию?"),
                                        [](ScreenScene& owner) {
                                            GameFlow* flow = owner.env().flow;
                                            if (flow != nullptr && !flow->settings().controls.empty()) {
                                                flow->settings().controls.clear();
                                                flow->applySettings();
                                            }
                                        }));
    }

    // Ячейка столбца column в строке rect (пиксели): имя — 40 % ширины, столбцы — поровну.
    [[nodiscard]] static RectF cellRect(const RectF& rect, int column) {
        const float left = rect.x + rect.width * 0.4f;
        const float width = rect.width * 0.6f / static_cast<float>(kColumns);
        return {std::round(left + width * static_cast<float>(column)), rect.y, std::round(width), rect.height};
    }

    void layout(const ScreenScene& screen) {
        const int count = static_cast<int>(m_rowActions.size()) + 1; // и «Сбросить»
        const float width = std::min(1000.0f, screen.width() - kMargin * 2.0f);
        const float x = std::round((screen.width() - width) / 2.0f);
        m_help = {x, kMargin, width, screen.windowHeight(2, 30.0f)};
        m_header = {x, m_help.y + m_help.height + kGap * 0.5f, width, 30.0f};
        const float top = m_header.y + m_header.height;
        const int index = std::max(0, m_rows.index());
        m_rows.layout(screen, {x, top, width, std::min(screen.windowHeight(count), screen.height() - top - kMargin)},
                      count);
        m_rows.restoreIndex(index);
    }

    input::Input* m_input = nullptr;
    bool m_prepared = false;
    std::vector<gameplay::GameAction> m_actions;
    input::Bindings m_project;
    input::Bindings m_bindings; // раскладка игрока сейчас
    std::vector<input::ActionId> m_rowActions;
    int m_column = 0;
    bool m_capturing = false;
    int m_captureSteps = 0;
    std::optional<std::int16_t> m_pending; // нажатая во время захвата клавиша или кнопка — ждёт отпускания
    std::string m_message; // почему не назначилось (до следующего захвата)
    RectF m_help;
    RectF m_header;
    ListWindow m_rows;
};

} // namespace

std::unique_ptr<Page> makeControlsPage() {
    return std::make_unique<ControlsPage>();
}

} // namespace rccfrg::ui::detail
