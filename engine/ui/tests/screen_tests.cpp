// Экраны меню и магазина без окна и GPU: демо-проект (только чтение), окно 1280×720 с рендерером-заглушкой,
// ввод — синтетические нажатия действий.

#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/ui/markup.hpp>
#include <rccfrg/ui/message_window.hpp>
#include <rccfrg/ui/screens.hpp>
#include <rccfrg/ui/virtual_gamepad.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>

using namespace rccfrg;
using input::Action;

namespace {

using rccfrg::test::FakeRenderer;

constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 720;

// Папка сохранений, которой нет: её никто не создаёт. Имя — своё у каждого процесса, со случайным суффиксом: папка с
// общим именем, оставленная кем-то другим, подсунула бы экранам сохранения.
std::string missingSaveFolder() {
    std::random_device random;
    const std::string name =
        "rccfrg-ui-screens-no-saves-" + std::to_string((std::uint64_t{random()} << 32U) | random());
    return (std::filesystem::temp_directory_path() / name).string();
}

// Ход игры: сохранений нет, «На титул» только считается.
class FakeFlow final : public ui::GameFlow {
public:
    void newGame() override {}
    bool loadGame(int /*slot*/) override { return false; }
    bool saveGame(int /*slot*/) override { return false; }
    void toTitle() override { ++toTitleCalls; }
    void quit() override {}
    [[nodiscard]] const gameplay::SaveStore& saves() const override { return m_saves; }
    [[nodiscard]] data::Settings& settings() override { return m_settings; }
    void applySettings() override {}
    void storeSettings() override {}

    int toTitleCalls = 0;

private:
    gameplay::SaveStore m_saves{missingSaveFolder(), 3};
    data::Settings m_settings;
};

// Демо-проект и всё, что нужно экранам; масштаб интерфейса — как в настройках плеера.
class ScreenLab {
public:
    explicit ScreenLab(double uiScale) {
        auto loaded = gameplay::loadGameData(RCCFRG_DEMO_DIR "/game.rccfrg");
        REQUIRE_MESSAGE(loaded.ok(), loaded.error);
        m_game.emplace(std::move(*loaded.value));
        party().setupNewGame();
        m_metrics.scale = uiScale;
        input.setWindowMetrics(kWindowWidth, kWindowHeight, 1.0f);
        input::applyDefaultKeyBindings(input);
    }

    [[nodiscard]] gameplay::Party party() { return {state, m_game->database}; }
    [[nodiscard]] data::Database& database() { return m_game->database; }
    [[nodiscard]] data::ProjectDef& project() { return m_game->project; }

    // Инвентарь — ровно эти предметы (ID → количество), без снаряжения.
    void setItems(std::initializer_list<std::pair<int, int>> items) {
        for (const data::ItemKind kind :
             {data::ItemKind::Item, data::ItemKind::Weapon, data::ItemKind::Armor, data::ItemKind::Accessory}) {
            const std::map<int, int> owned = state.items(kind);
            for (const auto& [id, count] : owned) {
                party().changeItems(kind, id, -count);
            }
        }
        for (const auto& [id, count] : items) {
            party().changeItems(data::ItemKind::Item, id, count);
        }
    }
    [[nodiscard]] int count(int itemId) const { return state.itemCount(data::ItemKind::Item, itemId); }

    [[nodiscard]] ui::ScreenEnv env() {
        return {.game = *m_game,
                .state = state,
                .ui = m_ui,
                .image = {},
                .reservedCommonEvents = nullptr,
                .flow = &flow,
                .formulas = nullptr,
                .messages = nullptr,
                .plugins = nullptr};
    }

    void open(std::unique_ptr<scene::Scene> scene) {
        m_scenes.push(std::move(scene));
        step(); // раскладка экранов известна после первой отрисовки
    }

    // Шаг игры и кадр, как в плеере: экраны раскладываются и в update, и в draw.
    void step() {
        input.beginStep();
        m_scenes.update();
        m_scenes.draw(m_renderer, 0.0);
    }

