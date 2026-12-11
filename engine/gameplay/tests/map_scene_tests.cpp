// Сцена карты без окна и GPU: демо-проект во временной папке, карта «lab» из теста, рендерер-заглушка,
// ввод — синтетические события SDL, окно сообщений — заглушка, которая держит сообщение открытым, пока
// тест не разрешит ответить.

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/parallax.hpp>
#include <rccfrg/gameplay/plugin_shaders.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/resources.hpp>
#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <algorithm>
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
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

using rccfrg::test::FakeRenderer;
using rccfrg::test::TempFolder;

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

// Карта 9×5 из пола дома демо (ячейка 6, 2 тайлсета «field» проходима, код 134); события — из теста.
// fields — поля карты версии 5 (M13c: "loop", "parallax"; M13d: "lighting"), через запятую; layerFields — поля
// слоя; extraLayer — второй слой целиком (доработка M13d: тенетайлы), tilemaps — тайлмапы карты.
std::string labMap(std::string_view events, std::string_view fields = {}, std::string_view layerFields = {},
                   std::string_view extraLayer = {}, std::string_view tilemaps = R"(["field"])") {
    std::string tiles;
    for (int i = 0; i < 9 * 5; ++i) {
        tiles += i == 0 ? "134" : ", 134";
    }
    return R"({ "format": "rccfrg.map", "version": 5, "id": "lab", "name": "Лаборатория", "width": 9, "height": 5, )" +
           (fields.empty() ? std::string() : std::string(fields) + ", ") + R"("tilemaps": )" + std::string(tilemaps) +
           R"(, "layers": [ { "name": "ground", )" +
           (layerFields.empty() ? std::string() : std::string(layerFields) + ", ") +
           R"("tilesets": [ { "tilemap": "field", "tileset": 1 } ],
  "tiles": [ )" +
           tiles + " ] }" + (extraLayer.empty() ? std::string() : ", " + std::string(extraLayer)) +
           R"( ], "events": )" + std::string(events) + " }";
}

struct Cell {
    int x = 0;
    int y = 0;
    friend bool operator==(const Cell&, const Cell&) = default;
};

[[maybe_unused]] std::ostream& operator<<(std::ostream& out, const Cell& cell) {
    return out << '(' << cell.x << ", " << cell.y << ')';
}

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
        render::registerResourceTypes(m_registry, m_renderer);
        m_resources = std::make_unique<ResourceCache>(m_registry, m_renderer, *m_game, render::TextureFilter::Nearest);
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
                                                            .reservedCommonEvents = {},
                                                            .gameAudio = {},
                                                            .alwaysDash = false,
                                                            .screen = {},
                                                            .weather = {},
                                                            .effectsQuality = data::EffectsQuality::High,
                                                            .heroLight = {},
                                                            .shaders = nullptr,
                                                            .heroMaterial = {},
                                                            .showDebug = false,
                                                            .menuButton = {},
                                                            .debugText = {},
                                                            .titleOutline = {},
                                                            .titleOutlineWidth = 1.0f});
    }

    ~Lab() {
        // Сцена и ресурсы — до папки проекта (её удаляет m_folder); колбэки, которые держат хэндлы, — до реестра.
        m_scene.reset();
        m_context.reset();
        m_resources.reset();
        core::stopAsync();
    }

    Lab(const Lab&) = delete;
    Lab& operator=(const Lab&) = delete;

    // События «lab» на диске. Сцена читает карту при открытии: так проект меняют между сохранением и
    // загрузкой (горячая перезагрузка плейтеста — тоже снимок и загрузка).
    void writeMap(std::string_view events, std::string_view fields = {}, std::string_view layerFields = {},
                  std::string_view extraLayer = {}, std::string_view tilemaps = R"(["field"])") {
        std::ofstream(m_folder.path() / "data/maps/lab.json", std::ios::binary)
            << labMap(events, fields, layerFields, extraLayer, tilemaps);
    }

    // Ещё один тайлмап проекта (доработка M13d: тенетайлы) — сразу в данных игры.
    void addTilemap(std::string_view text) {
        auto parsed =
            data::parseTilemap({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "tilemap.json");
        REQUIRE_MESSAGE(parsed.ok(), parsed.error);
        m_game->tilemaps.tilemaps.push_back(std::move(*parsed.value));
    }

    // Открыть «lab» с героем в клетке; restore — загрузка сохранения (GameState — из него).
    MapScene& open(int x, int y, const GameSnapshot* restore = nullptr) {
        m_scene.reset();
        // Как плеер при горячей перезагрузке: документ карты без ссылок забывается и читается заново.
        (void)m_resources->refresh();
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

    [[nodiscard]] Cell cellOf(scene::Entity entity) const {
        const auto& grid = m_scene->world().registry().get<scene::GridPosition>(entity);
        return {grid.x, grid.y};
    }
    [[nodiscard]] Cell eventCell(int eventId) const { return cellOf(m_scene->eventEntity(eventId)); }
    [[nodiscard]] Cell heroCell() const { return cellOf(m_scene->player()); }
    // Рендерер запоминает спрайты (sprites): что и где нарисовала сцена.
    [[nodiscard]] FakeRenderer& renderer() noexcept { return m_renderer; }
    [[nodiscard]] MapContext& context() noexcept { return *m_context; }
    [[nodiscard]] ResourceCache& resources() noexcept { return *m_resources; }
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return m_folder.path(); }
    [[nodiscard]] GameData& game() noexcept { return *m_game; }

    input::Input input;
    GameState state;
    HeldMessages messages;

private:
    TempFolder m_folder; // первое из своих полей: удаляется после них
    FakeRenderer m_renderer{1280, 720, true};
    std::optional<GameData> m_game;
    core::Resources m_registry; // после рендерера и данных игры: удаляется раньше них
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

TEST_CASE("Картинки 2048 px по стороне (план M9): лист 42 кадра в ширину и картинка 2048×2048 одним кадром") {
    const TempFolder folder("rccfrg-images-2048");
    std::filesystem::create_directories(folder / "assets/characters");
    const auto writePng = [&](const std::string& path, int width, int height) {
        render::Image image;
        image.width = width;
        image.height = height;
        image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 0x80);
        const std::vector<std::uint8_t> png = render::encodePng(image);
        REQUIRE_FALSE(png.empty());
        std::ofstream(folder / path, std::ios::binary)
            .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    };
    const auto writeText = [&](const std::string& path, std::string_view text) {
        std::ofstream(folder / path, std::ios::binary) << text;
    };
    // Лист 2048×192: 42 кадра 48×48 в строке, кадр 41 — последний целый (2016 px).
    writePng("assets/characters/wide.png", 2048, 192);
    writeText("assets/characters/wide.meta.json", R"({"format": "rccfrg.character", "version": 1,
        "frame": {"width": 48, "height": 48},
        "clips": {"idle": {"frames": [0]}, "walk": {"frames": [38, 39, 40, 41]}}})");
    // Картинка 2048×2048 — один кадр (раньше кадр больше 1024 не разбирался).
    writePng("assets/characters/giant.png", 2048, 2048);
    writeText("assets/characters/giant.meta.json", R"({"format": "rccfrg.character", "version": 1,
        "frame": {"width": 2048, "height": 2048}, "directions": ["down"], "clips": {"idle": {"frames": [0]}}})");

    FakeRenderer renderer;
    core::Resources registry;
    render::registerResourceTypes(registry, renderer);
    ResourceCache resources(registry, renderer, data::ProjectPaths(folder.path().string() + "/"),
                            render::TextureFilter::Nearest);
    const auto wide = resources.characterSheet("wide");
    REQUIRE_MESSAGE(wide.ok(), wide.error);
    CHECK((*wide.value)->texture().width == 2048);
    const auto giant = resources.characterSheet("giant");
    REQUIRE_MESSAGE(giant.ok(), giant.error);
    CHECK((*giant.value)->texture().height == 2048);
    CHECK((*giant.value)->def.frameWidth == 2048);

    // Кадр 42 уже не помещается — понятная ошибка, а не кадр за краем картинки.
    writeText("assets/characters/over.meta.json", R"({"format": "rccfrg.character", "version": 1,
        "frame": {"width": 48, "height": 48}, "clips": {"idle": {"frames": [42]}}})");
    std::filesystem::copy_file(folder / "assets/characters/wide.png", folder / "assets/characters/over.png");
    const auto over = resources.characterSheet("over");
    CHECK(over.error.find("2064") != std::string::npos);
}

TEST_CASE("Персонаж 48×48 без опоры стоит в своей клетке целиком (план M9)") {
    Lab lab("rccfrg-scene-cell", R"([ { "id": 1, "name": "Житель", "x": 2, "y": 1, "pages": [
        { "graphic": { "sheet": "villager", "direction": "down" } } ] } ])");
    MapScene& scene = lab.open(4, 3);
    FakeRenderer& renderer = lab.renderer();
    renderer.sprites.clear();
    scene.draw(renderer, 1.0);
    // Кадр листа 48×48 (лист демо) — ровно в клетку: левый верхний угол клетки, размер тайла.
    const auto drawnInCell = [&](Cell cell) {
        return std::any_of(renderer.sprites.begin(), renderer.sprites.end(), [&](const FakeRenderer::Sprite& sprite) {
            return sprite.source.width == 48.0f && sprite.source.height == 48.0f &&
                   sprite.target.x == static_cast<float>(cell.x * 48) &&
                   sprite.target.y == static_cast<float>(cell.y * 48) && sprite.target.width == 48.0f &&
                   sprite.target.height == 48.0f;
        });
    };
    CHECK(drawnInCell({2, 1})); // житель
    CHECK(drawnInCell({4, 3})); // герой
}

