// Действия игры и раскладки по слоям (M16d): встроенная, действия плагинов, проект, игрок; «Проверка» раскладки.

#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

GameData gameWithCamera() {
    GameData game;
    game.project.plugins = {{"camera", true, "{}"}, {"off", false, "{}"}};
    auto camera = std::make_shared<data::PluginDef>();
    camera->id = "camera";
    camera->api = 7;
    camera->actions = {{"camera.snap", "Снимок", {}, {"p", "e"}, "back"}, {"camera.zoom", {}, {}, {"e"}, "south"}};
    game.plugins["camera"] = camera;
    auto off = std::make_shared<data::PluginDef>();
    off->id = "off";
    off->api = 7;
    off->actions = {{"off.x", {}, {}, {"k"}, {}}};
    game.plugins["off"] = off;
    return game;
}

const input::ActionId kOk = input::actionId(input::Action::Ok);
const input::ActionId kCancel = input::actionId(input::Action::Cancel);
const input::ActionId kSnap = static_cast<input::ActionId>(input::kActionCount);
const input::ActionId kZoom = static_cast<input::ActionId>(input::kActionCount + 1);

} // namespace

TEST_CASE("Действия игры (M16d): встроенные и включённых плагинов по порядку") {
    const GameData game = gameWithCamera();
    const std::vector<GameAction> actions = gameActions(game);
    REQUIRE(actions.size() == input::kActionCount + 2); // выключенного плагина нет
    CHECK(actions[kOk].id == "ok");
    CHECK(actions[kOk].plugin.empty());
    CHECK(actions[kSnap].id == "camera.snap");
    CHECK(actions[kSnap].plugin == "camera");
    CHECK(actions[kSnap].label == "Снимок");
    CHECK(findAction(actions, "PageUp") == input::actionId(input::Action::PageUp));
    CHECK(findAction(actions, "camera.zoom") == kZoom);
    CHECK_FALSE(findAction(actions, "CAMERA.ZOOM")); // ID плагина — с учётом регистра
    CHECK_FALSE(findAction(actions, "off.x"));

    // Плагины выключены возможностью — их действий нет.
    GameData noPlugins = gameWithCamera();
    noPlugins.project.features.plugins = false;
    CHECK(gameActions(noPlugins).size() == input::kActionCount);
}

