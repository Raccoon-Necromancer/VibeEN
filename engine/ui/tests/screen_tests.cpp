// Экраны меню и магазина без окна и GPU: демо-проект (только чтение), окно 1280×720 с рендерером-заглушкой,
// ввод — синтетические нажатия действий.

#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/ui/screens.hpp>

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

    input::Input input;
    gameplay::GameState state;
    FakeFlow flow;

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
