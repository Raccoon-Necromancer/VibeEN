// Экраны меню и магазина без окна и GPU: демо-проект (только чтение), окно 1280×720 с рендерером-заглушкой,
// ввод — синтетические касания и клавиши. Координаты в проверках — лп интерфейса, как в раскладке экранов.

#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/ui/screens.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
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
    gameplay::SaveStore m_saves{(std::filesystem::temp_directory_path() / "rccfrg-ui-screens-no-saves").string(), 3};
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

// Главное меню: окно команд от (16, 16) лп, поля окна по умолчанию 20 × 14 лп, строка 52 лп.
constexpr float kCommandX = 80.0f;
constexpr float commandRow(int row) {
    return 16.0f + 14.0f + 52.0f * static_cast<float>(row) + 26.0f;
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