TEST_CASE("Погода: команда перекрывает погоду карты до перехода, снимок помнит её, событие шины (M13b)") {
    Lab lab("rccfrg-map-scene-weather", R"([
  { "id": 1, "name": "Небо", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "weather", "kind": "storm", "power": 6, "frames": 30, "wait": true },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] } ])");
    std::vector<WeatherChanged> changes;
    const core::Subscription subscription =
        core::events().subscribe<WeatherChanged>([&](const WeatherChanged& change) { changes.push_back(change); });
    MapScene& scene = lab.open(4, 2);
    Weather& weather = lab.context().weather;
    CHECK(weather.current().none());
    lab.run(10);
    CHECK(weather.current() == data::WeatherSetting{data::WeatherKind::Storm, 6, 0});
    CHECK(weather.changing());
    CHECK(scene.eventRunning()); // "wait": событие ждёт конца смены
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == data::WeatherKind::Storm);
    CHECK(changes[0].frames == 30);
    lab.run(40);
    CHECK_FALSE(scene.eventRunning());
    CHECK(scene.particleCount() > 0);
    scene.draw(lab.renderer(), 1.0);
    REQUIRE_FALSE(lab.renderer().worldFilters.empty()); // гроза темнит мир
    CHECK(lab.renderer().worldFilters[0].kind == render::FilterKind::Color);

    // Сохранение и загрузка: та же гроза, частицы — сразу.
    lab.reload(4, 2);
    CHECK(lab.context().weather.current().kind == data::WeatherKind::Storm);
    // Переход (вход без снимка): погода карты — у «lab» её нет.
    lab.open(4, 2);
    CHECK(lab.context().weather.current().none());
    CHECK(changes.back().kind == data::WeatherKind::None);
}

TEST_CASE("Фон карты: при входе — дорожки карты, без поля — прежний, снимок — фон из сохранения (M15a)") {
    // Событие ставит ветер на дорожку 3 поверх фона карты; потом сохранение, загрузка и переходы.
    constexpr std::string_view kEvents = R"([
  { "id": 1, "name": "Ветер", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "play-ambience", "track": 3, "file": "assets/audio/ambience/wind.ogg", "volume": 40, "pan": -50 },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] } ])";
    Lab lab("rccfrg-map-scene-ambience", kEvents);
    lab.writeMap(kEvents, R"("music": "assets/audio/music/house.ogg",
        "ambience": [ { "file": "assets/audio/ambience/birds.ogg", "volume": 70 } ])");
    const data::SoundSetting birds{"assets/audio/ambience/birds.ogg", 70, 100, 0};
    const data::SoundSetting wind{"assets/audio/ambience/wind.ogg", 40, 100, -50};
    lab.open(4, 2);
    const GameAudio& sound = lab.context().gameAudio;
    CHECK(sound.music().file == "assets/audio/music/house.ogg");
    CHECK(sound.ambience()[0] == birds);
    CHECK(sound.ambience()[2].file.empty());
    lab.run(5);
    CHECK(sound.ambience()[2] == wind);

    // Загрузка: фон — из снимка (с дорожкой команды), а не только по карте.
    lab.reload(4, 2);
    CHECK(sound.ambience()[0] == birds);
    CHECK(sound.ambience()[2] == wind);

    // Вход на карту без поля "ambience" — фон прежний; с пустым списком — тишина.
    lab.writeMap(kEvents, R"("music": "assets/audio/music/house.ogg")");
    lab.open(4, 2);
    CHECK(sound.ambience()[0] == birds);
    CHECK(sound.ambience()[2] == wind);
    lab.writeMap(kEvents, R"("ambience": [])");
    lab.open(4, 2);
    CHECK(std::all_of(sound.ambience().begin(), sound.ambience().end(),
                      [](const data::SoundSetting& track) { return track.file.empty(); }));
    CHECK(sound.music().file == "assets/audio/music/house.ogg"); // карта без музыки — музыка та же
}

TEST_CASE("Акустика карты (M15c): при входе — своя или проекта, команда — до перехода, снимок, выключатель") {
    // Событие ставит «Радио» на музыку поверх акустики карты; потом сохранение, загрузка и переходы.
    constexpr std::string_view kEvents = R"([
  { "id": 1, "name": "Радио", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "audio-effect", "bus": "music", "preset": "radio", "share": 60, "frames": 0 },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] } ])";
    Lab lab("rccfrg-map-scene-acoustics", kEvents);
    auto audio = audio::AudioSystem::create({.device = false});
    lab.context().audio = audio.get();
    lab.writeMap(kEvents, R"("acoustics": { "preset": "cave", "share": 80 })");
    lab.open(4, 2);
    const GameAudio& sound = lab.context().gameAudio;
    const data::AcousticsSetting cave{"cave", 80};
    CHECK(sound.effects() == EffectSettings{cave, cave, cave});
    CHECK(audio->stats().effects == 3);
    CHECK(audio->effect(audio::EffectBus::World).share == doctest::Approx(0.8f));
    lab.run(5);
    CHECK(sound.effects()[0] == data::AcousticsSetting{"radio", 60});
    CHECK(sound.effects()[2] == cave);

    // Загрузка: эффекты — из снимка (с «Радио» команды).
    lab.reload(4, 2);
    CHECK(sound.effects()[0] == data::AcousticsSetting{"radio", 60});
    CHECK(sound.effects()[1] == cave);

    // Карта с полем — её акустика; без поля — акустика проекта (у тестового проекта её нет — без эффектов).
    lab.writeMap(kEvents, R"("acoustics": { "preset": "room", "share": 30 })");
    lab.open(4, 2);
    CHECK(sound.effects()[1] == data::AcousticsSetting{"room", 30});
    // Шины без отметки (M15d, пункт 0) — без эффекта.
    lab.writeMap(kEvents, R"("acoustics": { "preset": "room", "share": 30, "music": false })");
    lab.open(4, 2);
    CHECK(sound.effects() == EffectSettings{data::AcousticsSetting{}, data::AcousticsSetting{"room", 30},
                                            data::AcousticsSetting{"room", 30}});
    CHECK(audio->effect(audio::EffectBus::Music).share == 0.0f);
    lab.writeMap(kEvents, "");
    lab.open(4, 2);
    CHECK(sound.effects() == EffectSettings{});
    CHECK(audio->stats().effects == 0);

    // Возможность «Эффекты звука» выключена — акустика не ставится в систему звука.
    lab.game().project.features.soundEffects = false;
    lab.writeMap(kEvents, R"("acoustics": { "preset": "cave" })");
    lab.open(4, 2);
    CHECK(audio->stats().effects == 0);
    lab.context().audio = nullptr;
}

TEST_CASE("Источники звука страниц (M15b): в радиусе звучат, за ним — без голоса; выключатель; шаги героя") {
    // Камера — у героя в клетке (4, 2): источник в клетке (5, 2) — в клетке справа, (8, 4) — за радиусом.
    constexpr std::string_view kEvents = R"([
  { "id": 1, "name": "Очаг", "x": 5, "y": 2, "pages": [
      { "priority": "below", "sound": { "file": "assets/audio/ambience/wind.ogg", "volume": 80, "radius": 4 } } ] },
  { "id": 2, "name": "Ручей", "x": 8, "y": 4, "pages": [
      { "priority": "below", "sound": { "file": "assets/audio/ambience/birds.ogg", "radius": 4 } } ] } ])";
    Lab lab("rccfrg-map-scene-sources", kEvents);
    auto audio = audio::AudioSystem::create({.device = false});
    lab.context().audio = audio.get();
    MapScene& scene = lab.open(4, 2);
    lab.run(2);
    CHECK(scene.soundSources().isPlaying(1));
    CHECK_FALSE(scene.soundSources().isPlaying(2));
    CHECK(scene.soundSources().volumeOf(1) == doctest::Approx(0.8f * 0.75f));
    CHECK(audio->stats().emitters == 1);

    // Шаги героя: кадр "footstep" листа — звук по тегу местности (у клеток лаборатории тега нет — строка тега 0).
    lab.game().database.system.footsteps = {{0, "assets/audio/sounds/ok.ogg", 50, 100}};
    int steps = 0;
    lab.key(SDL_SCANCODE_LEFT, true);
    for (int i = 0; i < 40; ++i) {
        lab.run(1);
        const std::vector<scene::Entity>& footsteps = scene.world().footsteps();
        steps += static_cast<int>(std::count(footsteps.begin(), footsteps.end(), scene.player()));
    }
    lab.key(SDL_SCANCODE_LEFT, false);
    CHECK(steps >= 2);
    // Шаг на одну клетку с места — один звук шага: нога встаёт в конце шага (кадр 2 клипа ходьбы).
    lab.run(30);
    const int before = scene.world().registry().get<scene::GridPosition>(scene.player()).x;
    steps = 0;
    lab.key(SDL_SCANCODE_RIGHT, true);
    lab.run(1);
    steps += static_cast<int>(
        std::count(scene.world().footsteps().begin(), scene.world().footsteps().end(), scene.player()));
    lab.key(SDL_SCANCODE_RIGHT, false);
    for (int i = 0; i < 30; ++i) {
        lab.run(1);
        steps += static_cast<int>(
            std::count(scene.world().footsteps().begin(), scene.world().footsteps().end(), scene.player()));
    }
    CHECK(scene.world().registry().get<scene::GridPosition>(scene.player()).x == before + 1);
    CHECK(steps == 1);

    // Позиционный звук выключен (M14b) — источники затихают.
    MapScene& back = lab.open(4, 2);
    lab.run(1);
    CHECK(back.soundSources().isPlaying(1));
    lab.game().project.features.positionalSound = false;
    lab.run(1);
    CHECK(back.soundSources().playing() == 0);
    CHECK(audio->stats().emitters == 0);
    lab.game().project.features.positionalSound = true;
    lab.run(1);
    CHECK(audio->stats().emitters == 1);
    // Уход с карты — голоса свободны.
    lab.writeMap("[]");
    lab.open(1, 2);
    CHECK(audio->stats().emitters == 0);
    lab.context().audio = nullptr;
}

