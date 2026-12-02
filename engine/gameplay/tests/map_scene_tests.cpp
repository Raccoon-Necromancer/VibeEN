// Сцена карты без окна и GPU: демо-проект во временной папке, карта «lab» из теста, рендерер-заглушка,
// ввод — синтетические события SDL, окно сообщений — заглушка, которая держит сообщение открытым, пока
// тест не разрешит ответить.

#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/renderer.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <ostream>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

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
    render::Viewport m_viewport = render::computeViewport(1280, 720);
};

// Окно сообщений: сообщение открыто, пока тест не выставит answer.
class HeldMessages final : public MessageView {
public:
    bool answer = false;
    int shown = 0; // сколько сообщений было открыто

    void update(MessageModel& model) override {
        if (!model.isOpen()) {
            return;
        }
        if (model.serial() != m_seen) {
            m_seen = model.serial();
            ++shown;
        }
        if (answer) {
            model.answer(model.request().hasChoices() ? 0 : -1);
        }
    }
    void draw(render::Renderer& /*renderer*/, const MessageModel& /*model*/, double /*alpha*/) override {}

private:
    std::uint64_t m_seen = 0;
};

// Карта 9×5 из пола дома демо (тайл 22 проходим); события — из теста.
std::string labMap(std::string_view events) {
    std::string tiles;
    for (int i = 0; i < 9 * 5; ++i) {
        tiles += i == 0 ? "22" : ", 22";
    }
    return R"({ "format": "rccfrg.map", "version": 2, "id": "lab", "name": "Лаборатория", "width": 9, "height": 5,
  "tileset": "field", "layers": [ { "name": "ground", "tiles": [ )" +
           tiles + R"( ] } ], "events": )" + std::string(events) + " }";
}

struct Cell {
    int x = 0;
    int y = 0;
    friend bool operator==(const Cell&, const Cell&) = default;
};

[[maybe_unused]] std::ostream& operator<<(std::ostream& out, const Cell& cell) {
    return out << '(' << cell.x << ", " << cell.y << ')';
}

// Временная папка теста. Имя — своё у каждого процесса: тесты из нескольких папок сборки (linux-debug, linux-asan)
// идут одновременно и с общим именем удаляли бы файлы друг друга. Папка удаляется в деструкторе — и когда тест
// остановился на REQUIRE.
class TempFolder {
public:
    explicit TempFolder(const char* name) : m_path(std::filesystem::temp_directory_path() / (name + processSuffix())) {
        std::filesystem::remove_all(m_path);
    }
    ~TempFolder() {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

private:
    // Случайный суффикс, один на процесс.
    static std::string processSuffix() {
        static const std::string suffix = [] {
            std::random_device random;
            return '-' + std::to_string((std::uint64_t{random()} << 32U) | random());
        }();
        return suffix;
    }

    std::filesystem::path m_path;
};

// Демо-проект с картой «lab» и всё, что нужно сцене карты.
class Lab {
public:
    Lab(const char* name, std::string_view events) : m_folder(name) {
        std::filesystem::copy(RCCFRG_DEMO_DIR, m_folder.path(), std::filesystem::copy_options::recursive);
        writeMap(events);
        auto loaded = loadGameData((m_folder.path() / "game.rccfrg").string());
        REQUIRE_MESSAGE(loaded.ok(), loaded.error);
        m_game.emplace(std::move(*loaded.value));
        m_game->maps.maps.push_back({"lab", "lab.json", ""});
        m_resources = std::make_unique<ResourceCache>(m_renderer, m_game->paths, render::TextureFilter::Nearest);
        input::applyDefaultKeyBindings(input);
        m_context = std::make_unique<MapContext>(MapContext{.game = *m_game,
                                                            .resources = *m_resources,
                                                            .input = input,
                                                            .state = state,
                                                            .text = nullptr,
                                                            .messageView = &messages,
                                                            .audio = nullptr,
                                                            .plugins = nullptr,
                                                            .frame = 0,
                                                            .screens = nullptr,
                                                            .uiMetrics = nullptr,
                                                            .reservedCommonEvents = {},
                                                            .music = {},
                                                            .alwaysDash = false,
                                                            .autosave = {},
                                                            .showDebug = false,
                                                            .debugButton = false,
                                                            .menuButton = false,
                                                            .debugText = {}});
    }

    ~Lab() {
        // Сцена и ресурсы — до папки проекта (её удаляет m_folder).
        m_scene.reset();
        m_context.reset();
        m_resources.reset();
    }

    Lab(const Lab&) = delete;
    Lab& operator=(const Lab&) = delete;

    // События «lab» на диске. Сцена читает карту при открытии: так проект меняют между сохранением и
    // загрузкой (горячая перезагрузка плейтеста — тоже снимок и загрузка).
    void writeMap(std::string_view events) {
        std::ofstream(m_folder.path() / "data/maps/lab.json", std::ios::binary) << labMap(events);
    }

    // Открыть «lab» с героем в клетке; restore — загрузка сохранения (GameState — из него).
    MapScene& open(int x, int y, const GameSnapshot* restore = nullptr) {
        m_scene.reset();
        if (restore != nullptr) {
            state = restore->state;
        }
        MapScene::Start start{"lab", x, y, Direction::Right};
        start.restore = restore;
        auto created = MapScene::create(*m_context, start);
        REQUIRE_MESSAGE(created.ok(), created.error);
        m_scene = std::move(*created.value);
        m_scene->start();
        return *m_scene;
    }

    // Сохранить и загрузить: снимок сцены проходит через файл сохранения, герой — в клетке (x, y). edit меняет
    // снимок перед записью (испорченный или собранный вручную файл).
    MapScene& reload(int x, int y, const std::function<void(GameSnapshot&)>& edit = {}) {
        GameSnapshot snapshot = m_scene->snapshot();
        if (edit) {
            edit(snapshot);
        }
        const auto loaded =
            decodeSave(encodeSave(makeSaveHeader(snapshot, "Лаборатория", 1), snapshot), "slot01.rccsave");
        REQUIRE_MESSAGE(loaded.ok(), loaded.error);
        return open(x, y, &loaded.value->snapshot);
    }

    void run(int steps) {
        for (int i = 0; i < steps; ++i) {
            input.beginStep();
            m_scene->update();
        }
    }

    void key(SDL_Scancode scancode, bool down) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.scancode = scancode;
        event.key.down = down;
        input.handleEvent(event);
    }

    // Нарисовать кадр: только после этого сцена знает, где карта на экране, и тап ведёт героя.
    void draw() { m_scene->draw(m_renderer, 0.0); }

    // Короткий тап по клетке.
    void tap(Cell cell) {
        const auto [x, y] = cellPoint(cell);
        input.injectTap(x, y);
    }

    // Левая кнопка мыши над клеткой: нажать или отпустить (палец, который держат).
    void mouse(Cell cell, bool down) {
        const auto [x, y] = cellPoint(cell);
        SDL_Event event{};
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = down;
        event.button.x = x;
        event.button.y = y;
        input.handleEvent(event);
    }

    [[nodiscard]] Cell cellOf(scene::Entity entity) const {
        const auto& grid = m_scene->world().registry().get<scene::GridPosition>(entity);
        return {grid.x, grid.y};
    }
    [[nodiscard]] Cell eventCell(int eventId) const { return cellOf(m_scene->eventEntity(eventId)); }
    [[nodiscard]] Cell heroCell() const { return cellOf(m_scene->player()); }

    input::Input input;
    GameState state;
    HeldMessages messages;

private:
    // Середина клетки в пикселях окна. Карта «lab» меньше экрана: камера ставит её посередине, куда бы ни
    // встал герой.
    [[nodiscard]] std::pair<float, float> cellPoint(Cell cell) const {
        const render::Viewport& viewport = m_renderer.viewport();
        const MapWorld& world = m_scene->world();
        const auto tile = static_cast<float>(world.tileSize());
        const render::Camera2D camera = render::followCamera(
            0.0f, 0.0f, static_cast<float>(viewport.visibleWidth), static_cast<float>(viewport.visibleHeight),
            world.pixelWidth(), world.pixelHeight(), m_renderer.worldSnapScale());
        const auto scale = static_cast<float>(viewport.scale);
        return {static_cast<float>(viewport.output.x) + ((static_cast<float>(cell.x) + 0.5f) * tile - camera.x) * scale,
                static_cast<float>(viewport.output.y) +
                    ((static_cast<float>(cell.y) + 0.5f) * tile - camera.y) * scale};
    }

    TempFolder m_folder; // первое из своих полей: удаляется после них
    FakeRenderer m_renderer;
    std::optional<GameData> m_game;
    std::unique_ptr<ResourceCache> m_resources;
    std::unique_ptr<MapContext> m_context;
    std::unique_ptr<MapScene> m_scene;
};

// Маршрут страницы по умолчанию у routeEvents и walkerAfterPages: без повтора на две клетки вправо.
constexpr std::string_view kRightTwice = R"("repeat": false,
                    "route": [ { "move": "right" }, { "move": "right" } ])";

// Ходок (1) идёт маршрутом страницы route (по умолчанию — без повтора на две клетки вправо, из (1, 1) в
// (3, 1); шаг — 12 кадров: первый — кадры 1…12, последний — 13…24). Толчок (2) — параллельное событие: через
// pushWait кадров маршрут из команды для Ходока (повернуться вниз), потом своя страница «A».
std::string routeEvents(int pushWait, std::string_view route = kRightTwice) {
    return R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "right" },
      "movement": { "type": "route", "speed": 4, )" +
           std::string(route) + R"( } } ] },
  { "id": 2, "name": "Толчок", "x": 8, "y": 4, "pages": [
      { "trigger": "parallel", "priority": "below", "commands": [
          { "cmd": "wait", "frames": )" +
           std::to_string(pushWait) + R"( },
          { "cmd": "move-route", "target": 1, "route": [ { "turn": "down" } ] },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] }
])";
}

