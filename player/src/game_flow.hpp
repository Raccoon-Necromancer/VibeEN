#pragma once

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/input_record.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/viewport.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/script/script_engine.hpp>
#include <rccfrg/ui/screens.hpp>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::player {

class InputRecording;

// Персонаж тестового боя (--test-party): ID и уровень (0 — начальный уровень из БД).
struct TestMember {
    int actor = 0;
    int level = 0;
};

// Ход игры в плеере (ui::GameFlow): титул, новая игра, загрузка и сохранение в слоты,
// автосохранение (переход между картами и уход в фон), настройки игрока.
class PlayerFlow final : public ui::GameFlow {
public:
    struct Deps {
        scene::SceneManager& scenes;
        gameplay::MapContext& map;
        gameplay::GameState& state;
        script::ScriptEngine& scripts;
        const gameplay::GameData& game;
        audio::AudioSystem* audio = nullptr;
        bool& running;
        // Снимки мира (M13a): миниатюры сохранений; nullptr — сохранения без миниатюр. Шрифт подписи миниатюры.
        ui::Snapshots* snapshots = nullptr;
        render::Font* captionFont = nullptr;
        // Ввод (M16d): настройки ставят ему раскладку игрока; действия раскладки — gameplay::gameActions. nullptr —
        // нет.
        input::Input* input = nullptr;
        const std::vector<gameplay::GameAction>* actions = nullptr;
    };

    // saveDirectory — папка сохранений и настроек (с '/' на конце или без).
    PlayerFlow(Deps deps, std::string saveDirectory);
    ~PlayerFlow() override;
    PlayerFlow(const PlayerFlow&) = delete;
    PlayerFlow& operator=(const PlayerFlow&) = delete;

    // Экраны титула и сохранения берут из этого окружения шрифт, скин, звуки и т.д.
    void setScreenEnv(const ui::ScreenEnv& env) { m_env = &env; }
    // Панель отладки можно показывать (M14b: в собранной игре — если возможность не выключена). Нельзя — настройка
    // «Панель отладки» её не показывает.
    void setDebugAllowed(bool allowed) {
        m_debugAllowed = allowed;
        m_deps.map.showDebug = m_deps.map.showDebug && allowed;
    }
    void showTitle();
    // Запись и воспроизведение ввода (M16c): старты игры — им; nullptr — без записи.
    void setRecording(InputRecording* recording) { m_recording = recording; }
    // Строка «Сохранить запись…» в настройках (собранная игра с записью ввода; при воспроизведении — как в записи).
    // previousFile — запись прошлого запуска: её строка сохраняет, пока у этого запуска записи нет (до старта игры).
    void enableRecordingExport(bool shown, std::string previousFile);
    // Новая игра: стартовая карта готовится в фоне (шаг M12b), пока гаснет экран; состояние игры меняется в сборке
    // сцены — на шаге конца затемнения (M16c). Не загрузилась — причина в логе; если других сцен нет (--new-game), —
    // окно ошибки, и плеер закрывается (fatalError()).
    void startNewGame();
    // «С этого места» (M16c, решение 7 плана M16): снимок карты, на которой ничего не идёт (idleMap), и сразу его
    // загрузка без затемнения — запись ввода начинается с неё. false — карта не свободна.
    bool restartFromHere();
    // Воспроизведение: первый старт записи — сразу при запуске (новая игра или снимок); если при записи перед ним
    // гас экран, — затемнение с пустой сцены.
    void replayStart(const gameplay::RecordStart& start);
    // Игра не началась: стартовая карта --new-game не загрузилась — код выхода 1.
    [[nodiscard]] bool fatalError() const noexcept { return m_fatalError; }
    // Тестовый бой из редактора (решение 8 плана M5c): новая игра с этой партией (пусто — начальная
    // из system.json; снаряжение — начальное, HP и MP полные) и сразу экран боя с группой troop.
    // После боя плеер закрывается, исход — в логе. Ошибка — текст (группы или персонажа нет).
    [[nodiscard]] std::string startTestBattle(int troop, const std::vector<TestMember>& party,
                                              const std::string& background);

