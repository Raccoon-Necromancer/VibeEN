// Слоты сохранений, подтверждение, настройки, экран сохранения и титул.

#include "screen_base.hpp"

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/ui/virtual_gamepad.hpp>

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::ui {

namespace detail {
namespace {

using render::Color;
using render::RectF;

// «29.11.2026 14:50» по местному времени.
std::string formatSavedAt(std::int64_t seconds) {
    SDL_DateTime time{};
    if (!SDL_TimeToDateTime(static_cast<SDL_Time>(seconds) * SDL_NS_PER_SECOND, &time, true)) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%02d.%02d.%04d %02d:%02d", time.day, time.month, time.year, time.hour,
                  time.minute);
    return text;
}

// --- подтверждение ------------------------------------------------------------------------

class ConfirmPage final : public Page {
public:
    ConfirmPage(std::string question, std::function<void(ScreenScene&)> onYes)
        : m_question(std::move(question)), m_onYes(std::move(onYes)) {}

    [[nodiscard]] bool overlay() const override { return true; }

    void update(ScreenScene& screen) override {
        layout(screen);
        const ListResult result = m_answers.update(screen, true);
        if (result.event == ListEvent::Ok) {
            if (m_answers.index() == 0) {
                screen.playOk();
                screen.popPage();
                m_onYes(screen);
            } else {
                screen.playCancel();
                screen.popPage();
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        screen.drawBacking(painter, m_window);
        const RectF frame = painter.toPixels(m_window);
        painter.frame(frame);
        const float padX = painter.px(screen.ui().paddingX());
        const float padY = painter.px(screen.ui().paddingY());
        painter.text(m_question, frame.x + padX, frame.y + padY, kFont, screen.ui().color("text", colors::kText));
        const Color text = screen.ui().color("text", colors::kText);
        m_answers.draw(painter, screen, true, [&](int index, const RectF& rect) {
            painter.textIn(index == 0 ? screen.term("menu.yes", "Да") : screen.term("menu.no", "Нет"), rect, kFont,
                           text, render::TextAlign::Center);
        });
    }

private:
    void layout(const ScreenScene& screen) {
        const float width = std::min(560.0f, screen.width() - kMargin * 2.0f);
        const float questionHeight = 44.0f;
        const float answers = screen.windowHeight(1);
        const float height = questionHeight + screen.ui().paddingY() + answers;
        m_window = {std::round((screen.width() - width) / 2.0f), std::round((screen.height() - height) / 2.0f), width,
                    height};
        const int index = std::max(0, m_answers.index());
        m_answers.layout(screen, {m_window.x, m_window.y + questionHeight + screen.ui().paddingY(), width, answers}, 2,
                         kRow, 2);
        if (m_initialized) {
            m_answers.restoreIndex(index);
        } else {
            m_answers.setIndex(1); // по умолчанию — «Нет»: случайное нажатие ничего не испортит
            m_initialized = true;
        }
    }

    std::string m_question;
    std::function<void(ScreenScene&)> m_onYes;
    RectF m_window;
    ListWindow m_answers;
    bool m_initialized = false;
};

// --- слоты --------------------------------------------------------------------------------

class SlotPage final : public Page {
public:
    SlotPage(bool save, bool closeAfterSave) : m_save(save), m_closeAfterSave(closeAfterSave) {}

    void update(ScreenScene& screen) override {
        refresh(screen);
        layout(screen);
        const ListResult result = m_slots.update(screen, true);
        if (result.event == ListEvent::Ok && m_slots.index() >= 0) {
            choose(screen, m_slots.index());
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void resume(ScreenScene& screen) override {
        m_loaded = false; // после подтверждения слот мог измениться
        refresh(screen);
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        refresh(screen);
        layout(screen);
        screen.drawHelp(painter, m_help,
                        m_save ? screen.term("save.saveHelp", "Куда сохранить игру?")
                               : screen.term("save.loadHelp", "Какое сохранение загрузить?"),
                        1);
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        m_slots.draw(painter, screen, true, [&](int slot, const RectF& rect) {
            const bool enabled = !(m_save && slot == gameplay::SaveStore::kAutosave);
            const float inset = painter.px(12.0f);
            const std::optional<gameplay::SaveHeader>& header = m_headers[static_cast<std::size_t>(slot)];
            // Миниатюра (M13a) — слева, 16:9 во всю высоту строки; у старого сохранения — пустая рамка.
            const float thumbHeight = std::round(rect.height - inset);
            const float thumbWidth = std::round(thumbHeight * static_cast<float>(gameplay::kThumbnailWidth) /
                                                static_cast<float>(gameplay::kThumbnailHeight));
            const RectF thumb{rect.x + inset, std::round(rect.y + inset / 2.0f), thumbWidth, thumbHeight};
            drawThumbnail(painter, screen, slot, header ? &*header : nullptr, thumb);
            const float left = thumb.x + thumb.width + inset;
            const float line = std::round((rect.height - inset) / 2.0f);
            const RectF top{left, rect.y + inset / 2.0f, rect.x + rect.width - inset - left, line};
            const RectF bottom{top.x, top.y + line, top.width, line};
            const std::string name = slot == gameplay::SaveStore::kAutosave
                                         ? screen.term("save.auto", "Автосохранение")
                                         : screen.term("save.slot", "Слот") + " " + std::to_string(slot);
            const float nameWidth = std::round(top.width * 0.3f);
            painter.textIn(name, {top.x, top.y, nameWidth, top.height}, kFont, enabled ? accent : colors::kDisabled);
            if (!header) {
                painter.textIn(screen.term("save.empty", "— пусто —"),
                               {top.x + nameWidth, top.y, top.width, top.height}, kSmallFont, colors::kDisabled);
                return;
            }
            painter.textIn(header->mapName, {top.x + nameWidth, top.y, top.width - nameWidth, top.height}, kFont,
                           enabled ? text : colors::kDisabled);
            painter.textIn(gameplay::formatPlayTime(header->playFrames), top, kSmallFont, muted,
                           render::TextAlign::Right);
            painter.textIn(formatSavedAt(header->savedAt),
                           {bottom.x + nameWidth, bottom.y, bottom.width, bottom.height}, kSmallFont, muted);
            // Партия: маленькие портреты справа снизу.
            const float size = std::min(bottom.height, painter.px(40.0f));
            float x = bottom.x + bottom.width - size;
            for (auto it = header->party.rbegin(); it != header->party.rend(); ++it) {
                const data::ActorDef* actor = screen.db().actor(*it);
                const render::Texture* portrait = actor != nullptr && !actor->portrait.empty() && screen.env().image
                                                      ? screen.env().image(actor->portrait)
                                                      : nullptr;
                if (portrait != nullptr) {
                    painter.image(*portrait, {x, std::round(bottom.y + (bottom.height - size) / 2.0f), size, size});
                    x -= size + painter.px(6.0f);
                }
            }
        });
    }

private:
    // Миниатюра слота в рамке; старое сохранение без миниатюры — рамка и тире, пустой слот — ничего.
    static void drawThumbnail(const UiPainter& painter, ScreenScene& screen, int slot,
                              const gameplay::SaveHeader* header, const RectF& rect) {
        if (header == nullptr) {
            return;
        }
        painter.fill(rect, {0.0f, 0.0f, 0.0f, 0.35f});
        const render::Texture* texture = screen.snapshots() != nullptr
                                             ? screen.snapshots()->slotTexture(painter.renderer(), slot, *header)
                                             : nullptr;
        if (texture != nullptr) {
            painter.image(*texture, rect);
        } else {
            painter.textIn("—", rect, kSmallFont, colors::kDisabled, render::TextAlign::Center);
        }
        const float line = std::max(1.0f, std::round(painter.px(1.5f)));
        const Color border = screen.ui().color("muted", colors::kMuted);
        painter.fill({rect.x, rect.y, rect.width, line}, border);
        painter.fill({rect.x, rect.y + rect.height - line, rect.width, line}, border);
        painter.fill({rect.x, rect.y, line, rect.height}, border);
        painter.fill({rect.x + rect.width - line, rect.y, line, rect.height}, border);
    }

    void refresh(ScreenScene& screen) {
        if (m_loaded || screen.env().flow == nullptr) {
            return;
        }
        const gameplay::SaveStore& saves = screen.env().flow->saves();
        m_headers.assign(static_cast<std::size_t>(saves.slots()) + 1, std::nullopt);
        for (int slot = 0; slot <= saves.slots(); ++slot) {
            m_headers[static_cast<std::size_t>(slot)] = saves.header(slot);
        }
        m_loaded = true;
    }

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_help = {kMargin, kMargin, width, screen.windowHeight(1, 34.0f)};
        const float top = m_help.y + m_help.height + kGap;
        const int index = m_slots.index();
        m_slots.layout(screen, {kMargin, top, width, screen.height() - top - kMargin},
                       static_cast<int>(m_headers.size()), 96.0f);
        if (index >= 0) {
            m_slots.restoreIndex(index);
        } else if (m_save) {
            m_slots.setIndex(1); // сохранять — не в автосохранение
        }
    }

    void choose(ScreenScene& screen, int slot) {
        GameFlow* flow = screen.env().flow;
        const bool exists = m_headers[static_cast<std::size_t>(slot)].has_value();
        if (!m_save) {
            if (!exists || flow == nullptr) {
                screen.playError();
                return;
            }
            screen.playOk();
            if (!flow->loadGame(slot)) {
                screen.playError();
            }
            return;
        }
        if (slot == gameplay::SaveStore::kAutosave || flow == nullptr) {
            screen.playError();
            return;
        }
        if (exists) {
            screen.playOk();
            screen.pushPage(makeConfirmPage(screen.term("save.overwrite", "Перезаписать") + " " +
                                                screen.term("save.slot", "Слот") + " " + std::to_string(slot) + "?",
                                            [this, slot](ScreenScene& s) { write(s, slot); }));
            return;
        }
        write(screen, slot);
    }

    void write(ScreenScene& screen, int slot) {
        if (!screen.env().flow->saveGame(slot)) {
            screen.playError();
            return;
        }
        screen.playOk();
        m_loaded = false;
        if (m_closeAfterSave) {
            screen.close();
        }
    }

    bool m_save;
    bool m_closeAfterSave;
    bool m_loaded = false;
    std::vector<std::optional<gameplay::SaveHeader>> m_headers;
    RectF m_help;
    ListWindow m_slots;
};

// --- расположение экранного геймпада ------------------------------------------------------

// Правка расположения экранного геймпада (решение 6 M8): геймпад поверх затемнённого экрана; элемент
// (крестовина, каждая кнопка, «≡») перетаскивается пальцем, размер выбранного — «−» и «+» (×0,6…×1,6),
// «Сбросить» — все места и размеры по умолчанию, «Готово», «действие» или «отмена» — закрыть. Касания
// здесь приходят не через экранный геймпад, а напрямую (Input::editTouch); ←/→ — выбрать элемент,
// ↑/↓ — его размер (клавиатура и геймпад).
class PadLayoutPage final : public Page {
public:
    PadLayoutPage() = default;
    PadLayoutPage(const PadLayoutPage&) = delete;
    PadLayoutPage& operator=(const PadLayoutPage&) = delete;
    ~PadLayoutPage() override {
        // Экран могли закрыть целиком («меню»): правка кончается вместе со страницей.
        if (m_input != nullptr) {
            m_input->setVirtualPadEditing(false);
        }
    }

    void update(ScreenScene& screen) override {
        VirtualGamepad* pad = screen.ui().virtualGamepad;
        GameFlow* flow = screen.env().flow;
        if (pad == nullptr || flow == nullptr) {
            screen.popPage();
            return;
        }
        if (m_input == nullptr) {
            // Касание или нажатие, которое открыло правку, ей не принадлежит.
            m_input = &screen.ui().input;
            m_input->setVirtualPadEditing(true);
            return;
        }
        layout(screen);
        const input::Input& in = *m_input;
        data::VirtualGamepadSettings& settings = flow->settings().virtualGamepad;
        if (in.isTriggered(input::Action::Ok) || in.isTriggered(input::Action::Cancel)) {
            finish(screen);
            return;
        }
        if (in.isRepeated(input::Action::Left) || in.isRepeated(input::Action::Right)) {
            const int step = in.isRepeated(input::Action::Right) ? 1 : -1;
            const int count = static_cast<int>(input::kPadElementCount);
            m_selected = m_selected < 0 ? (step > 0 ? 0 : count - 1) : (m_selected + step + count) % count;
            screen.playCursor();
        } else if (in.isRepeated(input::Action::Up)) {
            resize(screen, settings, +1);
        } else if (in.isRepeated(input::Action::Down)) {
            resize(screen, settings, -1);
        }

        const input::EditTouch& touch = in.editTouch();
        if (touch.triggered) {
            m_dragging = false;
            switch (buttonAt(screen, touch.x, touch.y)) {
            case Button::Minus:
                resize(screen, settings, -1);
                break;
            case Button::Plus:
                resize(screen, settings, +1);
                break;
            case Button::Reset:
                settings.elements = {};
                screen.playOk();
                break;
            case Button::Done:
                finish(screen);
                return;
            case Button::None:
                grab(screen, *pad, settings, touch.x, touch.y);
                break;
            }
        } else if (m_dragging && touch.pressed) {
            drag(*pad, settings, touch.x, touch.y);
        }
        if (!touch.pressed || touch.released) {
            m_dragging = false;
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        VirtualGamepad* pad = screen.ui().virtualGamepad;
        GameFlow* flow = screen.env().flow;
        if (pad == nullptr || flow == nullptr) {
            return;
        }
        render::Renderer& renderer = painter.renderer();
        const render::PixelRect& output = renderer.viewport().output;
        renderer.drawRect({0.0f, 0.0f, static_cast<float>(output.width), static_cast<float>(output.height)},
                          {0.0f, 0.0f, 0.0f, 0.55f * painter.opacity()});
        const data::VirtualGamepadSettings& settings = flow->settings().virtualGamepad;
        const input::PadLayout layout = pad->layout(settings);
        // Элементы видно и при большой прозрачности.
        const float opacity = std::max(0.6f, virtualGamepadOpacity(settings.transparency, false)) * painter.opacity();
        for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
            pad->drawElement(renderer, static_cast<input::PadElement>(i), layout[i], opacity,
                             m_dragging && static_cast<int>(i) == m_selected, {}, static_cast<int>(i) == m_selected);
        }

        screen.drawBacking(painter, m_panel);
        painter.frame(painter.toPixels(m_panel));
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        painter.textIn(screen.term("options.padLayoutEditHelp", "Перетащите кнопку пальцем. «−» и «+» — её размер."),
                       painter.toPixels(m_helpRow), kSmallFont, text, render::TextAlign::Center);
        const bool selected = m_selected >= 0;
        painter.button(painter.toPixels(m_minus), "−", kTitleFont);
        painter.button(painter.toPixels(m_plus), "+", kTitleFont);
        std::string scale = "—";
        if (selected) {
            char value[16];
            std::snprintf(value, sizeof(value), "×%.1f", settings.elements[static_cast<std::size_t>(m_selected)].scale);
            scale = value;
        }
        painter.textIn(scale, painter.toPixels(m_value), kFont, selected ? text : muted, render::TextAlign::Center);
        painter.button(painter.toPixels(m_reset), screen.term("options.padReset", "Сбросить"), kFont);
        painter.button(painter.toPixels(m_done), screen.term("options.padDone", "Готово"), kFont);
    }

private:
    enum class Button { None, Minus, Plus, Reset, Done };

    void finish(ScreenScene& screen) {
        screen.playOk();
        screen.env().flow->storeSettings();
        m_input->setVirtualPadEditing(false);
        m_input = nullptr;
        screen.popPage();
    }

    void resize(ScreenScene& screen, data::VirtualGamepadSettings& settings, int delta) {
        if (m_selected < 0) {
            screen.playError();
            return;
        }
        double& scale = settings.elements[static_cast<std::size_t>(m_selected)].scale;
        const double next = std::clamp(std::round(scale * 10.0 + delta) / 10.0, 0.6, 1.6);
        if (next == scale) {
            screen.playError();
            return;
        }
        scale = next;
        screen.playCursor();
    }

    // Палец лёг на элемент — выбрать и тащить; мимо элементов — выбор остаётся.
    void grab(ScreenScene& screen, const VirtualGamepad& pad, const data::VirtualGamepadSettings& settings, float x,
              float y) {
        const input::PadLayout layout = pad.layout(settings);
        int best = -1;
        float bestRatio = 1.15f;
        for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
            const input::PadCircle& circle = layout[i];
            const float ratio = std::hypot(x - circle.x, y - circle.y) / std::max(1.0f, circle.radius);
            if (ratio <= bestRatio) {
                bestRatio = ratio;
                best = static_cast<int>(i);
            }
        }
        if (best < 0) {
            return;
        }
        if (best != m_selected) {
            screen.playCursor();
        }
        m_selected = best;
        m_dragging = true;
        const input::PadCircle& circle = layout[static_cast<std::size_t>(best)];
        m_offsetX = circle.x - x;
        m_offsetY = circle.y - y;
    }

    void drag(const VirtualGamepad& pad, data::VirtualGamepadSettings& settings, float x, float y) const {
        const render::PixelRect& bounds = pad.screen().bounds;
        if (m_selected < 0 || bounds.width <= 0 || bounds.height <= 0) {
            return;
        }
        // Место — середина элемента в долях области вывода; элемент целиком на экране.
        const float radius = pad.layout(settings)[static_cast<std::size_t>(m_selected)].radius;
        const float left = static_cast<float>(bounds.x);
        const float top = static_cast<float>(bounds.y);
        const float width = static_cast<float>(bounds.width);
        const float height = static_cast<float>(bounds.height);
        const float centerX = std::clamp(x + m_offsetX, left + std::min(radius, width / 2.0f),
                                         left + width - std::min(radius, width / 2.0f));
        const float centerY = std::clamp(y + m_offsetY, top + std::min(radius, height / 2.0f),
                                         top + height - std::min(radius, height / 2.0f));
        data::PadPlacement& placement = settings.elements[static_cast<std::size_t>(m_selected)];
        placement.x = std::clamp(static_cast<double>((centerX - left) / width), 0.0, 1.0);
        placement.y = std::clamp(static_cast<double>((centerY - top) / height), 0.0, 1.0);
    }

    // Кнопка правки под точкой окна (пиксели окна → лп интерфейса).
    [[nodiscard]] Button buttonAt(const ScreenScene& screen, float windowX, float windowY) const {
        const VirtualGamepad* pad = screen.ui().virtualGamepad;
        const render::UiArea& area = screen.area();
        if (pad == nullptr || area.unit <= 0.0f) {
            return Button::None;
        }
        const render::PixelRect& output = pad->screen().bounds;
        const float x = (windowX - static_cast<float>(output.x) - area.x) / area.unit;
        const float y = (windowY - static_cast<float>(output.y) - area.y) / area.unit;
        const auto inside = [x, y](const RectF& rect) {
            return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
        };
        if (inside(m_minus)) {
            return Button::Minus;
        }
        if (inside(m_plus)) {
            return Button::Plus;
        }
        if (inside(m_reset)) {
            return Button::Reset;
        }
        return inside(m_done) ? Button::Done : Button::None;
    }

    // Окно с подсказкой и кнопками — посередине экрана: элементы по умолчанию стоят по углам.
    void layout(const ScreenScene& screen) {
        const float width = std::min(840.0f, screen.width() - kMargin * 2.0f);
        const float padX = screen.ui().paddingX();
        const float padY = screen.ui().paddingY();
        const float helpHeight = 44.0f;
        const float buttonHeight = 64.0f;
        const float height = padY * 2.0f + helpHeight + 12.0f + buttonHeight;
        m_panel = {std::round((screen.width() - width) / 2.0f), std::round((screen.height() - height) / 2.0f), width,
                   height};
        const float x = m_panel.x + padX;
        const float inner = width - padX * 2.0f;
        m_helpRow = {x, m_panel.y + padY, inner, helpHeight};
        // − значение + | Сбросить | Готово: доли 1 : 1,2 : 1 : 2,4 : 2,4, между кнопками — 14 лп.
        constexpr float kGapLp = 14.0f;
        const float unit = (inner - kGapLp * 3.0f) / 8.0f;
        const float y = m_helpRow.y + helpHeight + 12.0f;
        m_minus = {x, y, unit, buttonHeight};
        m_value = {x + unit, y, unit * 1.2f, buttonHeight};
        m_plus = {m_value.x + m_value.width, y, unit, buttonHeight};
        m_reset = {m_plus.x + unit + kGapLp * 2.0f, y, unit * 2.4f, buttonHeight};
        m_done = {m_reset.x + m_reset.width + kGapLp, y, unit * 2.4f, buttonHeight};
    }

    input::Input* m_input = nullptr; // правка включена
    int m_selected = -1;
    bool m_dragging = false;
    float m_offsetX = 0.0f; // от пальца до середины элемента
    float m_offsetY = 0.0f;
    RectF m_panel;
    RectF m_helpRow;
    RectF m_minus;
    RectF m_value;
    RectF m_plus;
    RectF m_reset;
    RectF m_done;
};

// --- настройки ----------------------------------------------------------------------------

class SettingsPage final : public Page {
public:
    void hints(const ScreenScene& screen, std::vector<HintItem>& out) const override {
        out.push_back(hint(screen, {input::Action::Left, input::Action::Right}, "hint.change", "Изменить"));
        out.push_back(hint(screen, input::Action::Cancel, "hint.back", "Назад"));
    }

    void update(ScreenScene& screen) override {
        layout(screen);
        GameFlow* flow = screen.env().flow;
        if (flow == nullptr) {
            screen.popPage();
            return;
        }
        const input::Input& in = screen.input();
        const ListResult result = m_rows.update(screen, true);
        const Row row = rowAt(m_rows.index());
        if (in.isRepeated(input::Action::Left)) {
            change(screen, row, -1);
        } else if (in.isRepeated(input::Action::Right)) {
            change(screen, row, +1);
        } else if (result.event == ListEvent::Ok) {
            change(screen, row, +1, true);
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            flow->storeSettings();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        GameFlow* flow = screen.env().flow;
        if (flow == nullptr) {
            return;
        }
        const data::Settings& settings = flow->settings();
        screen.drawHelp(painter, m_help, help(screen, rowAt(m_rows.index())), 1);
        const Color text = screen.ui().color("text", colors::kText);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        m_rows.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const Row row = rowAt(index);
            const float inset = painter.px(12.0f);
            painter.textIn(name(screen, row), {rect.x + inset, rect.y, rect.width, rect.height}, kFont, text);
            // ← значение →: стрелки меняют значение; у строки под курсором они ярче. У «расположения» и
            // «управления» значений нет — их открывает «действие».
            const RectF left = painter.toPixels(arrowRect(screen, index, false));
            const RectF right = painter.toPixels(arrowRect(screen, index, true));
            if (row != PadLayout && row != Recording && row != Controls) {
                const Color arrows = index == m_rows.index() ? accent : muted;
                painter.textIn("←", left, kFont, arrows, render::TextAlign::Center);
                painter.textIn("→", right, kFont, arrows, render::TextAlign::Center);
            }
            const RectF value{left.x + left.width, rect.y, right.x - left.x - left.width, rect.height};
            painter.textIn(valueText(screen, settings, row), value, kFont, text, render::TextAlign::Center);
        });
    }

private:
    enum Row {
        Master,
        Music,
        Ambience,
        Jingle,
        Sound,
        AlwaysDash,
        BattleSpeed,
        AutoBattle,
        UiScale,
        Effects,
        Controls,
        Hints,
        Rumble,
        PadSize,
        PadTransparency,
        PadLayout,
        Recording,
        Debug
    };

    // Строки по порядку: строки экранного геймпада — только там, где он есть (телефон, --virtual-gamepad); строк
    // выключенных возможностей (M14b) нет: бега, боя, эффектов (частицы, погода, эффекты экрана, свет — все
    // выключены), панели отладки.
    [[nodiscard]] static std::vector<Row> rows(const ScreenScene& screen) {
        const data::Features& features = screen.env().game.project.features;
        std::vector<Row> result = {Master, Music, Ambience, Jingle, Sound}; // громкость шин, как в MZ (M15a)
        if (features.dash) {
            result.push_back(AlwaysDash);
        }
        if (features.battle) {
            result.insert(result.end(), {BattleSpeed, AutoBattle});
        }
        result.push_back(UiScale);
        if (features.particles || features.weather || features.screenEffects || features.lighting) {
            result.push_back(Effects);
        }
        result.push_back(Controls); // раскладка игрока (M16d)
        result.insert(result.end(), {Hints, Rumble}); // подсказки кнопок и вибрация (M16e)
        if (screen.ui().virtualGamepad != nullptr) {
            result.insert(result.end(), {PadSize, PadTransparency, PadLayout});
        }
        if (const GameFlow* flow = screen.env().flow; flow != nullptr && flow->recordingExport()) {
            result.push_back(Recording); // запись ввода собранной игры (M16c)
        }
        if (screen.ui().debugPanel) {
            result.push_back(Debug);
        }
        return result;
    }

    [[nodiscard]] Row rowAt(int index) const {
        return index >= 0 && static_cast<std::size_t>(index) < m_order.size() ? m_order[static_cast<std::size_t>(index)]
                                                                              : Debug;
    }

    static std::string name(const ScreenScene& screen, Row row) {
        switch (row) {
        case Master:
            return screen.term("options.master", "Общая громкость");
        case Music:
            return screen.term("options.music", "Музыка");
        case Ambience:
            return screen.term("options.ambience", "Фон");
        case Jingle:
            return screen.term("options.jingle", "Джинглы");
        case Sound:
            return screen.term("options.sound", "Звуки");
        case AlwaysDash:
            return screen.term("options.alwaysDash", "Всегда бежать");
        case BattleSpeed:
            return screen.term("options.battleSpeed", "Скорость боя");
        case AutoBattle:
            return screen.term("options.autoBattle", "Автобой");
        case UiScale:
            return screen.term("options.uiScale", "Масштаб интерфейса");
        case Effects:
            return screen.term("options.effects", "Качество эффектов");
        case Controls:
            return screen.term("options.controls", "Управление");
        case Hints:
            return screen.term("options.buttonHints", "Подсказки кнопок");
        case Rumble:
            return screen.term("options.vibration", "Вибрация");
        case PadSize:
            return screen.term("options.padSize", "Экранный геймпад: размер");
        case PadTransparency:
            return screen.term("options.padTransparency", "Экранный геймпад: прозрачность");
        case PadLayout:
            return screen.term("options.padLayout", "Экранный геймпад: расположение");
        case Recording:
            return screen.term("options.recording", "Сохранить запись…");
        default:
            return screen.term("options.debug", "Панель отладки");
        }
    }

    static std::string help(const ScreenScene& screen, Row row) {
        switch (row) {
        case Master:
        case Music:
        case Ambience:
        case Jingle:
        case Sound:
            return screen.term("options.volumeHelp", "Громкость в процентах: ← и →.");
        case AlwaysDash:
            return screen.term("options.alwaysDashHelp", "Герой бежит без кнопки бега; с ней — идёт шагом.");
        case BattleSpeed:
            return screen.term("options.battleSpeedHelp", "Журнал, анимации и цифры урона в бою — быстрее.");
        case AutoBattle:
            return screen.term("options.autoBattleHelp",
                               "Партия в бою действует сама: атакует, лечит, применяет навыки.");
        case UiScale:
            return screen.term("options.uiScaleHelp", "Размер окон и текста. «Авто» — по плотности экрана.");
        case Effects:
            return screen.term("options.effectsHelp",
                               "Частицы и размытие. «Авто» — высокое на компьютере, среднее на телефоне.");
        case Controls:
            return screen.term("options.controlsHelp",
                               "«Действие» — клавиши клавиатуры и кнопки геймпада для каждого действия.");
        case Hints:
            return screen.term("options.buttonHintsHelp",
                               "Значки клавиш и кнопок на экране. «Авто» — того устройства, которым играете.");
        case Rumble:
            return screen.term("options.vibrationHelp",
                               "Вибрация геймпада, а с экранным геймпадом — телефона: удары в бою, события игры.");
        case PadSize:
            return screen.term("options.padSizeHelp", "Размер всего экранного геймпада.");
        case PadTransparency:
            return screen.term("options.padTransparencyHelp", "Насколько экранный геймпад просвечивает поверх игры.");
        case PadLayout:
            return screen.term("options.padLayoutHelp",
                               "«Действие» — переставить кнопки пальцем и изменить их размер.");
        case Recording:
            return screen.term(
                "options.recordingHelp",
                "Запись игры для разработчика: она повторяет игру шаг в шаг. «Действие» — сохранить файл.");
        default:
            return screen.term("options.debugHelp", "Рамка безопасной области и панель с FPS и состоянием игры.");
        }
    }

    static std::string valueText(const ScreenScene& screen, const data::Settings& s, Row row) {
        const auto onOff = [&](bool on) {
            return on ? screen.term("options.on", "Вкл.") : screen.term("options.off", "Выкл.");
        };
        const auto times = [](double value) {
            char text[16];
            std::snprintf(text, sizeof(text), "×%.1f", value);
            return std::string(text);
        };
        switch (row) {
        case Master:
            return std::to_string(s.masterVolume) + " %";
        case Music:
            return std::to_string(s.musicVolume) + " %";
        case Ambience:
            return std::to_string(s.ambienceVolume) + " %";
        case Jingle:
            return std::to_string(s.jingleVolume) + " %";
        case Sound:
            return std::to_string(s.soundVolume) + " %";
        case AlwaysDash:
            return onOff(s.alwaysDash);
        case BattleSpeed:
            return "×" + std::to_string(s.battleSpeed);
        case AutoBattle:
            return onOff(s.autoBattle);
        case UiScale:
            return s.uiScale <= 0.0 ? screen.term("options.auto", "Авто") : times(s.uiScale);
        case Effects:
            switch (s.effectsQuality) {
            case data::EffectsQuality::High:
                return screen.term("options.effectsHigh", "Высокое");
            case data::EffectsQuality::Medium:
                return screen.term("options.effectsMedium", "Среднее");
            case data::EffectsQuality::Low:
                return screen.term("options.effectsLow", "Низкое");
            case data::EffectsQuality::Auto:
                break;
            }
            return screen.term("options.auto", "Авто");
        case Controls:
            return s.controls.empty() ? screen.term("options.controlsDefault", "Обычное")
                                      : screen.term("options.controlsCustom", "Своё");
        case Hints:
            switch (s.buttonHints) {
            case data::ButtonHints::Keyboard:
                return screen.term("options.hintsKeyboard", "Клавиатура");
            case data::ButtonHints::Xbox:
                return "Xbox";
            case data::ButtonHints::PlayStation:
                return "PlayStation";
            case data::ButtonHints::Nintendo:
                return "Nintendo";
            case data::ButtonHints::Hidden:
                return screen.term("options.hintsHidden", "Скрыть");
            case data::ButtonHints::Auto:
                break;
            }
            return screen.term("options.auto", "Авто");
        case Rumble:
            return onOff(s.vibration);
        case PadSize:
            return times(s.virtualGamepad.size);
        case PadTransparency:
            return std::to_string(s.virtualGamepad.transparency) + " %";
        case PadLayout: {
            const bool custom = std::any_of(s.virtualGamepad.elements.begin(), s.virtualGamepad.elements.end(),
                                            [](const data::PadPlacement& p) { return p != data::PadPlacement{}; });
            return custom ? screen.term("options.padCustom", "Своё") : screen.term("options.padDefault", "Обычное");
        }
        case Recording:
            return screen.env().flow != nullptr ? screen.env().flow->recordingLabel() : std::string();
        default:
            return onOff(s.showDebug);
        }
    }

    // delta — шаг; byOk — «действие»: переключатель переключается, громкость растёт по кругу.
    void change(ScreenScene& screen, Row row, int delta, bool byOk = false) {
        data::Settings& s = screen.env().flow->settings();
        if (row == PadLayout) {
            if (byOk) {
                screen.playOk();
                screen.pushPage(std::make_unique<PadLayoutPage>());
            }
            return;
        }
        if (row == Controls) {
            if (byOk) {
                screen.playOk();
                screen.pushPage(makeControlsPage());
            }
            return;
        }
        if (row == Recording) {
            if (byOk) {
                screen.playOk();
                screen.env().flow->exportRecording();
            }
            return;
        }
        const data::Settings before = s;
        const auto volume = [&](int& value) {
            const int next = value + delta * 10;
            value = byOk && next > 100 ? 0 : std::clamp(next, 0, 100);
        };
        // Шаг 0,1 в пределах [low, high]; «действие» за верхним краем — на нижний.
        const auto tenths = [&](double& value, double low, double high) {
            double next = std::round(value * 10.0 + delta) / 10.0;
            if (byOk && next > high + 1e-9) {
                next = low;
            }
            value = std::clamp(next, low, high);
        };
        switch (row) {
        case Master:
            volume(s.masterVolume);
            break;
        case Music:
            volume(s.musicVolume);
            break;
        case Ambience:
            volume(s.ambienceVolume);
            break;
        case Jingle:
            volume(s.jingleVolume);
            break;
        case Sound:
            volume(s.soundVolume);
            break;
        case AlwaysDash:
            s.alwaysDash = !s.alwaysDash;
            break;
        case BattleSpeed: {
            int next = s.battleSpeed + delta;
            if (byOk && next > 3) {
                next = 1;
            }
            s.battleSpeed = std::clamp(next, 1, 3);
            break;
        }
        case AutoBattle:
            s.autoBattle = !s.autoBattle;
            break;
        case UiScale: {
            // Авто → 1.0 → 1.1 … 1.5 (и обратно); «действие» — по кругу.
            int step = s.uiScale <= 0.0 ? 0 : static_cast<int>(std::lround((s.uiScale - 1.0) * 10.0)) + 1;
            step += delta;
            if (byOk && step > 6) {
                step = 0;
            }
            step = std::clamp(step, 0, 6);
            s.uiScale = step == 0 ? 0.0 : 1.0 + 0.1 * (step - 1);
            break;
        }
        case Effects: {
            // Авто → высокое → среднее → низкое (порядок перечисления); «действие» — по кругу.
            int next = static_cast<int>(s.effectsQuality) + delta;
            if (byOk && next > static_cast<int>(data::EffectsQuality::Low)) {
                next = 0;
            }
            s.effectsQuality =
                static_cast<data::EffectsQuality>(std::clamp(next, 0, static_cast<int>(data::EffectsQuality::Low)));
            break;
        }
        case Hints: {
            // Авто → клавиатура → Xbox → PlayStation → Nintendo → скрыть; «действие» — по кругу.
            int next = static_cast<int>(s.buttonHints) + delta;
            if (byOk && next > static_cast<int>(data::ButtonHints::Hidden)) {
                next = 0;
            }
            s.buttonHints =
                static_cast<data::ButtonHints>(std::clamp(next, 0, static_cast<int>(data::ButtonHints::Hidden)));
            break;
        }
        case Rumble:
            s.vibration = !s.vibration;
            break;
        case PadSize:
            tenths(s.virtualGamepad.size, 0.8, 1.4);
            break;
        case PadTransparency: {
            int next = s.virtualGamepad.transparency + delta * 10;
            if (byOk && next > 90) {
                next = 10;
            }
            s.virtualGamepad.transparency = std::clamp(next, 10, 90);
            break;
        }
        default:
            s.showDebug = !s.showDebug;
            break;
        }
        if (s == before) {
            screen.playError();
            return;
        }
        screen.env().flow->applySettings();
        screen.playCursor();
    }

    [[nodiscard]] RectF arrowRect(const ScreenScene& screen, int index, bool plus) {
        const RectF inner = m_rows.content(screen);
        const int visible = index - m_rows.list().topRow();
        const float size = 44.0f;
        const float y = inner.y + kRow * static_cast<float>(visible) + (kRow - size) / 2.0f;
        const float right = inner.x + inner.width - 8.0f;
        const float valueWidth = 170.0f;
        return plus ? RectF{right - size, y, size, size} : RectF{right - size * 2.0f - valueWidth, y, size, size};
    }

    void layout(const ScreenScene& screen) {
        m_order = rows(screen);
        const int count = static_cast<int>(m_order.size());
        const float width = std::min(900.0f, screen.width() - kMargin * 2.0f);
        const float x = std::round((screen.width() - width) / 2.0f);
        m_help = {x, kMargin, width, screen.windowHeight(1, 34.0f)};
        const float top = m_help.y + m_help.height + kGap;
        const int index = std::max(0, m_rows.index());
        m_rows.layout(screen, {x, top, width, std::min(screen.windowHeight(count), screen.height() - top - kMargin)},
                      count);
        m_rows.restoreIndex(index);
    }

    std::vector<Row> m_order;
    RectF m_help;
    ListWindow m_rows;
};

// --- экран сохранения (команда "save-menu") -------------------------------------------------

class SaveScene final : public ScreenScene {
public:
    explicit SaveScene(const ScreenEnv& env) : ScreenScene(env) {
        m_closeOnMenu = false;
        pushPage(makeSlotPage(true, true));
    }
};

// --- титул --------------------------------------------------------------------------------

enum class TitleCommand { NewGame, Continue, Load, Options, Quit, Count };

class TitlePage final : public Page {
public:
    void update(ScreenScene& screen) override {
        m_age = std::min(m_age + 1, kTitleZoomSteps);
        layout(screen);
        const ListResult result = m_commands.update(screen, true);
        if (result.event != ListEvent::Ok) {
            return; // «отмена» на титуле ничего не делает
        }
        GameFlow* flow = screen.env().flow;
        if (flow == nullptr) {
            screen.playError();
            return;
        }
        const std::optional<int> latest = flow->saves().latest();
        switch (commandAt(m_commands.index())) {
        case TitleCommand::NewGame:
            screen.playOk();
            flow->newGame();
            break;
        case TitleCommand::Continue:
            if (!latest || !flow->loadGame(*latest)) {
                screen.playError();
            } else {
                screen.playOk();
            }
            break;
        case TitleCommand::Load:
            if (!latest) {
                screen.playError();
            } else {
                screen.playOk();
                screen.pushPage(makeSlotPage(false, false));
            }
            break;
        case TitleCommand::Options:
            screen.playOk();
            screen.pushPage(makeSettingsPage());
            break;
        case TitleCommand::Quit:
        case TitleCommand::Count:
            screen.playCancel();
            flow->quit();
            break;
        }
    }

    void resume(ScreenScene& screen) override {
        m_hasSaves.reset();
        layout(screen);
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        // Название игры — крупно, в верхней трети. Появляется наездом (M13e): с 1,3 до своего размера за 0,6 с —
        // SDF-текстом, буквы чёткие на всём пути.
        const RectF titleRow = painter.toPixels({0.0f, screen.height() * 0.16f, screen.width(), 80.0f});
        const float zoomLeft = 1.0f - static_cast<float>(m_age) / static_cast<float>(kTitleZoomSteps);
        painter.scaledTextIn(screen.text(screen.env().game.project.title), titleRow, 56.0f,
                             screen.ui().color("accent", colors::kAccent), 1.0f + 0.3f * zoomLeft * zoomLeft);
        if (!m_hasSaves && screen.env().flow != nullptr) {
            m_hasSaves = screen.env().flow->saves().latest().has_value();
        }
        const Color text = screen.ui().color("text", colors::kText);
        m_commands.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const TitleCommand command = commandAt(index);
            const bool disabled =
                (command == TitleCommand::Continue || command == TitleCommand::Load) && !m_hasSaves.value_or(false);
            painter.textIn(name(screen, command), rect, kFont, disabled ? colors::kDisabled : text,
                           render::TextAlign::Center);
        });
    }

private:
    static std::string name(const ScreenScene& screen, TitleCommand command) {
        switch (command) {
        case TitleCommand::NewGame:
            return screen.term("title.newGame", "Новая игра");
        case TitleCommand::Continue:
            return screen.term("title.continue", "Продолжить");
        case TitleCommand::Load:
            return screen.term("title.load", "Загрузить");
        case TitleCommand::Options:
            return screen.term("menu.options", "Настройки");
        default:
            return screen.term("title.quit", "Выход");
        }
    }

    // Команды титула: без сохранений (возможность выключена, M14b) — без «Продолжить» и «Загрузить».
    void buildCommands(const ScreenScene& screen) {
        m_list.clear();
        const bool saves = screen.env().game.project.features.saves;
        for (int i = 0; i < static_cast<int>(TitleCommand::Count); ++i) {
            const auto command = static_cast<TitleCommand>(i);
            if (saves || (command != TitleCommand::Continue && command != TitleCommand::Load)) {
                m_list.push_back(command);
            }
        }
    }

    [[nodiscard]] TitleCommand commandAt(int index) const {
        return index >= 0 && static_cast<std::size_t>(index) < m_list.size() ? m_list[static_cast<std::size_t>(index)]
                                                                             : TitleCommand::Count;
    }

    void layout(const ScreenScene& screen) {
        buildCommands(screen);
        const auto count = static_cast<int>(m_list.size());
        const float width = std::min(360.0f, screen.width() - kMargin * 2.0f);
        const float height = screen.windowHeight(count);
        const float top = std::max(screen.height() * 0.16f + 96.0f, screen.height() - kMargin * 2.0f - height);
        const int index = m_commands.index();
        m_commands.layout(screen, {std::round((screen.width() - width) / 2.0f), top, width, height}, count);
        if (index >= 0) {
            m_commands.restoreIndex(index);
        } else if (screen.env().flow != nullptr && screen.env().game.project.features.saves &&
                   screen.env().flow->saves().latest()) {
            m_commands.setIndex(static_cast<int>(TitleCommand::Continue)); // есть сохранения — сразу «Продолжить»
        }
    }

    static constexpr int kTitleZoomSteps = 36;

    ListWindow m_commands;
    std::vector<TitleCommand> m_list;
    std::optional<bool> m_hasSaves;
    int m_age = 0; // кадров с появления титула (до kTitleZoomSteps)
};

class TitleScene final : public ScreenScene {
public:
    explicit TitleScene(const ScreenEnv& env) : ScreenScene(env) {
        m_opaque = true;
        m_closeOnMenu = false;
        m_keepRoot = true;
        m_hintBar = false; // титул — без строки подсказок (M16e)
        pushPage(std::make_unique<TitlePage>());
    }

protected:
    void onStart() override {
        const std::string& music = env().game.project.titleScreen.music;
        if (ui().audio != nullptr) {
            if (music.empty()) {
                ui().audio->stopMusic(0.5f);
            } else {
                ui().audio->playMusic(env().game.paths.resolve(music));
            }
        }
        RCCFRG_LOG_INFO("ui", "Титул");
    }

    void drawBackground(render::Renderer& renderer, float /*opacity*/) override {
        const render::Viewport& viewport = renderer.viewport();
        const auto width = static_cast<float>(viewport.output.width);
        const auto height = static_cast<float>(viewport.output.height);
        renderer.drawRect({0.0f, 0.0f, width, height}, {0.05f, 0.07f, 0.1f, 1.0f});
        const std::string& file = env().game.project.titleScreen.image;
        const render::Texture* image = !file.empty() && env().image ? env().image(file) : nullptr;
        if (image == nullptr || image->width <= 0 || image->height <= 0) {
            return;
        }
        // Изображение заполняет область вывода целиком, лишнее по краям обрезается.
        const float scale =
            std::max(width / static_cast<float>(image->width), height / static_cast<float>(image->height));
        const float sourceWidth = width / scale;
        const float sourceHeight = height / scale;
        renderer.drawSprite(*image,
                            {(static_cast<float>(image->width) - sourceWidth) / 2.0f,
                             (static_cast<float>(image->height) - sourceHeight) / 2.0f, sourceWidth, sourceHeight},
                            {0.0f, 0.0f, width, height});
    }
};

} // namespace

std::unique_ptr<Page> makeSlotPage(bool save, bool closeAfterSave) {
    return std::make_unique<SlotPage>(save, closeAfterSave);
}

std::unique_ptr<Page> makeConfirmPage(std::string question, std::function<void(ScreenScene&)> onYes) {
    return std::make_unique<ConfirmPage>(std::move(question), std::move(onYes));
}

std::unique_ptr<Page> makeSettingsPage() {
    return std::make_unique<SettingsPage>();
}

} // namespace detail

std::unique_ptr<scene::Scene> createSaveScene(const ScreenEnv& env) {
    return std::make_unique<detail::SaveScene>(env);
}

std::unique_ptr<scene::Scene> createTitleScene(const ScreenEnv& env) {
    return std::make_unique<detail::TitleScene>(env);
}

} // namespace rccfrg::ui