// Кадров, через которые Ходок (1) оказался в клетке (не больше limit).
int framesUntil(Lab& lab, Cell cell, int limit = 300) {
    int frames = 0;
    for (; frames < limit && lab.eventCell(1) != cell; ++frames) {
        lab.run(1);
    }
    return frames;
}

// Когда и куда Ходок (1) переходил в следующие frames кадров: «кадр:(x, y)» при каждой смене клетки (клетка
// меняется в начале шага).
std::string walkerTrace(Lab& lab, int frames) {
    std::ostringstream trace;
    Cell last = lab.eventCell(1);
    for (int frame = 1; frame <= frames; ++frame) {
        lab.run(1);
        if (const Cell cell = lab.eventCell(1); cell != last) {
            trace << frame << ':' << cell << ' ';
            last = cell;
        }
    }
    return trace.str();
}

// Ходок (1) без маршрута: его убрали в редакторе.
constexpr std::string_view kStillWalker = R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "right" } } ] }
])";

// Единственная страница Ходока (1) — по его самопереключателю «A», маршрут без повтора на две клетки вправо.
constexpr std::string_view kHiddenWalker = R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ { "conditions": { "selfSwitch": "A" },
      "graphic": { "sheet": "villager", "direction": "right" },
      "movement": { "type": "route", "speed": 4, "repeat": false,
                    "route": [ { "move": "right" }, { "move": "right" } ] } } ] }
])";