TEST_CASE("Зацикленная карта: копии чанков и персонажей у края, камера не упирается в край (M13c)") {
    Lab lab("rccfrg-map-scene-loop", "[]");
    // Карта 9×5 (432×240 лп) без зацикливания: вид 1280×720 — карта по центру, один ряд чанков без сдвига.
    MapScene& plain = lab.open(0, 2);
    lab.renderer().meshDraws.clear();
    lab.renderer().views.clear();
    plain.draw(lab.renderer(), 1.0);
    REQUIRE_FALSE(lab.renderer().views.empty());
    CHECK(lab.renderer().views.front().x == doctest::Approx((432.0f - 1280.0f) / 2.0f));
    REQUIRE_FALSE(lab.renderer().meshDraws.empty());
    for (const render::MeshDrawParams& params : lab.renderer().meshDraws) {
        CHECK(params.offsetX == 0.0f);
        CHECK(params.offsetY == 0.0f);
    }
    const std::size_t plainMeshes = lab.renderer().meshDraws.size();
    lab.renderer().sprites.clear();

    // Зацикленная по обеим осям: вид — вокруг героя в (0, 2), за краем — копии карты.
    lab.writeMap("[]", R"("loop": "both")");
    MapScene& looped = lab.open(0, 2);
    lab.renderer().meshDraws.clear();
    lab.renderer().views.clear();
    lab.renderer().sprites.clear();
    looped.draw(lab.renderer(), 1.0);
    REQUIRE_FALSE(lab.renderer().views.empty());
    const render::RectF view = lab.renderer().views.front();
    CHECK(view.x == doctest::Approx(24.0f - 640.0f));
    CHECK(view.y == doctest::Approx(120.0f - 360.0f));
    // Копии по X: −2…1 (вид −616…664), по Y: −1…1 (вид −240…480) — 12 копий.
    const render::WorldCopies copies = render::worldCopies(view, 432.0f, 240.0f, true, true);
    CHECK(copies.count() == 12);
    CHECK(lab.renderer().meshDraws.size() == plainMeshes * 12);
    const auto drawn = [&lab](float x, float y) {
        return std::any_of(lab.renderer().meshDraws.begin(), lab.renderer().meshDraws.end(),
                           [x, y](const render::MeshDrawParams& p) { return p.offsetX == x && p.offsetY == y; });
    };
    CHECK(drawn(-864.0f, -240.0f));
    CHECK(drawn(432.0f, 240.0f));
    CHECK_FALSE(drawn(864.0f, 0.0f)); // правее вида

    // Герой у левого края виден и в копии справа от вида: его спрайт — в нескольких копиях.
    const auto heroSprites = std::count_if(
        lab.renderer().sprites.begin(), lab.renderer().sprites.end(),
        [](const FakeRenderer::Sprite& sprite) { return sprite.target.y > 0.0f && sprite.target.y < 240.0f; });
    CHECK(heroSprites >= 3); // копии −1, 0, 1 по X в ряду карты
}

TEST_CASE("Параллакс: положение слоя по оси — коэффициент, автопрокрутка, повтор, сетка (M13c)") {
    // Повтор, коэффициент 0,5, вид от 100: картинка сдвинута на 50 лп (начало — в 50), прямоугольник — на весь вид с
    // запасом 2 лп.
    ParallaxSpan span = parallaxSpan(100.0f, 100.0, 640.0f, 0.5, 0.0, 64.0f, true, 1.0);
    CHECK(span.start == doctest::Approx(98.0f));
    CHECK(span.length == doctest::Approx(644.0f));
    CHECK(span.source == doctest::Approx(48.0f));
    // Без повтора: коэффициент 1 — картинка в углу карты, 0 — стоит с экраном, автопрокрутка сдвигает её.
    span = parallaxSpan(100.0f, 100.0, 640.0f, 1.0, 0.0, 300.0f, false, 1.0);
    CHECK(span.start == doctest::Approx(0.0f));
    CHECK(span.source == 0.0f);
    CHECK(span.length == doctest::Approx(300.0f));
    CHECK(parallaxSpan(100.0f, 100.0, 640.0f, 0.0, 0.0, 300.0f, false, 1.0).start == doctest::Approx(100.0f));
    CHECK(parallaxSpan(100.0f, 100.0, 640.0f, 0.0, 30.0, 300.0f, false, 1.0).start == doctest::Approx(130.0f));
    // Ушла за вид — не рисуется.
    CHECK(parallaxSpan(1000.0f, 1000.0, 640.0f, 1.0, 0.0, 300.0f, false, 1.0).length == 0.0f);
    // Сетка привязки 2 (половина лп).
    CHECK(parallaxSpan(100.3f, 100.3, 640.0f, 0.0, 0.0, 300.0f, false, 2.0).start == doctest::Approx(100.5f));

    // Зацикленная карта шириной 432: камера перешла через край (вид 441,9 → 9,9 — на 0,1 лп дальше). Повторяющийся слой
    // не прыгает: тексель на краю экрана сдвинулся на 0,05 (коэффициент 0,5).
    const auto texelAtEdge = [](float view, double unwrapped) {
        const ParallaxSpan s = parallaxSpan(view, unwrapped, 640.0f, 0.5, 0.0, 64.0f, true, 0.0);
        return std::fmod(s.source + (view - s.start), 64.0f);
    };
    CHECK(texelAtEdge(9.9f, 441.9) == doctest::Approx(texelAtEdge(441.8f, 441.8) + 0.05f).epsilon(0.001));
}

TEST_CASE("Параллакс: слои под тайлами и над миром, прозрачность и смешивание, картинки нет — карта открывается "
          "(M13c)") {
    Lab lab("rccfrg-map-scene-parallax", "[]");
    // Картинка слоя 64×32.
    std::filesystem::create_directories(lab.folder() / "assets/parallax");
    render::Image image{64, 32, std::vector<std::uint8_t>(std::size_t{64} * 32 * 4, 200)};
    const std::vector<std::uint8_t> png = render::encodePng(image);
    std::ofstream(lab.folder() / "assets/parallax/test.png", std::ios::binary)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    lab.writeMap("[]", R"("parallax": [
        { "image": "assets/parallax/test.png", "scrollX": 0.5, "scrollY": 0.5 },
        { "image": "assets/parallax/test.png", "place": "above", "scrollX": 1.5, "repeatY": false, "opacity": 128,
          "blend": "add" } ])");
    MapScene& scene = lab.open(0, 2);
    core::Handle<render::Texture> texture = lab.resources().repeatingTexture("assets/parallax/test.png");
    lab.resources().registry().whenLoaded(texture).wait();
    REQUIRE(texture.ready());
    lab.renderer().sprites.clear();
    lab.renderer().views.clear();
    scene.draw(lab.renderer(), 1.0);
    REQUIRE_FALSE(lab.renderer().views.empty());
    const render::RectF view = lab.renderer().views.front();
    const auto& sprites = lab.renderer().sprites;
    std::vector<std::size_t> layers;
    for (std::size_t i = 0; i < sprites.size(); ++i) {
        if (sprites[i].texture == texture->id) {
            layers.push_back(i);
        }
    }
    REQUIRE(layers.size() == 2);
    // Нижний слой — первым (до персонажей), повтор по обеим осям — на весь вид.
    CHECK(layers[0] == 0);
    const FakeRenderer::Sprite& below = sprites[layers[0]];
    CHECK(below.target.x <= view.x);
    CHECK(below.target.y <= view.y);
    CHECK(below.target.x + below.target.width >= view.x + view.width);
    CHECK(below.target.y + below.target.height >= view.y + view.height);
    CHECK(below.tint.a == doctest::Approx(1.0f));
    CHECK(below.blend == render::BlendMode::Normal);
    // Верхний — после героя: без повтора по Y — высотой в картинку, полупрозрачный, сложением.
    CHECK(layers[1] == sprites.size() - 1);
    CHECK(layers[1] > 1);
    const FakeRenderer::Sprite& above = sprites[layers[1]];
    CHECK(above.target.height == doctest::Approx(32.0f));
    CHECK(above.source.y == 0.0f);
    CHECK(above.tint.a == doctest::Approx(128.0f / 255.0f));
    CHECK(above.blend == render::BlendMode::Add);

    // Картинки нет: карта открывается, слой не рисуется.
    lab.writeMap("[]", R"("parallax": [ { "image": "assets/parallax/missing.png" } ])");
    MapScene& missing = lab.open(0, 2);
    core::Handle<render::Texture> none = lab.resources().repeatingTexture("assets/parallax/missing.png");
    lab.resources().registry().whenLoaded(none).wait();
    CHECK(none.failed());
    lab.renderer().sprites.clear();
    missing.draw(lab.renderer(), 1.0);
    CHECK_FALSE(lab.renderer().sprites.empty()); // герой
}