    void press(Action action) {
        input.injectPress(action);
        step();
    }
    // Нажатие устройством device (геймпад, экранный геймпад): оно становится последним (M16b).
    void press(Action action, input::Device device) {
        input.injectPress(action, device);
        step();
    }
    // Есть ли экранная клавиатура (телефон, M16b).
    void setScreenKeyboard(bool available) { m_ui.screenKeyboard = available; }

    // Экранный геймпад, как на телефоне: окно — экран высотой 66 мм.
    void enableVirtualGamepad() {
        input.setVirtualPadEnabled(true);
        pad.setScreen({.bounds = {0, 0, kWindowWidth, kWindowHeight},
                       .deviceSafeArea = std::nullopt,
                       .pixelsPerMm = kWindowHeight / ui::kDesktopPadScreenMm,
                       .menuX = 12.0f,
                       .menuY = 12.0f});
        m_ui.virtualGamepad = &pad;
    }

    // Палец на экране (пиксели окна): коснулся, провёл за несколько шагов, поднял.
    void finger(SDL_EventType type, float x, float y) {
        SDL_Event event{};
        event.type = type;
        event.tfinger.touchID = 7;
        event.tfinger.fingerID = 1;
        event.tfinger.x = x / static_cast<float>(kWindowWidth);
        event.tfinger.y = y / static_cast<float>(kWindowHeight);
        input.handleEvent(event);
    }
    void drag(float fromX, float fromY, float toX, float toY) {
        finger(SDL_EVENT_FINGER_DOWN, fromX, fromY);
        step();
        constexpr int kMoves = 4;
        for (int i = 1; i <= kMoves; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kMoves);
            finger(SDL_EVENT_FINGER_MOTION, fromX + (toX - fromX) * t, fromY + (toY - fromY) * t);
            step();
        }
        finger(SDL_EVENT_FINGER_UP, toX, toY);
        step();
    }
    void touch(float x, float y) {
        input.injectTouch(x, y);
        step();
    }
    // Клавиша клавиатуры: нажать и отпустить, шаг.
    void key(SDL_Scancode scancode) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = scancode;
        event.key.down = true;
        input.handleEvent(event);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        input.handleEvent(event);
        step();
    }
    // Набрать текст (как событие набора SDL), шаг.
    void type(const char* text) {
        SDL_Event event{};
        event.type = SDL_EVENT_TEXT_INPUT;
        event.text.text = text;
        input.handleEvent(event);
        step();
    }

    input::Input input;
    gameplay::GameState state;
    FakeFlow flow;
    ui::VirtualGamepad pad;

private:
    std::optional<gameplay::GameData> m_game;
    render::UiMetrics m_metrics;
    ui::UiContext m_ui{.input = input,
                       .text = nullptr,
                       .skin = nullptr,
                       .audio = nullptr,
                       .metrics = &m_metrics,
                       .icons = nullptr,
                       .sounds = {}};
    FakeRenderer m_renderer;
    scene::SceneManager m_scenes;
};

// Предметы демо — на всю партию и всегда к месту («рост» атаки): применяются сразу, без выбора персонажа.
void usableOnParty(data::Database& database) {
    data::ItemEffect grow;
    grow.type = data::EffectType::Grow;
    grow.param = data::Param::Attack;
    grow.value = 1;
    for (data::ItemDef& item : database.items) {
        item.scope = data::ItemScope::Party;
        item.effects = {grow};
    }
}

data::ShopCommand carrotShop() {
    data::ShopCommand command;
    command.goods.push_back({data::ItemKind::Item, 1, -1});
    return command;
}

} // namespace

TEST_CASE("Главное меню на масштабе 1,5: с первой команды «вверх» — на последнюю, «На титул»") {
    // Масштаб интерфейса 1,5 (телефон): из восьми команд видно шесть, список прокручивается за курсором.
    ScreenLab lab(1.5);
    lab.open(ui::createMenuScene(lab.env()));
    lab.press(Action::Up); // с «Предметов» — на последнюю команду
    lab.press(Action::Ok);
    lab.press(Action::Left); // в вопросе — «Да»
    lab.press(Action::Ok);
    CHECK(lab.flow.toTitleCalls == 1);
}

