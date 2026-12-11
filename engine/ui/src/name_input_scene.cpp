// Экран «Ввод имени» (M16a, команда "name-input"): портрет, поле с именем персонажа, «Готово» и «По умолчанию».

#include "screen_base.hpp"

#include <rccfrg/core/log.hpp>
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

} // namespace

input::TextArea drawNameInput(const UiPainter& painter, const NameInputView& view) {
    const render::UiArea& area = painter.area();
    const float width = area.logicalWidth();
    const float height = area.logicalHeight();
    const float padX = painter.context().paddingX();
    const float padY = painter.context().paddingY();
    const float windowWidth = std::min(width - detail::kMargin * 2.0f, kMaxWidth);
    const float x = std::round((width - windowWidth) / 2.0f);
    const float y = std::round(std::max(detail::kMargin, height * 0.1f));
    const float contentHeight = std::max(kPortrait, kTitleRow + kFieldHeight + kCounterRow + 8.0f);
    const RectF window{x, y, windowWidth, contentHeight + padY * 2.0f};
    painter.frame(painter.toPixels(window));

    // Портрет слева (нет — подложка того же размера).
    const RectF portrait{x + padX, y + padY + std::round((contentHeight - kPortrait) / 2.0f), kPortrait, kPortrait};
    if (view.portrait != nullptr) {
        painter.image(*view.portrait, painter.toPixels(portrait));
    } else {
        painter.fill(painter.toPixels(portrait), {0.2f, 0.22f, 0.3f, 0.6f});
    }

    // Справа — заголовок, поле и счётчик букв «3/8».
    const float column = portrait.x + kPortrait + 20.0f;
    const float columnWidth = x + windowWidth - padX - column;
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

    // Окно команд под окном имени, посередине.
    const float commandsWidth = std::min(kCommandsWidth, windowWidth);
    const RectF commands{std::round((width - commandsWidth) / 2.0f), window.y + window.height + detail::kGap,
                         commandsWidth, kCommandRow * 2.0f + padY * 2.0f};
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
    explicit NameInputPage(data::NameInputCommand command) : m_command(command), m_field(command.maxLength) {}

    void update(ScreenScene& screen) override {
        input::Input& in = screen.ui().input;
        if (!m_text.active()) {
            // Набор — с первого шага экрана сверху: контекст «текст» над «меню» экрана.
            m_field.setText(screen.actorName(m_command.actor));
            m_text.enter(in, input::Context::Text);
            m_editedAt = screen.ticks();
            return;
        }
        if (m_field.apply(in.text().edits())) {
            m_editedAt = screen.ticks();
        }
        if (in.text().composition() != m_composition) {
            m_composition = in.text().composition();
            m_editedAt = screen.ticks(); // каретка видна сразу и во время составления IME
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
            screen.playOk();
            m_field.setText(defaultName(screen));
            m_editedAt = screen.ticks();
            m_selected = static_cast<int>(NameCommand::Done);
            return;
        }
        const std::string name = trimmed(m_field.text());
        if (name.empty()) {
            screen.playError(); // пустое имя не принимается
            return;
        }
        screen.playOk();
        // Имя как в базе данных — не своё: оно и дальше идёт за переводом строк.
        screen.env().state.setActorName(m_command.actor, name == defaultName(screen) ? std::string() : name);
        RCCFRG_LOG_INFO("ui", "Ввод имени: персонаж %d — «%s»", m_command.actor, name.c_str());
        finish(screen);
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
        const input::TextArea area = drawNameInput(painter, view);
        if (m_text.active()) {
            screen.ui().input.setTextArea(area); // окно кандидатов IME — у поля
        }
    }

private:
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
    input::ContextScope m_text;
    input::TextComposition m_composition;
    int m_selected = static_cast<int>(NameCommand::Done);
    std::uint64_t m_editedAt = 0;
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