TEST_CASE("Команды камеры: прокрутка с ожиданием, масштаб, тряска, цель и параллакс — в снимке; переход — сброс "
          "(M13c)") {
    Lab lab("rccfrg-map-scene-camera", R"([
  { "id": 1, "name": "Оператор", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "scroll-map", "direction": "right", "distance": 2, "speed": 4 },
          { "cmd": "scroll-map", "mode": "to", "x": 7, "y": 3, "wait": false },
          { "cmd": "camera-zoom", "zoom": 2, "frames": 20 },
          { "cmd": "screen-shake", "power": 5, "speed": 5, "frames": 60 },
          { "cmd": "camera", "target": "this" },
          { "cmd": "parallax", "layer": 2, "image": "assets/parallax/test.png", "scrollX": 0.25 },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] } ])");
    MapScene& scene = lab.open(4, 2);
    lab.run(10);
    // Прокрутка на 2 клетки со скоростью 4 (клетка за 12 шагов): событие ждёт её конца.
    CHECK(scene.eventRunning());
    CHECK(scene.camera().scrolling());
    CHECK(scene.camera().scrollX() > 0.0f);
    CHECK(scene.camera().scrollX() < 96.0f);
    lab.run(30);
    CHECK_FALSE(scene.eventRunning());
    // «К клетке» (7, 3): её середина — в середине экрана, пока цель (герой в (4, 2)) стоит.
    CHECK(scene.camera().scrollTargetX() == doctest::Approx(7.5f * 48.0f - 4.5f * 48.0f));
    CHECK(scene.camera().scrollTargetY() == doctest::Approx(3.5f * 48.0f - 2.5f * 48.0f));
    CHECK(scene.camera().targetZoom() == doctest::Approx(2.0f));
    CHECK(scene.camera().shaking());
    const GameSnapshot snapshot = scene.snapshot();
    CHECK(snapshot.camera.target == 1);
    CHECK(snapshot.camera.zoom == doctest::Approx(2.0f));
    REQUIRE(snapshot.parallax.has_value());
    CHECK((*snapshot.parallax)[1].image == "assets/parallax/test.png");
    CHECK((*snapshot.parallax)[1].scrollX == doctest::Approx(0.25));
    CHECK((*snapshot.parallax)[0].image.empty());

    // Сохранение и загрузка: камера — сразу на месте, за тем же событием; слои — как после команды.
    MapScene& loaded = lab.reload(4, 2);
    CHECK(loaded.camera().scrollX() == doctest::Approx(144.0f));
    CHECK(loaded.camera().scrollY() == doctest::Approx(48.0f));
    CHECK(loaded.camera().zoom(1.0) == doctest::Approx(2.0f));
    CHECK(loaded.snapshot().camera.target == 1);
    CHECK(loaded.parallax().layers()[1].image == "assets/parallax/test.png");

    // Переход на карту (вход без снимка): камера за героем, без сдвига и масштаба, слои — карты.
    MapScene& entered = lab.open(4, 2);
    CHECK(entered.camera().scrollX() == 0.0f);
    CHECK(entered.camera().zoom(1.0) == doctest::Approx(1.0f));
    CHECK(entered.snapshot().camera == SavedCamera{});
    CHECK_FALSE(entered.snapshot().parallax.has_value());
    CHECK(entered.parallax().empty());
}

// --- M13d: освещение, тени, свет и часы игры ---------------------------------------------------------------------

namespace {

// Спрайты режима blend.
std::vector<std::size_t> spritesWith(const FakeRenderer& renderer, render::BlendMode blend) {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
        if (renderer.sprites[i].blend == blend) {
            found.push_back(i);
        }
    }
    return found;
}

void clearRecords(FakeRenderer& renderer) {
    renderer.sprites.clear();
    renderer.geometryDraws.clear();
    renderer.meshDraws.clear();
    renderer.passTargets.clear();
    renderer.passClears.clear();
    renderer.targetPasses = 0;
    renderer.gpuSections = 0;
}

constexpr std::string_view kShadowEvents = R"([
  { "id": 1, "name": "Житель", "x": 2, "y": 2, "pages": [ { "graphic": { "sheet": "villager" } } ] },
  { "id": 2, "name": "Без тени", "x": 6, "y": 2, "pages": [ { "graphic": { "sheet": "villager" }, "shadow": false } ] }
])";

} // namespace

TEST_CASE("Освещение: режим «нет» — без целей и проходов; «улица» — маска теней и карта освещения по часам (M13d)") {
    Lab lab("rccfrg-map-scene-lighting", kShadowEvents);
    FakeRenderer& renderer = lab.renderer();

    // Карта без "lighting": мир — как до M13d, ни одной цели и отрезка GPU.
    MapScene& plain = lab.open(4, 2);
    clearRecords(renderer);
    plain.draw(renderer, 1.0);
    CHECK_FALSE(plain.lighting().enabled());
    CHECK(renderer.targetPasses == 0);
    CHECK(renderer.gpuSections == 0);
    CHECK(spritesWith(renderer, render::BlendMode::Light).empty());

    // Улица в полдень: маска теней (силуэты героя и Жителя — без тени у второго) и карта освещения, по проходу.
    // Флажок тени слоя версии 4 пропускается (доработка M13d: тень дают тенетайлы).
    lab.writeMap(kShadowEvents, R"("lighting": { "mode": "outdoor" })", R"("shadow": true)");
    lab.state.setClock({.day = 1, .minute = 13 * 60, .units = 0, .running = true, .speed = 100});
    MapScene& noon = lab.open(4, 2);
    clearRecords(renderer);
    noon.draw(renderer, 1.0);
    REQUIRE(noon.lighting().enabled());
    CHECK(renderer.targetPasses == 2);
    CHECK(renderer.gpuSections == 1);
    CHECK(noon.lighting().shadowsDrawn() == 2); // герой и Житель
    // Силуэты — «максимумом», одним вызовом на лист персонажей; слои в маску не рисуются.
    const auto maxGeometry =
        std::count_if(renderer.geometryDraws.begin(), renderer.geometryDraws.end(),
                      [](const FakeRenderer::GeometryDraw& draw) { return draw.blend == render::BlendMode::Max; });
    CHECK(maxGeometry >= 1);
    CHECK(std::none_of(renderer.meshDraws.begin(), renderer.meshDraws.end(),
                       [](const render::MeshDrawParams& params) { return params.blend == render::BlendMode::Max; }));
    const LightingSetup noonSetup = noon.lighting().setup();
    // На мир: маска (чёрный с силой теней) — до персонажей, карта освещения («свет») — после них.
    const std::vector<std::size_t> light = spritesWith(renderer, render::BlendMode::Light);
    REQUIRE(light.size() == 1);
    std::size_t maskApply = renderer.sprites.size();
    std::size_t firstVillager = renderer.sprites.size();
    for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
        const FakeRenderer::Sprite& sprite = renderer.sprites[i];
        if (sprite.blend == render::BlendMode::Normal && sprite.tint.r == 0.0f && sprite.tint.a > 0.0f &&
            sprite.tint.a == doctest::Approx(noonSetup.shadowStrength) && maskApply == renderer.sprites.size()) {
            maskApply = i;
        }
        if (sprite.blend == render::BlendMode::Normal && sprite.tint.r == 1.0f &&
            sprite.texture == lab.resources().sheetNow("villager")->texture().id &&
            firstVillager == renderer.sprites.size()) {
            firstVillager = i;
        }
    }
    CHECK(maskApply < firstVillager);
    CHECK(firstVillager < light.front());

    // Полночь: солнца нет — у персонажей круглые пятна (спрайты «максимумом» в маске), силуэтов нет; окружение синее.
    lab.state.setClock({.day = 1, .minute = 0, .units = 0, .running = true, .speed = 100});
    clearRecords(renderer);
    noon.draw(renderer, 1.0);
    CHECK(noon.lighting().setup().sun.none());
    CHECK(spritesWith(renderer, render::BlendMode::Max).size() == 2);
    CHECK(std::none_of(renderer.geometryDraws.begin(), renderer.geometryDraws.end(),
                       [](const FakeRenderer::GeometryDraw& draw) { return draw.blend == render::BlendMode::Max; }));
    REQUIRE(renderer.passClears.size() == 2);
    REQUIRE(renderer.passClears[1].has_value());
    CHECK(renderer.passClears[1]->b > renderer.passClears[1]->r); // карта освещения залита ночным окружением

    // Яркость источников на улице — по темноте: днём фонари не светят, ночью — полностью; в помещении — всегда.
    data::MapLightingDef outdoor;
    outdoor.mode = data::LightingMode::Outdoor;
    const data::DayTimeDef day;
    CHECK(lightingSetup(outdoor, day, 13.0).lightScale == 0.0f);
    CHECK(lightingSetup(outdoor, day, 0.0).lightScale == 1.0f);
    const float dusk = lightingSetup(outdoor, day, 19.0).lightScale;
    CHECK(dusk > 0.0f);
    CHECK(dusk < 1.0f);
    data::MapLightingDef indoor;
    indoor.mode = data::LightingMode::Indoor;
    CHECK(lightingSetup(indoor, day, 13.0).lightScale == 1.0f);
}

