#pragma once

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/render/viewport.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/script/script_engine.hpp>
#include <rccfrg/ui/screens.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace rccfrg::player {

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
    };

    // saveDirectory — папка сохранений и настроек (с '/' на конце или без).
    PlayerFlow(Deps deps, std::string saveDirectory);

    // Экраны титула и сохранения берут из этого окружения шрифт, скин, звуки и т.д.
    void setScreenEnv(const ui::ScreenEnv& env) { m_env = &env; }
    void showTitle();
    // Новая игра; false — стартовая карта не загрузилась (причина в логе).
    bool startNewGame();
    // Тестовый бой из редактора (решение 8 плана M5c): новая игра с этой партией (пусто — начальная
    // из system.json; снаряжение — начальное, HP и MP полные) и сразу экран боя с группой troop.
    // После боя плеер закрывается, исход — в логе. Ошибка — текст (группы или персонажа нет).
    [[nodiscard]] std::string startTestBattle(int troop, const std::vector<TestMember>& party,
                                              const std::string& background);

    // Масштаб UI: из настроек игрока или automatic («авто» — по плотности экрана или --ui-scale).
    [[nodiscard]] double uiScale(double automatic) const noexcept;

    // Фоновое автосохранение: главный цикл раз в секунду готовит снимок (только вне событий),
    // а наблюдатель событий SDL при уходе в фон пишет его — из другого потока, пока главный
    // поток на Android заблокирован.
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
    bool loadGame(int slot) override;
    bool saveGame(int slot) override;
    void toTitle() override;
    void quit() override;
    [[nodiscard]] const gameplay::SaveStore& saves() const override { return m_saves; }
    [[nodiscard]] data::Settings& settings() override { return m_settings; }
    void applySettings() override;
    void storeSettings() override;

private:
    [[nodiscard]] gameplay::MapScene* currentMap() const;
    [[nodiscard]] std::vector<std::uint8_t> encode(const gameplay::MapScene& map) const;
    bool enterMap(const gameplay::MapScene::Start& start);
    void loadSettings();

    Deps m_deps;
    std::string m_directory;
    gameplay::SaveStore m_saves;
    data::Settings m_settings;
    const ui::ScreenEnv* m_env = nullptr;

    std::mutex m_backgroundMutex;
    std::vector<std::uint8_t> m_backgroundSave; // готовое автосохранение для ухода в фон
};

} // namespace rccfrg::player
