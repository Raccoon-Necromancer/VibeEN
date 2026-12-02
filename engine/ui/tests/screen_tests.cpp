// Экраны меню и магазина без окна и GPU: демо-проект (только чтение), окно 1280×720 с рендерером-заглушкой,
// ввод — синтетические касания и клавиши. Координаты в проверках — лп интерфейса, как в раскладке экранов.

#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>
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

constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 720;

// Рендерер без GPU: текстуры — только номера.
class FakeRenderer final : public render::Renderer {
public:
    render::Texture createTexture(const render::Image& image, render::TextureFilter /*filter*/) override {
        return {++m_nextId, image.width, image.height};
    }
    bool updateTexture(const render::Texture& /*texture*/, int /*x*/, int /*y*/,
                       const render::Image& /*region*/) override {
        return true;
    }
    render::Texture whiteTexture() const override { return {1000, 1, 1}; }
    void destroyTexture(render::Texture& texture) override { texture = {}; }
    render::SpriteMesh createSpriteMesh(const render::Texture& /*texture*/,
                                        std::span<const render::SpriteQuad> /*quads*/) override {
        return {};
    }
    void destroySpriteMesh(render::SpriteMesh& mesh) override { mesh = {}; }
    void setWorldScaling(render::WorldScaling /*scaling*/) override {}
    render::WorldScaling worldScaling() const override { return render::WorldScaling::PixelArt; }
    double worldSnapScale() const override { return 1.0; }
    bool beginFrame(render::Color /*barColor*/) override { return true; }
    const render::Viewport& viewport() const override { return m_viewport; }
    void setView(const render::RectF& /*logicalRect*/) override {}
    void drawSprite(const render::Texture& /*texture*/, const render::RectF& /*source*/,
                    const render::RectF& /*target*/, render::Color /*tint*/) override {}
    void drawSpriteMesh(const render::SpriteMesh& /*mesh*/) override {}
    render::GeometryRange uploadGeometry(std::span<const render::Vertex2D> /*vertices*/,
                                         std::span<const std::uint32_t> /*indices*/) override {
        return {};
    }
    void drawGeometry(const render::Texture& /*texture*/, const render::GeometryRange& /*geometry*/,
                      std::uint32_t /*firstIndex*/, std::uint32_t /*indexCount*/) override {}
    void setClip(const render::PixelRect& /*rect*/) override {}
    void resetClip() override {}
    void beginUi() override {}
    void endFrame() override {}
    void onWindowResized() override {}
    void onSurfaceLost() override {}
    void onSurfaceRestored() override {}
    void requestScreenshot(const std::string& /*path*/) override {}
    std::string deviceName() const override { return "fake"; }
    render::FrameStats frameStats() const override { return {}; }

private:
    std::uint32_t m_nextId = 0;
    render::Viewport m_viewport = render::computeViewport(kWindowWidth, kWindowHeight);
};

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

    void tap(float x, float y) {
        input.injectTap(windowX(x), windowY(y));
        step();
    }

    // Палец ведут по вертикали за несколько шагов и отпускают.
    void drag(float x, float fromY, float toY) {
        finger(SDL_EVENT_FINGER_DOWN, x, fromY);
        step();
        constexpr int kMoves = 4;
        for (int i = 1; i <= kMoves; ++i) {
            finger(SDL_EVENT_FINGER_MOTION, x,
                   fromY + (toY - fromY) * static_cast<float>(i) / static_cast<float>(kMoves));
            step();
        }
        finger(SDL_EVENT_FINGER_UP, x, toY);
        step();
    }

    input::Input input;
    gameplay::GameState state;
    FakeFlow flow;

private:
    // Лп интерфейса → пиксели окна.
    [[nodiscard]] float windowX(float x) const {
        const render::UiArea area = m_ui.area(m_renderer.viewport());
        return static_cast<float>(m_renderer.viewport().output.x) + area.x + x * area.unit;
    }
    [[nodiscard]] float windowY(float y) const {
        const render::UiArea area = m_ui.area(m_renderer.viewport());
        return static_cast<float>(m_renderer.viewport().output.y) + area.y + y * area.unit;
    }

    void finger(SDL_EventType type, float x, float y) {
        SDL_Event event{};
        event.type = type;
        event.tfinger.touchID = 7;
        event.tfinger.fingerID = 1;
        event.tfinger.x = windowX(x) / static_cast<float>(kWindowWidth);
        event.tfinger.y = windowY(y) / static_cast<float>(kWindowHeight);
        input.handleEvent(event);
    }

    std::optional<gameplay::GameData> m_game;
    render::UiMetrics m_metrics;
    ui::UiContext m_ui{.input = input,
                       .text = nullptr,
                       .skin = nullptr,
                       .audio = nullptr,
                       .metrics = &m_metrics,
                       .icons = nullptr,
                       .sounds = {},
                       .touchButtons = false};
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

// Главное меню: окно команд от (16, 16) лп, поля окна по умолчанию 20 × 14 лп, строка 52 лп.
constexpr float kCommandX = 80.0f;
constexpr float commandRow(int row) {
    return 16.0f + 14.0f + 52.0f * static_cast<float>(row) + 26.0f;
}

// Предметы на экране 1280 лп: список от (16, 204) лп в две колонки по 614 лп, середина первой строки — 244 лп.
constexpr float kFirstColumnX = 333.0f;
constexpr float kSecondColumnX = 947.0f;
constexpr float kItemRowY = 244.0f;