TEST_CASE("Раскладка по слоям (M16d): плагин — если свободно, проект и игрок поверх, разница — слой игрока") {
    const GameData game = gameWithCamera();
    const std::vector<GameAction> actions = gameActions(game);
    const input::Bindings builtin = builtinBindings(actions);
    // P свободна — у «Снимка»; E — листание, не даётся; Back — свободна. «Масштабу» нижняя кнопка занята «действием».
    CHECK(builtin.keys(kSnap)[0] == SDL_SCANCODE_P);
    CHECK(builtin.keys(kSnap)[1] == SDL_SCANCODE_UNKNOWN);
    CHECK(builtin.button(kSnap) == SDL_GAMEPAD_BUTTON_BACK);
    CHECK(builtin.keys(kZoom)[0] == SDL_SCANCODE_UNKNOWN);
    CHECK(builtin.button(kZoom) == input::kNoButton);

    // Проект: «действие» — пробел и F, «масштаб» — E (снимается с листания) и кнопка R3.
    const std::vector<data::ActionBinding> projectLayer = {
        {"ok", std::vector<std::string>{"space", "f"}, std::nullopt},
        {"camera.zoom", std::vector<std::string>{"e"}, std::string("rightstick")},
    };
    std::vector<LayerProblem> problems;
    const input::Bindings project = projectBindings(actions, projectLayer, &problems);
    CHECK(problems.empty());
    CHECK(project.keys(kOk)[1] == SDL_SCANCODE_F);
    CHECK(project.keys(kZoom)[0] == SDL_SCANCODE_E);
    CHECK(project.keys(input::actionId(input::Action::PageDown))[0] == SDL_SCANCODE_UNKNOWN);
    CHECK(project.button(kZoom) == SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    // Разница с встроенной — тот же слой проекта (порядок — по действиям).
    CHECK(bindingLayer(project, builtin, actions) ==
          std::vector<data::ActionBinding>{{"ok", std::vector<std::string>{"space", "f"}, std::nullopt},
                                           {"pageDown", std::vector<std::string>{"pagedown"}, std::nullopt},
                                           {"camera.zoom", std::vector<std::string>{"e"}, std::string("rightstick")}});

    // Игрок меняет «действие» и «отмену» кнопками и ставит X «действию»: слой игрока — только изменённые.
    input::Bindings player = project;
    REQUIRE(player.setButton(kOk, SDL_GAMEPAD_BUTTON_EAST));
    REQUIRE(player.setKey(kOk, 0, SDL_SCANCODE_X));
    const std::vector<data::ActionBinding> layer = bindingLayer(player, project, actions);
    CHECK(layer == std::vector<data::ActionBinding>{
                       {"ok", std::vector<std::string>{"x", "f"}, std::string("east")},
                       {"cancel", std::vector<std::string>{"space", "backspace"}, std::string("south")},
                   });
    // Слой игрока поверх проекта даёт ту же раскладку.
    input::Bindings again = project;
    applyLayer(again, actions, layer);
    CHECK(again == player);
    CHECK(gameBindings(
              [&] {
                  GameData copy = gameWithCamera();
                  copy.project.controls.bindings = projectLayer;
                  return copy;
              }(),
              actions, layer) == player);

    // Неизвестное и системное пропускается, с номером привязки.
    problems.clear();
    input::Bindings odd = project;
    applyLayer(odd, actions,
               std::vector<data::ActionBinding>{{"nope", std::vector<std::string>{"a"}, std::nullopt},
                                                {"ok", std::vector<std::string>{"return", "???"}, std::nullopt},
                                                {"up", std::nullopt, std::string("north")},
                                                {"debug", std::vector<std::string>{"g"}, std::nullopt},
                                                {"cancel", std::nullopt, std::string("start")},
                                                {"menu", std::nullopt, std::string()}},
               &problems);
    REQUIRE(problems.size() == 7);
    CHECK(problems[0].index == 0);
    CHECK(problems[1].index == 1); // return — системная
    CHECK(problems[2].index == 1); // ??? — нет такой
    CHECK(problems[3].index == 2); // у направления кнопки нет
    CHECK(problems[4].index == 3); // debug не переназначается
    CHECK(problems[5].index == 4); // start — системная
    CHECK(problems[6].index == 5); // у встроенного кнопку не снять — только поменять
    CHECK(odd.button(input::actionId(input::Action::Menu)) == SDL_GAMEPAD_BUTTON_NORTH);
    CHECK(odd.keys(kOk)[0] == SDL_SCANCODE_UNKNOWN); // «действию» — пустые клавиши (Enter остаётся системной)

    data::ControlsDef controls;
    CHECK(longPressSteps(controls) == 30);
    controls.longPress = 1.0;
    CHECK(longPressSteps(controls) == 60);
}

TEST_CASE("Проверка проекта: раскладка (M16d) — ошибки у привязки и манифеста, занятое по умолчанию") {
    GameData game = gameWithCamera();
    auto broken = std::make_shared<data::PluginDef>(*game.plugins["camera"]);
    broken->actions = {{"camera.snap", {}, {}, {"nokey"}, "dpup"}, {"camera.zoom", {}, {}, {"e"}, {}}};
    game.plugins["camera"] = broken;
    game.project.controls.bindings = {{"ok", std::vector<std::string>{"escape"}, std::nullopt}};
    std::vector<ProjectIssue> issues;
    std::vector<ProjectIssue> warnings;
    checkControls(game, "/games/demo/game.rccfrg", issues, warnings);
    REQUIRE(issues.size() == 3);
    CHECK(issues[0].file == "plugins/camera/plugin.json");
    CHECK(issues[0].field == "actions[0].keys");
    CHECK(issues[1].field == "actions[0].button");
    CHECK(issues[2].file == "game.rccfrg");
    CHECK(issues[2].field == "controls.bindings[0]");
    // E занята листанием, а проект «масштабу» ничего не назначил — предупреждение.
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].file == "plugins/camera/plugin.json");
    CHECK(warnings[0].message.find("camera.zoom") != std::string::npos);
}