// Ходоку (1) добавили страницу 1 без условий (активна она) со своим маршрутом без повтора — на две клетки вниз.
constexpr std::string_view kTwoPageWalker = R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "right" },
      "movement": { "type": "route", "speed": 4, "repeat": false,
                    "route": [ { "move": "right" }, { "move": "right" } ] } },
    { "graphic": { "sheet": "villager", "direction": "down" },
      "movement": { "type": "route", "speed": 4, "repeat": false,
                    "route": [ { "move": "down" }, { "move": "down" } ] } } ] }
])";

// Ходок (1): перед страницей с маршрутом route (по умолчанию — без повтора на две клетки вправо) — before страниц без
// маршрута. Активна последняя страница, с маршрутом; её номер — before.
std::string walkerAfterPages(int before, std::string_view route = kRightTwice) {
    std::string pages;
    for (int i = 0; i < before; ++i) {
        pages += R"({ "graphic": { "sheet": "villager", "direction": "down" } }, )";
    }
    return R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ )" +
           pages + R"({
      "graphic": { "sheet": "villager", "direction": "right" },
      "movement": { "type": "route", "speed": 4, )" +
           std::string(route) + R"( } } ] }
])";
}

// Ходок (1) в (1, 1), through — «сквозь» его страницы; route — маршрут страницы без шагов движения (пусто — без
// маршрута). С push — ещё Толчок (2), параллельное событие: маршрут из команды включает Ходоку «сквозь», потом своя
// страница «A».
std::string stillWalkerEvents(bool through, bool push, std::string_view route = {}) {
    std::string events = R"([
  { "id": 1, "name": "Ходок", "x": 1, "y": 1, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "right" }, "through": )" +
                         std::string(through ? "true" : "false");
    if (!route.empty()) {
        events += R"(, "movement": { "type": "route", "speed": 4, )" + std::string(route) + " }";
    }
    events += " } ] }";
    if (push) {
        events += R"(,
  { "id": 2, "name": "Толчок", "x": 8, "y": 4, "pages": [
      { "trigger": "parallel", "priority": "below", "commands": [
          { "cmd": "move-route", "target": 1, "route": [ { "through": true } ] },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] })";
    }
    return events + "\n]";
}

// Герой шагает вверх и идёт ещё 30 кадров.
void stepHeroUp(Lab& lab) {
    lab.key(SDL_SCANCODE_UP, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_UP, false);
    lab.run(30);
}

// Подсказка (1) — параллельное событие: через 4 кадра сообщение, потом своя страница «A».
constexpr std::string_view kHintEvents = R"([
  { "id": 1, "name": "Подсказка", "x": 8, "y": 4, "pages": [
      { "trigger": "parallel", "priority": "below", "commands": [
          { "cmd": "wait", "frames": 4 },
          { "cmd": "text", "text": "Подсказка" },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] }
])";

// Дверь (1) с «касанием» ниже персонажей прибавляет переменную 20. Подсказка (2) — параллельное
// событие: через 4 кадра сообщение, потом своя страница «A». Житель (3) за дверью: разговор («действие»)
// прибавляет переменную 21.
constexpr std::string_view kTouchEvents = R"([
  { "id": 1, "name": "Дверь", "x": 3, "y": 2, "pages": [ { "trigger": "touch", "priority": "below",
      "commands": [ { "cmd": "set-var", "id": 20, "op": "+=", "value": 1 } ] } ] },
  { "id": 2, "name": "Подсказка", "x": 8, "y": 4, "pages": [
      { "trigger": "parallel", "priority": "below", "commands": [
          { "cmd": "wait", "frames": 4 },
          { "cmd": "text", "text": "Подсказка" },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] },
  { "id": 3, "name": "Житель", "x": 4, "y": 2, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "left" }, "trigger": "action",
      "commands": [ { "cmd": "set-var", "id": 21, "op": "+=", "value": 1 } ] } ] }
])";

} // namespace

TEST_CASE("Маршрут страницы без повтора не начинается заново после маршрута из команды и после загрузки (M7a)") {
    Lab lab("rccfrg-map-scene-route", routeEvents(60));
    MapScene& scene = lab.open(7, 3);
    lab.run(50);
    CHECK(lab.eventCell(1) == Cell{3, 1}); // маршрут страницы пройден
    REQUIRE(scene.eventPage(2) == 0);

    // Маршрут из команды кончился — маршрут страницы не начинается снова (Ходок шёл бы до (5, 1)).
    lab.run(150);
    REQUIRE(scene.eventPage(2) == 1);
    CHECK(scene.world().registry().get<scene::GridPosition>(scene.eventEntity(1)).direction == Direction::Down);
    CHECK(lab.eventCell(1) == Cell{3, 1});

    // Сохранение и загрузка: пройденный маршрут остаётся пройденным.
    lab.reload(7, 3);
    CHECK(lab.eventCell(1) == Cell{3, 1});
    lab.run(100);
    CHECK(lab.eventCell(1) == Cell{3, 1});
}

TEST_CASE("Маршрут из команды посреди маршрута страницы без повтора: тот продолжается с того же шага (M7a)") {
    // Маршрут из команды приходит в первом шаге Ходока, в последнем, в кадр, когда последний кончается, и после
    // конца. Ходок всё равно приходит в (3, 1): маршрут страницы не начинается заново с первого шага (было (4, 1)
    // и (5, 1)).
    for (const int wait : {6, 18, 24, 40}) {
        CAPTURE(wait);
        Lab lab("rccfrg-map-scene-route-forced", routeEvents(wait));
        MapScene& scene = lab.open(7, 3);
        lab.run(150);
        REQUIRE(scene.eventPage(2) == 1);
        CHECK(lab.eventCell(1) == Cell{3, 1});
    }
}