    // Масштаб UI: из настроек игрока или automatic («авто» — по плотности экрана или --ui-scale).
    [[nodiscard]] double uiScale(double automatic) const noexcept;

    // Фоновое автосохранение: главный цикл раз в секунду готовит снимок (только вне событий),
    // а наблюдатель событий SDL при уходе в фон пишет его — из другого потока, пока главный
    // поток на Android заблокирован. Снимок кодируется (JSON, CBOR, zstd) в своём потоке: главный только
    // копирует состояние — на карте с тысячами событий кодирование занимало треть кадра (M7b); запись
    // дожидается последнего снимка. Автосохранение после перехода на карту идёт тем же потоком и пишется им же
    // (M12b); при выходе из игры оно дописывается.
    void prepareBackgroundSave();
    void writeBackgroundSave();

    // Горячая перезагрузка плейтеста (решение 4 плана M6e). Карта на экране, и на ней ничего не идёт:
    // нет меню, боя, события, сообщения, затемнения — иначе nullptr (перезагрузка ждёт).
    [[nodiscard]] gameplay::MapScene* idleMap() const;
    // Войти на карту заново сразу, без затемнения (данные игры уже новые, старых сцен нет): в клетку
    // героя, если карта есть и клетка в её пределах, иначе — в стартовую точку проекта. События — на
    // своих местах из данных, музыка — карты. false — не загрузилась ни она, ни стартовая (причина в логе).
    bool reenterMap(const std::string& mapId, int x, int y, data::Direction direction);

    // ui::GameFlow
    void newGame() override;
    // Загрузка идёт в фоне (шаг M12b): сохранение читается и разбирается, затем готовится его карта, и только тогда
    // меняется состояние игры. false — слота нет. Не загрузилось — причина в логе, звук ошибки, прежняя сцена
    // остаётся (если её нет — --load-slot, — титул).
    bool loadGame(int slot) override;
    bool saveGame(int slot) override;
    void toTitle() override;
    void quit() override;
    [[nodiscard]] const gameplay::SaveStore& saves() const override { return m_saves; }
    [[nodiscard]] data::Settings& settings() override { return m_settings; }
    void applySettings() override;
    void storeSettings() override;
    [[nodiscard]] bool recordingExport() const override { return m_recordingExport; }
    [[nodiscard]] std::string recordingLabel() const override;
    void exportRecording() override;

    // Текст интерфейса игры из таблицы строк ("str:…"), иначе по-русски (подписи строки подсказок окна сообщений).
    [[nodiscard]] std::string term(std::string_view key, std::string_view fallback) const;

private:
    // Прочитанное сохранение: снимок и файл без миниатюры (для записи ввода — снимок старта).
    struct LoadedFile {
        gameplay::LoadedSave save;
        std::vector<std::uint8_t> bytes;
    };
    // Загрузка: прочитанное в фоне сохранение, затем его карта; состояние — в сборке сцены. slot — слот (событие
    // gameLoaded), -1 — снимок «с этого места»; fade — затемнение.
    void startLoad(core::Future<std::shared_ptr<LoadedFile>> read, int slot, bool fade);
    // Разобрать файл сохранения в фоне.
    [[nodiscard]] static core::Future<std::shared_ptr<LoadedFile>> decodeInBackground(std::vector<std::uint8_t> bytes);
    [[nodiscard]] gameplay::MapScene* currentMap() const;
    // В сборке сцены старта: перед ней гас экран со сцены, которая была на экране (InputRecording::Start::fade).
    [[nodiscard]] bool fadedOut() const;
    [[nodiscard]] std::vector<std::uint8_t> encode(const gameplay::MapScene& map) const;
    // Сцена карты из подготовленного мира (MapScene::prepare) для новой игры и загрузки: общие события, отложенные
    // меню, достаются новой карте, автосохранение — после следующих переходов. Ошибка — в тексте.
    [[nodiscard]] data::LoadResult<std::unique_ptr<gameplay::MapScene>>
    createMap(const gameplay::MapScene::Start& start, gameplay::PreparedMap prepared);
    void loadSettings();
    // Громкость шин звука по настройкам (подписка на SettingsChanged).
    void applyVolume();
    // Вход на карту переходом (MapEntered с transfer) — автосохранение: снимок здесь, кодирование и запись — в фоне.
    // Миниатюра (M13a) снимается за пару кадров: снимок ждёт её (m_thumbnailWait) и уходит на кодирование с ней.
    void autosaveAfterTransfer(const gameplay::MapEntered& entered);
    void rumble(const gameplay::RumbleRequested& request);
    // Миниатюра с подписью названия карты (шрифт — общий с интерфейсом: только главный поток); пустая — нет картинки.
    [[nodiscard]] render::Image captionedThumbnail(const render::Image& image, const std::string& mapName) const;
    // Отдать на кодирование снимок, ждущий миниатюры (уход в фон, выход): без неё.
    void flushThumbnailWait();