TEST_CASE("Свет: страница, команда «Свет» у героя и события; снимок помнит фонарь героя и свет события (M13d)") {
    const std::string events = R"([
  { "id": 1, "name": "Лампа", "x": 1, "y": 1, "pages": [ { "graphic": { "sheet": "villager" },
      "light": { "radius": 200, "color": "#ffc080" } } ] },
  { "id": 2, "name": "Фонари", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "light", "target": "player", "radius": 160, "color": "#ffe0a0", "offsetY": -16 },
          { "cmd": "light", "target": 3, "radius": 96, "flicker": 0.3 },
          { "cmd": "light", "target": 1, "mode": "off" },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] },
  { "id": 3, "name": "Костёр", "x": 6, "y": 1, "pages": [ { "graphic": { "sheet": "villager" } } ] }
])";
    Lab lab("rccfrg-map-scene-light", events);
    lab.writeMap(events, R"("lighting": { "mode": "indoor", "ambient": "#403020" })");
    MapScene& scene = lab.open(4, 2);
    lab.run(5);
    REQUIRE(lab.context().heroLight.has_value());
    CHECK(lab.context().heroLight->radius == 160);
    CHECK(lab.context().heroLight->offsetY == -16);
    clearRecords(lab.renderer());
    scene.draw(lab.renderer(), 1.0);
    // Лампа — свет страницы («выключить» снимает только свет команды), герой и Костёр — из команды.
    CHECK(scene.lighting().lightsDrawn() == 3);
    // Помещение: окружение карты, солнца нет — круглые тени.
    CHECK(scene.lighting().setup().sun.none());
    REQUIRE_FALSE(lab.renderer().passClears.empty());
    CHECK(lab.renderer().passClears.back()->r == doctest::Approx(0x40 / 255.0f * 0.5f));

    // Сохранение и загрузка: фонарь героя и свет Костра — те же; автозапуск уже прошёл.
    const GameSnapshot saved = scene.snapshot();
    REQUIRE(saved.heroLight.has_value());
    MapScene& loaded = lab.reload(4, 2);
    REQUIRE(lab.context().heroLight.has_value());
    CHECK(*lab.context().heroLight == *saved.heroLight);
    const GameSnapshot again = loaded.snapshot();
    const auto fire =
        std::find_if(again.events.begin(), again.events.end(), [](const SavedEvent& event) { return event.id == 3; });
    REQUIRE(fire != again.events.end());
    REQUIRE(fire->light.has_value());
    CHECK(fire->light->radius == 96);
    CHECK(fire->light->flicker == doctest::Approx(0.3));
    clearRecords(lab.renderer());
    loaded.draw(lab.renderer(), 1.0);
    CHECK(loaded.lighting().lightsDrawn() == 3);
}

TEST_CASE("Часы игры идут с шагом карты и стоят, пока открыто сообщение; время — в снимке (M13d)") {
    const std::string events = R"([
  { "id": 1, "name": "Собеседник", "x": 5, "y": 2, "pages": [ { "graphic": { "sheet": "villager" },
      "commands": [ { "cmd": "text", "text": "Привет" } ] } ] } ])";
    Lab lab("rccfrg-map-scene-clock", events);
    lab.state.setClock({.day = 3, .minute = 9 * 60, .units = 0, .running = true, .speed = 100});
    lab.open(4, 2);
    // Длина суток демо по умолчанию — 24 минуты: игровая минута — секунда, 60 шагов.
    lab.run(60);
    CHECK(lab.state.clock().minute == 9 * 60 + 1);
    // Разговор: пока сообщение открыто, часы стоят.
    lab.key(SDL_SCANCODE_RETURN, true);
    lab.run(1);
    lab.key(SDL_SCANCODE_RETURN, false);
    lab.run(5);
    REQUIRE(lab.messages.shown == 1);
    const GameClock during = lab.state.clock();
    lab.run(120);
    CHECK(lab.state.clock() == during);
    lab.messages.answer = true;
    lab.run(2);
    lab.messages.answer = false;
    lab.run(120);
    CHECK(lab.state.clock().minute > during.minute);

    // Снимок через файл сохранения: день, минута и доля минуты — те же.
    const GameClock before = lab.state.clock();
    lab.reload(4, 2);
    CHECK(lab.state.clock() == before);
}

namespace {

// Тайлмап «lab» с тенетайлами (доработка M13d): дерево 1 × 2 (крона проходима, ствол — стена) и фонарь 1 × 2 со светом
// у верхней ячейки — из ячеек мастер-файла поля демо.
constexpr std::string_view kShadowTilemap = R"({
  "format": "rccfrg.tilemap", "version": 3, "id": "lab",
  "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 } ],
  "shadowtiles": { "columns": 2, "rows": 2,
                   "cells": [ { "at": [0, 0], "src": [0, 3, 0], "passage": "above" },
                              { "at": [0, 1], "src": [0, 3, 1], "passage": "blocked" },
                              { "at": [1, 0], "src": [0, 4, 0], "passage": "above",
                                "light": { "radius": 150, "color": "#ffd080" } },
                              { "at": [1, 1], "src": [0, 4, 1], "passage": "blocked" } ],
                   "items": [ { "id": 1, "at": [0, 0], "size": [1, 2], "name": "Дерево" },
                              { "id": 2, "at": [1, 0], "size": [1, 2], "name": "Фонарь" } ] }
})";

// Слой с деревом (крона — (3, 1), ствол — (3, 2)) и фонарём ((6, 1) и (6, 2)).
std::string shadowLayer() {
    std::string tiles;
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 9; ++x) {
            int code = data::kNoTile;
            if (x == 3 && (y == 1 || y == 2)) {
                code = data::shadowtileCode(0, 0, y - 1);
            } else if (x == 6 && (y == 1 || y == 2)) {
                code = data::shadowtileCode(1, 0, y - 1);
            }
            tiles += (tiles.empty() ? "" : ", ") + std::to_string(code);
        }
    }
    return R"({ "name": "decor", "shadowtiles": [ { "tilemap": "lab", "shadowtile": 1 },
                                                 { "tilemap": "lab", "shadowtile": 2 } ], "tiles": [ )" +
           tiles + " ] }";
}

// Номер спрайта с этим прямоугольником не из листа skip (часть тенетайла рисуется ровно в клетку, а кадр героя бывает
// того же размера); нет — число спрайтов.
std::size_t spriteAt(const FakeRenderer& renderer, float x, float y, std::uint32_t skip) {
    for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
        const render::RectF& target = renderer.sprites[i].target;
        if (target.x == x && target.y == y && target.width == 48.0f && target.height == 48.0f &&
            renderer.sprites[i].blend == render::BlendMode::Normal && renderer.sprites[i].texture != skip) {
            return i;
        }
    }
    return renderer.sprites.size();
}

} // namespace

TEST_CASE("Тенетайлы: рисуются с персонажами по основанию, стена у ствола, тени от солнца и фонаря (доработка M13d)") {
    const std::string events = R"([
  { "id": 1, "name": "Житель", "x": 5, "y": 3, "pages": [ { "graphic": { "sheet": "villager" } } ] } ])";
    Lab lab("rccfrg-map-scene-shadowtiles", events);
    lab.addTilemap(kShadowTilemap);
    lab.writeMap(events, R"("lighting": { "mode": "outdoor" })", {}, shadowLayer(), R"(["field", "lab"])");
    lab.state.setClock({.day = 1, .minute = 13 * 60, .units = 0, .running = true, .speed = 100});
    FakeRenderer& renderer = lab.renderer();
    const std::uint32_t hero = lab.resources().sheetNow("hero")->texture().id;
    const auto heroSprite = [&] {
        for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
            if (renderer.sprites[i].texture == hero && renderer.sprites[i].blend == render::BlendMode::Normal) {
                return i;
            }
        }
        return renderer.sprites.size();
    };

    // Герой за деревом (в клетке кроны — она проходима): дерево рисуется после него, крона закрывает героя.
    MapScene& behind = lab.open(3, 1);
    CHECK(behind.world().shadowtileCount() == 4);
    const physics::PassabilityGrid& grid = behind.world().collision().grid();
    CHECK(grid.blockedSides({3, 1}) == 0);
    CHECK(grid.blockedSides({3, 2}) != 0);
    CHECK(grid.blockedSides({6, 2}) != 0);
    clearRecords(renderer);
    behind.draw(renderer, 1.0);
    const std::size_t crown = spriteAt(renderer, 3 * 48.0f, 1 * 48.0f, hero);
    const std::size_t trunk = spriteAt(renderer, 3 * 48.0f, 2 * 48.0f, hero);
    REQUIRE(crown < renderer.sprites.size());
    REQUIRE(trunk < renderer.sprites.size());
    REQUIRE(heroSprite() < renderer.sprites.size());
    CHECK(heroSprite() < crown);
    // Полдень: тени героя, Жителя и четырёх частей; маска — до персонажей и тенетайлов.
    CHECK(behind.lighting().shadowsDrawn() == 6);
    CHECK(behind.lighting().lightShadowsDrawn() == 0); // днём фонарь не светит
    CHECK(renderer.targetPasses == 2);
    std::size_t maskApply = renderer.sprites.size();
    for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
        const FakeRenderer::Sprite& sprite = renderer.sprites[i];
        if (sprite.blend == render::BlendMode::Normal && sprite.tint.r == 0.0f && sprite.tint.a > 0.0f &&
            sprite.tint.a == doctest::Approx(behind.lighting().setup().shadowStrength)) {
            maskApply = i;
            break;
        }
    }
    CHECK(maskApply < crown);

    // Перед деревом — герой поверх ствола.
    MapScene& front = lab.open(3, 3);
    clearRecords(renderer);
    front.draw(renderer, 1.0);
    REQUIRE(heroSprite() < renderer.sprites.size());
    CHECK(spriteAt(renderer, 3 * 48.0f, 2 * 48.0f, hero) < heroSprite());

    // Полночь: фонарь светит и даёт тени (третий проход — атлас теней от источников); его ячейка ложится на карту
    // освещения сложением вместо пятна. Свой свет фонарь не затеняет: у него одна ячейка, а не пустая.
    lab.state.setClock({.day = 1, .minute = 0, .units = 0, .running = true, .speed = 100});
    clearRecords(renderer);
    front.draw(renderer, 1.0);
    CHECK(front.lighting().lightsDrawn() == 1);
    CHECK(front.lighting().lightShadowsDrawn() == 1);
    CHECK(renderer.targetPasses == 3);
    CHECK_FALSE(renderer.clips.empty()); // обрезка по ячейке
    const std::uint32_t spot = lab.resources().defaultTexture(render::DefaultTexture::Light).id;
    const auto cells = std::count_if(renderer.sprites.begin(), renderer.sprites.end(), [&](const auto& sprite) {
        return sprite.blend == render::BlendMode::Add && sprite.texture != spot;
    });
    CHECK(cells == 1);
    // Силуэты в ячейке стирают свет — обычным смешиванием.
    CHECK(std::any_of(renderer.geometryDraws.begin(), renderer.geometryDraws.end(),
                      [](const FakeRenderer::GeometryDraw& draw) { return draw.blend == render::BlendMode::Normal; }));
}