TEST_CASE("Маршрут страницы, сохранённый посреди пути, после загрузки идёт дальше с того же шага (M7a)") {
    // Сохранение в первом шаге Ходока, в последнем и после конца: после загрузки он приходит ровно в (3, 1) —
    // маршрут не начинается заново от сохранённой клетки (было (4, 1) и (5, 1)). Проверяется клетка, а не кадр:
    // сохранённый посреди шага Ходок после загрузки сразу в клетке, куда шёл, и следующий шаг начинает раньше, чем
    // без сохранения (остаток шага теряется).
    for (const int frames : {5, 20, 30}) {
        CAPTURE(frames);
        Lab lab("rccfrg-map-scene-route-unfinished", routeEvents(600));
        lab.open(7, 3);
        lab.run(frames);
        lab.reload(7, 3);
        lab.run(100);
        CHECK(lab.eventCell(1) == Cell{3, 1});
    }

    // Сохранение, пока маршрут страницы прерван маршрутом из команды (тот ждёт конца первого шага): в снимке —
    // шаг прерванного маршрута. После загрузки Толчок толкает Ходока снова (команда ждёт конца маршрута, своя
    // страница «A» ещё не включена).
    {
        Lab lab("rccfrg-map-scene-route-pushed", routeEvents(6));
        lab.open(7, 3);
        lab.run(10);
        lab.reload(7, 3);
        lab.run(100);
        CHECK(lab.eventCell(1) == Cell{3, 1});
    }

    // Маршрут с повтором (патруль между (1, 1) и (3, 1)) после загрузки не сдвигается.
    Lab lab("rccfrg-map-scene-route-patrol", routeEvents(600, R"("route": [ { "move": "right" }, { "move": "right" },
        { "move": "left" }, { "move": "left" } ])"));
    lab.open(7, 3);
    lab.run(20); // второй шаг вправо
    lab.reload(7, 3);
    for (int frame = 0; frame < 200; ++frame) {
        lab.run(1);
        const Cell cell = lab.eventCell(1);
        CAPTURE(frame);
        REQUIRE(cell.x >= 1);
        REQUIRE(cell.x <= 3);
    }
}

TEST_CASE("После загрузки посреди маршрута страницы его скорость и «сквозь» — как до сохранения (M7a)") {
    // Ходок медленно (скорость 1 — 64 кадра на клетку) идёт сквозь героя, который стоит в (3, 1).
    Lab lab("rccfrg-map-scene-route-speed", routeEvents(600, R"("repeat": false, "route": [ { "through": true },
        { "speed": 1 }, { "move": "right" }, { "move": "right" } ])"));
    lab.open(3, 1);
    lab.run(5); // первый шаг
    REQUIRE(lab.eventCell(1) == Cell{2, 1});
    MapScene& scene = lab.reload(3, 1);
    lab.run(30);
    CHECK(lab.eventCell(1) == Cell{3, 1}); // шагнул в клетку героя — «сквозь» действует
    CHECK(scene.world().isMoving(scene.eventEntity(1))); // и медленно: 30 кадров из 64
    lab.run(100);
    CHECK(lab.eventCell(1) == Cell{3, 1});
}

TEST_CASE("Отметка «маршрут пройден» из сохранения не переходит на другую страницу события (M7a)") {
    // Маршрут Ходока без повтора пройден — в снимке "routeDone". Проект меняют между сохранением и загрузкой
    // (горячая перезагрузка плейтеста — тоже снимок и загрузка): отметка — о маршруте, который был пройден, а
    // не о странице, активной после загрузки.
    const auto finishRoute = [](Lab& lab) {
        lab.open(7, 3);
        lab.run(50);
        REQUIRE(lab.eventCell(1) == Cell{3, 1});
    };

    // Маршрут убрали, потом вернули: страница без маршрута отметку не держит (не пишет в следующий снимок), и
    // вернувшийся маршрут идёт снова.
    {
        Lab lab("rccfrg-map-scene-route-removed", routeEvents(600));
        finishRoute(lab);
        lab.writeMap(kStillWalker);
        lab.reload(7, 3);
        lab.run(50);
        CHECK(lab.eventCell(1) == Cell{3, 1});
        lab.writeMap(routeEvents(600));
        lab.reload(7, 3);
        lab.run(50);
        CHECK(lab.eventCell(1) == Cell{5, 1});
    }

    // Маршрут стал повторяющимся (патруль вправо-влево): отметка его не останавливает.
    {
        Lab lab("rccfrg-map-scene-route-repeating", routeEvents(600));
        finishRoute(lab);
        lab.writeMap(routeEvents(600, R"("route": [ { "move": "right" }, { "move": "left" } ])"));
        lab.reload(7, 3);
        CHECK(framesUntil(lab, {4, 1}) < 300);
    }

    // После загрузки у Ходока нет активной страницы (она — по самопереключателю «A»). Страница включилась — её
    // маршрут идёт.
    {
        Lab lab("rccfrg-map-scene-route-no-page", routeEvents(600));
        finishRoute(lab);
        lab.writeMap(kHiddenWalker);
        MapScene& scene = lab.reload(7, 3);
        REQUIRE(scene.eventPage(1) == -1);
        lab.run(10);
        lab.state.setSelfSwitch("lab", 1, 'A', true);
        lab.run(50);
        REQUIRE(scene.eventPage(1) == 0);
        CHECK(lab.eventCell(1) == Cell{5, 1});
    }

    // Активна другая страница со своим маршрутом (Ходоку добавили страницу 1): отметка и шаг маршрута страницы 0
    // ей не достаются — её маршрут идёт с первого шага, на две клетки вниз. Раньше их брала любая страница с
    // маршрутом: пройденный маршрут страницы 0 не давал маршруту страницы 1 начаться, а сохранённый посреди
    // первого шага — начинал его со второго.
    for (const int frames : {50, 5}) {
        CAPTURE(frames);
        Lab lab("rccfrg-map-scene-route-other-page", routeEvents(600));
        lab.open(7, 3);
        lab.run(frames);
        const Cell saved = lab.eventCell(1);
        lab.writeMap(kTwoPageWalker);
        MapScene& scene = lab.reload(7, 3);
        REQUIRE(scene.eventPage(1) == 1);
        lab.run(100);
        CHECK(lab.eventCell(1) == Cell{saved.x, saved.y + 2});
    }
}

