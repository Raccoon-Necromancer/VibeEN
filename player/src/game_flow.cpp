#include "game_flow.hpp"

#include "input_recording.hpp"

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/gamepad.hpp>
#include <rccfrg/input/input.hpp>

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>

#include <chrono>
#include <stdexcept>
#include <utility>

namespace rccfrg::player {

namespace {

std::int64_t nowSeconds() {
    SDL_Time now = 0;
    if (!SDL_GetCurrentTime(&now)) {
        return 0;
    }
    return static_cast<std::int64_t>(now / SDL_NS_PER_SECOND);
}

// Пустой чёрный экран: воспроизведение ставит его перед первым стартом, если при записи перед ним гас экран (M16c).
class BlankScene final : public scene::Scene {
public:
    void update() override {}
    void draw(render::Renderer& /*renderer*/, double /*alpha*/) override {}
};

} // namespace

PlayerFlow::PlayerFlow(Deps deps, std::string saveDirectory)
    : m_deps(deps), m_directory(std::move(saveDirectory)), m_saves(m_directory, deps.game.database.system.saveSlots) {
    if (!m_directory.empty() && !m_directory.ends_with('/') && !m_directory.ends_with('\\')) {
        m_directory += '/';
    }
    const std::string real = core::realPath(m_directory);
    RCCFRG_LOG_INFO("save", "Папка сохранений: %s%s%s", m_directory.c_str(), real == m_directory ? "" : " — ",
                    real == m_directory ? "" : real.c_str());
    // Подписки на шину (шаг M12e) — до чтения настроек: громкость ставит подписка на SettingsChanged.
    m_mapEntered = core::events().subscribe<gameplay::MapEntered>(
        [this](const gameplay::MapEntered& entered) { autosaveAfterTransfer(entered); });
    m_settingsChanged = core::events().subscribe<gameplay::SettingsChanged>(
        [this](const gameplay::SettingsChanged&) { applyVolume(); });
    m_rumble = core::events().subscribe<gameplay::RumbleRequested>(
        [this](const gameplay::RumbleRequested& request) { rumble(request); });
    m_deps.scripts.setSettings(&m_settings);
    loadSettings();
}

void PlayerFlow::rumble(const gameplay::RumbleRequested& request) {
    // Вибрация (M16e): команда «Вибрация», удар в бою, input.rumble. Трясётся геймпад, а с экранным геймпадом — телефон
    // (решение 17 M16); выключенная игроком — ничего. Только вывод: на ход игры не влияет.
    const int ms = request.frames * 1000 / 60;
    if (!m_settings.vibration) {
        RCCFRG_LOG_INFO("input", "Вибрация: сила %d %%, %d мс — выключена в настройках", request.power, ms);
        return;
    }
    const input::RumbleTarget target = m_deps.input != nullptr
                                           ? m_deps.input->rumble(static_cast<float>(request.power) / 100.0f, ms)
                                           : input::RumbleTarget::None;
    const char* where = target == input::RumbleTarget::Gamepad ? "геймпад"
                        : target == input::RumbleTarget::Phone ? "телефон"
                                                               : "нечему вибрировать";
    RCCFRG_LOG_INFO("input", "Вибрация: сила %d %%, %d мс — %s", request.power, ms, where);
}

void PlayerFlow::autosaveAfterTransfer(const gameplay::MapEntered& entered) {
    // Автосохранение или сохранения выключены (M14b) — без него.
    if (!entered.transfer || !data::featureEnabled(m_deps.game.project.features, "autosave")) {
        return;
    }
    const gameplay::MapScene* map = currentMap();
    if (map == nullptr || map->world().map().id != entered.mapId) {
        return; // карта ещё не на экране (такого не бывает: start() — у сцены, уже стоящей в стеке)
    }
    SnapshotJob job = [&] {
        const core::ScopedTiming timing("save-snapshot");
        return takeSnapshot(*map);
    }();
    job.autosaveMap = entered.mapId;
    // Событие — на шаге снимка, в главном потоке (M16c): файл пишет фоновая задача, на разных машинах — на разных
    // шагах.
    core::events().enqueue(gameplay::GameSaved{gameplay::SaveStore::kAutosave});
    if (m_deps.snapshots == nullptr || !m_deps.game.project.features.saveThumbnails) {
        queueSnapshot(std::move(job));
        return;
    }
    // Миниатюра новой карты — через пару кадров (снимок мира, уменьшение, чтение с GPU); снимок состояния — этого
    // кадра. Прежний ждущий (два перехода подряд) уходит без миниатюры.
    flushThumbnailWait();
    std::uint64_t request = 0;
    {
        const std::lock_guard lock(m_backgroundMutex);
        m_thumbnailWait = std::move(job);
        request = ++m_thumbnailRequest;
    }
    m_deps.snapshots->requestThumbnail(
        [this, alive = std::weak_ptr<bool>(m_alive), request](const render::Image& image) {
            if (alive.expired()) {
                return;
            }
            std::optional<SnapshotJob> ready;
            {
                const std::lock_guard lock(m_backgroundMutex);
                if (!m_thumbnailWait || m_thumbnailRequest != request) {
                    return; // ушёл без миниатюры (уход в фон, следующий переход)
                }
                ready = std::move(m_thumbnailWait);
                m_thumbnailWait.reset();
            }
            ready->thumbnail = captionedThumbnail(image, ready->header.mapName);
            queueSnapshot(std::move(*ready));
        });
}

render::Image PlayerFlow::captionedThumbnail(const render::Image& image, const std::string& mapName) const {
    if (image.width <= 0 || image.height <= 0) {
        return {};
    }
    const core::ScopedTiming timing("save-thumbnail");
    return ui::captionThumbnail(image, mapName, m_deps.captionFont);
}

void PlayerFlow::flushThumbnailWait() {
    std::optional<SnapshotJob> job;
    {
        const std::lock_guard lock(m_backgroundMutex);
        job = std::move(m_thumbnailWait);
        m_thumbnailWait.reset();
    }
    if (job) {
        queueSnapshot(std::move(*job));
    }
}

double PlayerFlow::uiScale(double automatic) const noexcept {
    return m_settings.uiScale > 0.0 ? m_settings.uiScale : automatic;
}

gameplay::MapScene* PlayerFlow::currentMap() const {
    // Карта — нижняя сцена: над ней может быть меню или экран сохранения.
    return dynamic_cast<gameplay::MapScene*>(m_deps.scenes.bottom());
}

PlayerFlow::SnapshotJob PlayerFlow::takeSnapshot(const gameplay::MapScene& map) const {
    SnapshotJob job;
    job.snapshot = map.snapshot();
    job.snapshot.pluginData = m_deps.scripts.saveData(); // движок скриптов — только в главном потоке
    job.snapshot.pluginRandom = m_deps.scripts.randomState(); // генератор плагинов (M16c)
    job.header = gameplay::makeSaveHeader(job.snapshot, map.mapName(), nowSeconds());
    return job;
}

std::vector<std::uint8_t> PlayerFlow::encode(const gameplay::MapScene& map) const {
    gameplay::GameSnapshot snapshot = map.snapshot();
    snapshot.pluginData = m_deps.scripts.saveData();
    snapshot.pluginRandom = m_deps.scripts.randomState();
    gameplay::SaveHeader header = gameplay::makeSaveHeader(snapshot, map.mapName(), nowSeconds());
    // Сохранение из меню: миниатюра — с фона меню (снимок карты этого открытия). Миниатюры выключены (M14b) — без неё.
    if (m_deps.snapshots != nullptr && m_deps.game.project.features.saveThumbnails) {
        if (const render::Image* thumbnail = m_deps.snapshots->latestThumbnail()) {
            header.thumbnail = render::encodePng(captionedThumbnail(*thumbnail, header.mapName));
        }
    }
    return gameplay::encodeSave(header, snapshot);
}

data::LoadResult<std::unique_ptr<gameplay::MapScene>> PlayerFlow::createMap(const gameplay::MapScene::Start& start,
                                                                            gameplay::PreparedMap prepared) {
    auto reserved = std::move(m_deps.map.reservedCommonEvents);
    m_deps.map.reservedCommonEvents.clear();
    auto map = gameplay::MapScene::create(m_deps.map, start, std::move(prepared));
    if (!map) {
        m_deps.map.reservedCommonEvents = std::move(reserved); // карта не загрузилась — игра идёт, как шла
        return map;
    }
    return map;
}

bool PlayerFlow::fadedOut() const {
    return m_deps.scenes.depth() > 0 && m_deps.scenes.fadeAmount() > 0.0f;
}

gameplay::MapScene* PlayerFlow::idleMap() const {
    // Отложенная смена сцены (бой из случайной встречи — push в этом кадре) — карта уже не «свободна»:
    // replaceNow при горячей перезагрузке молча отменил бы её.
    if (m_deps.scenes.depth() != 1 || m_deps.scenes.isTransitioning() || m_deps.scenes.hasPending()) {
        return nullptr;
    }
    gameplay::MapScene* map = currentMap();
    return map != nullptr && map->idle() ? map : nullptr;
}

bool PlayerFlow::reenterMap(const std::string& mapId, int x, int y, data::Direction direction) {
    gameplay::MapScene::Start start{mapId, x, y, direction};
    const data::LoadResult<data::MapDef> map = gameplay::loadMap(m_deps.game, mapId);
    if (!map || !map.value->contains(x, y)) {
        const data::ProjectDef& project = m_deps.game.project;
        RCCFRG_LOG_WARN("player", "Перезагрузка: %s — герой в стартовой точке проекта",
                        map ? "клетка героя за краем карты" : map.error.c_str());
        start = {project.startMap, project.startX, project.startY, project.startDirection};
    }
    m_deps.map.reservedCommonEvents.clear();
    auto scene = gameplay::MapScene::create(m_deps.map, start);
    if (!scene) {
        RCCFRG_LOG_ERROR("player", "Перезагрузка: не удалось загрузить карту: %s", scene.error.c_str());
        return false;
    }
    m_deps.scenes.replaceNow(std::move(*scene.value));
    return true;
}

void PlayerFlow::showTitle() {
    {
        const std::lock_guard lock(m_backgroundMutex);
        m_backgroundSave.clear(); // на титуле автосохранять нечего
        m_pendingSnapshot.reset();
        ++m_generation;
    }
    // Фильтры плагинов (M13e) — только в игре: на титуле кадр без них.
    if (m_deps.map.shaders != nullptr) {
        m_deps.map.shaders->reset();
    }
    // Фон карты и джингл на титуле не звучат (замечание после M15a), музыку сменит титул.
    m_deps.map.gameAudio.leaveGame(30);
    if (m_env == nullptr) {
        startNewGame(); // без шрифта титула нет — сразу игра
        return;
    }
    m_deps.scenes.goTo(ui::createTitleScene(*m_env));
}

void PlayerFlow::newGame() {
    startNewGame();
}

void PlayerFlow::startNewGame() {
    using core::Future;
    using Builder = scene::SceneManager::SceneBuilder;
    using SceneResult = std::unique_ptr<scene::Scene>;
    const data::ProjectDef& project = m_deps.game.project;
    const gameplay::MapScene::Start start{project.startMap, project.startX, project.startY, project.startDirection};
    RCCFRG_LOG_INFO("player", "Новая игра");
    // Состояние новой игры — в сборке сцены, на шаге конца затемнения (M16c): до этого на экране гаснет титул.
    const auto began = core::Profiler::Clock::now();
    Future<Builder> scene =
        gameplay::MapScene::prepare(m_deps.map, start.mapId)
            .then([this, start, began](Future<gameplay::PreparedMap>& done) {
                if (done.failed()) {
                    return Future<Builder>::failure(done.error());
                }
                // Время загрузки карты, как у перехода (MapScene::load).
                if (core::timingLog()) {
                    core::logTiming(
                        "map-load",
                        std::chrono::duration<double, std::milli>(core::Profiler::Clock::now() - began).count());
                }
                auto prepared = std::make_shared<gameplay::PreparedMap>(done.take());
                return Future<Builder>::resolved([this, start, prepared](std::string& error) -> SceneResult {
                    if (m_recording != nullptr) {
                        // Генератор плагинов при воспроизведении — из записи, до кода плагинов (loadData).
                        m_recording->started({.newGame = true, .fade = fadedOut(), .slot = -1, .save = {}}, m_settings,
                                             m_saves);
                    }
                    m_deps.state = gameplay::GameState{};
                    gameplay::Party(m_deps.state, m_deps.game.database).setupNewGame();
                    m_deps.scripts.loadData("{}");
                    m_deps.map.gameAudio.reset(); // музыка, фон и запомненная музыка прежней игры (M15a)
                    m_deps.map.screen.reset(); // тон и эффекты экрана прежней игры
                    m_deps.map.heroLight.reset(); // и фонарь героя (M13d)
                    m_deps.map.heroMaterial.reset(); // фильтры и материал героя плагинов (M13e)
                    if (m_deps.map.shaders != nullptr) {
                        m_deps.map.shaders->reset();
                    }
                    auto map = createMap(start, std::move(*prepared));
                    if (!map) {
                        error = map.error;
                        return nullptr;
                    }
                    return std::move(*map.value);
                });
            });
    m_deps.scenes.goTo(std::move(scene), true, [this](const std::string& error) {
        RCCFRG_LOG_ERROR("player", "Не удалось загрузить карту: %s", error.c_str());
        if (m_deps.scenes.depth() == 0) {
            // --new-game: показывать нечего.
            m_fatalError = true;
            m_deps.running = false;
            core::showFatalError("Raccoon RPG Forge",
                                 "Не удалось загрузить стартовую карту.\n\n" + error + "\n\nПодробности — в логе.");
        }
    });
}

bool PlayerFlow::restartFromHere() {
    gameplay::MapScene* map = idleMap();
    if (map == nullptr || !map->canSnapshot()) {
        return false;
    }
    gameplay::GameSnapshot snapshot = map->snapshot();
    snapshot.pluginData = m_deps.scripts.saveData();
    snapshot.pluginRandom = m_deps.scripts.randomState();
    std::vector<std::uint8_t> bytes =
        gameplay::encodeSave(gameplay::makeSaveHeader(snapshot, map->mapName(), nowSeconds()), snapshot);
    if (bytes.empty()) {
        return false;
    }
    RCCFRG_LOG_INFO("player", "Игра заново с этого места: карта \"%s\"", snapshot.mapId.c_str());
    startLoad(decodeInBackground(std::move(bytes)), -1, false);
    return true;
}

void PlayerFlow::replayStart(const gameplay::RecordStart& start) {
    // Затемнение было — и сейчас будет: со сцены, которой нет, на шаге старта сцены не обновляются.
    if (start.fade) {
        m_deps.scenes.replaceNow(std::make_unique<BlankScene>());
    }
    if (start.newGame) {
        startNewGame();
        return;
    }
    // Снимок «с этого места» шёл без затемнения, загрузка слота — с ним.
    startLoad(decodeInBackground(start.save), start.slot, start.slot >= 0);
}

std::string PlayerFlow::startTestBattle(int troop, const std::vector<TestMember>& party,
                                        const std::string& background) {
    const data::Database& db = m_deps.game.database;
    const data::TroopDef* troopDef = db.troop(troop);
    if (troopDef == nullptr) {
        return "группы врагов " + std::to_string(troop) + " нет в data/database/troops.json";
    }
    if (m_env == nullptr) {
        return "экранов нет (нет шрифта)";
    }
    m_deps.state = gameplay::GameState{};
    gameplay::Party rules(m_deps.state, db);
    rules.setupNewGame();
    m_deps.scripts.loadData("{}");
    if (!party.empty()) {
        for (const int id : std::vector<int>(m_deps.state.party())) {
            rules.remove(id);
        }
        for (const TestMember& member : party) {
            const data::ActorDef* actor = db.actor(member.actor);
            if (actor == nullptr) {
                return "персонажа " + std::to_string(member.actor) + " нет в data/database/actors.json";
            }
            rules.add(member.actor, true);
            const gameplay::ActorState* state = m_deps.state.actor(member.actor);
            if (member.level > 0 && state != nullptr && member.level != state->level) {
                rules.changeLevel(member.actor, member.level - state->level);
            }
            rules.recoverAll(member.actor);
        }
    }
    std::string members;
    for (const int id : m_deps.state.party()) {
        const gameplay::ActorState* state = m_deps.state.actor(id);
        members += (members.empty() ? "" : ", ") + std::to_string(id) + ":" +
                   std::to_string(state != nullptr ? state->level : 0);
    }
    RCCFRG_LOG_INFO("player", "Тестовый бой: группа %d, партия %s", troop, members.c_str());

    // Музыка боя — как при встрече на карте: у группы, иначе из system.json.
    const std::string& music = !troopDef->music.empty() ? troopDef->music : db.system.battle.music;
    if (m_deps.audio != nullptr && !music.empty()) {
        m_deps.audio->playMusic(m_deps.game.paths.resolve(music), 1.0f, 0.2f);
    }
    data::BattleCommand command;
    command.troop = troop;
    command.canEscape = true;
    command.canLose = true; // поражение — тоже исход: без окна «Поражение» и титула
    bool& running = m_deps.running;
    m_deps.scenes.goTo(ui::createBattleScene(
        *m_env, std::move(command),
        [&running](gameplay::BattleOutcome outcome) {
            constexpr const char* kNames[] = {"победа", "побег", "поражение"};
            RCCFRG_LOG_INFO("player", "Тестовый бой окончен: %s", kNames[static_cast<int>(outcome)]);
            running = false;
        },
        background));
    return {};
}

core::Future<std::shared_ptr<PlayerFlow::LoadedFile>> PlayerFlow::decodeInBackground(std::vector<std::uint8_t> bytes) {
    return core::runInBackground([bytes = std::move(bytes)] {
        auto loaded = gameplay::decodeSave(bytes, "снимок");
        if (!loaded) {
            throw std::runtime_error(loaded.error);
        }
        return std::make_shared<LoadedFile>(LoadedFile{std::move(*loaded.value), bytes});
    });
}

bool PlayerFlow::loadGame(int slot) {
    if (!m_saves.exists(slot)) {
        RCCFRG_LOG_ERROR("save", "Загрузка не удалась: слот %d пуст", slot);
        return false;
    }
    if (m_recording != nullptr && m_recording->replaying()) {
        // Воспроизведение: снимок — из записи (сохранения на этой машине другие).
        std::optional<std::vector<std::uint8_t>> bytes = m_recording->replayLoad(slot);
        if (!bytes) {
            return false;
        }
        startLoad(decodeInBackground(std::move(*bytes)), slot, true);
        return true;
    }
    // Чтение и разбор (zstd, CBOR) — на фоновом потоке; файл с ошибкой — резервная копия, как у SaveStore::read. Пока
    // идёт запись ввода, снимок старта для неё — файл без миниатюры, и игра грузит именно его (воспроизведение — тоже).
    const bool keepBytes = m_recording != nullptr && m_recording->armed();
    startLoad(core::runInBackground([store = m_saves, slot, keepBytes] {
                  const core::ScopedTiming timing("save-read");
                  auto loaded = store.read(slot);
                  if (!loaded) {
                      throw std::runtime_error(loaded.error);
                  }
                  if (!keepBytes) {
                      return std::make_shared<LoadedFile>(LoadedFile{std::move(*loaded.value), {}});
                  }
                  gameplay::SaveHeader header = loaded.value->header;
                  header.thumbnail.clear();
                  std::vector<std::uint8_t> bytes = gameplay::encodeSave(header, loaded.value->snapshot);
                  auto again = gameplay::decodeSave(bytes, store.path(slot));
                  if (!again) {
                      throw std::runtime_error(again.error);
                  }
                  return std::make_shared<LoadedFile>(LoadedFile{std::move(*again.value), std::move(bytes)});
              }),
              slot, true);
    return true;
}

void PlayerFlow::startLoad(core::Future<std::shared_ptr<LoadedFile>> read, int slot, bool fade) {
    using core::Future;
    using Builder = scene::SceneManager::SceneBuilder;
    using SceneResult = std::unique_ptr<scene::Scene>;
    using File = std::shared_ptr<LoadedFile>;
    using World = std::shared_ptr<gameplay::PreparedMap>;
    // Затем карта сохранения; состояние игры меняется в сборке сцены, когда готово всё.
    Future<Builder> scene =
        read.then([this](Future<File>& done) {
                if (done.failed()) {
                    return Future<std::pair<File, World>>::failure(done.error());
                }
                File file = done.take();
                return gameplay::MapScene::prepare(m_deps.map, file->save.snapshot.mapId)
                    .then([file](Future<gameplay::PreparedMap>& world) {
                        return world.failed() ? Future<std::pair<File, World>>::failure(world.error())
                                              : Future<std::pair<File, World>>::resolved(
                                                    {file, std::make_shared<gameplay::PreparedMap>(world.take())});
                    });
            })
            .then([this, slot](Future<std::pair<File, World>>& done) {
                if (done.failed()) {
                    return Future<Builder>::failure(done.error());
                }
                auto [file, world] = done.take();
                return Future<Builder>::resolved([this, slot, file, world](std::string& error) -> SceneResult {
                    const gameplay::GameSnapshot& snapshot = file->save.snapshot;
                    if (m_recording != nullptr) {
                        m_recording->started({.newGame = false, .fade = fadedOut(), .slot = slot, .save = file->bytes},
                                             m_settings, m_saves);
                    }
                    const gameplay::GameState previous = m_deps.state;
                    m_deps.state = snapshot.state;
                    gameplay::Party restored(m_deps.state, m_deps.game.database);
                    restored.restoreSkills();
                    restored.restoreEquipmentKinds(
                        snapshot.legacyEquipment); // сохранения до M5d — снаряжение одним видом
                    // Данные плагинов — как и состояние: загрузка не удалась (карту сохранения удалили) — прежние,
                    // иначе текущая игра шла бы дальше с хранилищем плагинов из другого сохранения.
                    const std::string previousPlugins = m_deps.scripts.saveData();
                    const core::RandomState previousRandom = m_deps.scripts.randomState();
                    m_deps.scripts.loadData(snapshot.pluginData);
                    if (snapshot.pluginRandom) {
                        m_deps.scripts.setRandomState(*snapshot.pluginRandom); // генератор плагинов (M16c)
                    }
                    gameplay::MapScene::Start start{snapshot.mapId, snapshot.x, snapshot.y, snapshot.direction};
                    start.restore = &snapshot;
                    auto map = createMap(start, std::move(*world));
                    if (!map) {
                        m_deps.state = previous;
                        m_deps.scripts.loadData(previousPlugins);
                        m_deps.scripts.setRandomState(previousRandom);
                        error = map.error;
                        return nullptr;
                    }
                    if (slot >= 0) {
                        RCCFRG_LOG_INFO("save", "Загружено: слот %d (карта \"%s\", время %s)", slot,
                                        snapshot.mapId.c_str(),
                                        gameplay::formatPlayTime(snapshot.state.playFrames()).c_str());
                        core::events().enqueue(gameplay::GameLoaded{slot});
                    } else {
                        RCCFRG_LOG_INFO("save", "Загружен снимок (карта \"%s\", время %s)", snapshot.mapId.c_str(),
                                        gameplay::formatPlayTime(snapshot.state.playFrames()).c_str());
                    }
                    return std::move(*map.value);
                });
            });
    m_deps.scenes.goTo(std::move(scene), fade, [this](const std::string& error) {
        RCCFRG_LOG_ERROR("save", "Загрузка не удалась: %s", error.c_str());
        if (m_env != nullptr) {
            const ui::UiContext& ui = m_env->ui;
            ui.play(!ui.sounds.error.empty() ? ui.sounds.error : ui.sounds.cancel);
        }
        if (m_deps.scenes.depth() == 0) {
            showTitle(); // --load-slot: другого экрана нет
        }
    });
}

bool PlayerFlow::saveGame(int slot) {
    const gameplay::MapScene* map = currentMap();
    if (map == nullptr) {
        return false;
    }
    const core::ScopedTiming timing("save-write");
    if (!m_saves.write(slot, encode(*map))) {
        return false;
    }
    core::events().enqueue(gameplay::GameSaved{slot}); // в главном потоке, на шаге сохранения (M16c)
    return true;
}

void PlayerFlow::toTitle() {
    RCCFRG_LOG_INFO("player", "Выход на титул");
    showTitle();
}

void PlayerFlow::quit() {
    RCCFRG_LOG_INFO("player", "Выход из игры");
    m_deps.running = false;
}

void PlayerFlow::prepareBackgroundSave() {
    const gameplay::MapScene* map = currentMap();
    if (map == nullptr || !map->canSnapshot()) {
        return; // посреди события — остаётся прежний снимок
    }
    {
        const std::lock_guard lock(m_backgroundMutex);
        if (m_thumbnailWait) {
            return; // автосохранение перехода ждёт миниатюры — оно и станет снимком через пару кадров
        }
    }
    SnapshotJob job = [&] {
        const core::ScopedTiming timing("save-snapshot");
        return takeSnapshot(*map);
    }();
    queueSnapshot(std::move(job));
}

void PlayerFlow::queueSnapshot(SnapshotJob job) {
    const std::lock_guard lock(m_backgroundMutex);
    job.generation = m_generation;
    // Новый снимок заменяет неначатый; автосохранение перехода, которое тот вёз, пишет новый (состояние новее).
    if (m_pendingSnapshot && job.autosaveMap.empty()) {
        job.autosaveMap = std::move(m_pendingSnapshot->autosaveMap);
    }
    m_pendingSnapshot = std::move(job);
    // Задача кодирования берёт снимки, пока они есть: идёт — новый снимок она возьмёт сама (признак меняется под
    // блокировкой: задача, которая уже решила закончить, его снимает).
    if (!m_encoderRunning) {
        m_encoderRunning = true;
        m_encoderTask = core::jobs().schedule([this] { encodePending(); }, {}, core::JobPriority::Background);
    }
}

std::vector<std::uint8_t> PlayerFlow::encodeSnapshot(const SnapshotJob& job) {
    std::vector<std::uint8_t> bytes = [&] {
        const core::ScopedTiming timing("save-snapshot-encode");
        if (job.thumbnail.width > 0 && job.header.thumbnail.empty()) {
            gameplay::SaveHeader header = job.header; // заголовок маленький: партия, уровни, название карты
            header.thumbnail = render::encodePng(job.thumbnail);
            return gameplay::encodeSave(header, job.snapshot);
        }
        return gameplay::encodeSave(job.header, job.snapshot);
    }();
    // Пока m_encoding, запись при уходе в фон ждёт: файл автосохранения пишет кто-то один.
    if (!job.autosaveMap.empty() && !bytes.empty() && m_saves.write(gameplay::SaveStore::kAutosave, bytes)) {
        RCCFRG_LOG_INFO("save", "Автосохранение: переход на карту \"%s\"", job.autosaveMap.c_str());
    }
    return bytes;
}

void PlayerFlow::encodePending() {
    std::unique_lock lock(m_backgroundMutex);
    // Остановка: неначатое автосохранение перехода всё же пишется — иначе выход сразу после перехода его терял бы.
    while (m_pendingSnapshot && (!m_stopEncoder || !m_pendingSnapshot->autosaveMap.empty())) {
        SnapshotJob job = std::move(*m_pendingSnapshot);
        m_pendingSnapshot.reset();
        m_encoding = true;
        lock.unlock();
        std::vector<std::uint8_t> bytes = encodeSnapshot(job);
        lock.lock();
        m_encoding = false;
        if (!bytes.empty() && job.generation == m_generation) {
            m_backgroundSave = std::move(bytes);
        }
        m_encoderIdle.notify_all();
    }
    m_encoderRunning = false;
    m_encoderIdle.notify_all();
}

PlayerFlow::~PlayerFlow() {
    m_alive.reset();
    flushThumbnailWait(); // выход сразу после перехода: автосохранение — без миниатюры
    core::TaskHandle task;
    {
        const std::lock_guard lock(m_backgroundMutex);
        m_stopEncoder = true;
        task = m_encoderTask;
    }
    core::jobs().wait(task); // ждущий помогает; после остановки планировщика (stopAsync) не ждёт
    // Задачу отбросила остановка планировщика — неначатое автосохранение перехода пишется здесь.
    std::optional<SnapshotJob> left;
    {
        const std::lock_guard lock(m_backgroundMutex);
        left = std::move(m_pendingSnapshot);
        m_pendingSnapshot.reset();
    }
    if (left && !left->autosaveMap.empty()) {
        (void)encodeSnapshot(*left);
    }
}

void PlayerFlow::writeBackgroundSave() {
    flushThumbnailWait(); // главный поток стоит — миниатюры не будет
    core::TaskHandle task;
    {
        const std::lock_guard lock(m_backgroundMutex);
        task = m_encoderTask;
    }
    // Последний снимок ещё кодируется или ждёт рабочего потока — дождаться (ждущий выполняет задачи сам).
    core::jobs().wait(task);
    std::unique_lock lock(m_backgroundMutex);
    m_encoderIdle.wait(lock, [this] { return m_stopEncoder || (!m_encoding && !m_pendingSnapshot); });
    if (m_backgroundSave.empty()) {
        return;
    }
    if (m_saves.write(gameplay::SaveStore::kAutosave, m_backgroundSave)) {
        RCCFRG_LOG_INFO("save", "Автосохранение: уход в фон");
    }
}

void PlayerFlow::loadSettings() {
    // Громкость у нового игрока — из проекта (M15a, "audio.volumes" в system.json).
    const data::AudioSystemDef::Volumes& volumes = m_deps.game.database.system.audio.volumes;
    m_settings.masterVolume = volumes.master;
    m_settings.musicVolume = volumes.music;
    m_settings.ambienceVolume = volumes.ambience;
    m_settings.jingleVolume = volumes.jingle;
    m_settings.soundVolume = volumes.sound;
    const std::string path = m_directory + "settings.json";
    if (!core::fileModifiedTime(path)) {
        applySettings();
        return;
    }
    const auto bytes = core::readFile(path);
    if (bytes) {
        auto parsed = data::parseSettings(*bytes, path);
        if (parsed) {
            m_settings = *parsed.value;
        } else {
            RCCFRG_LOG_WARN("save", "Настройки не прочитаны (%s) — по умолчанию", parsed.error.c_str());
        }
    }
    applySettings();
}

void PlayerFlow::applySettings() {
    if (m_deps.input != nullptr && m_deps.actions != nullptr) {
        // Раскладка игрока поверх раскладки проекта (M16d) и порог долгого нажатия проекта.
        m_deps.input->setBindings(gameplay::gameBindings(m_deps.game, *m_deps.actions, m_settings.controls));
        m_deps.input->setLongPressSteps(gameplay::longPressSteps(m_deps.game.project.controls));
    }
    m_deps.map.alwaysDash = m_settings.alwaysDash;
    m_deps.map.showDebug = m_settings.showDebug && m_debugAllowed;
    m_deps.map.effectsQuality = data::resolveEffectsQuality(m_settings.effectsQuality, core::Platform::isMobile());
    // Громкость (подписка выше), плагины (rccfrg.settings — уже новые значения).
    core::events().publish(gameplay::SettingsChanged{});
}

void PlayerFlow::applyVolume() {
    if (m_deps.audio != nullptr) {
        m_deps.audio->setVolume(audio::Bus::Master, static_cast<float>(m_settings.masterVolume) / 100.0f);
        m_deps.audio->setVolume(audio::Bus::Music, static_cast<float>(m_settings.musicVolume) / 100.0f);
        m_deps.audio->setVolume(audio::Bus::Sound, static_cast<float>(m_settings.soundVolume) / 100.0f);
        m_deps.audio->setVolume(audio::Bus::Ambience, static_cast<float>(m_settings.ambienceVolume) / 100.0f);
        m_deps.audio->setVolume(audio::Bus::Jingle, static_cast<float>(m_settings.jingleVolume) / 100.0f);
    }
}

std::string PlayerFlow::term(std::string_view key, std::string_view fallback) const {
    if (m_deps.game.strings.has(key)) {
        return m_deps.game.text(std::string(data::kStringKeyPrefix) + std::string(key));
    }
    return std::string(fallback);
}

void PlayerFlow::enableRecordingExport(bool shown, std::string previousFile) {
    m_recordingExport = shown;
    m_previousRecording = core::fileExists(previousFile) ? std::move(previousFile) : std::string();
}

std::string PlayerFlow::recordingLabel() const {
    if (m_recording != nullptr && m_recording->recording()) {
        const std::uint64_t seconds = m_recording->steps() / 60;
        char time[32];
        std::snprintf(time, sizeof(time), ", %llu:%02llu", static_cast<unsigned long long>(seconds / 60),
                      static_cast<unsigned long long>(seconds % 60));
        return term("options.recordingThis", "этот запуск") + time;
    }
    if (!m_previousRecording.empty()) {
        return term("options.recordingPrevious", "прошлый запуск");
    }
    return term("options.recordingNone", "нет");
}

void PlayerFlow::exportRecording() {
    // Запись этого запуска, а до старта игры — прошлого (после сбоя игрок открывает настройки с титула).
    auto bytes = std::make_unique<std::vector<std::uint8_t>>();
    if (m_recording != nullptr && m_recording->recording()) {
        *bytes = m_recording->encode();
    } else if (!m_previousRecording.empty()) {
        if (auto previous = core::readFile(m_previousRecording)) {
            *bytes = std::move(*previous);
        }
    }
    if (bytes->empty()) {
        RCCFRG_LOG_WARN("record", "Сохранить запись: записи нет");
        return;
    }
    // Колбэк диалога — из другого потока (на Android — из Java): он только пишет готовые байты.
    static const SDL_DialogFileFilter kFilter{"Запись ввода (*.rccrec)", "rccrec"};
    char name[64];
    const std::int64_t now = nowSeconds();
    std::snprintf(name, sizeof(name), "%s-%lld.rccrec",
                  m_deps.game.project.id.empty() ? "game" : m_deps.game.project.id.c_str(),
                  static_cast<long long>(now));
    SDL_ShowSaveFileDialog(
        [](void* userdata, const char* const* files, int /*filter*/) {
            const std::unique_ptr<std::vector<std::uint8_t>> data(static_cast<std::vector<std::uint8_t>*>(userdata));
            if (files == nullptr) {
                RCCFRG_LOG_ERROR("record", "Диалог сохранения не открылся: %s", SDL_GetError());
                return;
            }
            if (files[0] == nullptr) {
                return; // отказ
            }
            SDL_IOStream* out = SDL_IOFromFile(files[0], "wb");
            const bool written = out != nullptr && SDL_WriteIO(out, data->data(), data->size()) == data->size();
            if (out != nullptr && !SDL_CloseIO(out)) {
                RCCFRG_LOG_ERROR("record", "Запись ввода: %s", SDL_GetError());
                return;
            }
            if (!written) {
                RCCFRG_LOG_ERROR("record", "Запись ввода не сохранилась в %s: %s", files[0], SDL_GetError());
                return;
            }
            RCCFRG_LOG_INFO("record", "Запись ввода сохранена: %s (%zu байт)", files[0], data->size());
        },
        bytes.release(), nullptr, &kFilter, 1, name);
}

void PlayerFlow::storeSettings() {
    core::createDirectories(m_directory);
    const std::string text = data::serializeSettings(m_settings);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    if (core::writeFileAtomic(m_directory + "settings.json", {bytes, text.size()})) {
        RCCFRG_LOG_INFO("save", "Настройки сохранены");
    }
}

} // namespace rccfrg::player