TEST_CASE("Анитайл с тенью — с персонажами, кадр по времени; тенетайл без тени — без тени (штрихи M13d)") {
    // Фонарь-анитайл с тенью и светом в (6, 2), ковёр-тенетайл без тени в (3, 2).
    constexpr std::string_view kTilemap = R"({
  "format": "rccfrg.tilemap", "version": 3, "id": "lab",
  "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 } ],
  "anitiles": { "columns": 1, "rows": 1,
                "items": [ { "id": 1, "at": [0, 0], "name": "Фонарь", "frameTime": 10, "shadow": true,
                             "frames": [[0, 4, 0], [0, 5, 0]], "passage": "blocked",
                             "light": { "radius": 150, "color": "#ffd080" } } ] },
  "shadowtiles": { "columns": 1, "rows": 1, "cells": [ { "at": [0, 0], "src": [0, 2, 3] } ],
                   "items": [ { "id": 1, "at": [0, 0], "name": "Ковёр", "shadow": false } ] }
})";
    std::string tiles;
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 9; ++x) {
            const int code = y == 2 && x == 6   ? data::anitileCode(0)
                             : y == 2 && x == 3 ? data::shadowtileCode(0)
                                                : data::kNoTile;
            tiles += (tiles.empty() ? "" : ", ") + std::to_string(code);
        }
    }
    const std::string layer = R"({ "name": "decor", "anitiles": [ { "tilemap": "lab", "anitile": 1 } ],
                                   "shadowtiles": [ { "tilemap": "lab", "shadowtile": 1 } ], "tiles": [ )" +
                              tiles + " ] }";
    Lab lab("rccfrg-map-scene-shadow-anitile", "[]");
    lab.addTilemap(kTilemap);
    lab.writeMap("[]", R"("lighting": { "mode": "outdoor" })", {}, layer, R"(["field", "lab"])");
    lab.state.setClock({.day = 1, .minute = 13 * 60, .units = 0, .running = true, .speed = 100});
    FakeRenderer& renderer = lab.renderer();
    const std::uint32_t hero = lab.resources().sheetNow("hero")->texture().id;

    MapScene& scene = lab.open(1, 3);
    CHECK(scene.world().shadowtileCount() == 1);
    CHECK(scene.world().shadowtiles().anitileCount() == 1);
    CHECK(scene.world().collision().grid().blockedSides({6, 2}) != 0);
    clearRecords(renderer);
    scene.draw(renderer, 1.0);
    // Обе клетки — с персонажами (после маски теней), тень — у героя и фонаря, у ковра её нет.
    const std::size_t lamp = spriteAt(renderer, 6 * 48.0f, 2 * 48.0f, hero);
    REQUIRE(lamp < renderer.sprites.size());
    REQUIRE(spriteAt(renderer, 3 * 48.0f, 2 * 48.0f, hero) < renderer.sprites.size());
    CHECK(scene.lighting().shadowsDrawn() == 2);
    const render::RectF firstFrame = renderer.sprites[lamp].source;
    // Кадр — по общему таймеру анимации тайлов: через 10 шагов — второй.
    lab.run(10);
    clearRecords(renderer);
    scene.draw(renderer, 1.0);
    const std::size_t later = spriteAt(renderer, 6 * 48.0f, 2 * 48.0f, hero);
    REQUIRE(later < renderer.sprites.size());
    CHECK(renderer.sprites[later].source.x != firstFrame.x);

    // Ночь: свет фонаря не затеняет сам фонарь (хозяин — его клетка), тень даёт только герой.
    lab.state.setClock({.day = 1, .minute = 0, .units = 0, .running = true, .speed = 100});
    MapScene& near = lab.open(5, 3);
    clearRecords(renderer);
    near.draw(renderer, 1.0);
    CHECK(near.lighting().lightsDrawn() == 1);
    CHECK(near.lighting().lightShadowsDrawn() == 1);
    // Без героя рядом — источник без теней: ковёр тени не даёт, а фонарь свой свет не гасит.
    MapScene& away = lab.open(1, 0);
    clearRecords(renderer);
    away.draw(renderer, 1.0);
    CHECK(away.lighting().lightsDrawn() == 1);
    CHECK(away.lighting().lightShadowsDrawn() == 0);
}

TEST_CASE("Автотайл с тенью — клетки из четвертинок с персонажами, тень от солнца и от источника (ещё штрих M13d)") {
    // Изгородь-автотайл с тенью в (3–5, 2), фонарь-анитайл со светом, но без тени, в (4, 4).
    constexpr std::string_view kTilemap = R"({
  "format": "rccfrg.tilemap", "version": 3, "id": "lab",
  "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 } ],
  "autotiles": { "columns": 1, "rows": 1,
                 "items": [ { "id": 1, "at": [0, 0], "name": "Изгородь", "src": [0, 0, 4], "shadow": true,
                              "passage": "blocked" } ] },
  "anitiles": { "columns": 1, "rows": 1,
                "items": [ { "id": 1, "at": [0, 0], "name": "Фонарь", "frames": [[0, 4, 0]],
                             "light": { "radius": 150, "color": "#ffd080" } } ] }
})";
    std::string tiles;
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 9; ++x) {
            const int code = y == 2 && x >= 3 && x <= 5 ? data::autotileCode(0)
                             : y == 4 && x == 4         ? data::anitileCode(0)
                                                        : data::kNoTile;
            tiles += (tiles.empty() ? "" : ", ") + std::to_string(code);
        }
    }
    const std::string layer = R"({ "name": "decor", "autotiles": [ { "tilemap": "lab", "autotile": 1 } ],
                                   "anitiles": [ { "tilemap": "lab", "anitile": 1 } ], "tiles": [ )" +
                              tiles + " ] }";
    Lab lab("rccfrg-map-scene-shadow-autotile", "[]");
    lab.addTilemap(kTilemap);
    lab.writeMap("[]", R"("lighting": { "mode": "outdoor" })", {}, layer, R"(["field", "lab"])");
    lab.state.setClock({.day = 1, .minute = 13 * 60, .units = 0, .running = true, .speed = 100});
    FakeRenderer& renderer = lab.renderer();
    // Четвертинка клетки — спрайт 24 × 24 в своей четверти клетки.
    const auto quarterAt = [&](float x, float y) {
        for (std::size_t i = 0; i < renderer.sprites.size(); ++i) {
            const render::RectF& target = renderer.sprites[i].target;
            if (target.x == x && target.y == y && target.width == 24.0f && target.height == 24.0f) {
                return i;
            }
        }
        return renderer.sprites.size();
    };

    MapScene& scene = lab.open(1, 0);
    CHECK(scene.world().shadowtiles().autotileCount() == 3);
    CHECK(scene.world().shadowtileCount() == 0);
    CHECK(scene.world().collision().grid().blockedSides({4, 2}) != 0);
    clearRecords(renderer);
    scene.draw(renderer, 1.0);
    // Клетки — с персонажами, каждая из четырёх четвертинок своей формы.
    for (int x = 3; x <= 5; ++x) {
        for (int q = 0; q < 4; ++q) {
            CHECK(quarterAt(static_cast<float>(x) * 48.0f + static_cast<float>(q % 2) * 24.0f,
                            2 * 48.0f + static_cast<float>(q / 2) * 24.0f) < renderer.sprites.size());
        }
    }
    // Левый конец изгороди — внешний угол, середина — край: левые верхние четвертинки разные.
    const std::size_t end = quarterAt(3 * 48.0f, 2 * 48.0f);
    const std::size_t middle = quarterAt(4 * 48.0f, 2 * 48.0f);
    REQUIRE(end < renderer.sprites.size());
    REQUIRE(middle < renderer.sprites.size());
    CHECK((renderer.sprites[end].source.x != renderer.sprites[middle].source.x ||
           renderer.sprites[end].source.y != renderer.sprites[middle].source.y));
    // Тень — у героя и по силуэту на каждую четвертинку трёх клеток.
    CHECK(scene.lighting().shadowsDrawn() == 1 + 3 * 4);

    // Ночь: фонарь у изгороди — его свет затеняет изгородь (герой далеко).
    lab.state.setClock({.day = 1, .minute = 0, .units = 0, .running = true, .speed = 100});
    MapScene& night = lab.open(1, 0);
    clearRecords(renderer);
    night.draw(renderer, 1.0);
    CHECK(night.lighting().lightsDrawn() == 1);
    CHECK(night.lighting().lightShadowsDrawn() == 1);
}