TEST_CASE("Состояние маршрута из сохранения узнаёт страницу по её маршруту, а не по номеру (M7a)") {
    // Перед страницей с маршрутом удалили страницу или вставили новую (горячая перезагрузка плейтеста; обновлённая
    // игра загружает старое сохранение): номер страницы другой, маршрут тот же. Пройденный маршрут без повтора
    // остаётся пройденным, сохранённый посреди первого шага идёт дальше со второго — Ходок приходит ровно в (3, 1).
    // Раньше страницу узнавали по номеру, и маршрут шёл заново: Ходок уходил в (5, 1) или (4, 1).
    for (const auto& [before, after] : {std::pair{1, 0}, std::pair{1, 2}}) {
        for (const int frames : {50, 5}) {
            CAPTURE(after);
            CAPTURE(frames);
            Lab lab("rccfrg-map-scene-route-page-moved", walkerAfterPages(before));
            REQUIRE(lab.open(7, 3).eventPage(1) == before);
            lab.run(frames);
            lab.writeMap(walkerAfterPages(after));
            REQUIRE(lab.reload(7, 3).eventPage(1) == after);
            lab.run(100);
            CHECK(lab.eventCell(1) == Cell{3, 1});
        }
    }

    // То же с «сквозь», скоростью и ожиданием из маршрута: он включает «сквозь», сбавляет скорость до 1 (64 кадра на
    // клетку против 12 у страницы) и ждёт 100 кадров перед двумя шагами вправо. Сохранение посреди ожидания (между
    // шагами), перед загрузкой страница сдвинулась: после загрузки герой проходит в клетку Ходока, а Ходок шагает в
    // те же кадры, что и без сохранения, — дожидается остатка ожидания и идёт медленно. Узнай загрузка страницу
    // по номеру хоть для одного из полей "routeThrough", "routeStepTicks", "routeWait" — герой упрётся в Ходока или
    // Ходок шагнёт раньше или быстрее; маршрут, начатый заново, шагнёт позже.
    constexpr std::string_view kThroughSlowWait = R"("repeat": false, "route": [ { "through": true }, { "speed": 1 },
                    { "wait": 100 }, { "move": "right" }, { "move": "right" } ])";
    std::string expected;
    {
        Lab lab("rccfrg-map-scene-route-page-moved-plain", walkerAfterPages(1, kThroughSlowWait));
        lab.open(1, 2);
        lab.run(40);
        stepHeroUp(lab);
        REQUIRE(lab.heroCell() == Cell{1, 1});
        expected = walkerTrace(lab, 300);
    }
    REQUIRE(expected == "30:(2, 1) 94:(3, 1) ");
    for (const int after : {0, 2}) {
        CAPTURE(after);
        Lab lab("rccfrg-map-scene-route-page-moved-through", walkerAfterPages(1, kThroughSlowWait));
        REQUIRE(lab.open(1, 2).eventPage(1) == 1);
        lab.run(40);
        lab.writeMap(walkerAfterPages(after, kThroughSlowWait));
        REQUIRE(lab.reload(1, 2).eventPage(1) == after);
        stepHeroUp(lab);
        CHECK(lab.heroCell() == Cell{1, 1});
        CHECK(walkerTrace(lab, 300) == expected);
    }

    // У страницы с тем же номером другой маршрут (на две клетки вниз): состояние прежнего ей не достаётся, её
    // маршрут идёт с первого шага. Раньше пройденный маршрут вправо не давал начаться маршруту вниз, а сохранённый
    // посреди первого шага начинал его со второго.
    for (const int frames : {50, 5}) {
        CAPTURE(frames);
        Lab lab("rccfrg-map-scene-route-page-edited", routeEvents(600));
        lab.open(7, 3);
        lab.run(frames);
        const Cell saved = lab.eventCell(1);
        lab.writeMap(routeEvents(600, R"("repeat": false, "route": [ { "move": "down" }, { "move": "down" } ])"));
        MapScene& scene = lab.reload(7, 3);
        REQUIRE(scene.eventPage(1) == 0);
        lab.run(100);
        CHECK(lab.eventCell(1) == Cell{saved.x, saved.y + 2});
    }
}