// Магазин на экране 1280 лп: команды — три колонки от (26, 128) лп шириной 958 лп, середина «Продать» —
// (505, 154) лп; список продажи — от (26, 218) лп, строка 52 лп.
constexpr float kSellX = 505.0f;
constexpr float kShopCommandY = 154.0f;
constexpr float kSellListX = 126.0f;
constexpr float sellRow(int row) {
    return 218.0f + 52.0f * static_cast<float>(row) + 26.0f;
}

data::ShopCommand carrotShop() {
    data::ShopCommand command;
    command.goods.push_back({data::ItemKind::Item, 1, -1});
    return command;
}

} // namespace

TEST_CASE("Главное меню: свайп по списку команд не отменяет раскладка каждого кадра (M7a)") {
    // Масштаб интерфейса 1,5 (телефон): из восьми команд видно шесть, список листается. Раскладка
    // ставила курсор через setIndex — и возвращала список к курсору («Предметы») после каждого шага.
    ScreenLab lab(1.5);
    lab.open(ui::createMenuScene(lab.env()));
    lab.drag(kCommandX, commandRow(4), commandRow(2)); // на две строки вверх: видно «Снаряжение»…«На титул»
    lab.tap(kCommandX, commandRow(5)); // нижняя видимая строка — «На титул» (без прокрутки там «Сохранить»)
    lab.press(Action::Left); // в вопросе — «Да»
    lab.press(Action::Ok);
    CHECK(lab.flow.toTitleCalls == 1);
}

TEST_CASE("Предметы: вещь кончилась — следующую на её месте применяет только второй тап (M7a)") {
    // Выделение первым тапом пережило смену списка: последняя морковка применена, пирожок сдвинулся на
    // её строку, и первый же тап по нему применял его — без описания.
    ScreenLab lab(1.0);
    usableOnParty(lab.database());
    lab.setItems({{1, 1}, {2, 2}});
    lab.open(ui::createMenuScene(lab.env()));
    lab.tap(kCommandX, commandRow(0)); // «Предметы»
    lab.press(Action::Ok); // из вкладок — в список
    lab.tap(kFirstColumnX, kItemRowY); // морковка: выделить
    lab.tap(kFirstColumnX, kItemRowY); // и применить
    REQUIRE(lab.count(1) == 0);

    lab.tap(kFirstColumnX, kItemRowY); // пирожок на её месте — только выделение
    CHECK(lab.count(2) == 2);
    lab.tap(kFirstColumnX, kItemRowY);
    CHECK(lab.count(2) == 1);
    // В строке та же вещь (стало меньше штук) — выделение держится: следующий тап сразу применяет.
    lab.tap(kFirstColumnX, kItemRowY);
    CHECK(lab.count(2) == 0);
}

TEST_CASE("Предметы: в выделенной строке другая вещь при том же числе строк — двойной тап заново (M7a)") {
    ScreenLab lab(1.0);
    usableOnParty(lab.database());
    lab.setItems({{1, 1}, {2, 1}});
    lab.open(ui::createMenuScene(lab.env()));
    lab.tap(kCommandX, commandRow(0));
    lab.press(Action::Ok);
    lab.tap(kSecondColumnX, kItemRowY); // пирожок: выделить
    // Вместо пирожка в той же строке роса, строк столько же.
    lab.party().changeItems(data::ItemKind::Item, 2, -1);
    lab.party().changeItems(data::ItemKind::Item, 3, 1);
    lab.step();
    lab.tap(kSecondColumnX, kItemRowY); // роса — только выделение
    CHECK(lab.count(3) == 1);
    lab.tap(kSecondColumnX, kItemRowY);
    CHECK(lab.count(3) == 0);
}

TEST_CASE("Магазин: вещь продана вся — следующую на её месте открывает только второй тап (M7a)") {
    ScreenLab lab(1.0);
    lab.setItems({{1, 1}, {2, 2}});
    lab.open(ui::createShopScene(lab.env(), carrotShop()));
    lab.tap(kSellX, kShopCommandY); // «Продать»
    lab.tap(kSellListX, sellRow(0)); // морковка: выделить
    lab.tap(kSellListX, sellRow(0)); // окно количества
    lab.press(Action::Ok); // продать одну — последнюю
    REQUIRE(lab.count(1) == 0);

    lab.tap(kSellListX, sellRow(0)); // пирожок на её месте — только выделение
    lab.press(Action::Ok); // «действие» в списке открывает окно количества, а не продаёт
    CHECK(lab.count(2) == 2);
    lab.press(Action::Ok); // продать в окне количества
    CHECK(lab.count(2) == 1);
}

TEST_CASE("Магазин: в выделенной строке продажи другая вещь при том же числе строк — двойной тап заново (M7a)") {
    ScreenLab lab(1.0);
    lab.setItems({{1, 1}, {2, 1}});
    lab.open(ui::createShopScene(lab.env(), carrotShop()));
    lab.tap(kSellX, kShopCommandY);
    lab.tap(kSellListX, sellRow(1)); // пирожок: выделить
    lab.party().changeItems(data::ItemKind::Item, 2, -1);
    lab.party().changeItems(data::ItemKind::Item, 3, 1);
    lab.step();
    lab.tap(kSellListX, sellRow(1)); // роса — только выделение
    lab.press(Action::Ok); // окно количества
    CHECK(lab.count(3) == 1);
    lab.press(Action::Ok);
    CHECK(lab.count(3) == 0);
}