TEST_CASE("Предметы: вещь кончилась — курсор на вещи, что встала на её место") {
    ScreenLab lab(1.0);
    usableOnParty(lab.database());
    lab.setItems({{1, 1}, {2, 2}});
    lab.open(ui::createMenuScene(lab.env()));
    lab.press(Action::Ok); // «Предметы»
    lab.press(Action::Ok); // из вкладок — в список
    lab.press(Action::Ok); // морковка — последняя
    REQUIRE(lab.count(1) == 0);
    lab.press(Action::Ok); // пирожок на её месте
    CHECK(lab.count(2) == 1);
    lab.press(Action::Ok);
    CHECK(lab.count(2) == 0);
}

TEST_CASE("Магазин: продажа клавишами, количество ←/→, вещь кончилась — на её месте следующая") {
    ScreenLab lab(1.0);
    lab.setItems({{1, 1}, {2, 3}});
    lab.open(ui::createShopScene(lab.env(), carrotShop()));
    lab.press(Action::Right); // «Продать»
    lab.press(Action::Ok);
    lab.press(Action::Ok); // морковка: окно количества
    lab.press(Action::Right); // больше, чем есть, — нельзя
    lab.press(Action::Ok); // продать одну — последнюю
    REQUIRE(lab.count(1) == 0);

    lab.press(Action::Ok); // пирожок на её месте: окно количества
    lab.press(Action::Right);
    lab.press(Action::Ok); // продать два
    CHECK(lab.count(2) == 1);
    lab.press(Action::Ok);
    lab.press(Action::Cancel); // передумал
    CHECK(lab.count(2) == 1);
}

TEST_CASE("Настройки: экранный геймпад — размер, прозрачность и правка расположения пальцем") {
    ScreenLab lab(1.0);
    lab.enableVirtualGamepad();
    lab.open(ui::createMenuScene(lab.env()));
    for (int i = 0; i < 6; ++i) {
        lab.press(Action::Down); // «Настройки»
    }
    lab.press(Action::Ok);
    for (int i = 0; i < 13; ++i) {
        lab.press(Action::Down); // «Экранный геймпад: размер» (после «Управления» — M16d, «Подсказок кнопок» и
                                 // «Вибрации» — M16e)
    }
    lab.press(Action::Right);
    lab.press(Action::Right);
    data::VirtualGamepadSettings& pad = lab.flow.settings().virtualGamepad;
    CHECK(pad.size == doctest::Approx(1.2));
    lab.press(Action::Down); // прозрачность
    lab.press(Action::Left);
    CHECK(pad.transparency == 40);
    pad.size = 1.0;

    lab.press(Action::Down); // расположение
    lab.press(Action::Ok);
    lab.step(); // правка включается шагом позже: нажатие, которое её открыло, ей не принадлежит
    REQUIRE(lab.input.virtualPadEditing());

    // «Действие» — с нижней кнопки ромба на середину верхней половины экрана.
    const input::PadCircle ok = ui::defaultPadCircle(lab.pad.screen(), pad, input::PadElement::Ok);
    lab.drag(ok.x, ok.y, 640.0f, 200.0f);
    const data::PadPlacement& placed = pad.elements[static_cast<std::size_t>(input::PadElement::Ok)];
    REQUIRE(placed.placed());
    CHECK(placed.x == doctest::Approx(0.5).epsilon(0.01));
    CHECK(placed.y == doctest::Approx(200.0 / 720.0).epsilon(0.01));
    CHECK_FALSE(lab.input.isPressed(Action::Ok)); // в правке кнопки не нажимаются

    // Окно правки — посередине (1280×720, поля окна 20 × 14 лп): «+» — размер выбранной, «Сбросить» —
    // всё на места, «Готово» — закрыть.
    lab.touch(495.0f, 388.0f);
    CHECK(placed.scale == doctest::Approx(1.1));
    lab.touch(685.0f, 388.0f);
    CHECK(pad.elements[static_cast<std::size_t>(input::PadElement::Ok)] == data::PadPlacement{});
    lab.touch(926.0f, 388.0f);
    CHECK_FALSE(lab.input.virtualPadEditing());
}