TEST_CASE("Шаг, ожидание и скорость маршрута из испорченного снимка не уводят маршрут за его шаги (M7a)") {
    // Отпечаток маршрута в снимке совпадает, а шаг, ожидание или скорость — не из этого маршрута: файл испорчен или
    // собран вручную. Загрузка не читает за концом маршрута и не берёт ожидание дольше шага "wait" и скорость не из
    // шага "speed".
    const auto load = [](const char* name, std::string_view route, int frames,
                         const std::function<void(SavedEvent&)>& edit) {
        auto lab = std::make_unique<Lab>(name, routeEvents(600, route));
        lab->open(7, 3);
        lab->run(frames);
        lab->reload(7, 3, [&edit](GameSnapshot& snapshot) {
            for (SavedEvent& event : snapshot.events) {
                if (event.id == 1) {
                    REQUIRE(event.routeHash.has_value());
                    edit(event);
                }
            }
        });
        return lab;
    };

    // Шаг за концом маршрута без повтора — маршрут пройден: Ходок стоит, где был.
    {
        const auto lab = load("rccfrg-map-scene-route-bad-step", R"("repeat": false,
            "route": [ { "move": "right" }, { "move": "right" } ])",
                              5, [](SavedEvent& event) { event.routeStep = 1000; });
        lab->run(100);
        CHECK(lab->eventCell(1) == Cell{2, 1});
    }
    // С повтором — маршрут идёт с первого шага, остаток ожидания — от последнего шага "wait" (5 кадров).
    {
        const auto lab = load("rccfrg-map-scene-route-bad-loop", R"("route": [ { "move": "right" }, { "wait": 60 } ])",
                              5, [](SavedEvent& event) {
                                  event.routeStep = 1000;
                                  event.routeWait = 5;
                              });
        CHECK(framesUntil(*lab, {3, 1}) == 6);
    }
    // Ожидание дольше шага "wait" (60 кадров) — не дольше него.
    {
        const auto lab = load("rccfrg-map-scene-route-bad-wait", R"("repeat": false,
            "route": [ { "move": "right" }, { "wait": 60 }, { "move": "right" } ])",
                              30, [](SavedEvent& event) { event.routeWait = 100000; });
        CHECK(framesUntil(*lab, {3, 1}) < 61);
    }
    // Остаток ожидания, а перед шагом не "wait" (скорость 4) — ожидания нет: Ходок шагает сразу.
    {
        const auto lab = load("rccfrg-map-scene-route-bad-before", R"("repeat": false,
            "route": [ { "move": "right" }, { "speed": 4 }, { "move": "right" } ])",
                              5, [](SavedEvent& event) {
                                  event.routeStep = 2;
                                  event.routeWait = 100;
                              });
        CHECK(framesUntil(*lab, {3, 1}) == 1);
    }
    // Скорость не из шага "speed" (такого в маршруте нет) — скорость страницы, 12 кадров на клетку.
    {
        const auto lab =
            load("rccfrg-map-scene-route-bad-speed", R"("route": [ { "move": "right" }, { "move": "left" } ])", 5,
                 [](SavedEvent& event) { event.routeStepTicks = 1000; });
        REQUIRE(framesUntil(*lab, {1, 1}) <= 1);
        CHECK(framesUntil(*lab, {2, 1}) < 20);
    }
}

TEST_CASE("Маршрут страницы, сохранённый посреди ожидания, после загрузки дожидается его конца (M7a)") {
    // Ходок шагает в (2, 1), ждёт 60 кадров и шагает в (3, 1): маршрут без повтора и с повтором, где ожидание —
    // последний шаг (после него маршрут идёт с первого). Сохранение — на 30-м кадре, посреди ожидания (между
    // шагами): после загрузки второй шаг — в тот же кадр, что и без сохранения. Раньше остаток ожидания терялся, и
    // после загрузки Ходок шагал сразу. Сохранение посреди шага так точно не продолжается — остаток шага теряется.
    constexpr std::string_view kRoutes[] = {
        R"("repeat": false, "route": [ { "move": "right" }, { "wait": 60 }, { "move": "right" } ])",
        R"("route": [ { "move": "right" }, { "wait": 60 } ])"};
    for (const std::string_view route : kRoutes) {
        CAPTURE(route);
        int expected = 0;
        {
            Lab lab("rccfrg-map-scene-route-wait-plain", routeEvents(600, route));
            lab.open(7, 3);
            expected = framesUntil(lab, {3, 1});
        }
        REQUIRE(expected > 60);
        Lab lab("rccfrg-map-scene-route-wait", routeEvents(600, route));
        lab.open(7, 3);
        lab.run(30);
        REQUIRE(lab.eventCell(1) == Cell{2, 1});
        lab.reload(7, 3);
        CHECK(30 + framesUntil(lab, {3, 1}) == expected);
    }

    // Маршрут изменили между сохранением и загрузкой (горячая перезагрузка плейтеста): ожидание стало короче или
    // перед вторым шагом уже не ожидание. Шаг и остаток ожидания из снимка — о прежнем маршруте: новый идёт с первого
    // шага от сохранённой клетки, без остатка — Ходок шагает сразу и приходит в (4, 1).
    constexpr std::string_view kEdited[] = {
        R"("repeat": false, "route": [ { "move": "right" }, { "wait": 20 }, { "move": "right" } ])",
        R"("repeat": false, "route": [ { "move": "right" }, { "speed": 4 }, { "move": "right" } ])"};
    for (const std::string_view route : kEdited) {
        CAPTURE(route);
        Lab lab("rccfrg-map-scene-route-wait-edited", routeEvents(600, kRoutes[0]));
        lab.open(7, 3);
        lab.run(30);
        lab.writeMap(routeEvents(600, route));
        lab.reload(7, 3);
        CHECK(framesUntil(lab, {3, 1}) == 1);
        lab.run(100);
        CHECK(lab.eventCell(1) == Cell{4, 1});
    }
}

