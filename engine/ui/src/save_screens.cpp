// Слоты сохранений, подтверждение, настройки, экран сохранения и титул.

#include "screen_base.hpp"

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>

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
    SlotPage(bool save, bool closeAfterSave) : m_save(save), m_closeAfterSave(closeAfterSave) {
        m_slots.list().setTapToConfirm(true);
    }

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
            const float line = std::round((rect.height - inset) / 2.0f);
            const RectF top{rect.x + inset, rect.y + inset / 2.0f, rect.width - inset * 2.0f, line};
            const RectF bottom{top.x, top.y + line, top.width, line};
            const std::string name = slot == gameplay::SaveStore::kAutosave
                                         ? screen.term("save.auto", "Автосохранение")
                                         : screen.term("save.slot", "Слот") + " " + std::to_string(slot);
            const float nameWidth = std::round(rect.width * 0.28f);
            painter.textIn(name, {top.x, top.y, nameWidth, top.height}, kFont, enabled ? accent : colors::kDisabled);
            const std::optional<gameplay::SaveHeader>& header = m_headers[static_cast<std::size_t>(slot)];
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

// --- настройки ----------------------------------------------------------------------------

class SettingsPage final : public Page {
public:
    void update(ScreenScene& screen) override {
        layout(screen);
        GameFlow* flow = screen.env().flow;
        if (flow == nullptr) {
            screen.popPage();
            return;
        }
        const input::Input& in = screen.input();
        // Кнопки «−» и «+» в строке под курсором и в любой видимой строке.
        for (int row = 0; row < kRows; ++row) {
            const int visible = row - m_rows.list().topRow();
            if (visible < 0 || visible >= m_rows.list().visibleRows()) {
                continue;
            }
            if (screen.tapped(buttonRect(screen, row, false))) {
                change(screen, row, -1);
                return;
            }
            if (screen.tapped(buttonRect(screen, row, true))) {
                change(screen, row, +1);
                return;
            }
        }
        const ListResult result = m_rows.update(screen, true);
        const int row = m_rows.index();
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
        screen.drawHelp(painter, m_help, help(screen, m_rows.index()), 1);
        const Color text = screen.ui().color("text", colors::kText);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        m_rows.draw(painter, screen, true, [&](int row, const RectF& rect) {
            const float inset = painter.px(12.0f);
            painter.textIn(name(screen, row), {rect.x + inset, rect.y, rect.width, rect.height}, kFont, text);
            const RectF minus = painter.toPixels(buttonRect(screen, row, false));
            const RectF plus = painter.toPixels(buttonRect(screen, row, true));
            const auto button = [&](const RectF& r, std::string_view label) {
                painter.fill(r, {0.12f, 0.14f, 0.22f, 0.9f});
                painter.cursor(r, 0.0f, true);
                painter.textIn(label, r, kFont, accent, render::TextAlign::Center);
            };
            button(minus, "−");
            button(plus, "+");
            const RectF value{minus.x + minus.width, rect.y, plus.x - minus.x - minus.width, rect.height};
            painter.textIn(valueText(screen, settings, row), value, kFont, text, render::TextAlign::Center);
        });
    }

private:
    static constexpr int kRows = 8;
    enum Row { Master, Music, Sound, AlwaysDash, BattleSpeed, AutoBattle, UiScale, Debug };

    static std::string name(const ScreenScene& screen, int row) {
        switch (row) {
        case Master:
            return screen.term("options.master", "Общая громкость");
        case Music:
            return screen.term("options.music", "Музыка");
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
        default:
            return screen.term("options.debug", "Панель отладки");
        }
    }

    static std::string help(const ScreenScene& screen, int row) {
        switch (row) {
        case Master:
        case Music:
        case Sound:
            return screen.term("options.volumeHelp", "Громкость в процентах: ← → или кнопки «−» и «+».");
        case AlwaysDash:
            return screen.term("options.alwaysDashHelp", "Герой бежит без кнопки бега; с ней — идёт шагом.");
        case BattleSpeed:
            return screen.term("options.battleSpeedHelp", "Журнал, анимации и цифры урона в бою — быстрее.");
        case AutoBattle:
            return screen.term("options.autoBattleHelp",
                               "Партия в бою действует сама: атакует, лечит, применяет навыки.");
        case UiScale:
            return screen.term("options.uiScaleHelp", "Размер окон и текста. «Авто» — по плотности экрана.");
        default:
            return screen.term("options.debugHelp", "Рамка безопасной области и панель с FPS и состоянием игры.");
        }
    }