TEST_CASE("Настройки (M16e): «Подсказки кнопок» — по кругу до «Скрыть», «Вибрация» — флажок") {
    ScreenLab lab(1.0);
    lab.open(ui::createMenuScene(lab.env()));
    for (int i = 0; i < 6; ++i) {
        lab.press(Action::Down); // «Настройки»
    }
    lab.press(Action::Ok);
    for (int i = 0; i < 11; ++i) {
        lab.press(Action::Down); // «Подсказки кнопок» — после «Управления»
    }
    data::Settings& settings = lab.flow.settings();
    CHECK(settings.buttonHints == data::ButtonHints::Auto);
    lab.press(Action::Right);
    CHECK(settings.buttonHints == data::ButtonHints::Keyboard);
    lab.press(Action::Left);
    lab.press(Action::Left); // у края — стоит
    CHECK(settings.buttonHints == data::ButtonHints::Auto);
    for (int i = 0; i < 5; ++i) {
        lab.press(Action::Ok); // «действие» — по кругу
    }
    CHECK(settings.buttonHints == data::ButtonHints::Hidden);
    lab.press(Action::Ok);
    CHECK(settings.buttonHints == data::ButtonHints::Auto);

    lab.press(Action::Down); // «Вибрация»
    CHECK(settings.vibration);
    lab.press(Action::Ok);
    CHECK_FALSE(settings.vibration);
    lab.press(Action::Right);
    CHECK(settings.vibration);
}