TEST_CASE("Маршрут с повтором, сохранённый в следующем круге, после загрузки идёт с той же скоростью и «сквозь» "
          "(M7a)") {
    // Скорость страницы — 4 (12 кадров на клетку), шаг "speed" маршрута — 1 (64 кадра). Сохранение в последнем
    // ожидании первого круга (в снимке — первый шаг и остаток ожидания) и в ожидании второго круга, между шагами:
    // после загрузки Ходок шагает в те же кадры, что и без сохранения. Раньше скорость восстанавливалась по шагам
    // маршрута до сохранённого — как в первом круге: после загрузки Ходок снова шёл со скоростью страницы.
    const std::pair<std::string_view, int> kRoutes[] = {
        {R"("route": [ { "move": "right" }, { "speed": 1 }, { "move": "left" }, { "wait": 30 } ])", 90},
        {R"("route": [ { "move": "right" }, { "wait": 30 }, { "move": "left" }, { "speed": 1 } ])", 130}};
    for (const auto& [route, frames] : kRoutes) {
        CAPTURE(route);
        std::string expected;
        {
            Lab lab("rccfrg-map-scene-route-loop-plain", routeEvents(600, route));
            lab.open(7, 3);
            lab.run(frames);
            expected = walkerTrace(lab, 300);
        }
        REQUIRE_FALSE(expected.empty());
        Lab lab("rccfrg-map-scene-route-loop", routeEvents(600, route));
        lab.open(7, 3);
        lab.run(frames);
        REQUIRE(lab.eventCell(1) == (frames == 90 ? Cell{1, 1} : Cell{2, 1}));
        lab.reload(7, 3);
        CHECK(walkerTrace(lab, 300) == expected);
    }

    // «Сквозь»: у страницы его нет, маршрут включает его первым шагом. В последнем ожидании круга герой проходит в
    // клетку Ходока — и после сохранения посреди этого ожидания тоже (раньше нет: в снимке — первый шаг, и
    // «сквозь» не восстанавливалось).
    for (const bool save : {false, true}) {
        CAPTURE(save);
        Lab lab("rccfrg-map-scene-route-loop-through",
                routeEvents(600, R"("route": [ { "through": true }, { "move": "right" }, { "move": "left" },
                    { "wait": 200 } ])"));
        lab.open(1, 2);
        lab.run(60);
        REQUIRE(lab.eventCell(1) == Cell{1, 1});
        if (save) {
            lab.reload(1, 2);
        }
        stepHeroUp(lab);
        CHECK(lab.heroCell() == Cell{1, 1});
    }
}

TEST_CASE("«Сквозь» из маршрута команды после загрузки остаётся, а изменённые в проекте скорость и «сквозь» "
          "страницы действуют (M7a)") {
    // Маршрут из команды включил Ходоку «сквозь»: оно держится до смены страницы — и после загрузки (раньше
    // терялось: герой упирался в Ходока).
    {
        Lab lab("rccfrg-map-scene-through-forced", stillWalkerEvents(false, true));
        MapScene& scene = lab.open(1, 2);
        lab.run(10);
        REQUIRE(scene.eventPage(2) == 1);
        lab.reload(1, 2);
        stepHeroUp(lab);
        CHECK(lab.heroCell() == Cell{1, 1});
    }

    // Без команды и шага "through" у твёрдого Ходока «сквозь» нет — и после загрузки герой упирается в него. Снимок
    // берёт «сквозь» из тела персонажа (MapWorld::isThrough): событие появляется со «сквозь», страница его снимает.
    {
        Lab lab("rccfrg-map-scene-through-none", stillWalkerEvents(false, false));
        lab.open(1, 2);
        lab.run(5);
        lab.reload(1, 2);
        stepHeroUp(lab);
        CHECK(lab.heroCell() == Cell{1, 2});
    }

    // В снимке — только «сквозь» и скорость, которые задали маршрут или команда. Странице включили «сквозь» и
    // сбавили скорость между сохранением и загрузкой (горячая перезагрузка плейтеста): после загрузки действуют
    // новые.
    {
        Lab lab("rccfrg-map-scene-through-edited", stillWalkerEvents(false, false));
        lab.open(1, 2);
        lab.run(5);
        lab.writeMap(stillWalkerEvents(true, false));
        lab.reload(1, 2);
        stepHeroUp(lab);
        CHECK(lab.heroCell() == Cell{1, 1});
    }

    // Ходок патрулирует между (1, 1) и (2, 1); сохранение посреди первого шага, перед загрузкой проект меняют.
    // Странице сбавили скорость до 1, маршрут тот же: он идёт дальше со второго шага (в (1, 1)), и до следующего шага
    // 64 кадра, а не 12. Шаг "speed" (скорость 1) в маршруте заменили поворотом: маршрут другой и идёт с первого шага
    // (в (3, 1)) со скоростью страницы — до следующего шага 12 кадров, а не 64.
    const auto nextStep = [](std::string_view before, std::string_view after, Cell first) {
        Lab lab("rccfrg-map-scene-speed-edited", before);
        lab.open(7, 3);
        lab.run(5);
        REQUIRE(lab.eventCell(1) == Cell{2, 1});
        lab.writeMap(after);
        lab.reload(7, 3);
        REQUIRE(framesUntil(lab, first) <= 1);
        return framesUntil(lab, {2, 1});
    };
    constexpr std::string_view kPatrol = R"("route": [ { "move": "right" }, { "move": "left" } ])";
    std::string slowPage = routeEvents(600, kPatrol);
    slowPage.replace(slowPage.find(R"("speed": 4)"), 10, R"("speed": 1)");
    CHECK(nextStep(routeEvents(600, kPatrol), slowPage, {1, 1}) > 60);
    CHECK(nextStep(routeEvents(600, R"("route": [ { "speed": 1 }, { "move": "right" }, { "move": "left" } ])"),
                   routeEvents(600, R"("route": [ { "turn": "right" }, { "move": "right" }, { "move": "left" } ])"),
                   {3, 1}) < 20);
}

