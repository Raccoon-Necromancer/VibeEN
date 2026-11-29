#pragma once

#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::ui {

// Что нужно экранам меню и магазина. Ссылки живут дольше экранов.
struct ScreenEnv {
    const gameplay::GameData& game;
    gameplay::GameState& state;
    const UiContext& ui;
    // Портрет по пути от корня проекта (nullptr — нет или не загрузился).
    std::function<const render::Texture*(const std::string&)> portrait;
    // Куда положить общие события из эффектов предметов — их выполнит карта после меню.
    std::vector<int>* reservedCommonEvents = nullptr;
};

// Стандартные экраны (docs/architecture/11-ui.md, 11.5) — сцены поверх карты.
//
// Главное меню: Предметы, Снаряжение, Статус, Порядок, Настройки (до M3c недоступны); справа —
// партия (портрет, имя, класс, уровень, HP и MP), снизу слева — золото. Для снаряжения, статуса
// и порядка курсор переходит на партию. «Отмена» — шаг назад, с первого уровня — закрыть меню;
// «Меню» закрывает меню целиком.
//
// Предметы: категории «Предметы» и «Снаряжение», список с количеством и справкой; предмет на
// одного персонажа — выбор цели. Снаряжение: слоты → подходящие вещи (и «снять»), сравнение
// параметров; PageUp/PageDown — другой персонаж. Статус: параметры, опыт, снаряжение.
// Порядок: выбрать двух персонажей — они поменяются местами.
//
// Магазин: Купить / Продать / Выйти, список с ценами, количество (←/→ ±1, ↑/↓ ±10, кнопки
// «−» и «+» для пальца), золото в углу, кто из партии может надеть вещь и как изменятся параметры.
[[nodiscard]] std::unique_ptr<scene::Scene> createMenuScene(const ScreenEnv& env);
[[nodiscard]] std::unique_ptr<scene::Scene> createShopScene(const ScreenEnv& env, data::ShopCommand command);

// Фабрика экранов для карты.
class Screens final : public gameplay::ScreenFactory {
public:
    explicit Screens(ScreenEnv env) : m_env(std::move(env)) {}

    [[nodiscard]] std::unique_ptr<scene::Scene> createMenu() override { return createMenuScene(m_env); }
    [[nodiscard]] std::unique_ptr<scene::Scene> createShop(const data::ShopCommand& command) override {
        return createShopScene(m_env, command);
    }

private:
    ScreenEnv m_env;
};

} // namespace rccfrg::ui