TEST_CASE("Настройки → Управление (M16d): захват клавиши и кнопки, обмен, «меню» не закрывает, выход, «Сбросить»") {
    ScreenLab lab(1.0);
    lab.open(ui::createMenuScene(lab.env()));
    for (int i = 0; i < 6; ++i) {
        lab.press(Action::Down); // «Настройки»
    }
    lab.press(Action::Ok);
    for (int i = 0; i < 10; ++i) {
        lab.press(Action::Down); // «Управление» — после «Качества эффектов»
    }
    lab.press(Action::Ok);
    for (int i = 0; i < 4; ++i) {
        lab.press(Action::Down); // «Действие»
    }
    std::vector<data::ActionBinding>& layer = lab.flow.settings().controls;
    const auto keys = [](std::initializer_list<const char*> names) {
        return std::optional<std::vector<std::string>>(std::vector<std::string>(names.begin(), names.end()));
    };

    // «Действие» на ячейке — захват; клавиша назначается, когда её отпустили.
    lab.press(Action::Ok);
    REQUIRE(lab.input.capturing());
    lab.key(SDL_SCANCODE_F);
    CHECK_FALSE(lab.input.capturing());
    CHECK(layer == std::vector<data::ActionBinding>{{"ok", keys({"f", "z"}), std::nullopt}});

    // X — у «отмены»: обмен, у «отмены» встаёт F. Короткое нажатие клавиши отмены — назначение, не выход.
    lab.press(Action::Ok);
    lab.key(SDL_SCANCODE_X);
    CHECK(layer == std::vector<data::ActionBinding>{{"ok", keys({"x", "z"}), std::nullopt},
                                                    {"cancel", keys({"f", "backspace"}), std::nullopt}});

    // M — клавиша «меню»: в захвате экран не закрывается, M встаёт в ячейку.
    lab.press(Action::Ok);
    lab.key(SDL_SCANCODE_M);
    CHECK(layer.front().keys == keys({"m", "z"}));
    CHECK(lab.input.context() == input::Context::Menu); // экран открыт

    // Системная клавиша не назначается (захват ждёт дальше), Esc — выход без изменений.
    const std::vector<data::ActionBinding> before = layer;
    lab.press(Action::Ok);
    lab.key(SDL_SCANCODE_RETURN);
    CHECK(lab.input.capturing());
    lab.key(SDL_SCANCODE_ESCAPE);
    CHECK_FALSE(lab.input.capturing());
    CHECK(layer == before);

    // Кнопка геймпада — в своём столбце: обмен с «отменой».
    lab.press(Action::Right);
    lab.press(Action::Right);
    lab.press(Action::Ok);
    lab.input.injectButton(SDL_GAMEPAD_BUTTON_EAST, true);
    lab.input.injectButton(SDL_GAMEPAD_BUTTON_EAST, false);
    lab.step();
    CHECK(layer[0].button == "east");
    CHECK(layer[1].button == "south");

    // Удержание «отмены» — выход без изменений.
    const std::vector<data::ActionBinding> kept = layer;
    lab.press(Action::Ok);
    SDL_Event hold{};
    hold.type = SDL_EVENT_KEY_DOWN;
    hold.key.scancode = SDL_SCANCODE_BACKSPACE;
    hold.key.down = true;
    lab.input.handleEvent(hold);
    for (int i = 0; i <= lab.input.longPressSteps() && lab.input.capturing(); ++i) {
        lab.step();
    }
    CHECK_FALSE(lab.input.capturing());
    hold.type = SDL_EVENT_KEY_UP;
    hold.key.down = false;
    lab.input.handleEvent(hold);
    lab.step();
    CHECK(layer == kept);

    // У направления кнопки нет — захвата нет. «Сбросить» (последняя строка) — раскладка проекта.
    for (int i = 0; i < 4; ++i) {
        lab.press(Action::Up);
    }
    lab.press(Action::Ok);
    CHECK_FALSE(lab.input.capturing());
    lab.press(Action::Up); // с первой строки — на последнюю: «Сбросить»
    lab.press(Action::Ok);
    lab.press(Action::Left); // «Да»
    lab.press(Action::Ok);
    CHECK(layer.empty());

    // Экран закрыли посреди захвата — захват кончился.
    lab.press(Action::Down); // «Вверх»
    lab.press(Action::Left); // столбец геймпада → клавиша 1 (по кругу)
    lab.press(Action::Right);
    lab.press(Action::Right);
    lab.press(Action::Ok);
    REQUIRE(lab.input.capturing());
    lab.press(Action::Cancel); // в захвате «отмена» — не выход со страницы
    CHECK(lab.input.capturing());
}

// --- ввод имени (M16a) ---

namespace {

data::NameInputCommand nameInput(int maxLength = 8) {
    return {.actor = 1, .maxLength = maxLength};
}

} // namespace

TEST_CASE("Ввод имени: набор с клавиатуры, буквы не нажимают действий, Backspace стирает, Enter принимает") {
    ScreenLab lab(1.0);
    lab.open(ui::createNameInputScene(lab.env(), nameInput()));
    lab.step();
    REQUIRE(lab.input.context() == input::Context::Text);
    // Поле — с нынешним именем «Енот»: стереть его Backspace (не «отмена»).
    for (int i = 0; i < 4; ++i) {
        lab.key(SDL_SCANCODE_BACKSPACE);
    }
    REQUIRE(lab.input.context() == input::Context::Text); // экран не закрылся
    // X и Esc в раскладке — «отмена», Z и пробел — Ok: в поле X, Z и пробел — буквы.
    lab.key(SDL_SCANCODE_X);
    lab.key(SDL_SCANCODE_Z);
    lab.key(SDL_SCANCODE_SPACE);
    lab.key(SDL_SCANCODE_DOWN); // курсор — на «По умолчанию» и обратно
    lab.key(SDL_SCANCODE_UP);
    lab.type("Аня");
    CHECK(lab.state.actorName(1) == nullptr);
    lab.key(SDL_SCANCODE_RETURN);
    REQUIRE(lab.state.actorName(1) != nullptr);
    CHECK(*lab.state.actorName(1) == "Аня");
    CHECK(lab.input.context() != input::Context::Text); // поле закрыто сразу, экран гаснет
}