    Deps m_deps;
    std::string m_directory;
    gameplay::SaveStore m_saves;
    data::Settings m_settings;
    const ui::ScreenEnv* m_env = nullptr;
    bool m_fatalError = false;
    bool m_debugAllowed = true;
    InputRecording* m_recording = nullptr;
    bool m_recordingExport = false;
    std::string m_previousRecording; // файл записи прошлого запуска; пусто — нет
    core::Subscription m_mapEntered; // автосохранение после перехода
    core::Subscription m_settingsChanged; // громкость
    core::Subscription m_rumble; // вибрация (M16e)

    // Снимок для кодирования фоновой задачей: копия состояния, заголовок — на момент снимка.
    struct SnapshotJob {
        gameplay::SaveHeader header;
        gameplay::GameSnapshot snapshot;
        std::uint64_t generation = 0;
        // Автосохранение после перехода на карту (её ID): задача кодирования и пишет его (шаг M12b — главный поток
        // не ждёт ни кодирования, ни диска). Пусто — снимок только для ухода в фон.
        std::string autosaveMap;
        // Миниатюра с подписью (M13a): PNG из неё делает задача кодирования, а не главный поток.
        render::Image thumbnail;
    };
    [[nodiscard]] SnapshotJob takeSnapshot(const gameplay::MapScene& map) const;
    // Отдать снимок на кодирование: фоновая задача планировщика (M12d; до M12d — свой поток) кодирует снимки, пока
    // они приходят.
    void queueSnapshot(SnapshotJob job);
    void encodePending();
    // Закодировать снимок и записать автосохранение перехода (если оно в снимке); байты — пустые при ошибке.
    std::vector<std::uint8_t> encodeSnapshot(const SnapshotJob& job);

    // Всё ниже — под m_backgroundMutex.
    std::mutex m_backgroundMutex;
    std::vector<std::uint8_t> m_backgroundSave; // готовое автосохранение для ухода в фон
    std::optional<SnapshotJob> m_pendingSnapshot; // ждёт кодирования (новый заменяет неначатый)
    bool m_encoding = false;
    bool m_encoderRunning = false; // задача кодирования поставлена и ещё не закончила
    bool m_stopEncoder = false;
    std::uint64_t m_generation = 0; // растёт, когда снимок сброшен (титул): закодированный раньше не вернётся
    std::condition_variable m_encoderIdle; // снимок закодирован
    core::TaskHandle m_encoderTask; // задача кодирования; выполнена — новый снимок ставит новую
    std::optional<SnapshotJob> m_thumbnailWait; // автосохранение перехода ждёт миниатюры
    std::uint64_t m_thumbnailRequest = 0; // номер последнего запроса миниатюры

    // Ответ снимков миниатюр приходит в начале следующих кадров: объект ещё жив?
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace rccfrg::player
