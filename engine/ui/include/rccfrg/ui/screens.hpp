#pragma once

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/ui/snapshots.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::ui {

// Ход игры, который экраны просят у плеера: титул, новая игра, загрузка и сохранение, выход,
// настройки. Реализует плеер (он владеет сценами, папкой сохранений и звуком).
class GameFlow {
public:
    virtual ~GameFlow() = default;
    virtual void newGame() = 0;
    // false — слот не загрузился (причина в логе), экран остаётся.
    virtual bool loadGame(int slot) = 0;
    // Сохранить текущую игру в слот (снимок карты под экраном).
    virtual bool saveGame(int slot) = 0;
    virtual void toTitle() = 0;
    virtual void quit() = 0;
    [[nodiscard]] virtual const gameplay::SaveStore& saves() const = 0;
    [[nodiscard]] virtual data::Settings& settings() = 0;
    // Применить настройки сразу (громкость, масштаб, бег) и записать их в файл.
    virtual void applySettings() = 0;
    virtual void storeSettings() = 0;
    // Запись ввода собранной игры (M16c, возможность «Запись ввода в собранной игре»): в настройках есть строка
    // «Сохранить запись…» (от этого зависит число строк — при воспроизведении записи оно то же, что при записи).
    [[nodiscard]] virtual bool recordingExport() const { return false; }
    // Что она сохранит: «этот запуск, 3:12», «прошлый запуск», «нет».
    [[nodiscard]] virtual std::string recordingLabel() const { return {}; }
    // Сохранить эту запись — системный диалог сохранения файла (на телефоне — выбор папки или облачного диска).
    virtual void exportRecording() {}
};

// Что нужно экранам меню, магазина, сохранений и титула. Ссылки живут дольше экранов.
struct ScreenEnv {
    const gameplay::GameData& game;
    gameplay::GameState& state;
    const UiContext& ui;
    // Изображение по пути от корня проекта: портреты, фон титула (nullptr — нет или не загрузилось).
    std::function<const render::Texture*(const std::string&)> image;
    // Куда положить общие события из эффектов предметов — их выполнит карта после меню.
    std::vector<int>* reservedCommonEvents = nullptr;
    GameFlow* flow = nullptr; // nullptr — без сохранений, настроек и титула
    gameplay::FormulaEngine* formulas = nullptr; // формулы урона в бою; nullptr — урон 0
    gameplay::MessageView* messages = nullptr; // окно сообщений (боевые события); nullptr — без окна
    gameplay::PluginHost* plugins = nullptr; // хуки боя плагинов (M6c); nullptr — без плагинов
    // Снимки мира (M13a): фон экранов поверх карты — размытый снимок, миниатюры слотов; nullptr — затемнение карты.
    Snapshots* snapshots = nullptr;
    // Звук игры (M15a): команды звука боевых событий (джингл, фон, «Остановить звуки»); nullptr — пропускаются.
    gameplay::GameAudio* gameAudio = nullptr;
};

// Стандартные экраны (docs/architecture/11-ui.md, 11.5) — сцены поверх карты.
//
// Главное меню: Предметы, Навыки, Снаряжение, Статус, Порядок, Сохранить (если system.json разрешает),
// Настройки, На титул (с подтверждением); справа —
// партия (портрет, имя, класс, уровень, HP и MP), снизу слева — золото. Для снаряжения, статуса
// и порядка курсор переходит на партию. «Отмена» — шаг назад, с первого уровня — закрыть меню;
// «Меню» закрывает меню целиком.
//
// Предметы: вкладки «Предметы», «Оружие», «Экипировка», «Аксессуары», список с количеством и справкой; предмет на
// одного персонажа — выбор цели. Снаряжение: слоты → подходящие вещи (и «снять»), сравнение
// параметров; PageUp/PageDown — другой персонаж. Статус: параметры, опыт, снаряжение.
// Порядок: выбрать двух персонажей — они поменяются местами.
//
// Магазин: Купить / Продать / Выйти, список с ценами, количество (←/→ ±1, ↑/↓ ±10, кнопки
// «−» и «+» для пальца), золото в углу, кто из партии может надеть вещь и как изменятся параметры.
[[nodiscard]] std::unique_ptr<scene::Scene> createMenuScene(const ScreenEnv& env);
[[nodiscard]] std::unique_ptr<scene::Scene> createShopScene(const ScreenEnv& env, data::ShopCommand command);
// Экран сохранения поверх карты (команда "save-menu"): после записи закрывается.
[[nodiscard]] std::unique_ptr<scene::Scene> createSaveScene(const ScreenEnv& env);
// Экран «Ввод имени» поверх карты (команда "name-input", M16a): портрет персонажа, поле с его нынешним именем, «Готово»
// и «По умолчанию». Набор — с клавиатуры (контекст ввода «текст», IME); Enter — выбранная команда, Esc — закрыть, не
// меняя имени. Пустое имя не принимается. Принятое имя — в состоянии игры (GameState::setActorName).
[[nodiscard]] std::unique_ptr<scene::Scene> createNameInputScene(const ScreenEnv& env, data::NameInputCommand command);
// Бой (команда "battle") — непрозрачный экран поверх карты; вид — "battle.view" из system.json
// (сейчас — вид спереди): враги на фоне, журнал сверху, команды и окно партии снизу. onFinish —
// исход боя (не вызывается, если после поражения игрок ушёл на титул или в загрузку). Фон —
// у группы, иначе mapBackground (фон карты), иначе "battle.background".
[[nodiscard]] std::unique_ptr<scene::Scene> createBattleScene(const ScreenEnv& env, data::BattleCommand command,
                                                              std::function<void(gameplay::BattleOutcome)> onFinish,
                                                              std::string mapBackground = {});
// Раскладка экрана боя (вид спереди) — её же показывают предпросмотры редактора (форма врага, M6a).
// Поле боя (где стоят враги) на экране width × height лп при партии в partyRows строк: между журналом
// сверху и полосой команд над партией.
[[nodiscard]] render::RectF battleFieldRect(float width, float height, int partyRows);
// Изображение врага imageWidth × imageHeight в поле field: середина — по доле x ширины поля, низ — по
// доле y его высоты (как в troops.json); размер — от высоты экрана screenHeight (картинки нарисованы
// под 720 лп), но не выше поля.
[[nodiscard]] render::RectF battleEnemyRect(const render::RectF& field, float screenHeight, double x, double y,
                                            int imageWidth, int imageHeight);
// Ячейка бойца партии index (с 0) в полосе партии экрана width × height при members бойцах: сетка в
// две колонки (одна — на узком экране или для одного бойца).
[[nodiscard]] render::RectF battlePartyCellRect(float width, float height, int members, int index);

// Анимация эффекта на экране боя (M6b: и в предпросмотре формы анимации редактора). Точка привязки и
// множитель размера: по центру поля ("position": "screen"), на враге — середина изображения, на бойце
// партии — середина верха ячейки, меньше (× 0,8).
struct EffectAnchor {
    float x = 0.0f;
    float y = 0.0f;
    float scale = 1.0f;
};
enum class EffectAnchorKind { Field, Enemy, Party };
// rect — поле боя, изображение врага или ячейка бойца партии.
[[nodiscard]] EffectAnchor battleEffectAnchor(EffectAnchorKind kind, const render::RectF& rect);
// Клетка листа эффекта: размер (без "cellWidth"/"cellHeight" — квадрат по высоте листа) и место в листе.
[[nodiscard]] render::RectF effectCellSource(const data::AnimationDef& animation, int cell, int sheetWidth,
                                             int sheetHeight);
// Где рисуется ячейка cell анимации на экране высотой screenHeight (лист нарисован под 720 лп, как враги):
// сдвиг ячейки — в пикселях листа, масштаб — анимации × ячейки × множитель точки привязки.
[[nodiscard]] render::RectF battleEffectCellRect(const data::AnimationDef& animation, const data::AnimationCell& cell,
                                                 int sheetWidth, int sheetHeight, float screenHeight,
                                                 const EffectAnchor& anchor);

// Окно «Поражение» вне боя (вся партия «Без сил» на карте): последнее сохранение или титул.
[[nodiscard]] std::unique_ptr<scene::Scene> createGameOverScene(const ScreenEnv& env);
// Титул: фон и музыка из проекта (titleScreen), название игры, Новая игра, Продолжить (самое
// новое сохранение), Загрузить, Настройки, Выход.
[[nodiscard]] std::unique_ptr<scene::Scene> createTitleScene(const ScreenEnv& env);

// Фабрика экранов для карты.
class Screens final : public gameplay::ScreenFactory {
public:
    explicit Screens(ScreenEnv env) : m_env(std::move(env)) {}

    [[nodiscard]] std::unique_ptr<scene::Scene> createMenu() override { return createMenuScene(m_env); }
    [[nodiscard]] std::unique_ptr<scene::Scene> createShop(const data::ShopCommand& command) override {
        return createShopScene(m_env, command);
    }
    [[nodiscard]] std::unique_ptr<scene::Scene> createSaveMenu() override {
        return m_env.flow != nullptr ? createSaveScene(m_env) : nullptr;
    }
    [[nodiscard]] std::unique_ptr<scene::Scene> createNameInput(const data::NameInputCommand& command) override {
        return createNameInputScene(m_env, command);
    }
    [[nodiscard]] std::unique_ptr<scene::Scene> createBattle(const data::BattleCommand& command,
                                                             std::function<void(gameplay::BattleOutcome)> onFinish,
                                                             const std::string& mapBackground) override {
        return createBattleScene(m_env, command, std::move(onFinish), mapBackground);
    }
    [[nodiscard]] std::unique_ptr<scene::Scene> createGameOver() override { return createGameOverScene(m_env); }

private:
    ScreenEnv m_env;
};

} // namespace rccfrg::ui