TEST_CASE("Ввод имени: предел длины, пустое не принимается, «По умолчанию» и отмена") {
    ScreenLab lab(1.0);
    lab.state.setActorName(1, "Лис");
    lab.open(ui::createNameInputScene(lab.env(), nameInput(4)));
    lab.step();
    lab.type("ичка"); // «Лисичка» не помещается: «Лиси»
    lab.input.injectText({input::TextEditKind::Home, {}});
    for (int i = 0; i < 6; ++i) {
        lab.input.injectText({input::TextEditKind::Delete, {}});
    }
    lab.type("  ");
    lab.key(SDL_SCANCODE_RETURN); // одни пробелы — пустое имя: экран остаётся
    CHECK(lab.input.context() == input::Context::Text);
    CHECK(*lab.state.actorName(1) == "Лис");

    // «По умолчанию» — имя из базы данных; принять его — снова имя из базы (за переводом строк).
    lab.key(SDL_SCANCODE_DOWN);
    lab.key(SDL_SCANCODE_RETURN);
    lab.key(SDL_SCANCODE_RETURN);
    CHECK(lab.state.actorName(1) == nullptr);

    // Отмена — имя прежнее.
    ScreenLab cancel(1.0);
    cancel.state.setActorName(1, "Лис");
    cancel.open(ui::createNameInputScene(cancel.env(), nameInput()));
    cancel.step();
    cancel.type("ица");
    cancel.key(SDL_SCANCODE_ESCAPE);
    CHECK(*cancel.state.actorName(1) == "Лис");
    CHECK(cancel.input.context() != input::Context::Text);
}

TEST_CASE("Ввод имени: персонажа нет — экрана нет; имя игрока — в {actor:N} и в меню") {
    ScreenLab lab(1.0);
    CHECK(ui::createNameInputScene(lab.env(), {.actor = 99, .maxLength = 8}) == nullptr);
    lab.state.setActorName(1, "Аня");
    const gameplay::GameData& game = lab.env().game;
    const ui::MarkupContext markup = ui::makeMarkupContext(game, lab.state, nullptr, nullptr);
    CHECK(ui::parseMarkup("{actor:1} и {actor:2}", markup).text == "Аня и Енотёнок");
    CHECK(gameplay::actorDisplayName(lab.state, game.database, 1,
                                     [&game](std::string_view key) { return game.text(key); }) == "Аня");
}

// --- ввод имени без клавиатуры (M16b) ---

TEST_CASE("Ввод имени: сетка букв с геймпада — «отмена» стирает, буквы, «меню» — на «Готово»") {
    ScreenLab lab(1.0);
    lab.input.setLastDevice(input::Device::Gamepad);
    lab.open(ui::createNameInputScene(lab.env(), nameInput()));
    lab.step();
    REQUIRE(lab.input.context() == input::Context::Text);
    // Сетка прячет экранную клавиатуру, набор при этом включён.
    CHECK_FALSE(lab.input.text().options().screenKeyboard);
    CHECK(lab.input.text().options().kind == input::TextKind::Name);
    for (int i = 0; i < 5; ++i) {
        lab.press(Action::Cancel, input::Device::Gamepad); // «Енот» стёрт; пятый раз — стирать нечего
    }
    REQUIRE(lab.input.context() == input::Context::Text); // «отмена» в сетке экран не закрывает
    // Кириллица: «А» — первая буква, «л» — пятая строка (строчные со второй половины), вторая колонка.
    lab.press(Action::Ok, input::Device::Gamepad);
    for (int i = 0; i < 4; ++i) {
        lab.press(Action::Down, input::Device::Gamepad);
    }
    lab.press(Action::Right, input::Device::Gamepad);
    lab.press(Action::Ok, input::Device::Gamepad);
    lab.press(Action::Menu, input::Device::Gamepad); // курсор — на «Готово»
    lab.press(Action::Ok, input::Device::Gamepad);
    REQUIRE(lab.state.actorName(1) != nullptr);
    CHECK(*lab.state.actorName(1) == "Ал");
    CHECK(lab.input.context() != input::Context::Text);
}