TEST_CASE("Тени от источников: свой хозяин без тени, предел по качеству (доработка M13d)") {
    FakeRenderer renderer(1280, 720, true);
    REQUIRE(renderer.beginFrame({}));
    data::MapDef map;
    map.width = 4;
    map.height = 4;
    const data::MapTileTable table;
    MapLighting lighting;
    lighting.build(map, table, 48.0f);
    LightingSetup setup;
    setup.mode = data::LightingMode::Indoor;
    setup.ambient = {0.3f, 0.3f, 0.3f, 1.0f};
    setup.shadowStrength = 0.5f;
    const render::RectF view{0.0f, 0.0f, 1280.0f, 720.0f};
    const render::Texture sheet{50, 96, 96};
    const render::Texture spot{60, 64, 64};
    const render::Texture blob{61, 16, 16};
    data::LightSource lantern;
    lantern.radius = 160;

    // Фонарь героя: сам герой его свет не гасит — источник без теней.
    lighting.beginFrame(setup, view, 0.0, 0);
    lighting.addLight(lantern, 200.0f, 200.0f, 1u, entityOwner(7));
    lighting.addCharacterShadow(sheet, {176.0f, 160.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 200.0f, 224.0f,
                                entityOwner(7));
    lighting.render(renderer, spot, blob, 1, false);
    CHECK(lighting.lightShadowsDrawn() == 0);
    // Сосед рядом — тень от фонаря героя.
    lighting.beginFrame(setup, view, 0.0, 0);
    lighting.addLight(lantern, 200.0f, 200.0f, 1u, entityOwner(7));
    lighting.addCharacterShadow(sheet, {176.0f, 160.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 200.0f, 224.0f,
                                entityOwner(7));
    lighting.addCharacterShadow(sheet, {256.0f, 160.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 280.0f, 224.0f,
                                entityOwner(8));
    lighting.render(renderer, spot, blob, 1, false);
    CHECK(lighting.lightShadowsDrawn() == 1);
    // Далеко за радиусом — не в счёт.
    lighting.beginFrame(setup, view, 0.0, 0);
    lighting.addLight(lantern, 200.0f, 200.0f, 1u, 0);
    lighting.addCharacterShadow(sheet, {900.0f, 160.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 924.0f, 224.0f, 0);
    lighting.render(renderer, spot, blob, 1, false);
    CHECK(lighting.lightShadowsDrawn() == 0);

    // 20 источников с соседями: высокое качество — 16 с тенями, среднее — 8, низкое — 4.
    const auto many = [&](int divisor) {
        lighting.beginFrame(setup, view, 0.0, 0);
        for (int i = 0; i < 20; ++i) {
            const float x = 40.0f + static_cast<float>(i) * 60.0f;
            lighting.addLight(lantern, x, 300.0f, static_cast<std::uint32_t>(i), 0);
            lighting.addCharacterShadow(sheet, {x, 320.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, x + 24.0f, 384.0f,
                                        0);
        }
        lighting.render(renderer, spot, blob, divisor, false);
        return lighting.lightShadowsDrawn();
    };
    CHECK(many(1) == 16);
    CHECK(many(2) == 8);
    CHECK(many(4) == 4);
    lighting.release(renderer);
}

// --- M13e: шейдеры плагинов -----------------------------------------------------------------------------------------

namespace {

// Файл .spv: SPIR-V-заглушка (рендерер-заглушка его не разбирает) или ошибка компиляции.
void writeShader(const std::filesystem::path& path, render::ShaderKind kind, std::string_view error = {}) {
    render::ShaderBinary binary;
    binary.kind = kind;
    if (error.empty()) {
        binary.code = {render::kSpirvMagic, 0x00010000u, 0u, 8u, 0u};
    } else {
        binary.error = std::string(error);
    }
    const std::vector<std::uint8_t> bytes = render::packShaderBinary(binary);
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// Плагин «glow» с шейдерами: фильтр мира tint (сила, цвет), фильтр кадра frame, материал shine, сломанный фильтр
// broken (в .spv ошибка компиляции) и фильтр missing без .spv. Сразу в данных игры, включён.
void addGlowPlugin(Lab& lab) {
    const std::filesystem::path dir = lab.folder() / "plugins/glow";
    std::filesystem::create_directories(dir);
    const std::string manifest = R"({ "format": "rccfrg.plugin", "version": 3, "id": "glow", "name": "Сияние",
  "main": "main.js", "api": 4, "permissions": ["shaders"],
  "shaders": [
    { "id": "glow.tint", "file": "shaders/tint.frag", "kind": "filter", "target": "world",
      "params": [ { "id": "strength", "type": "number", "default": 1, "min": 0, "max": 1 },
                  { "id": "tone", "type": "color", "default": "#ff0000" } ] },
    { "id": "glow.frame", "file": "shaders/frame.frag", "kind": "filter", "target": "screen" },
    { "id": "glow.shine", "file": "shaders/shine.frag", "kind": "material",
      "params": [ { "id": "speed", "type": "number", "default": 1 } ] },
    { "id": "glow.broken", "file": "shaders/broken.frag", "kind": "filter", "target": "world" },
    { "id": "glow.missing", "file": "shaders/missing.frag", "kind": "filter", "target": "world" } ] })";
    std::ofstream(dir / "plugin.json", std::ios::binary) << manifest;
    std::ofstream(dir / "main.js", std::ios::binary) << "// пусто\n";
    writeShader(dir / "shaders/tint.spv", render::ShaderKind::Filter);
    writeShader(dir / "shaders/frame.spv", render::ShaderKind::Filter);
    writeShader(dir / "shaders/shine.spv", render::ShaderKind::Material);
    writeShader(dir / "shaders/broken.spv", render::ShaderKind::Filter, "shaders/broken.frag:3: ошибка");
    auto parsed =
        data::parsePlugin({reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size()}, "plugin.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    lab.game().plugins["glow"] = std::make_shared<const data::PluginDef>(std::move(*parsed.value));
    lab.game().project.plugins.push_back({"glow", true, "{}"});
}

// Дождаться загрузки .spv и картинок шейдеров (те же ресурсы реестра, что держит библиотека).
void waitShaders(Lab& lab) {
    core::Resources& registry = lab.resources().registry();
    for (const char* path :
         {"plugins/glow/shaders/tint.spv", "plugins/glow/shaders/frame.spv", "plugins/glow/shaders/shine.spv",
          "plugins/glow/shaders/broken.spv", "plugins/glow/shaders/missing.spv",
          "plugins/daynight-grade/shaders/grade.spv", "plugins/daynight-grade/shaders/shimmer.spv"}) {
        auto handle = registry.load<render::ShaderProgram>(lab.resources().paths().resolve(path));
        registry.whenLoaded(handle).wait();
    }
    // Таблица цветов «Красок суток» демо.
    auto lut = lab.resources().texture("plugins/daynight-grade/shaders/grade_lut.png", core::ReadPriority::Prefetch);
    registry.whenLoaded(lut).wait();
}

const render::ScreenFilter* customFilter(std::span<const render::ScreenFilter> filters) {
    const auto it = std::find_if(filters.begin(), filters.end(), [](const render::ScreenFilter& filter) {
        return filter.kind == render::FilterKind::Shader;
    });
    return it == filters.end() ? nullptr : &*it;
}

} // namespace

TEST_CASE("Шейдеры плагинов: фильтры, материал страницы, снимок, сломанный шейдер (M13e)") {
    Lab lab("map-plugin-shaders", "[]");
    addGlowPlugin(lab);
    PluginShaders shaders;
    lab.context().shaders = &shaders;
    shaders.load(lab.resources(), lab.game());
    waitShaders(lab);
    REQUIRE(shaders.size() == 7); // и два шейдера «Красок суток» демо
    REQUIRE(shaders.def("glow.tint") != nullptr);
    CHECK_FALSE(shaders.loading());

    // Параллельное событие: фильтр мира плавно за 10 шагов, сломанный и без .spv — сразу, фильтр кадра; житель
    // с материалом страницы.
    lab.writeMap(R"([
  { "id": 1, "name": "Режиссёр", "x": 8, "y": 4, "pages": [
      { "trigger": "parallel", "priority": "below", "commands": [
          { "cmd": "screen-filter", "shader": "glow.tint", "params": { "strength": 0.5 }, "frames": 10 },
          { "cmd": "screen-filter", "shader": "glow.broken", "frames": 0 },
          { "cmd": "screen-filter", "shader": "glow.missing", "frames": 0 },
          { "cmd": "screen-filter", "shader": "glow.frame", "frames": 0 },
          { "cmd": "screen-filter", "shader": "glow.nope", "frames": 0 },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] },
  { "id": 2, "name": "Сияющий", "x": 3, "y": 2, "pages": [
      { "graphic": { "sheet": "villager", "direction": "down" },
        "material": { "shader": "glow.shine", "params": { "speed": 3 } } } ] }
])");
    MapScene& scene = lab.open(1, 2);
    lab.run(1);
    CHECK(shaders.enabled("glow.tint"));
    CHECK(shaders.enabled("glow.broken"));
    CHECK(shaders.enabled("glow.frame"));
    CHECK_FALSE(shaders.enabled("glow.nope"));
    CHECK(shaders.activeCount() == 4);

    // Посреди появления — доля эффекта между 0 и 1; сломанный и без .spv в кадр не попадают (игра идёт).
    lab.run(4);
    scene.draw(lab.renderer(), 1.0);
    const render::ScreenFilter* tint = customFilter(lab.renderer().worldFilters);
    REQUIRE(tint != nullptr);
    CHECK(tint->shaderParams.fade > 0.0f);
    CHECK(tint->shaderParams.fade < 1.0f);
    CHECK(tint->shaderParams.values[0][0] == doctest::Approx(0.5f));
    CHECK(tint->shaderParams.values[1][0] == doctest::Approx(1.0f)); // цвет по умолчанию — красный
    CHECK(tint->shaderParams.values[1][1] == doctest::Approx(0.0f));
    CHECK(std::count_if(lab.renderer().worldFilters.begin(), lab.renderer().worldFilters.end(),
                        [](const render::ScreenFilter& f) { return f.kind == render::FilterKind::Shader; }) == 1);
    lab.run(10);
    scene.draw(lab.renderer(), 1.0);
    tint = customFilter(lab.renderer().worldFilters);
    REQUIRE(tint != nullptr);
    CHECK(tint->shaderParams.fade == doctest::Approx(1.0f));
    // Фильтр кадра — у плеера (setScreenFilters).
    std::vector<render::ScreenFilter> screen;
    shaders.appendFilters(data::PluginShaderTarget::Screen, screen);
    CHECK(screen.size() == 1);
    // Блок кадра: час по часам игры, время — по шагам игры.
    CHECK(lab.renderer().shaderFrame.hour >= 0.0f);

    // Материал страницы: кадр жителя — шейдером материала с параметром страницы.
    const auto shone = std::find_if(lab.renderer().sprites.begin(), lab.renderer().sprites.end(),
                                    [](const FakeRenderer::Sprite& sprite) { return sprite.shader != 0; });
    REQUIRE(shone != lab.renderer().sprites.end());
    CHECK(shone->shaderParams.values[0][0] == doctest::Approx(3.0f));

    // Параметр — плавно; снимок хранит цель.
    CHECK(shaders.set("glow.tint", data::JsonDocument::object({{"strength", 0.25}}), 4));
    lab.run(2);
    // Снимок и загрузка: фильтры — сразу видны, материал героя из снимка — на герое.
    MapScene& loaded = lab.reload(1, 2, [](GameSnapshot& snapshot) {
        // Включённые по порядку манифеста: шейдеры с ошибкой и без .spv тоже — после исправления они заработают.
        REQUIRE(snapshot.shaders.size() == 4);
        CHECK(snapshot.shaders[0].shader == "glow.tint");
        CHECK(snapshot.shaders[0].paramsJson.find("0.25") != std::string::npos);
        snapshot.heroMaterial = data::MaterialSetting{"glow.shine", R"({"speed":2})"};
    });
    CHECK(shaders.enabled("glow.tint"));
    CHECK(loaded.world().registry().all_of<PluginShaders::MaterialRef>(loaded.player()));
    lab.renderer().sprites.clear();
    loaded.draw(lab.renderer(), 1.0);
    tint = customFilter(lab.renderer().worldFilters);
    REQUIRE(tint != nullptr);
    CHECK(tint->shaderParams.fade == doctest::Approx(1.0f));
    CHECK(tint->shaderParams.values[0][0] == doctest::Approx(0.25f));

    // Выключение — гаснет и снимается.
    CHECK(shaders.disable("glow.tint", 5));
    CHECK_FALSE(shaders.enabled("glow.tint"));
    lab.run(5);
    loaded.draw(lab.renderer(), 1.0);
    CHECK(customFilter(lab.renderer().worldFilters) == nullptr);
    CHECK_FALSE(shaders.disable("glow.tint", 0));
    lab.context().shaders = nullptr;
}

TEST_CASE("Выключенные возможности: частиц, погоды, параллакса, света и часов нет, бег — шагом (M14b)") {
    const std::string events = R"([
  { "id": 1, "name": "Костёр", "x": 6, "y": 1, "pages": [ { "particles": 1, "priority": "below" } ] },
  { "id": 2, "name": "Небо", "x": 8, "y": 4, "pages": [
      { "trigger": "autorun", "priority": "below", "commands": [
          { "cmd": "weather", "kind": "storm", "power": 6 },
          { "cmd": "particles", "effect": 1, "target": "player", "mode": "loop" },
          { "cmd": "self-switch", "id": "A" } ] },
      { "conditions": { "selfSwitch": "A" }, "priority": "below" } ] } ])";
    Lab lab("rccfrg-map-scene-features", events);
    lab.writeMap(events, R"("weather": { "kind": "rain", "power": 5 }, "lighting": { "mode": "outdoor" },
        "parallax": [ { "image": "assets/parallax/none.png" } ])");
    data::Features& features = lab.game().project.features;

    SUBCASE("всё включено — системы есть") {
        lab.state.setClock({.day = 1, .minute = 12 * 60, .units = 0, .running = true, .speed = 100});
        MapScene& scene = lab.open(4, 2);
        lab.run(60);
        CHECK(scene.particleCount() > 0);
        CHECK(lab.context().weather.current().kind == data::WeatherKind::Storm);
        CHECK_FALSE(scene.parallax().empty());
        scene.draw(lab.renderer(), 1.0);
        CHECK(scene.lighting().enabled());
        CHECK(lab.state.clock().minute > 12 * 60);
    }
    SUBCASE("выключены — их системы не создаются, команды пропущены") {
        features.particles = false;
        features.weather = false;
        features.parallax = false;
        features.lighting = false;
        features.dayTime = false;
        features.dash = false;
        lab.state.setClock({.day = 1, .minute = 12 * 60, .units = 0, .running = true, .speed = 100});
        MapScene& scene = lab.open(4, 2);
        lab.run(60);
        CHECK(scene.particleCount() == 0);
        CHECK(lab.context().weather.current().none());
        CHECK(lab.context().weather.particleCount() == 0);
        CHECK(scene.parallax().empty());
        scene.draw(lab.renderer(), 1.0);
        CHECK_FALSE(scene.lighting().enabled());
        CHECK(lab.state.clock().minute == 12 * 60); // часы стоят
        // Снимок: ни погоды, ни слоёв параллакса.
        const GameSnapshot snapshot = scene.snapshot();
        CHECK(snapshot.weather.none());
        CHECK_FALSE(snapshot.parallax.has_value());

        // Бег выключен: и с «всегда бежать» шаг — 12 кадров (бегом — 6).
        lab.context().alwaysDash = true;
        lab.key(SDL_SCANCODE_LEFT, true);
        lab.run(1);
        lab.key(SDL_SCANCODE_LEFT, false);
        lab.run(7);
        CHECK(lab.heroCell() == Cell{3, 2});
        CHECK(scene.world().isMoving(scene.player())); // бегом шаг уже кончился бы
    }
}

TEST_CASE("Генераторы карты (M16c): после загрузки ходьба и встречи продолжают последовательности сохранения") {
    Lab lab("rccfrg-map-scene-random", R"([
  { "id": 1, "name": "Бродяга", "x": 2, "y": 2, "pages": [ {
      "graphic": { "sheet": "villager", "direction": "down" },
      "movement": { "type": "random", "speed": 4, "frequency": 5 } } ] }
])");
    const auto randomHash = [](const MapScene& scene) {
        StateHasher hasher;
        scene.hashRandom(hasher);
        return hasher.value();
    };
    MapScene& scene = lab.open(7, 3);
    const std::uint64_t seeded = randomHash(scene);
    lab.run(240); // житель бродит: генератор ходьбы сдвинулся
    const std::uint64_t played = randomHash(scene);
    CHECK(played != seeded);
    CHECK(randomHash(lab.reload(7, 3)) == played); // снимок продолжает последовательность

    // Снимок до M16c (генераторов в нём нет): ходьба — с зерна карты, встречи — от шагов героя, как при входе.
    const std::uint64_t old = randomHash(lab.reload(7, 3, [](GameSnapshot& snapshot) {
        REQUIRE(snapshot.random);
        snapshot.random.reset();
    }));
    CHECK(old == randomHash(lab.open(7, 3)));
}