    static std::string valueText(const ScreenScene& screen, const data::Settings& s, int row) {
        const auto onOff = [&](bool on) {
            return on ? screen.term("options.on", "Вкл.") : screen.term("options.off", "Выкл.");
        };
        switch (row) {
        case Master:
            return std::to_string(s.masterVolume) + " %";
        case Music:
            return std::to_string(s.musicVolume) + " %";
        case Sound:
            return std::to_string(s.soundVolume) + " %";
        case AlwaysDash:
            return onOff(s.alwaysDash);
        case BattleSpeed:
            return "×" + std::to_string(s.battleSpeed);
        case AutoBattle:
            return onOff(s.autoBattle);
        case UiScale: {
            if (s.uiScale <= 0.0) {
                return screen.term("options.auto", "Авто");
            }
            char text[16];
            std::snprintf(text, sizeof(text), "×%.1f", s.uiScale);
            return text;
        }
        default:
            return onOff(s.showDebug);
        }
    }

    // delta — шаг; byOk — «действие»: переключатель переключается, громкость растёт по кругу.
    void change(ScreenScene& screen, int row, int delta, bool byOk = false) {
        data::Settings& s = screen.env().flow->settings();
        const data::Settings before = s;
        const auto volume = [&](int& value) {
            const int next = value + delta * 10;
            value = byOk && next > 100 ? 0 : std::clamp(next, 0, 100);
        };
        switch (row) {
        case Master:
            volume(s.masterVolume);
            break;
        case Music:
            volume(s.musicVolume);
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
        default:
            s.showDebug = !s.showDebug;
            break;
        }
        m_rows.setIndex(row);
        if (s == before) {
            screen.playError();
            return;
        }
        screen.env().flow->applySettings();
        screen.playCursor();
    }

    [[nodiscard]] RectF buttonRect(const ScreenScene& screen, int row, bool plus) {
        const RectF inner = m_rows.content(screen);
        const int visible = row - m_rows.list().topRow();
        const float size = 44.0f;
        const float y = inner.y + kRow * static_cast<float>(visible) + (kRow - size) / 2.0f;
        const float right = inner.x + inner.width - 8.0f;
        const float valueWidth = 150.0f;
        return plus ? RectF{right - size, y, size, size} : RectF{right - size * 2.0f - valueWidth, y, size, size};
    }

    void layout(const ScreenScene& screen) {
        const float width = std::min(820.0f, screen.width() - kMargin * 2.0f);
        const float x = std::round((screen.width() - width) / 2.0f);
        m_help = {x, kMargin, width, screen.windowHeight(1, 34.0f)};
        const float top = m_help.y + m_help.height + kGap;
        const int index = std::max(0, m_rows.index());
        m_rows.layout(screen, {x, top, width, std::min(screen.windowHeight(kRows), screen.height() - top - kMargin)},
                      kRows);
        m_rows.restoreIndex(index);
    }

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
        switch (static_cast<TitleCommand>(m_commands.index())) {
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
        // Название игры — крупно, в верхней трети.
        const RectF titleRow = painter.toPixels({0.0f, screen.height() * 0.16f, screen.width(), 80.0f});
        painter.textIn(screen.text(screen.env().game.project.title), titleRow, 56.0f,
                       screen.ui().color("accent", colors::kAccent), render::TextAlign::Center);
        if (!m_hasSaves && screen.env().flow != nullptr) {
            m_hasSaves = screen.env().flow->saves().latest().has_value();
        }
        const Color text = screen.ui().color("text", colors::kText);
        m_commands.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const auto command = static_cast<TitleCommand>(index);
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

    void layout(const ScreenScene& screen) {
        const auto count = static_cast<int>(TitleCommand::Count);
        const float width = std::min(360.0f, screen.width() - kMargin * 2.0f);
        const float height = screen.windowHeight(count);
        const float top = std::max(screen.height() * 0.16f + 96.0f, screen.height() - kMargin * 2.0f - height);
        const int index = m_commands.index();
        m_commands.layout(screen, {std::round((screen.width() - width) / 2.0f), top, width, height}, count);
        if (index >= 0) {
            m_commands.restoreIndex(index);
        } else if (screen.env().flow != nullptr && screen.env().flow->saves().latest()) {
            m_commands.setIndex(static_cast<int>(TitleCommand::Continue)); // есть сохранения — сразу «Продолжить»
        }
    }

    ListWindow m_commands;
    std::optional<bool> m_hasSaves;
};

class TitleScene final : public ScreenScene {
public:
    explicit TitleScene(const ScreenEnv& env) : ScreenScene(env) {
        m_opaque = true;
        m_closeOnMenu = false;
        m_keepRoot = true;
        pushPage(std::make_unique<TitlePage>());
    }

    void start() override {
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

protected:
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