TEST_CASE("«Сквозь» из маршрута страницы после загрузки — только с тем же маршрутом, из команды — остаётся (M7a)") {
    // Маршрут страницы включает Ходоку «сквозь» и ждёт; сохранение посреди ожидания, загрузка, ещё раз то же (после
    // загрузки «сквозь» — по-прежнему из маршрута страницы). Маршрут не меняли — после загрузки герой проходит в клетку
    // Ходока. Перед второй загрузкой шаг "through" из маршрута убрали (горячая перезагрузка плейтеста) — маршрут
    // другой и идёт с первого шага, «сквозь» — как у страницы: герой упирается в Ходока. Раньше «сквозь» из снимка
    // оставалось до смены страницы, у события с одной страницей — навсегда.
    constexpr std::string_view kThroughWait = R"("route": [ { "through": true }, { "wait": 200 } ])";
    for (const bool edited : {false, true}) {
        CAPTURE(edited);
        Lab lab("rccfrg-map-scene-route-through-edited", stillWalkerEvents(false, false, kThroughWait));
        lab.open(1, 2);
        lab.run(5);
        lab.reload(1, 2);
        lab.run(5);
        if (edited) {
            lab.writeMap(stillWalkerEvents(false, false, R"("route": [ { "wait": 200 } ])"));
        }
        lab.reload(1, 2);
        stepHeroUp(lab);
        CHECK(lab.heroCell() == (edited ? Cell{1, 2} : Cell{1, 1}));
    }

    // «Сквозь» включил маршрут из команды (Толчок), а маршрут страницы изменили: «сквозь» из команды не связано с
    // маршрутом страницы и остаётся.
    Lab lab("rccfrg-map-scene-command-through-route-edited",
            stillWalkerEvents(false, true, R"("route": [ { "wait": 200 } ])"));
    MapScene& scene = lab.open(1, 2);
    lab.run(10);
    REQUIRE(scene.eventPage(2) == 1);
    lab.writeMap(stillWalkerEvents(false, true, R"("route": [ { "wait": 100 } ])"));
    lab.reload(1, 2);
    stepHeroUp(lab);
    CHECK(lab.heroCell() == Cell{1, 1});
}

TEST_CASE("Касание под героем срабатывает, когда шаг кончился при открытом сообщении параллельного события (M7a)") {
    Lab lab("rccfrg-map-scene-touch", kTouchEvents);
    MapScene& scene = lab.open(2, 2);
    // Шаг на дверь: подсказка открывается посреди шага и остаётся открытой.
    lab.key(SDL_SCANCODE_RIGHT, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_RIGHT, false);
    for (int i = 0; i < 30 && lab.messages.shown == 0; ++i) {
        lab.run(1);
    }
    REQUIRE(lab.messages.shown == 1);
    REQUIRE(scene.world().isMoving(scene.player()));
    lab.run(30);
    REQUIRE(scene.messages().isOpen());
    CHECK(lab.heroCell() == Cell{3, 2});
    CHECK(lab.state.variable(20) == 1); // дверь сработала, не дожидаясь подсказки

    // Ввод сообщение по-прежнему забирает: «действие» не начинает разговор с жителем перед героем,
    // стрелка не ведёт и не поворачивает героя.
    lab.key(SDL_SCANCODE_RETURN, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_RETURN, false);
    lab.run(5);
    CHECK(lab.state.variable(21) == 0);
    lab.key(SDL_SCANCODE_DOWN, true);
    lab.run(30);
    lab.key(SDL_SCANCODE_DOWN, false);
    lab.run(1);
    CHECK(lab.heroCell() == Cell{3, 2});
    CHECK(scene.world().registry().get<scene::GridPosition>(scene.player()).direction == Direction::Right);
    CHECK(lab.state.variable(20) == 1);

    // Подсказка закрыта — ввод снова у героя: разговор с жителем, шаг вниз; дверь, с которой герой сошёл,
    // ещё раз не срабатывает.
    lab.messages.answer = true;
    lab.run(5);
    CHECK_FALSE(scene.messages().busy());
    CHECK(scene.eventPage(2) == 1);
    lab.key(SDL_SCANCODE_RETURN, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_RETURN, false);
    lab.run(5);
    CHECK(lab.state.variable(21) == 1);
    lab.key(SDL_SCANCODE_DOWN, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_DOWN, false);
    lab.run(30);
    CHECK(lab.heroCell() == Cell{3, 3});
    CHECK(lab.state.variable(20) == 1);
}

TEST_CASE("Путь по тапу и палец, начатые до сообщения параллельного события, после него героя не ведут (M7a)") {
    // Сообщение забирает ввод: путь по тапу сбрасывается, а палец, который держат, ведёт героя снова только после
    // того, как его отпустят. Раньше путь, начатый до подсказки, шёл дальше, как только её закрывали.

    // Короткий тап по дальней клетке: герой доходит только шаг, начатый до подсказки.
    {
        Lab lab("rccfrg-map-scene-walk-hint", kHintEvents);
        MapScene& scene = lab.open(0, 2);
        lab.draw();
        lab.tap({8, 2});
        lab.run(1);
        REQUIRE(scene.world().isMoving(scene.player()));
        for (int i = 0; i < 30 && lab.messages.shown == 0; ++i) {
            lab.run(1);
        }
        REQUIRE(lab.messages.shown == 1);
        lab.run(60);
        CHECK(lab.heroCell() == Cell{1, 2});
        lab.messages.answer = true;
        lab.run(120);
        CHECK_FALSE(scene.messages().busy());
        CHECK(lab.heroCell() == Cell{1, 2});
    }

    // Палец на дальней клетке держат с начала пути до после подсказки: пока его не отпустят, герой стоит.
    // Новый тап снова ведёт героя.
    Lab lab("rccfrg-map-scene-hold-hint", kHintEvents);
    MapScene& scene = lab.open(0, 2);
    lab.draw();
    lab.mouse({8, 2}, true);
    lab.run(1);
    REQUIRE(scene.world().isMoving(scene.player()));
    for (int i = 0; i < 30 && lab.messages.shown == 0; ++i) {
        lab.run(1);
    }
    REQUIRE(lab.messages.shown == 1);
    lab.run(60);
    lab.messages.answer = true;
    lab.run(120);
    CHECK_FALSE(scene.messages().busy());
    CHECK(lab.heroCell() == Cell{1, 2});
    lab.mouse({8, 2}, false);
    lab.run(30);
    CHECK(lab.heroCell() == Cell{1, 2});
    lab.tap({3, 2});
    lab.run(60);
    CHECK(lab.heroCell() == Cell{3, 2});
}
