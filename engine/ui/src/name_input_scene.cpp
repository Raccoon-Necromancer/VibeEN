// Экран «Ввод имени» (M16a, команда "name-input"): портрет, поле с именем персонажа, «Готово» и «По умолчанию»; с M16b
// — сетка букв для геймпада и подъём над экранной клавиатурой телефона.

#include "screen_base.hpp"

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/controls.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/ui/name_input.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui {

using render::Color;
using render::RectF;

namespace {

// Размеры в лп интерфейса.
constexpr float kMaxWidth = 720.0f;
constexpr float kPortrait = 112.0f;
constexpr float kTitleRow = 36.0f;
constexpr float kFieldHeight = 52.0f;
constexpr float kCounterRow = 24.0f;
constexpr float kCommandRow = 48.0f;
constexpr float kCommandsWidth = 320.0f;
constexpr float kCommandsBeside = 260.0f; // окно команд справа от окна имени (над высокой клавиатурой)
constexpr float kMinNameWidth = 420.0f; // окно имени, рядом с которым ещё встаёт окно команд
constexpr float kTightMargin = 8.0f; // от края экрана и клавиатуры, когда места мало
constexpr float kGridCell = 46.0f; // высота строки сетки букв: обычная и самая малая
constexpr float kGridMinCell = 32.0f;
constexpr float kMinGridWidth = 520.0f; // окно сетки уже — геймпад остаётся поверх него

float contentHeight() {
    return std::max(kPortrait, kTitleRow + kFieldHeight + kCounterRow + 8.0f);
}

} // namespace

NameInputMode nameInputModeFor(input::Device device, bool screenKeyboard, bool hasGrid) noexcept {
    if (!hasGrid) {
        return NameInputMode::Typing;
    }
    switch (device) {
    case input::Device::Keyboard:
        return NameInputMode::Typing;
    case input::Device::Touch:
        return screenKeyboard ? NameInputMode::Typing : NameInputMode::Grid;
    case input::Device::Gamepad:
        break;
    }
    return NameInputMode::Grid;
}

NameInputLayout layoutNameInput(const UiPainter& painter, const NameInputView& view) {
    const render::UiArea& area = painter.area();
    const float width = area.logicalWidth();
    const float height = area.logicalHeight();
    const float padY = painter.context().paddingY();
    const float margin = detail::kMargin;
    const float gap = detail::kGap;
    const float windowWidth = std::min(width - margin * 2.0f, kMaxWidth);
    const float x = std::round((width - windowWidth) / 2.0f);
    const float nameHeight = contentHeight() + padY * 2.0f;
    const float defaultY = std::round(std::max(margin, height * 0.1f));
    // Видимый низ: над экранной клавиатурой или у края экрана.
    const float bottom = view.keyboardTop ? std::min(height, *view.keyboardTop) - kTightMargin : height - margin;

    NameInputLayout layout;
    if (view.grid != nullptr) {
        // Окно имени и под ним сетка: строки сетки — от обычной высоты до самой малой, дальше — прокрутка.
        const int rows = view.grid->rows();
        const float fixed = nameHeight + gap + padY * 2.0f + view.grid->tabsHeight();
        float y = defaultY;
        if (bottom - y - fixed < static_cast<float>(rows) * kGridCell) {
            y = std::max(std::min(margin, defaultY), bottom - fixed - static_cast<float>(rows) * kGridCell);
            y = std::min(y, defaultY);
        }
        const float available = std::max(0.0f, bottom - y - fixed);
        float cell = std::min(kGridCell, available / static_cast<float>(rows));
        int visible = rows;
        if (cell < kGridMinCell) {
            cell = kGridMinCell;
            visible = std::max(1, static_cast<int>(available / kGridMinCell));
        }
        cell = std::floor(cell);
        visible = std::max(visible, static_cast<int>(view.grid->commands().size()));
        y = std::round(y);
        layout.window = {x, y, windowWidth, nameHeight};
        layout.grid = {x, y + nameHeight + gap, windowWidth,
                       padY * 2.0f + view.grid->tabsHeight() + cell * static_cast<float>(visible)};
        if (view.padGap) {
            // Экранный геймпад у низа экрана: сетка — между крестовиной и кнопками, если там хватает места.
            const float left = std::max(x, std::ceil(view.padGap->first + gap));
            const float right = std::min(x + windowWidth, std::floor(view.padGap->second - gap));
            if (right - left >= kMinGridWidth) {
                layout.grid.x = left;
                layout.grid.width = right - left;
            }
        }
        layout.gridRows = visible;
        return layout;
    }

    // Набор: окно команд под окном имени; над высокой экранной клавиатурой — справа от него или (узкий экран) нигде:
    // «Готово» тогда — Enter клавиатуры.
    const float commandsWidth = std::min(kCommandsWidth, windowWidth);
    const float commandsHeight = kCommandRow * 2.0f + padY * 2.0f;
    const float stack = nameHeight + gap + commandsHeight;
    float y = defaultY;
    if (y + stack > bottom) {
        y = bottom - stack;
    }
    if (y >= kTightMargin) {
        y = std::round(y);
        layout.window = {x, y, windowWidth, nameHeight};
        layout.commands = {std::round((width - commandsWidth) / 2.0f), y + nameHeight + gap, commandsWidth,
                           commandsHeight};
        return layout;
    }
    y = std::round(std::clamp(bottom - nameHeight, kTightMargin, defaultY));
    const float besideWidth = std::min(kCommandsBeside, commandsWidth);
    if (windowWidth - besideWidth - gap >= kMinNameWidth) {
        layout.window = {x, y, windowWidth - besideWidth - gap, nameHeight};
        layout.commands = {x + windowWidth - besideWidth, y, besideWidth, commandsHeight};
    } else {
        layout.window = {x, y, windowWidth, nameHeight};
    }
    return layout;
}

input::TextArea drawNameInput(const UiPainter& painter, const NameInputView& view) {
    const NameInputLayout layout = layoutNameInput(painter, view);
    const float padX = painter.context().paddingX();
    const float padY = painter.context().paddingY();
    const RectF& window = layout.window;
    painter.frame(painter.toPixels(window));
    const float x = window.x;
    const float y = window.y;
    const float content = contentHeight();

    // Портрет слева (нет — подложка того же размера).
    const RectF portrait{x + padX, y + padY + std::round((content - kPortrait) / 2.0f), kPortrait, kPortrait};
    if (view.portrait != nullptr) {
        painter.image(*view.portrait, painter.toPixels(portrait));
    } else {
        painter.fill(painter.toPixels(portrait), {0.2f, 0.22f, 0.3f, 0.6f});
    }

    // Справа — заголовок, поле и счётчик букв «3/8».
    const float column = portrait.x + kPortrait + 20.0f;
    const float columnWidth = x + window.width - padX - column;
    const Color accent = painter.color("accent", colors::kAccent);
    const Color muted = painter.color("muted", colors::kMuted);
    painter.textIn(view.title, painter.toPixels({column, y + padY, columnWidth, kTitleRow}), detail::kFont, accent);
    input::TextArea fieldArea;
    const RectF fieldRect = painter.toPixels({column, y + padY + kTitleRow + 4.0f, columnWidth, kFieldHeight});
    if (view.field != nullptr) {
        fieldArea = view.field->draw(painter, fieldRect, 28.0f, view.composition, view.focused, view.caretTicks);
        const std::string counter =
            std::to_string(view.field->length()) + "/" + std::to_string(view.field->maxLength());
        painter.textIn(counter,
                       painter.toPixels({column, y + padY + kTitleRow + kFieldHeight + 8.0f, columnWidth, kCounterRow}),
                       detail::kSmallFont, muted, render::TextAlign::Right);
    }

    // Сетка букв (M16b) — окном под окном имени.
    if (view.grid != nullptr) {
        view.grid->setVisibleRows(layout.gridRows);
        painter.frame(painter.toPixels(layout.grid));
        const RectF inner{layout.grid.x + padX, layout.grid.y + padY, layout.grid.width - padX * 2.0f,
                          layout.grid.height - padY * 2.0f};
        view.grid->draw(painter, painter.toPixels(inner), view.gridLabels, view.pulse);
        return fieldArea;
    }

    // Окно команд.
    const RectF& commands = layout.commands;
    if (commands.width <= 0.0f) {
        return fieldArea;
    }
    painter.frame(painter.toPixels(commands));
    const Color text = painter.color("text", colors::kText);
    const std::string* labels[] = {&view.done, &view.reset};
    for (int i = 0; i < 2; ++i) {
        const RectF row = painter.toPixels({commands.x + std::round(padX / 2.0f),
                                            commands.y + padY + kCommandRow * static_cast<float>(i),
                                            commands.width - std::round(padX / 2.0f) * 2.0f, kCommandRow});
        if (i == view.selected) {
            painter.cursor(row, view.pulse);
        }
        const float inset = painter.px(16.0f);
        painter.textIn(*labels[i], {row.x + inset, row.y, row.width - inset * 2.0f, row.height}, detail::kFont, text);
    }
    return fieldArea;
}

namespace detail {

namespace {

enum class NameCommand { Done, Reset };

// Команды сетки букв по порядку колонки; «Клавиатура» — только где есть экранная клавиатура (телефон).
constexpr GridCommand kGridCommands[] = {GridCommand::Space,    GridCommand::Erase, GridCommand::Page,
                                         GridCommand::Keyboard, GridCommand::Reset, GridCommand::Done};

// Действия, нажатие которых показывает, каким устройством играют.
constexpr input::Action kDeviceActions[] = {
    input::Action::Up,     input::Action::Down, input::Action::Left, input::Action::Right,  input::Action::Ok,
    input::Action::Cancel, input::Action::Menu, input::Action::Dash, input::Action::PageUp, input::Action::PageDown};

// Без пробелов по краям (обычных и широкого U+3000 — японская раскладка).
std::string trimmed(std::string_view name) {
    constexpr std::string_view kWide = "\xE3\x80\x80";
    bool changed = true;
    while (changed && !name.empty()) {
        changed = false;
        if (name.front() == ' ') {
            name.remove_prefix(1);
            changed = true;
        } else if (name.starts_with(kWide)) {
            name.remove_prefix(kWide.size());
            changed = true;
        }
        if (!name.empty() && name.back() == ' ') {
            name.remove_suffix(1);
            changed = true;
        } else if (name.ends_with(kWide)) {
            name.remove_suffix(kWide.size());
            changed = true;
        }
    }
    return std::string(name);
}

class NameInputPage final : public Page {
public:
    // Строка подсказок (M16e): у сетки букв — свои действия; при наборе клавиши — у поля (пробел и буквы набирают),
    // команды экрана видны и так — строка пуста.
    void hints(const ScreenScene& screen, std::vector<HintItem>& out) const override {
        if (m_mode != NameInputMode::Grid) {
            return;
        }
        out.push_back(hint(screen, input::Action::Ok, "hint.select", "Выбрать"));
        out.push_back(hint(screen, input::Action::Cancel, "hint.erase", "Стереть"));
        out.push_back(hint(screen, input::Action::Menu, "hint.done", "Готово"));
        if (m_grid.pageCount() > 1) {
            out.push_back(hint(screen, {input::Action::PageUp, input::Action::PageDown}, "hint.page", "Страница"));
        }
    }

    explicit NameInputPage(data::NameInputCommand command) : m_command(command), m_field(command.maxLength) {}

    void update(ScreenScene& screen) override {
        input::Input& in = screen.ui().input;
        if (!m_text.active()) {
            start(screen, in);
            return;
        }
        if (followDevice(screen, in)) {
            return; // кнопка геймпада только показала сетку
        }
        if (m_field.apply(in.text().edits())) {
            m_editedAt = screen.ticks();
        }
        if (in.text().composition() != m_composition) {
            m_composition = in.text().composition();
            m_editedAt = screen.ticks(); // каретка видна сразу и во время составления IME
        }
        if (m_mode == NameInputMode::Grid) {
            updateGrid(screen, in);
            return;
        }
        if (in.isRepeated(input::Action::Up) || in.isRepeated(input::Action::Down)) {
            m_selected = 1 - m_selected;
            screen.playCursor();
        }
        if (in.isTriggered(input::Action::Cancel)) {
            // Отмена — имя прежнее.
            screen.playCancel();
            RCCFRG_LOG_INFO("ui", "Ввод имени: персонаж %d — отменён", m_command.actor);
            finish(screen);
            return;
        }
        if (!in.isTriggered(input::Action::Ok)) {
            return;
        }
        if (m_selected == static_cast<int>(NameCommand::Reset)) {
            reset(screen);
            m_selected = static_cast<int>(NameCommand::Done);
            return;
        }
        accept(screen);
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        NameInputView view;
        const data::ActorDef* def = screen.db().actor(m_command.actor);
        if (def != nullptr && !def->portrait.empty() && screen.env().image) {
            view.portrait = screen.env().image(def->portrait);
        }
        view.title = screen.term("menu.nameInput.title", "Введите имя");
        view.done = screen.term("menu.nameInput.done", "Готово");
        view.reset = screen.term("menu.nameInput.reset", "По умолчанию");
        view.field = &m_field;
        view.composition = m_composition;
        view.selected = m_selected;
        view.focused = m_text.active();
        view.caretTicks = screen.ticks() - std::min(m_editedAt, screen.ticks());
        view.pulse = screen.pulse();
        view.keyboardTop = screen.keyboardTop();
        view.padGap = screen.padGap();
        if (m_mode == NameInputMode::Grid) {
            view.grid = &m_grid;
            view.gridLabels = gridLabels(screen);
        }
        const input::TextArea area = drawNameInput(painter, view);
        if (m_text.active()) {
            screen.ui().input.setTextArea(area); // окно кандидатов IME — у поля
        }
    }

private:
    void start(ScreenScene& screen, input::Input& in) {
        m_field.setText(screen.actorName(m_command.actor));
        const data::ProjectDef& project = screen.env().game.project;
        m_grid.setPages(data::letterPages(project.controls, project.language));
        std::vector<GridCommand> commands;
        for (const GridCommand command : kGridCommands) {
            if (command != GridCommand::Keyboard || screen.ui().screenKeyboard) {
                commands.push_back(command);
            }
        }
        m_grid.setCommands(commands);
        m_mode = nameInputModeFor(in.lastDevice(), screen.ui().screenKeyboard, m_grid.pageCount() > 0);
        // Набор — с первого шага экрана сверху: контекст «текст» над «меню» экрана. Сетка прячет экранную клавиатуру.
        in.setTextOptions({input::TextKind::Name, m_mode == NameInputMode::Typing});
        m_text.enter(in, input::Context::Text);
        m_editedAt = screen.ticks();
        logMode();
    }

    // Способ ввода — по устройству, которым нажали: клавиатура — набор, геймпад и экранный геймпад — сетка. На телефоне
    // экранную клавиатуру, спрятанную игроком, сменяет сетка. true — шаг ушёл на смену набора на сетку.
    bool followDevice(ScreenScene& screen, input::Input& in) {
        const bool shown = in.text().screenKeyboardShown();
        const bool keyboardHidden = m_keyboardShown && !shown;
        m_keyboardShown = shown;
        if (m_grid.pageCount() == 0) {
            return false;
        }
        if (keyboardHidden && m_mode == NameInputMode::Typing && screen.ui().screenKeyboard) {
            setMode(in, NameInputMode::Grid);
            return true;
        }
        // Набранный текст — всегда клавиатура (на телефоне — экранная).
        const bool typed = !in.text().edits().empty();
        const bool acted = typed || std::any_of(std::begin(kDeviceActions), std::end(kDeviceActions),
                                                [&in](input::Action action) { return in.isTriggered(action); });
        if (!acted) {
            return false;
        }
        if (typed || in.lastDevice() == input::Device::Keyboard) {
            if (m_mode == NameInputMode::Grid) {
                setMode(in, NameInputMode::Typing); // и набранное в этом шаге — в поле
            }
            return false;
        }
        if (m_mode == NameInputMode::Typing) {
            setMode(in, NameInputMode::Grid);
            return true;
        }
        return false;
    }

    void setMode(input::Input& in, NameInputMode mode) {
        if (mode == m_mode) {
            return;
        }
        m_mode = mode;
        in.setTextOptions({input::TextKind::Name, mode == NameInputMode::Typing});
        logMode();
    }

    void logMode() const {
        RCCFRG_LOG_INFO("ui", "Ввод имени: %s", m_mode == NameInputMode::Grid ? "сетка букв" : "набор с клавиатуры");
    }

    void updateGrid(ScreenScene& screen, input::Input& in) {
        const GridStep step = m_grid.update(in);
        if (step.moved) {
            screen.playCursor();
        }
        switch (step.event) {
        case GridEvent::None:
            break;
        case GridEvent::Letter:
            insert(screen, step.letter);
            break;
        case GridEvent::Space:
            insert(screen, " ");
            break;
        case GridEvent::Erase:
            if (m_field.apply(input::TextEdit{input::TextEditKind::Backspace, {}})) {
                screen.playCancel();
                m_editedAt = screen.ticks();
            } else {
                screen.playError(); // стирать нечего
            }
            break;
        case GridEvent::Keyboard:
            screen.playOk();
            setMode(in, NameInputMode::Typing);
            break;
        case GridEvent::Reset:
            reset(screen);
            break;
        case GridEvent::Done:
            accept(screen);
            break;
        }
    }

    // Буква из сетки — у каретки; поле заполнено — курсор на «Готово».
    void insert(ScreenScene& screen, const std::string& letter) {
        if (!m_field.apply(input::TextEdit{input::TextEditKind::Insert, letter})) {
            screen.playError(); // предел длины
            return;
        }
        screen.playOk();
        m_editedAt = screen.ticks();
        if (m_field.length() >= m_field.maxLength()) {
            m_grid.selectCommand(GridCommand::Done);
        }
    }

    void reset(ScreenScene& screen) {
        screen.playOk();
        m_field.setText(defaultName(screen));
        m_editedAt = screen.ticks();
    }

    void accept(ScreenScene& screen) {
        const std::string name = trimmed(m_field.text());
        if (name.empty()) {
            screen.playError(); // пустое имя не принимается
            return;
        }
        screen.playOk();
        // Имя как в базе данных — не своё: оно и дальше идёт за переводом строк.
        screen.env().state.setActorName(m_command.actor, name == defaultName(screen) ? std::string() : name);
        RCCFRG_LOG_INFO("ui", "Ввод имени: персонаж %d — «%s»", m_command.actor, name.c_str());
        core::events().enqueue(gameplay::TextEntered{m_command.actor, name}); // плагинам — на этом шаге игры (M16d)
        finish(screen);
    }

    [[nodiscard]] static GridLabels gridLabels(const ScreenScene& screen) {
        GridLabels labels;
        const auto at = [&labels](GridCommand command) -> std::string& {
            return labels.commands[static_cast<std::size_t>(command)];
        };
        at(GridCommand::Space) = screen.term("menu.nameInput.space", "Пробел");
        at(GridCommand::Erase) = screen.term("menu.nameInput.erase", "Стереть");
        at(GridCommand::Page) = screen.term("menu.nameInput.page", "Страница");
        at(GridCommand::Keyboard) = screen.term("menu.nameInput.keyboard", "Клавиатура");
        at(GridCommand::Reset) = screen.term("menu.nameInput.reset", "По умолчанию");
        at(GridCommand::Done) = screen.term("menu.nameInput.done", "Готово");
        return labels;
    }

    [[nodiscard]] std::string defaultName(const ScreenScene& screen) const {
        const data::ActorDef* def = screen.db().actor(m_command.actor);
        return def != nullptr ? screen.text(def->name) : std::string();
    }

    void finish(ScreenScene& screen) {
        m_text.leave(); // буквы больше не набираются: экран гаснет
        screen.close();
    }

    data::NameInputCommand m_command;
    TextField m_field;
    LetterGrid m_grid;
    NameInputMode m_mode = NameInputMode::Typing;
    input::ContextScope m_text;
    input::TextComposition m_composition;
    int m_selected = static_cast<int>(NameCommand::Done);
    std::uint64_t m_editedAt = 0;
    bool m_keyboardShown = false; // экранная клавиатура была видна в прошлом шаге
};

class NameInputScene final : public ScreenScene {
public:
    NameInputScene(const ScreenEnv& env, data::NameInputCommand command) : ScreenScene(env) {
        m_closeOnMenu = false;
        pushPage(std::make_unique<NameInputPage>(command));
    }
};

} // namespace

} // namespace detail

std::unique_ptr<scene::Scene> createNameInputScene(const ScreenEnv& env, data::NameInputCommand command) {
    if (env.game.database.actor(command.actor) == nullptr) {
        RCCFRG_LOG_WARN("ui", "Ввод имени: персонажа %d нет в базе данных", command.actor);
        return nullptr;
    }
    command.maxLength = std::clamp(command.maxLength, 1, data::kMaxNameLength);
    RCCFRG_LOG_INFO("ui", "Ввод имени: персонаж %d, до %d букв", command.actor, command.maxLength);
    return std::make_unique<detail::NameInputScene>(env, command);
}

} // namespace rccfrg::ui