TEST_CASE("Ввод имени: клавиша клавиатуры сменяет сетку набором, кнопка геймпада — набор сеткой") {
    ScreenLab lab(1.0);
    lab.input.setLastDevice(input::Device::Gamepad);
    lab.open(ui::createNameInputScene(lab.env(), nameInput()));
    lab.step();
    REQUIRE_FALSE(lab.input.text().options().screenKeyboard);
    lab.type("ик"); // набранное с клавиатуры — в поле, дальше — набор
    CHECK(lab.input.text().options().screenKeyboard);
    // Кнопка геймпада только показывает сетку: «действие» не принимает имя.
    lab.press(Action::Ok, input::Device::Gamepad);
    CHECK_FALSE(lab.input.text().options().screenKeyboard);
    CHECK(lab.state.actorName(1) == nullptr);
    lab.key(SDL_SCANCODE_RETURN); // Enter — снова набор, и «Готово» под курсором набора
    REQUIRE(lab.state.actorName(1) != nullptr);
    CHECK(*lab.state.actorName(1) == "Енотик");
}

TEST_CASE("Ввод имени на телефоне: экранная клавиатура, спрятанная игроком, — сетка; «Клавиатура» — снова набор") {
    ScreenLab lab(1.0);
    lab.setScreenKeyboard(true);
    lab.input.setLastDevice(input::Device::Touch);
    lab.open(ui::createNameInputScene(lab.env(), nameInput()));
    lab.step();
    CHECK(lab.input.text().options().screenKeyboard); // экранный геймпад на телефоне — экранная клавиатура
    // Набор (автоматический — как с экранной клавиатуры) — по-прежнему набор, текст — в поле.
    lab.input.setLastDevice(input::Device::Touch);
    lab.input.injectText({input::TextEditKind::Insert, "ик"});
    lab.step();
    CHECK(lab.input.text().options().screenKeyboard);
    CHECK(lab.input.lastDevice() == input::Device::Keyboard);
    SDL_Event event{};
    event.type = SDL_EVENT_SCREEN_KEYBOARD_SHOWN;
    lab.input.handleEvent(event);
    lab.step();
    CHECK(lab.input.text().options().screenKeyboard);
    event.type = SDL_EVENT_SCREEN_KEYBOARD_HIDDEN; // игрок спрятал клавиатуру жестом «назад»
    lab.input.handleEvent(event);
    lab.step();
    CHECK_FALSE(lab.input.text().options().screenKeyboard);
    // Команды сетки на телефоне: …, «Клавиатура», «По умолчанию», «Готово».
    lab.press(Action::Menu, input::Device::Touch);
    lab.press(Action::Up, input::Device::Touch);
    lab.press(Action::Up, input::Device::Touch);
    lab.press(Action::Ok, input::Device::Touch);
    CHECK(lab.input.text().options().screenKeyboard);
    CHECK(lab.input.context() == input::Context::Text);
}

TEST_CASE("Ввод имени: у языка без сетки (пустой список страниц) геймпад выбирает «Готово» в наборе") {
    ScreenLab lab(1.0);
    lab.project().controls.letterPages.emplace();
    lab.input.setLastDevice(input::Device::Gamepad);
    lab.open(ui::createNameInputScene(lab.env(), nameInput()));
    lab.step();
    CHECK(lab.input.text().options().screenKeyboard); // сетки нет — набор
    lab.press(Action::Ok, input::Device::Gamepad);
    CHECK(lab.input.context() != input::Context::Text);
    CHECK(lab.state.actorName(1) == nullptr); // принято имя из базы данных
}
