// Плеер Raccoon RPG Forge: окно, Vulkan, ввод и игровой цикл. Загружает проект игры — собранную игру
// game.rccpak рядом с программой (на Android — в ресурсах APK), иначе assets/game.rccfrg (демо-проект
// samples/demo) — и показывает титул.
//
// Параметры командной строки (десктоп):
//   --project PATH      файл проекта *.rccfrg, архив игры *.rccpak или папка с game.rccfrg (game.rccpak)
//   --size WxH          размер окна (по умолчанию 1280x720)
//   --frames N          закрыться после N отрисованных кадров (для автоматических проверок)
//   --seconds S         закрыться через S секунд
//   --steps N           закрыться после N логических шагов (1/60 с; вместе с --press — повторяемо)
//   --screenshot PATH   сохранить последний кадр в PNG (вместе с --frames, --seconds или --steps)
//   --screenshot-series N  вместе с --steps и --screenshot: снимки кадров N последних шагов, каждый — в свой файл
//                       с номером (shot.png → shot-000.png … ; проверка плавной прокрутки, M13c)
//   --fixed-step        каждый кадр — ровно один логический шаг, без реального времени и интерполяции: кадры
//                       повторяемы (серия снимков сравнивается кадр с кадром)
//   --press LIST        автоматический ввод по логическим шагам, через запятую: действие@шаг
//                       (up, down, left, right, ok, cancel, menu, dash, pageup, pagedown, debug)
//                       или касание экрана tap:X:Y@шаг (физические пиксели окна; нажимает экранный геймпад),
//                       например --press right@10,ok@90,down@150,tap:900:500@200; действие плагина — по ID
//                       (camera.snap@300); клавиша и кнопка геймпада — через раскладку (M16d): key:ИМЯ@шаг,
//                       button:ИМЯ@шаг, удержание N шагов — key:x:40@шаг (имена — input/bindings.hpp: f, space,
//                       lshift, escape…; south, east, back, lefttrigger…)
//   --text TEXT@STEP    автоматический ввод текста в поле (M16a) на логическом шаге (можно несколько раз): текст и
//                       клавиши правки {bs}, {del}, {left}, {right}, {home}, {end}; {compose:かな} — строка составления
//                       IME (подчёркнута, ещё не принята); {{ — сам символ «{». Например --text
//                       "{bs}{bs}{bs}{bs}Аня@300"
//   --validation        включить слой проверки Vulkan (по умолчанию включён в отладочной сборке)
//   --no-validation     выключить слой проверки Vulkan
//   --no-vsync          без вертикальной синхронизации
//   --filter MODE       вывод мира: pixel-art или smooth (по умолчанию — как в проекте)
//   --show-debug        сразу показать рамку безопасной области и панель отладки (F3 — показать и скрыть)
//   --ui-scale X        масштаб интерфейса (по умолчанию на телефоне — по плотности экрана, иначе 1)
//   --virtual-gamepad   экранный геймпад, как на телефоне (окно — экран высотой 66 мм; мышь — палец)
//   --device DEVICE     последнее устройство с запуска и устройство нажатий --press (M16b): keyboard (по умолчанию),
//                       gamepad или touch (экранный геймпад) — от него зависит, например, сетка букв при вводе имени;
//                       gamepad:xbox, gamepad:ps, gamepad:nintendo, gamepad:generic — геймпад с этими значками
//                       подсказок (M16e), как подключённый геймпад такого типа
//   --screen-keyboard P экранная клавиатура телефона на компьютере (M16b, проверки раскладки): пока идёт набор текста
//                       с клавиатурой, нижние P процентов окна закрывает её заглушка
//   --new-game          сразу новая игра, без титула (автоматические проверки)
//   --start-map ID      новая игра с карты ID вместо стартовой (плейтест из редактора; включает --new-game)
//   --start-pos X,Y     клетка героя на этой карте (по умолчанию — как в проекте, на другой карте — её середина)
//   --start-time H:MM   время на часах новой игры (по умолчанию — из «Системы»; плейтест, проверки CI, M13d)
//   --load-slot N       сразу загрузить слот N (0 — автосохранение)
//   --test-battle ID    тестовый бой с группой врагов ID (из редактора): сразу экран боя, после боя —
//                       выход с исходом в логе
//   --test-party LIST   партия тестового боя: ID:уровень через запятую, например 1:5,2:4 (по умолчанию —
//                       начальная партия из system.json)
//   --test-background PATH  фон тестового боя (по умолчанию — у группы, иначе "battle.background")
//   --save-dir PATH     папка сохранений и настроек (по умолчанию — папка данных пользователя)
//   --log-dir PATH      папка файлов лога (по умолчанию — logs/ в папке сохранений; на Android — во внешней
//                       папке приложения, её видно с компьютера по USB)
//   --log-level LEVEL   самый низкий уровень лога: debug, info (по умолчанию), warning, error
//   --no-audio          без звука (не открывать устройство вывода)
//   --simulate-background  через 60 шагов логики «уйти в фон» на 0,5 с, не опрашивая события (как блокирует Android),
//                       и вернуться — проверка пути Android на десктопе
//   --profile           раз в секунду писать сводку профайлера служебной строкой "##profile {…}" (плейтест
//                       из редактора — панель «Профайлер»; проверки CI)
//   --stdin-commands    читать команды редактора из ввода процесса: "reload<TAB>файл…" — горячая
//                       перезагрузка данных на карте вне события, боя и меню (плейтест, проверки CI)
//   --glyph-stress FONT стресс атласа глифов (проверки CI, M13b): каждый кадр — 100 новых иероглифов шрифта FONT
//                       (с U+4E00, размер 32 px), всего 5000; в конце — строка лога «Стресс атласа глифов: …»
//   --record FILE       записать ввод в FILE (M16c, формат .rccrec): с первого старта игры (новая игра, загрузка) до
//                       выхода; файл обновляется раз в 10 секунд игры
//   --replay FILE       воспроизвести запись FILE: ввод с устройств логика не видит, первый старт — сразу, окно и
//                       настройки — как при записи, сохранения — в user://replay/; расхождение хешей — строка лога;
//                       после конца записи игра идёт дальше от игрока
//   --replay-check      вместе с --replay: в конце записи закрыться, код выхода 1 — если было расхождение (CI)
//   --frame-rate N      кадры идут по N в секунду времени игры, а не по часам (проверки записи на 30 и 144 Гц, M16c)

#include "command_input.hpp"
#include "game_flow.hpp"
#include "input_recording.hpp"
#include "screen_keyboard.hpp"

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/async.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/fixed_step_clock.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/gameplay/day_time.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/input_record.hpp>
#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/gameplay/state_hash.hpp>
#include <rccfrg/input/gamepad.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/resources.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/scene/components.hpp>
#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/script/expression_engine.hpp>
#include <rccfrg/script/script_engine.hpp>
#include <rccfrg/ui/button_prompts.hpp>
#include <rccfrg/ui/message_window.hpp>
#include <rccfrg/ui/screens.hpp>
#include <rccfrg/ui/ui_kit.hpp>
#include <rccfrg/ui/virtual_gamepad.hpp>
#include <rccfrg/ui/window_skin.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rccfrg;

namespace {

// Одно нажатие автоматического ввода (--press).
struct ScriptedInput {
    enum class Kind { Action, PluginAction, Tap, Key, Button };
    long step = 0;
    Kind kind = Kind::Action;
    input::Action action = input::Action::Ok;
    std::string name; // PluginAction — ID действия плагина ("camera.snap")
    int code = 0; // Key — SDL_Scancode, Button — input::PadButton
    long hold = 0; // Key, Button: отпустить через столько шагов (0 — в том же шаге)
    float x = 0.0f;
    float y = 0.0f;
};

// Ввод текста на шаге (--text): правки и строки составления по порядку.
struct ScriptedText {
    long step = 0;
    struct Item {
        bool composition = false; // строка составления IME (edit.text), а не правка
        input::TextEdit edit;
    };
    std::vector<Item> items;
};

struct Options {
    int width = 1280;
    int height = 720;
    long frames = 0;
    long steps = 0;
    std::vector<ScriptedInput> presses;
    std::vector<ScriptedText> texts;
    double seconds = 0.0;
    std::string screenshot;
    int screenshotSeries = 0;
    bool fixedStep = false;
    std::string project;
    bool validation =
#ifdef NDEBUG
        false;
#else
        true;
#endif
    bool vsync = true;
    bool simulateBackground = false;
    bool showDebug = false;
    bool virtualGamepad = false;
    std::optional<input::Device> device; // --device: последнее устройство и устройство нажатий --press (M16b)
    std::optional<input::GamepadFamily> gamepadFamily; // --device gamepad:ps…: семейство значков геймпада (M16e)
    double screenKeyboard = 0.0; // --screen-keyboard: заглушка экранной клавиатуры, проценты высоты окна (M16b)
    double uiScale = 0.0; // 0 — по умолчанию
    bool newGame = false;
    std::string startMap;
    std::optional<std::pair<int, int>> startPos;
    std::optional<std::pair<int, int>> startTime; // час и минута (M13d)
    int loadSlot = -1;
    int testBattle = 0;
    std::vector<player::TestMember> testParty;
    std::string testBackground;
    std::string saveDir;
    std::string logDir; // пусто — по умолчанию (playerLogDirectory)
    std::optional<core::LogLevel> logLevel;
    bool audio = true;
    bool profile = false; // сводка профайлера в лог ("##profile")
    bool stdinCommands = false; // команды редактора через ввод процесса (горячая перезагрузка)
    std::string glyphStress; // шрифт стресса атласа глифов
    std::optional<data::FilterMode> filter; // пусто — как в проекте
    std::string record; // --record: файл записи ввода (M16c)
    std::string replay; // --replay: файл записи для воспроизведения
    bool replayCheck = false; // --replay-check: в конце записи — выход, расхождение — код 1
    int frameRate = 0; // --frame-rate: кадров в секунду времени игры (0 — по часам)
};

std::optional<input::Action> actionByName(std::string_view name) {
    constexpr std::pair<std::string_view, input::Action> kNames[] = {
        {"up", input::Action::Up},         {"down", input::Action::Down},
        {"left", input::Action::Left},     {"right", input::Action::Right},
        {"ok", input::Action::Ok},         {"cancel", input::Action::Cancel},
        {"menu", input::Action::Menu},     {"dash", input::Action::Dash},
        {"pageup", input::Action::PageUp}, {"pagedown", input::Action::PageDown},
        {"debug", input::Action::Debug},
    };
    for (const auto& [key, action] : kNames) {
        if (key == name) {
            return action;
        }
    }
    return std::nullopt;
}

// "ok@90,down@150,tap:640:600@180"
// Путь снимка серии: номер — перед расширением (shot.png, 7 → shot-007.png).
std::string seriesPath(const std::string& path, int index) {
    char number[16];
    std::snprintf(number, sizeof(number), "-%03d", index);
    const std::size_t dot = path.rfind('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return path + number;
    }
    return path.substr(0, dot) + number + path.substr(dot);
}

std::vector<ScriptedInput> parsePresses(std::string_view list) {
    std::vector<ScriptedInput> presses;
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        const std::string entry(list.substr(0, comma));
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        const std::size_t at = entry.rfind('@');
        if (at == std::string::npos) {
            RCCFRG_LOG_WARN("player", "--press: нет номера шага в «%s»", entry.c_str());
            continue;
        }
        ScriptedInput press;
        press.step = std::strtol(entry.c_str() + at + 1, nullptr, 10);
        const std::string name = entry.substr(0, at);
        if (name.starts_with("tap:")) {
            press.kind = ScriptedInput::Kind::Tap;
            if (std::sscanf(name.c_str(), "tap:%f:%f", &press.x, &press.y) != 2) {
                RCCFRG_LOG_WARN("player", "--press: касание пишется как tap:X:Y@шаг, а не «%s»", entry.c_str());
                continue;
            }
        } else if (name.starts_with("key:") || name.starts_with("button:")) {
            // key:ИМЯ[:ШАГИ] и button:ИМЯ[:ШАГИ] — клавиша или кнопка геймпада (M16d): через раскладку.
            const bool key = name.starts_with("key:");
            std::string rest = name.substr(key ? 4 : 7);
            if (const std::size_t colon = rest.find(':'); colon != std::string::npos) {
                press.hold = std::max(0L, std::strtol(rest.c_str() + colon + 1, nullptr, 10));
                rest.resize(colon);
            }
            press.kind = key ? ScriptedInput::Kind::Key : ScriptedInput::Kind::Button;
            press.code = key ? static_cast<int>(input::keyFromName(rest)) : input::buttonFromName(rest);
            if (key ? press.code == SDL_SCANCODE_UNKNOWN : press.code == input::kNoButton) {
                RCCFRG_LOG_WARN("player", "--press: неизвестная %s «%s»", key ? "клавиша" : "кнопка", rest.c_str());
                continue;
            }
        } else if (const auto action = actionByName(name)) {
            press.action = *action;
        } else if (name.find('.') != std::string::npos) {
            press.kind = ScriptedInput::Kind::PluginAction; // действие плагина — по ID, когда данные игры загружены
            press.name = name;
        } else {
            RCCFRG_LOG_WARN("player", "--press: неизвестное действие «%s»", name.c_str());
            continue;
        }
        presses.push_back(press);
    }
    return presses;
}

// "{bs}{bs}Аня{compose:かな}@300" — ввод текста на шаге (--text).
std::optional<ScriptedText> parseText(std::string_view value) {
    const std::size_t at = value.rfind('@');
    if (at == std::string_view::npos) {
        RCCFRG_LOG_WARN("player", "--text: нет номера шага в «%s»", std::string(value).c_str());
        return std::nullopt;
    }
    ScriptedText scripted;
    scripted.step = std::strtol(std::string(value.substr(at + 1)).c_str(), nullptr, 10);
    std::string_view text = value.substr(0, at);
    std::string plain;
    const auto flush = [&] {
        if (!plain.empty()) {
            scripted.items.push_back({false, {input::TextEditKind::Insert, std::move(plain)}});
            plain.clear();
        }
    };
    constexpr std::pair<std::string_view, input::TextEditKind> kKeys[] = {
        {"bs", input::TextEditKind::Backspace}, {"del", input::TextEditKind::Delete},
        {"left", input::TextEditKind::Left},    {"right", input::TextEditKind::Right},
        {"home", input::TextEditKind::Home},    {"end", input::TextEditKind::End},
    };
    while (!text.empty()) {
        if (text.starts_with("{{")) {
            plain += '{';
            text.remove_prefix(2);
            continue;
        }
        if (text.front() != '{') {
            plain += text.front();
            text.remove_prefix(1);
            continue;
        }
        const std::size_t close = text.find('}');
        if (close == std::string_view::npos) {
            RCCFRG_LOG_WARN("player", "--text: незакрытая «{» в «%s»", std::string(value).c_str());
            return std::nullopt;
        }
        const std::string_view name = text.substr(1, close - 1);
        text.remove_prefix(close + 1);
        flush();
        if (name.starts_with("compose:")) {
            std::string composition(name.substr(8));
            scripted.items.push_back({true, {input::TextEditKind::Insert, std::move(composition)}});
            continue;
        }
        const auto key =
            std::find_if(std::begin(kKeys), std::end(kKeys), [name](const auto& entry) { return entry.first == name; });
        if (key == std::end(kKeys)) {
            RCCFRG_LOG_WARN("player", "--text: неизвестная клавиша {%s}", std::string(name).c_str());
            return std::nullopt;
        }
        scripted.items.push_back({false, {key->second, {}}});
    }
    flush();
    return scripted;
}

// "1:5,2:4" — персонажи и уровни тестового боя.
std::vector<player::TestMember> parseTestParty(std::string_view list) {
    std::vector<player::TestMember> members;
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        const std::string entry(list.substr(0, comma));
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        player::TestMember member;
        if (std::sscanf(entry.c_str(), "%d:%d", &member.actor, &member.level) == 2 ||
            std::sscanf(entry.c_str(), "%d", &member.actor) == 1) {
            members.push_back(member);
        } else {
            RCCFRG_LOG_WARN("player", "--test-party: персонаж пишется как ID:уровень, а не «%s»", entry.c_str());
        }
    }
    return members;
}

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--size" && hasValue) {
            std::sscanf(argv[++i], "%dx%d", &options.width, &options.height);
        } else if (arg == "--frames" && hasValue) {
            options.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (arg == "--steps" && hasValue) {
            options.steps = std::strtol(argv[++i], nullptr, 10);
        } else if (arg == "--press" && hasValue) {
            const std::vector<ScriptedInput> more = parsePresses(argv[++i]);
            options.presses.insert(options.presses.end(), more.begin(), more.end());
        } else if (arg == "--text" && hasValue) {
            if (std::optional<ScriptedText> text = parseText(argv[++i])) {
                options.texts.push_back(std::move(*text));
            }
        } else if (arg == "--seconds" && hasValue) {
            options.seconds = std::strtod(argv[++i], nullptr);
        } else if (arg == "--project" && hasValue) {
            options.project = argv[++i];
        } else if (arg == "--screenshot" && hasValue) {
            options.screenshot = argv[++i];
        } else if (arg == "--screenshot-series" && hasValue) {
            options.screenshotSeries = std::max(0, static_cast<int>(std::strtol(argv[++i], nullptr, 10)));
        } else if (arg == "--fixed-step") {
            options.fixedStep = true;
        } else if (arg == "--validation") {
            options.validation = true;
        } else if (arg == "--no-validation") {
            options.validation = false;
        } else if (arg == "--no-vsync") {
            options.vsync = false;
        } else if (arg == "--simulate-background") {
            options.simulateBackground = true;
        } else if (arg == "--glyph-stress" && hasValue) {
            options.glyphStress = argv[++i];
        } else if (arg == "--virtual-gamepad") {
            options.virtualGamepad = true;
        } else if (arg == "--device" && hasValue) {
            const std::string_view device = argv[++i];
            if (device == "keyboard") {
                options.device = input::Device::Keyboard;
            } else if (device == "gamepad") {
                options.device = input::Device::Gamepad;
            } else if (device.starts_with("gamepad:") && input::gamepadFamilyFromName(device.substr(8))) {
                // Геймпад семейства (M16e): значки подсказок — его, как у подключённого геймпада этого типа.
                options.device = input::Device::Gamepad;
                options.gamepadFamily = input::gamepadFamilyFromName(device.substr(8));
            } else if (device == "touch") {
                options.device = input::Device::Touch;
            } else {
                RCCFRG_LOG_WARN("player",
                                "--device: нужно keyboard, gamepad, gamepad:xbox, gamepad:ps, gamepad:nintendo, "
                                "gamepad:generic или touch, а не «%s»",
                                argv[i]);
            }
        } else if (arg == "--screen-keyboard" && hasValue) {
            options.screenKeyboard = std::clamp(std::strtod(argv[++i], nullptr), 0.0, 90.0);
        } else if (arg == "--show-debug") {
            options.showDebug = true;
        } else if (arg == "--ui-scale" && hasValue) {
            options.uiScale = std::strtod(argv[++i], nullptr);
        } else if (arg == "--new-game") {
            options.newGame = true;
        } else if (arg == "--start-map" && hasValue) {
            options.startMap = argv[++i];
            options.newGame = true;
        } else if (arg == "--start-pos" && hasValue) {
            int x = 0;
            int y = 0;
            if (std::sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
                options.startPos = std::make_pair(x, y);
            } else {
                RCCFRG_LOG_WARN("player", "--start-pos пишется как X,Y, а не «%s»", argv[i]);
            }
        } else if (arg == "--start-time" && hasValue) {
            int hour = 0;
            int minute = 0;
            if (std::sscanf(argv[++i], "%d:%d", &hour, &minute) == 2 && hour >= 0 && hour < 24 && minute >= 0 &&
                minute < 60) {
                options.startTime = std::make_pair(hour, minute);
            } else {
                RCCFRG_LOG_WARN("player", "--start-time пишется как Ч:ММ (0:00–23:59), а не «%s»", argv[i]);
            }
        } else if (arg == "--load-slot" && hasValue) {
            options.loadSlot = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
        } else if (arg == "--test-battle" && hasValue) {
            options.testBattle = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
        } else if (arg == "--test-party" && hasValue) {
            options.testParty = parseTestParty(argv[++i]);
        } else if (arg == "--test-background" && hasValue) {
            options.testBackground = argv[++i];
        } else if (arg == "--save-dir" && hasValue) {
            options.saveDir = argv[++i];
        } else if (arg == "--log-dir" && hasValue) {
            options.logDir = argv[++i];
        } else if (arg == "--log-level" && hasValue) {
            options.logLevel = core::parseLogLevel(argv[++i]);
            if (!options.logLevel) {
                RCCFRG_LOG_WARN("player", "--log-level: нужно debug, info, warning или error, а не «%s»", argv[i]);
            }
        } else if (arg == "--no-audio") {
            options.audio = false;
        } else if (arg == "--profile") {
            options.profile = true;
        } else if (arg == "--stdin-commands") {
            options.stdinCommands = true;
        } else if (arg == "--record" && hasValue) {
            options.record = argv[++i];
        } else if (arg == "--replay" && hasValue) {
            options.replay = argv[++i];
        } else if (arg == "--replay-check") {
            options.replayCheck = true;
        } else if (arg == "--frame-rate" && hasValue) {
            options.frameRate = std::clamp(static_cast<int>(std::strtol(argv[++i], nullptr, 10)), 0, 1000);
        } else if (arg == "--filter" && hasValue) {
            const std::string_view mode = argv[++i];
            if (mode == "pixel-art") {
                options.filter = data::FilterMode::PixelArt;
            } else if (mode == "smooth") {
                options.filter = data::FilterMode::Smooth;
            }
        }
    }
    if (const char* env = SDL_getenv("RCCFRG_VALIDATION")) {
        options.validation = std::string_view(env) != "0";
    }
    return options;
}

// Формулы урона: движок выражений заменяется при горячей перезагрузке (таблица "battle.params" могла
// измениться), а ссылку на эти формулы держат экраны боя.
class ReloadableFormulas final : public gameplay::FormulaEngine {
public:
    explicit ReloadableFormulas(std::unique_ptr<script::ExpressionEngine> engine) : m_engine(std::move(engine)) {}
    void reset(std::unique_ptr<script::ExpressionEngine> engine) { m_engine = std::move(engine); }
    [[nodiscard]] std::string compile(const std::string& source) override { return m_engine->compile(source); }
    [[nodiscard]] std::optional<double> evaluate(const std::string& source,
                                                 const gameplay::FormulaScope& scope) override {
        return m_engine->evaluate(source, scope);
    }

private:
    std::unique_ptr<script::ExpressionEngine> m_engine;
};

// Движок формул базы данных со всеми формулами; пустой — ошибка (текст — в error).
std::unique_ptr<script::ExpressionEngine> compileFormulas(const gameplay::GameData& game, std::string& error) {
    std::vector<std::string> keys;
    keys.reserve(game.database.system.battle.params.size());
    for (const data::FormulaParam& param : game.database.system.battle.params) {
        keys.push_back(param.key);
    }
    auto engine = std::make_unique<script::ExpressionEngine>(std::move(keys));
    error = gameplay::compileDatabaseFormulas(*engine, game.database, game.paths.database("skills.json")).message;
    return error.empty() ? std::move(engine) : nullptr;
}

// «3 файла» — число с существительным в нужной форме.
std::string countFiles(std::size_t count) {
    const std::size_t tens = count % 100;
    const std::size_t ones = count % 10;
    const char* word = (tens >= 11 && tens <= 14) || ones == 0 || ones >= 5 ? "файлов" : ones == 1 ? "файл" : "файла";
    return std::to_string(count) + " " + word;
}

// «3.2 МБ» — память для панели отладки.
std::string megabytes(std::uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f МБ", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

// Строки профайлера для панели отладки (F3): время кадра и фазы, счётчики, самое медленное.
std::string profileLines(const core::ProfileSummary& summary) {
    if (summary.frames == 0) {
        return {};
    }
    char line[512];
    std::string text;
    if (summary.counters.gpuMs >= 0.0) {
        std::snprintf(line, sizeof(line), "Кадр %.2f мс (самый долгий %.2f) · GPU %.2f мс", summary.avgFrameMs,
                      summary.maxFrameMs, summary.counters.gpuMs);
    } else {
        std::snprintf(line, sizeof(line), "Кадр %.2f мс (самый долгий %.2f) · GPU — нет меток времени",
                      summary.avgFrameMs, summary.maxFrameMs);
    }
    text += line;
    text += "\n";
    for (std::size_t i = 0; i < core::kProfilePhaseCount; ++i) {
        std::snprintf(line, sizeof(line), "%s%s %.2f", i == 0 ? "" : " · ",
                      std::string(core::profilePhaseLabel(static_cast<core::ProfilePhase>(i))).c_str(),
                      summary.phaseMs[i]);
        text += line;
    }
    std::snprintf(line, sizeof(line), " · прочее %.2f мс", summary.otherMs);
    text += line;
    const core::FrameCounters& c = summary.counters;
    std::snprintf(line, sizeof(line), "\nОтрисовок %u · вершин %u · текстур %u (%s) · буферы %s · сущностей %u",
                  c.drawCalls, c.vertices, c.textures, megabytes(c.textureBytes).c_str(),
                  megabytes(c.bufferBytes).c_str(), c.entities);
    text += line;
    std::string slow;
    for (std::size_t i = 0; i < summary.slow.size() && i < 3; ++i) {
        const core::ProfileSlow& entry = summary.slow[i];
        const core::ProfileSource& s = entry.source;
        std::string who;
        switch (s.kind) {
        case core::ProfileSource::Kind::MapEvent:
            who = "карта " + s.map + " · событие " + std::to_string(s.id);
            if (s.page >= 0) {
                who += " стр. " + std::to_string(s.page + 1);
            }
            break;
        case core::ProfileSource::Kind::CommonEvent:
            who = "общее событие " + std::to_string(s.id);
            break;
        case core::ProfileSource::Kind::TroopEvent:
            who = "группа " + std::to_string(s.id) + " · стр. " + std::to_string(s.page + 1);
            break;
        case core::ProfileSource::Kind::Plugin:
            who = "плагин " + s.plugin + " · " + s.what;
            break;
        }
        std::snprintf(line, sizeof(line), "%s%s %.2f мс", slow.empty() ? "" : "; ", who.c_str(), entry.totalMs);
        slow += line;
    }
    if (!slow.empty()) {
        text += "\nМедленнее всего за секунду: " + slow;
    }
    return text;
}

// «14 КБ» или «1.2 МБ».
std::string memorySize(std::uint64_t bytes) {
    if (bytes < std::uint64_t{1024} * 1024) {
        return std::to_string((bytes + 512) / 1024) + " КБ";
    }
    return megabytes(bytes);
}

// Строки «Память» и «Задачи» панели отладки (F3, шаг M12d).
std::string memoryLines(const core::ProfileSummary& summary) {
    std::string text;
    char line[256];
    if (summary.memory) {
        const core::MemorySummary& m = *summary.memory;
        std::string allocations;
        if (m.counting) {
            allocations = "выделений за кадр " + std::to_string(m.allocations);
            if (m.allocationsMax > m.allocations) {
                allocations += " (больше всего " + std::to_string(m.allocationsMax) + ")";
            }
        } else {
            allocations = "выделения не считаются (сборка с санитайзером)";
        }
        std::snprintf(line, sizeof(line), "Память: кадр %s · %s · пулы %zu/%zu (%s) · арены %zu (%s)",
                      memorySize(m.frameBytes).c_str(), allocations.c_str(), m.stats.poolBlocksUsed, m.stats.poolBlocks,
                      memorySize(m.stats.poolBytes).c_str(), m.stats.arenas, memorySize(m.stats.arenaBytes).c_str());
        text += line;
    }
    if (summary.jobs) {
        const core::JobSummary& j = *summary.jobs;
        std::snprintf(line, sizeof(line), "%sЗадачи: потоков %d · за кадр %.1f · украдено %llu · ожидание %.2f мс",
                      text.empty() ? "" : "\n", j.workers, j.perFrame, static_cast<unsigned long long>(j.stolen),
                      j.waitMs);
        text += line;
    }
    return text;
}

// Строка «Ресурсы» панели отладки (F3): реестр ресурсов по группам и загрузки с запуска.
std::string resourceLine(const core::ResourceStats& stats) {
    const gameplay::ResourceOverview r = gameplay::resourceOverview(stats);
    char line[256];
    std::snprintf(line, sizeof(line),
                  "Ресурсы: %zu · текстуры %zu (%s) · звуки %zu (%s) · данные %zu · без ссылок %zu · загрузок %llu",
                  r.count, r.textures, megabytes(r.textureBytes).c_str(), r.sounds, megabytes(r.soundBytes).c_str(),
                  r.data, r.unused, static_cast<unsigned long long>(r.loads));
    std::string text = line;
    if (r.reloads > 0) {
        text += ", перезагрузок " + std::to_string(r.reloads);
    }
    return text;
}

// Строка атласа глифов (M13b): глифы в атласе, его страницы и вытесненные с запуска.
std::string glyphLine(const render::GlyphAtlas::Stats& atlas) {
    char line[128];
    std::snprintf(line, sizeof(line), "Глифы: %zu на %d %s, вытеснено %llu", atlas.glyphs, atlas.pages,
                  atlas.pages == 1 ? "странице" : "страницах", static_cast<unsigned long long>(atlas.evicted));
    return line;
}

// Строка «Рендер» панели отладки (F3, шаг M13a): цели рисования и их память, проходы фильтров, живые частицы;
// с M13b — пайплайны и атлас глифов интерфейса (text).
std::string renderLine(const render::FrameStats& stats, int particles, const render::TextRenderer* text) {
    char line[256];
    std::snprintf(line, sizeof(line),
                  "Рендер: целей %u (%s) · проходов %u · фильтров %u · частиц %d\n"
                  "Пайплайнов %u, создано в кадре: %u · кэш с диска %s",
                  static_cast<unsigned>(stats.renderTargets), megabytes(stats.renderTargetBytes).c_str(),
                  static_cast<unsigned>(stats.renderPasses), static_cast<unsigned>(stats.filterPasses), particles,
                  static_cast<unsigned>(stats.pipelines), static_cast<unsigned>(stats.pipelinesCreatedInFrames),
                  stats.pipelineCacheLoaded > 0 ? megabytes(stats.pipelineCacheLoaded).c_str() : "нет");
    std::string result = line;
    if (text != nullptr) {
        result += " · " + glyphLine(text->atlasStats());
    }
    return result;
}

// «Звук: голосов 9 · звуков 2 · фон 1 · источников 1 · MIDI 1 · эффекты на 3 шинах — 0,8 % времени звука» (M15c):
// эффекты считает поток звука, не кадр — их доля видна здесь. «MIDI» (M15d) — голоса синтезатора, если они есть.
std::string audioLine(const audio::AudioStats& stats) {
    char line[256];
    std::snprintf(line, sizeof(line), "Звук: голосов %d · звуков %d · фон %d · источников %d · ", stats.voices,
                  stats.sounds, stats.ambience, stats.emitters);
    std::string result = line;
    if (stats.midi > 0) {
        result += "MIDI " + std::to_string(stats.midi) + " · ";
    }
    if (stats.effects == 0) {
        return result + "эффектов нет";
    }
    std::snprintf(line, sizeof(line), "эффекты на %d шинах — %.1f %% времени звука", stats.effects,
                  static_cast<double>(stats.effectLoad));
    return result + line;
}

// «Время: день 2, 19:40 · свет: источников 12 (с тенями 3) · теней 5 · освещение 0,21 мс GPU» (M13d). Карта без
// освещения — только время; GPU-время — если метки времени есть.
std::string timeLine(const gameplay::GameClock& clock, const gameplay::MapLighting& lighting,
                     const render::FrameStats& stats) {
    std::string result = "Время: день " + std::to_string(clock.day) + ", " + gameplay::formatClock(clock);
    if (!clock.running) {
        result += " (стоят)";
    }
    if (!lighting.enabled()) {
        return result + " · освещения нет";
    }
    result += " · свет: источников " + std::to_string(lighting.lightsDrawn()) + " (с тенями " +
              std::to_string(lighting.lightShadowsDrawn()) + ") · теней " + std::to_string(lighting.shadowsDrawn());
    if (stats.sectionGpuMs >= 0.0) {
        char gpu[48];
        std::snprintf(gpu, sizeof(gpu), " · освещение %.2f мс GPU", stats.sectionGpuMs);
        result += gpu;
    }
    return result;
}

// Символ Юникода в UTF-8.
void appendUtf8(std::string& out, char32_t code) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xc0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xe0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    }
}

// Стресс атласа глифов (--glyph-stress, M13b): свой TextRenderer со шрифтом CJK, по 100 новых иероглифов за кадр.
class GlyphStress {
public:
    static constexpr int kTotal = 5000;
    static constexpr int kPerFrame = 100;

    GlyphStress(render::Renderer& renderer, const std::string& fontPath) {
        std::string error;
        std::unique_ptr<render::Font> font;
        if (auto bytes = core::readFile(fontPath)) {
            font = render::Font::load(std::move(*bytes), error);
        } else {
            error = "не удалось прочитать файл";
        }
        if (!font) {
            RCCFRG_LOG_ERROR("player", "Стресс атласа глифов: шрифт %s — %s", fontPath.c_str(), error.c_str());
            return;
        }
        m_text = std::make_unique<render::TextRenderer>(renderer, std::move(font));
    }

    // Строка кадра: пять строк по 20 иероглифов в левом верхнем углу.
    void draw() {
        if (!m_text || m_drawn >= kTotal) {
            return;
        }
        std::string text;
        for (int i = 0; i < kPerFrame && m_drawn < kTotal; ++i, ++m_drawn) {
            if (i > 0 && i % 20 == 0) {
                text += '\n';
            }
            appendUtf8(text, static_cast<char32_t>(0x4e00 + m_drawn));
        }
        render::TextStyle style;
        style.pixelSize = 32;
        style.shadow = true;
        m_text->draw(text, 16.0f, 16.0f, style);
        if (m_drawn >= kTotal) {
            RCCFRG_LOG_INFO("player", "Стресс атласа глифов: выведено %d глифов · %s", m_drawn,
                            glyphLine(m_text->atlasStats()).c_str());
        }
    }

private:
    std::unique_ptr<render::TextRenderer> m_text;
    int m_drawn = 0;
};

const char* deviceName(input::Device device) {
    switch (device) {
    case input::Device::Keyboard:
        return "клавиатура";
    case input::Device::Touch:
        return "экранный геймпад";
    case input::Device::Gamepad:
        return "геймпад";
    }
    return "?";
}

struct LifecycleWatch {
    audio::AudioSystem* audio = nullptr;
    player::PlayerFlow* flow = nullptr;
};

// Наблюдатель событий SDL: при уходе в фон — пауза звука, автосохранение и сброс лога на диск (в фоне
// Android может убить процесс без выхода из main), при возврате — продолжение звука. Вызывается в момент
// постановки события в очередь (на Android — из потока Java, пока главный поток вот-вот заблокируется).
bool SDLCALL onAppLifecycle(void* userdata, SDL_Event* event) {
    auto* watch = static_cast<LifecycleWatch*>(userdata);
    if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        watch->audio->pause();
        if (watch->flow != nullptr) {
            watch->flow->writeBackgroundSave();
        }
        core::flushLog();
    } else if (event->type == SDL_EVENT_TERMINATING || event->type == SDL_EVENT_LOW_MEMORY) {
        core::flushLog();
    } else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        watch->audio->resume();
    }
    return true;
}

// Изображение интерфейса (иконки, портреты) из реестра ресурсов с линейной фильтрацией: оно рисуется с дробным
// масштабом в физических пикселях. Ошибка — в лог, хэндл с ошибкой.
core::Handle<render::Texture> loadUiTexture(core::Resources& registry, const data::ProjectPaths& paths,
                                            const std::string& file) {
    core::Handle<render::Texture> image;
    try {
        image = registry.loadNow<render::Texture>(paths.resolve(file),
                                                  render::textureVariant(render::TextureFilter::Linear));
    } catch (const std::logic_error& error) { // тип «texture» не зарегистрирован — ошибка программы
        RCCFRG_LOG_ERROR("player", "%s: %s", file.c_str(), error.what());
        return image;
    }
    if (!image.ready()) {
        RCCFRG_LOG_WARN("player", "%s", image.error().c_str());
    }
    return image;
}

#if !defined(SDL_PLATFORM_WINDOWS) && !defined(SDL_PLATFORM_ANDROID)
// Значок окна (решение 2 плана M6): PNG 256 из appicons/PlayerIconLinux.png (tools/make_app_icons.py).
// На Windows значок окна — из ресурса программы (res/player.rc), на Android — значок APK.
constexpr std::uint8_t kWindowIconPng[] = {
#include "player_icon.png.inc"
};
#endif

// Где игра (решение 4 плана M6d): --project — файл *.rccfrg, архив *.rccpak или папка (с game.rccfrg
// или game.rccpak); без него — game.rccpak рядом с программой (на Android — в ресурсах APK), иначе
// assets/game.rccfrg (копия демо у плеера разработчика; на Android демо — в корне ресурсов APK). Схема project://
// (шаг M12b) монтируется туда, где игра; файл проекта — "project://<имя>.rccfrg".
struct GameLocation {
    std::string projectFile;
    bool archive = false; // игра из архива .rccpak (собранная)
    std::string error; // архив не открылся
};

GameLocation mountGame(const std::string& archive) {
    GameLocation location;
    location.archive = true;
    location.projectFile = "project://game.rccfrg";
    (void)core::mountArchive(core::kProjectScheme, archive, location.error);
    return location;
}

GameLocation mountFolder(const std::string& folder, const std::string& projectName) {
    core::mountDirectory(core::kProjectScheme, folder);
    return {"project://" + projectName, false, {}};
}

GameLocation locateGame(const Options& options) {
    if (!options.project.empty()) {
        std::string path = options.project;
        if (path.ends_with(".rccpak")) {
            return mountGame(path);
        }
        if (path.ends_with(".rccfrg")) {
            const std::size_t slash = path.find_last_of("/\\");
            return slash == std::string::npos ? mountFolder(".", path)
                                              : mountFolder(path.substr(0, slash + 1), path.substr(slash + 1));
        }
        if (!path.ends_with('/') && !path.ends_with('\\')) {
            path += '/';
        }
        if (!core::fileExists(path + "game.rccfrg") && core::fileExists(path + "game.rccpak")) {
            return mountGame(path + "game.rccpak");
        }
        return mountFolder(path, "game.rccfrg");
    }
    // Собранная игра: архив рядом с программой (engine://), на Android — в ресурсах APK.
    if (core::fileExists("engine://game.rccpak")) {
#if defined(SDL_PLATFORM_ANDROID)
        return mountGame("game.rccpak");
#else
        return mountGame(core::realPath("engine://game.rccpak"));
#endif
    }
#if defined(SDL_PLATFORM_ANDROID)
    core::mountPackage(core::kProjectScheme, "");
    return {"project://game.rccfrg", false, {}};
#else
    return mountFolder(core::realPath("engine://assets/"), "game.rccfrg");
#endif
}

// Схема user:// (шаг M12b) — папка сохранений и настроек: --save-dir или папка данных пользователя по ID проекта
// (решение M3: SDL_GetPrefPath) — сохранения прежних версий на месте. Пусто — папки нет.
std::string mountUserData(const Options& options, const std::string& projectId) {
    std::string directory = options.saveDir;
    if (directory.empty()) {
        directory = core::userDataPath("RaccoonRPGForge", projectId.empty() ? "game" : projectId);
    }
    if (directory.empty()) {
        return {};
    }
    core::mountDirectory(core::kUserScheme, directory);
    return directory;
}

// Лог в файл (шаг M12a): --log-dir; иначе user://logs/ — там же, где сохранения игры; на Android — во внешней
// папке приложения (её видно с компьютера по USB). Не открылся — игра идёт без файла.
void openPlayerLog(const Options& options, const std::string& projectId, int argc, char** argv) {
    std::string directory = options.logDir;
#if defined(SDL_PLATFORM_ANDROID)
    if (directory.empty() && options.saveDir.empty()) {
        directory = core::logDirectory("RaccoonRPGForge", projectId.empty() ? "game" : projectId);
    }
#else
    (void)projectId;
#endif
    if (directory.empty() && core::mountInfo(core::kUserScheme)) {
        directory = "user://logs/";
    }
    if (directory.empty()) {
        return;
    }
    std::string command = "Запуск:";
    for (int i = 0; i < argc; ++i) {
        command += ' ';
        command += argv[i];
    }
    core::LogFileOptions logOptions;
    logOptions.header.push_back(std::move(command));
    std::string error;
    if (core::openLogFile(core::realPath(directory), "player", logOptions, error)) {
        RCCFRG_LOG_INFO("player", "Лог: %s", core::logFilePath().c_str());
    }
}

// engine:// — папка программы (на Android — ресурсы APK): копия демо у плеера разработчика, архив собранной игры.
void mountEngine() {
#if defined(SDL_PLATFORM_ANDROID)
    core::mountPackage(core::kEngineScheme, "");
#else
    const char* base = SDL_GetBasePath();
    core::mountDirectory(core::kEngineScheme, base != nullptr ? base : "./");
#endif
}

// «Загрузка…» в правом нижнем углу области интерфейса: сцена из фона (переход на карту, загрузка сохранения —
// шаг M12b) готовится дольше полусекунды после затемнения. waited — шагов ожидания, надпись проявляется за 0,25 с.
void drawLoading(render::Renderer& renderer, render::TextRenderer& text, const render::UiMetrics& metrics,
                 const std::string& label, int waited) {
    constexpr int kDelaySteps = 30; // 0,5 с
    constexpr float kFadeSteps = 15.0f;
    if (waited < kDelaySteps) {
        return;
    }
    const float alpha = std::min(1.0f, static_cast<float>(waited - kDelaySteps + 1) / kFadeSteps);
    const render::Viewport& viewport = renderer.viewport();
    const render::UiArea area = render::computeUiArea(viewport, metrics);
    renderer.beginUi();
    renderer.resetClip();
    renderer.setView(
        {0.0f, 0.0f, static_cast<float>(viewport.output.width), static_cast<float>(viewport.output.height)});
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(26.0f, area.unit);
    style.align = render::TextAlign::Right;
    style.color = {1.0f, 1.0f, 1.0f, 0.85f * alpha};
    style.shadow = true;
    style.shadowColor = {0.0f, 0.0f, 0.0f, 0.6f * alpha};
    const render::TextSize size = text.measure(label, style.pixelSize);
    text.draw(label, area.x + area.width - area.px(32.0f), area.y + area.height - area.px(28.0f) - size.height, style);
}

// Заглушка экранной клавиатуры телефона (--screen-keyboard, M16b): закрывает окно от top (пиксели окна) до низа, как
// клавиатура, — для снимков раскладки экрана ввода имени на компьютере.
void drawScreenKeyboard(render::Renderer& renderer, render::TextRenderer& text, const render::UiMetrics& metrics,
                        int top) {
    const render::Viewport& viewport = renderer.viewport();
    const render::UiArea area = render::computeUiArea(viewport, metrics);
    renderer.beginUi();
    renderer.resetClip();
    const auto width = static_cast<float>(viewport.output.width);
    const auto height = static_cast<float>(viewport.output.height);
    renderer.setView({0.0f, 0.0f, width, height});
    const float y = static_cast<float>(top - viewport.output.y);
    renderer.drawRect({0.0f, y, width, height - y}, {0.16f, 0.17f, 0.19f, 1.0f});
    renderer.drawRect({0.0f, y, width, std::max(1.0f, area.px(2.0f))}, {0.4f, 0.42f, 0.46f, 1.0f});
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(26.0f, area.unit);
    style.align = render::TextAlign::Center;
    style.color = {0.75f, 0.77f, 0.8f, 1.0f};
    text.draw("Экранная клавиатура (--screen-keyboard)", width / 2.0f, y + area.px(24.0f), style);
}

} // namespace

int main(int argc, char** argv) {
    const auto launchTime = core::monotonicTime();
    // Игровое состояние, JavaScript и реестр ресурсов — только в этом потоке (отладочная сборка проверяет, M12d).
    core::setMainThread();
    // Папка лога известна после загрузки игры (ID проекта), строки до неё ждут в памяти (M12a).
    core::bufferLogUntilFileOpens();
    Options options = parseOptions(argc, argv);
    if (options.logLevel) {
        core::setLogLevel(*options.logLevel);
    }
    core::setTimingLog(options.profile); // время запуска, загрузки карт и сохранений — "##time" (замеры M7b)

    // Игра загружается до окна: название окна, ID программы и значок — из проекта.
    mountEngine();
    const GameLocation location = locateGame(options);
    if (!location.error.empty()) {
        (void)mountUserData(options, {});
        openPlayerLog(options, {}, argc, argv);
        core::showFatalError("Raccoon RPG Forge", "Не удалось открыть архив игры.\n\n" + location.error);
        return 1;
    }
    const std::string& gameFile = location.projectFile;
    data::LoadResult<gameplay::GameData> game = [&] {
        const core::ScopedTiming timing("game-data");
        return gameplay::loadGameData(gameFile);
    }();
    const std::string saveDir = mountUserData(options, game ? game.value->project.id : std::string());
    openPlayerLog(options, game ? game.value->project.id : std::string(), argc, argv);
    if (!game) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось загрузить игру.\n\n" + game.error);
        return 1;
    }
    // Воспроизведение записи (M16c): окно, устройство и экранный геймпад — как при записи; ввод с устройств выключен.
    std::optional<gameplay::InputRecord> replayRecord;
    if (!options.replay.empty()) {
        data::LoadResult<gameplay::InputRecord> loaded = player::InputRecording::readReplay(options.replay);
        if (!loaded) {
            core::showFatalError("Raccoon RPG Forge", "Не удалось открыть запись ввода.\n\n" + loaded.error);
            return 1;
        }
        replayRecord = std::move(*loaded.value);
        const gameplay::RecordHeader& header = replayRecord->header;
        options.width = header.window.width; // пиксели окна; плотность экрана — после создания окна
        options.height = header.window.height;
        options.device = header.device;
        options.virtualGamepad = header.virtualPad;
        options.presses.clear(); // ввод — из записи
        options.texts.clear();
        // Новая игра — оттуда же, откуда при записи (флаги плейтеста --start-map, --start-pos, --start-time).
        data::ProjectDef& start = game.value->project;
        start.startMap = header.newGame.map;
        start.startX = header.newGame.x;
        start.startY = header.newGame.y;
        start.startDirection = static_cast<data::Direction>(header.newGame.direction);
        options.startMap.clear();
        options.startPos.reset();
        options.startTime = std::make_pair(header.newGame.hour, header.newGame.minute);
    } else if (!options.record.empty() && options.testBattle > 0) {
        RCCFRG_LOG_WARN("player", "--record: тестовый бой не записывается (запись начинается со старта игры)");
    }
    const std::string gameTitle = game.value->text(game.value->project.title);
    // ID программы игры (класс окна X11 и app_id Wayland — по нему меню Linux находит ярлык со значком) —
    // только у собранной игры; плеер разработчика и плейтест остаются плеером.
    const std::string appId = location.archive ? game.value->project.appId() : core::kPlayerAppId;

    // Ввод текста (M16a, решение 3 плана M16): строку составления IME рисует поле игры, окно кандидатов — системное.
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
    core::Platform platform(gameTitle.empty() ? "Raccoon RPG Forge" : gameTitle.c_str(), appId.c_str());
    if (!platform.ok()) {
        core::showFatalError("Raccoon RPG Forge",
                             std::string("Не удалось инициализировать платформу: ") + SDL_GetError());
        return 1;
    }

    auto window = core::Window::create({.title = gameTitle.empty() ? "Raccoon RPG Forge" : gameTitle,
                                        .width = options.width,
                                        .height = options.height});
    if (!window) {
        core::showFatalError("Raccoon RPG Forge", std::string("Не удалось создать окно: ") + SDL_GetError());
        return 1;
    }
    // Воспроизведение: окно — размера записи в пикселях (на экране с плотностью больше 1 — меньше в точках).
    const auto resizeForReplay = [&window](int width, int height) {
        const float density = window->pixelDensity();
        if (density > 0.0f) {
            (void)SDL_SetWindowSize(window->handle(),
                                    static_cast<int>(std::lround(static_cast<float>(width) / density)),
                                    static_cast<int>(std::lround(static_cast<float>(height) / density)));
        }
    };
    std::pair<int, int> replayWindowSize{options.width, options.height};
    if (!options.replay.empty() && window->pixelDensity() != 1.0f) {
        resizeForReplay(options.width, options.height);
    }
#if !defined(SDL_PLATFORM_WINDOWS) && !defined(SDL_PLATFORM_ANDROID)
    // Значок окна: "icon" проекта, без него — значок плеера. На Windows значок окна — из ресурса
    // программы (у собранной игры его заменил сборщик), на Android — значок APK.
    std::optional<render::Image> icon;
    if (const std::string& iconFile = game.value->project.icon; !iconFile.empty()) {
        if (const auto bytes = core::readFile(game.value->paths.resolve(iconFile))) {
            icon = render::decodePng(*bytes);
        }
        if (!icon) {
            RCCFRG_LOG_WARN("player", "Значок игры %s не прочитался — у окна значок плеера", iconFile.c_str());
        }
    }
    if (!icon) {
        icon = render::decodePng(kWindowIconPng);
    }
    if (icon) {
        (void)window->setIcon(icon->width, icon->height, icon->pixels);
    }
#endif

    std::string error;
    // Кэш пайплайнов (M13b) — в папке данных пользователя: второй запуск не компилирует шейдеры заново.
    const std::string pipelineCache =
        core::mountInfo(core::kUserScheme) ? std::string("user://cache/pipelines.bin") : std::string();
    auto renderer = render::Renderer::create(window->handle(),
                                             {.validation = options.validation,
                                              .vsync = options.vsync,
                                              .viewport = {},
                                              .worldScaling = render::WorldScaling::PixelArt,
                                              .pipelineCachePath = pipelineCache},
                                             error);
    if (!renderer) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось запустить графику Vulkan.\n\n" + error);
        return 1;
    }

    // Плейтест из редактора: новая игра с выбранной карты и клетки.
    if (!options.startMap.empty() || options.startPos) {
        data::ProjectDef& start = game.value->project;
        if (!options.startMap.empty()) {
            if (game.value->maps.find(options.startMap) == nullptr) {
                core::showFatalError("Raccoon RPG Forge",
                                     "Карты \"" + options.startMap + "\" нет в дереве карт (data/maps/index.json).");
                return 1;
            }
            // Другая карта без --start-pos: стартовая клетка проекта может быть за её краем — середина карты.
            if (!options.startPos && options.startMap != start.startMap) {
                const data::LoadResult<data::MapDef> map = gameplay::loadMap(*game.value, options.startMap);
                if (map) {
                    start.startX = map.value->width / 2;
                    start.startY = map.value->height / 2;
                }
            }
            start.startMap = options.startMap;
        }
        if (options.startPos) {
            start.startX = options.startPos->first;
            start.startY = options.startPos->second;
        }
        RCCFRG_LOG_INFO("player", "Старт с карты \"%s\", клетка (%d, %d)", start.startMap.c_str(), start.startX,
                        start.startY);
    }
    // Время на часах новой игры (M13d): плейтест с часом предпросмотра, проверки CI.
    if (options.startTime) {
        data::DayTimeDef& time = game.value->database.system.time;
        time.startHour = options.startTime->first;
        time.startMinute = options.startTime->second;
        RCCFRG_LOG_INFO("player", "Часы новой игры: %d:%02d", time.startHour, time.startMinute);
    }
    const std::optional<core::MountInfo> projectMount = core::mountInfo(core::kProjectScheme);
    RCCFRG_LOG_INFO("player", "Игра «%s»: %s%s — %s", gameTitle.c_str(), gameFile.c_str(),
                    location.archive ? " (архив)" : "",
                    projectMount && !projectMount->source.empty() ? projectMount->source.c_str() : "ресурсы программы");

    input::Input input;
    // Действия раскладки (M16d): встроенные и плагинов; раскладку игрока ставят настройки (PlayerFlow::applySettings).
    std::vector<std::string> actionProblems;
    std::vector<gameplay::GameAction> gameActions = gameplay::gameActions(*game.value, &actionProblems);
    for (const std::string& problem : actionProblems) {
        RCCFRG_LOG_WARN("input", "%s", problem.c_str());
    }
    input.setBindings(gameplay::projectBindings(gameActions, game.value->project.controls.bindings));
    input.setLongPressSteps(gameplay::longPressSteps(game.value->project.controls));
    if (options.device) {
        input.setLastDevice(*options.device);
    }
    if (options.gamepadFamily) {
        input.setLastGamepadType(input::gamepadTypeFor(*options.gamepadFamily));
    }
    input.setWindow(window->handle()); // ввод текста и окно кандидатов IME (M16a)
    input.openPhoneVibrator(); // вибромотор телефона (M16e, Android): вибрация, когда играют экранным геймпадом

    const data::FilterMode filterMode = options.filter.value_or(game.value->project.filter);
    const bool pixelArt = filterMode == data::FilterMode::PixelArt;
    renderer->setWorldScaling(pixelArt ? render::WorldScaling::PixelArt : render::WorldScaling::Smooth);
    const render::TextureFilter filter = pixelArt ? render::TextureFilter::Nearest : render::TextureFilter::Linear;
    // Реестр ресурсов (шаг M12c): текстуры, звуки, исходники плагинов, листы, атласы и документы карт. Объявлен после
    // рендерера и данных игры и раньше всего, что держит его хэндлы: удаляется после них и до рендерера.
    core::Resources registry;
    // Описания типов и события движка (шаг M12e): по имени — для плагинов (events.on) и панели отладки.
    gameplay::registerEvents();
    data::registerTypes();
    scene::registerTypes();
    render::registerResourceTypes(registry, *renderer);
    audio::registerSoundResource(registry);
    script::registerScriptResource(registry);
    // Горячая перезагрузка (решение 6): игра из папки на компьютере — изменённые картинки и звуки подхватываются
    // примерно через секунду (на телефоне реестр её не включает).
    registry.setHotReload(!location.archive);
    gameplay::ResourceCache resources(registry, *renderer, *game.value, filter);

    const data::ProjectDef& project = game.value->project;

    // Шрифт интерфейса. Без него игра идёт, но без надписей.
    std::unique_ptr<render::TextRenderer> text;
    if (project.font.empty()) {
        RCCFRG_LOG_WARN("player", "В проекте не указан шрифт (поле \"font\"): надписи не рисуются");
    } else {
        const std::string fontPath = game.value->paths.resolve(project.font);
        std::string fontError;
        std::unique_ptr<render::Font> font;
        if (auto bytes = core::readFile(fontPath)) {
            font = render::Font::load(std::move(*bytes), fontError);
        } else {
            fontError = "не удалось прочитать файл";
        }
        if (font) {
            RCCFRG_LOG_INFO("player", "Шрифт: %s", font->familyName().c_str());
            text = std::make_unique<render::TextRenderer>(*renderer, std::move(font));
        } else {
            RCCFRG_LOG_WARN("player", "Шрифт %s: %s — надписи не рисуются", fontPath.c_str(), fontError.c_str());
        }
    }

    std::unique_ptr<GlyphStress> glyphStress;
    if (!options.glyphStress.empty()) {
        glyphStress = std::make_unique<GlyphStress>(*renderer, options.glyphStress);
    }

    // Звук. Без устройства вывода (или с --no-audio) игра идёт молча.
    std::unique_ptr<audio::AudioSystem> audio = audio::AudioSystem::create({.device = options.audio});
    audio->setResources(&registry);
    audio->setProjectRoot(game.value->paths.root()); // события звука для плагинов — с путями от корня проекта
    audio->setTuningProvider(gameplay::soundTuningProvider()); // петли и громкость из метаданных звуков (M15b)

    // Скин окон и окно сообщений. Без шрифта окна нет: сообщения пропускаются, в выборе — первый вариант.
    std::optional<ui::WindowSkin> windowSkin;
    if (!project.windowSkin.empty()) {
        auto skin = ui::loadWindowSkin(registry, game.value->paths, project.windowSkin);
        if (skin) {
            windowSkin = std::move(*skin.value);
        } else {
            RCCFRG_LOG_WARN("player", "Скин окна: %s — окна рисуются без скина", skin.error.c_str());
        }
    }

    // Состояние игры (переключатели, переменные) и всё, что общее у карт, живёт дольше карт.
    // Новую игру или загрузку начинает PlayerFlow (титул, --new-game, --load-slot).
    gameplay::GameState gameState;
    gameState.setPublishEvents(true); // золото, вещи, переключатели, переменные — события шины (очередь кадра)
    const gameplay::GameData& gameData = *game.value;

    // Плагины JavaScript из поля "plugins" проекта. Плагин с ошибкой пропускается (причина — в логе).
    script::ScriptEngine scripts(gameState, {}, &gameData.database);
    scripts.setResources(&registry);
    scripts.setFeatures(&project.features); // функции выключенных возможностей ничего не делают (M14b)
    // Выключенная возможность «Плагины» (M14b): плагины не грузятся, их файлы не читаются.
    const auto pluginList = [&project] {
        return project.features.plugins ? project.plugins : std::vector<data::ProjectPlugin>{};
    };
    if (!project.features.plugins) {
        RCCFRG_LOG_INFO("player", "Плагины выключены (\"features\" файла проекта)");
    }
    scripts.loadPlugins(gameData.paths, pluginList());

    // Выражения в данных (формулы урона): отдельный контекст QuickJS, компиляция при загрузке.
    std::string formulaError;
    std::unique_ptr<script::ExpressionEngine> compiledFormulas = compileFormulas(gameData, formulaError);
    if (!compiledFormulas) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось загрузить игру.\n\n" + formulaError);
        return 1;
    }
    ReloadableFormulas formulas(std::move(compiledFormulas));
    // Масштаб интерфейса и вырез камеры — пересчитываются каждый кадр (поворот, смена окна).
    render::UiMetrics uiMetrics;

    // Шейдеры плагинов (M13e): .spv и картинки — в фоне через реестр; фильтры живут дольше карт.
    gameplay::PluginShaders pluginShaders;
    pluginShaders.load(resources, gameData);
    std::vector<render::ScreenFilter> pluginScreenFilters; // фильтры кадра плагинов — без выделений памяти в кадре

    gameplay::MapContext mapContext{.game = gameData,
                                    .resources = resources,
                                    .input = input,
                                    .state = gameState,
                                    .text = text.get(),
                                    .messageView = nullptr,
                                    .audio = audio.get(),
                                    .plugins = &scripts,
                                    .frame = 0,
                                    .screens = nullptr,
                                    .reservedCommonEvents = {},
                                    .gameAudio = {},
                                    .alwaysDash = false,
                                    .screen = {},
                                    .weather = {},
                                    .effectsQuality = data::EffectsQuality::High,
                                    .heroLight = {},
                                    .shaders = &pluginShaders,
                                    .heroMaterial = {},
                                    .showDebug = options.showDebug,
                                    .menuButton = {},
                                    .debugText = {},
                                    .titleOutline = windowSkin ? ui::toColor(windowSkin->def.outlineColor)
                                                               : render::Color{0.0f, 0.0f, 0.0f, 0.86f},
                                    .titleOutlineWidth = windowSkin ? windowSkin->def.outlineWidth : 1.0f};
    // Звук игры (M15a) — сразу: плагины (audio.*, API 6) зовут его и с титула.
    mapContext.gameAudio.bind(audio.get(), &gameData.paths);
    mapContext.gameAudio.bindEffects(&gameData.database.system.audio, gameData.project.features.soundEffects);
    mapContext.gameAudio.bindMidi(gameData.database.system.audio.soundFont, gameData.project.features.midi); // M15d
    scripts.setAudio(&mapContext.gameAudio);
    // Ввод для плагинов (API 7, M16d): действия шага и ID действий; снимок кадра screen.screenshot — в
    // user://screenshots/ (рендер пишет его после отрисовки кадра).
    scripts.setInput(&input, gameActions);
    scripts.setScreenshot([&renderer, &gameData, shot = 0]() mutable {
        if (!core::mountInfo(core::kUserScheme)) {
            RCCFRG_LOG_WARN("player", "Снимок кадра: папки данных пользователя нет");
            return;
        }
        const std::string folder = core::realPath("user://screenshots/");
        core::createDirectories(folder);
        char name[96];
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        std::snprintf(name, sizeof(name), "%s-%04d%02d%02d-%02d%02d%02d-%d.png",
                      gameData.project.id.empty() ? "game" : gameData.project.id.c_str(), local.tm_year + 1900,
                      local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, ++shot);
        renderer->requestScreenshot(folder + name);
        RCCFRG_LOG_INFO("player", "Снимок кадра: %s%s", folder.c_str(), name);
    });

    // Звуки окон и меню: из проекта (курсор, выбор, отмена) и из system.json (покупка и т.д.).
    const auto soundPath = [&gameData](const std::string& file) {
        return file.empty() ? std::string() : gameData.paths.resolve(file);
    };
    const data::SystemDef& system = gameData.database.system;

    // Иконки предметов и портреты персонажей.
    std::optional<ui::IconSheet> icons;
    if (!system.icons.image.empty()) {
        if (core::Handle<render::Texture> image = loadUiTexture(registry, gameData.paths, system.icons.image);
            image.ready()) {
            icons = ui::IconSheet{std::move(image), system.icons.size};
        }
    }
    std::map<std::string, core::Handle<render::Texture>, std::less<>> portraits;
    const auto portrait = [&](const std::string& file) -> const render::Texture* {
        auto it = portraits.find(file);
        if (it == portraits.end()) {
            it = portraits.emplace(file, loadUiTexture(registry, gameData.paths, file)).first;
        }
        return it->second.get();
    };

    ui::UiContext uiContext{.input = input,
                            .text = text.get(),
                            .skin = windowSkin ? &*windowSkin : nullptr,
                            .audio = audio.get(),
                            .metrics = &uiMetrics,
                            .icons = icons ? &*icons : nullptr,
                            .sounds = {soundPath(project.sounds.cursor), soundPath(project.sounds.ok),
                                       soundPath(project.sounds.cancel), soundPath(system.sounds.error),
                                       soundPath(system.sounds.buy), soundPath(system.sounds.use),
                                       soundPath(system.sounds.equip)}};
    // Значки кнопок и строка подсказок (M16e): живут меньше рендерера — текстура значков его. Свой лист проекта
    // ("buttonPrompts") заменяет значки движка в занятых клетках; действия плагинов — по действиям раскладки.
    ui::ButtonPrompts prompts;
    prompts.setActionLookup([&gameActions](std::string_view name) { return gameplay::findAction(gameActions, name); });
    core::Handle<render::Texture> promptSheet;
    const auto loadPromptSheet = [&] {
        prompts.setSheet({}, 0, {});
        promptSheet = {};
        const data::ProjectDef::ButtonPromptSheet& sheet = project.buttonPrompts;
        if (sheet.image.empty()) {
            return;
        }
        const auto bytes = core::readFile(gameData.paths.resolve(sheet.image));
        const std::optional<render::Image> image = bytes ? render::decodePng(*bytes) : std::nullopt;
        promptSheet = loadUiTexture(registry, gameData.paths, sheet.image);
        if (!image || !promptSheet.ready()) {
            RCCFRG_LOG_WARN("ui", "Лист значков кнопок %s не прочитался — значки движка", sheet.image.c_str());
            return;
        }
        std::vector<std::uint8_t> filled = ui::promptSheetFilled(*image, sheet.cell);
        const auto count = std::count(filled.begin(), filled.end(), std::uint8_t{1});
        prompts.setSheet(*promptSheet.get(), sheet.cell, std::move(filled));
        RCCFRG_LOG_INFO("ui", "Значки кнопок: свой лист %s, клетка %d, своих значков %d", sheet.image.c_str(),
                        sheet.cell, static_cast<int>(count));
    };
    loadPromptSheet();
    uiContext.prompts = &prompts;
    // Экранная клавиатура (M16b): на телефоне; на компьютере — заглушка с --screen-keyboard; при воспроизведении — как
    // при записи (от неё зависит ввод имени).
    uiContext.screenKeyboard =
        replayRecord ? replayRecord->header.screenKeyboard : core::Platform::isMobile() || options.screenKeyboard > 0.0;
    // Экранный геймпад: на телефоне всегда, на компьютере — с --virtual-gamepad (решение 5 M8); выключенная возможность
    // (M14b) — нигде.
    std::unique_ptr<ui::VirtualGamepad> virtualGamepad;
    const bool padWanted =
        replayRecord ? replayRecord->header.virtualPad
                     : (options.virtualGamepad || core::Platform::isMobile()) && project.features.virtualGamepad;
    if (padWanted) {
        virtualGamepad = std::make_unique<ui::VirtualGamepad>();
        input.setVirtualPadEnabled(true);
        uiContext.virtualGamepad = virtualGamepad.get();
    }
    // Курсор мыши над окном прячется, пока играют клавиатурой или геймпадом (решение 2 M8).
    bool cursorShown = true;
    // Снимки мира (M13a): размытый фон меню и миниатюры сохранений; живут дольше сцен (экраны их отпускают).
    ui::Snapshots snapshots;
    // Ход игры: титул, сохранения, настройки — в user:// (папка — mountUserData).
    scene::SceneManager scenes;
    bool running = true;
    // Воспроизведение: сохранения и настройки — в своей папке, с настройками и слотами на начало записи (M16c): игра
    // видит те же «Продолжить» и списки слотов, а сохранения игрока не трогаются.
    std::string flowDirectory = saveDir.empty() ? std::string() : std::string("user://");
    if (replayRecord && !saveDir.empty()) {
        flowDirectory = "user://replay/";
        if (!player::InputRecording::writeReplaySaves(*replayRecord, flowDirectory)) {
            RCCFRG_LOG_WARN("replay", "Папка сохранений воспроизведения не записалась — настройки по умолчанию");
        }
    }
    player::PlayerFlow flow({.scenes = scenes,
                             .map = mapContext,
                             .state = gameState,
                             .scripts = scripts,
                             .game = gameData,
                             .audio = audio.get(),
                             .running = running,
                             .snapshots = &snapshots,
                             .captionFont = text ? &text->font() : nullptr,
                             .input = &input,
                             .actions = &gameActions},
                            flowDirectory);
    // Панель отладки (M14b): в собранной игре (из архива) — только если возможность не выключена; плейтест из папки
    // проекта — всегда. --show-debug показывает её в любом случае.
    const bool debugAllowed =
        replayRecord ? replayRecord->header.debugPanel : !location.archive || project.features.debugPanel;
    mapContext.debugAllowed = debugAllowed;
    uiContext.debugPanel = debugAllowed;
    flow.setDebugAllowed(debugAllowed);
    if (options.showDebug) {
        mapContext.showDebug = true;
    }

    std::unique_ptr<ui::MessageWindow> messageWindow;
    if (text) {
        const ui::WindowSkin* skin = windowSkin ? &*windowSkin : nullptr;
        ui::MarkupContext markup = ui::makeMarkupContext(gameData, gameState, skin, &scripts);
        markup.actionExists = [&prompts](std::string_view name) { return prompts.findAction(name).has_value(); };
        messageWindow = std::make_unique<ui::MessageWindow>(
            input, *text, skin, std::move(markup), [&gameData](std::string_view key) { return gameData.text(key); });
        messageWindow->setMetrics(&uiMetrics);
        messageWindow->setPrompts(&prompts);
        messageWindow->setHintLabels(flow.term("hint.next", "Дальше"), flow.term("hint.select", "Выбрать"),
                                     flow.term("hint.cancel", "Отмена"));
        messageWindow->setSounds(audio.get(), {soundPath(project.sounds.cursor), soundPath(project.sounds.ok),
                                               soundPath(project.sounds.cancel)});
        mapContext.messageView = messageWindow.get();
    } else {
        RCCFRG_LOG_WARN("player", "Без шрифта окна сообщений не показываются");
    }

    const ui::ScreenEnv screenEnv{.game = gameData,
                                  .state = gameState,
                                  .ui = uiContext,
                                  .image = portrait,
                                  .reservedCommonEvents = &mapContext.reservedCommonEvents,
                                  .flow = &flow,
                                  .formulas = &formulas,
                                  .messages = messageWindow.get(),
                                  .plugins = &scripts,
                                  .snapshots = &snapshots,
                                  .gameAudio = &mapContext.gameAudio};
    std::unique_ptr<ui::Screens> screens;
    if (text) {
        screens = std::make_unique<ui::Screens>(screenEnv);
        mapContext.screens = screens.get();
        flow.setScreenEnv(screenEnv);
    } else {
        RCCFRG_LOG_WARN("player", "Без шрифта меню, магазина и титула нет");
    }

    // Запись ввода (M16c): --record — в файл; плейтест (игра из папки проекта с командами редактора) — всегда, в
    // памяти (F4 при панели отладки — сохранить); собранная игра с возможностью «Запись ввода в собранной игре» —
    // записи двух последних запусков в user://recordings/ (в настройках — «Сохранить запись…»).
    const bool playtestRecording = !location.archive && options.stdinCommands && !replayRecord;
    const bool builtRecording =
        location.archive && project.features.inputRecording && !replayRecord && !saveDir.empty();
    const std::string lastLaunchRecording = "user://recordings/launch-1.rccrec";
    const std::string previousLaunchRecording = "user://recordings/launch-2.rccrec";
    const data::DayTimeDef& dayTime = gameData.database.system.time;
    player::InputRecording recording(
        scripts, {.project = project.id,
                  .newGame = {project.startMap, project.startX, project.startY,
                              static_cast<int>(project.startDirection), dayTime.startHour, dayTime.startMinute},
                  .virtualPad = virtualGamepad != nullptr,
                  .screenKeyboard = uiContext.screenKeyboard,
                  .debugPanel = debugAllowed,
                  .recordingExport = builtRecording});
    flow.setRecording(&recording);
    if (replayRecord) {
        flow.enableRecordingExport(replayRecord->header.recordingExport, {});
        recording.startReplay(std::move(*replayRecord), options.replayCheck);
        replayRecord.reset();
    } else if (!options.record.empty()) {
        recording.arm(options.record);
    } else if (builtRecording) {
        // Прошлая запись этого файла станет записью прошлого запуска при первой записи этого — после старта игры.
        flow.enableRecordingExport(true, lastLaunchRecording);
        recording.arm(lastLaunchRecording, previousLaunchRecording);
    } else if (playtestRecording) {
        recording.arm({});
    }
    if (recording.armed() || recording.replaying()) {
        recording.hashData(gameplay::dataHashFiles(gameData, gameFile)); // хеш данных — в фоне
    }

    // Первая сцена: титул, или сразу новая игра (--new-game), или загрузка слота (--load-slot), или
    // тестовый бой (--test-battle); при воспроизведении — первый старт записи.
    if (recording.replaying()) {
        flow.replayStart(recording.record().starts.front());
    } else if (options.testBattle > 0) {
        if (!screens) {
            core::showFatalError("Raccoon RPG Forge", "Тестовый бой: без шрифта экрана боя нет.");
            return 1;
        }
        if (std::string testError = flow.startTestBattle(options.testBattle, options.testParty, options.testBackground);
            !testError.empty()) {
            core::showFatalError("Raccoon RPG Forge", "Тестовый бой: " + testError);
            return 1;
        }
    } else if (options.newGame) {
        flow.startNewGame(); // карта — в фоне: не загрузилась — окно ошибки и выход (flow.fatalError())
    } else if (options.loadSlot >= 0) {
        if (!flow.loadGame(options.loadSlot)) {
            flow.showTitle();
        }
    } else {
        flow.showTitle();
    }

    // Надпись при долгой загрузке — из таблицы строк игры ("term.loading"), иначе по-русски.
    const std::string loadingLabel =
        gameData.strings.has("term.loading") ? gameData.text("str:term.loading") : "Загрузка…";

    core::FixedStepClock clock;
    auto lastTime = core::monotonicTime();
    auto fpsTime = lastTime;
    int fpsFrames = 0;
    long renderedFrames = 0;
    long logicSteps = 0; // номер следующего логического шага (для --press и --steps)
    std::optional<input::Device> gameStepDevice; // последнее устройство прошлого шага игры (событие deviceChanged)
    const auto startTime = lastTime;
    bool lastFrame = false; // следующий отрисованный кадр — последний (--frames / --seconds)
    int seriesIndex = 0; // номер следующего снимка серии (--screenshot-series)
    bool inBackground = false;
    bool simulatedBackground = false;
    double reportedUiScale = 0.0;

    // Звук при уходе в фон: наблюдатель событий вызывается в момент постановки события в очередь.
    // На Android главный поток блокируется сразу после этого, и в цикле событий пауза пришла бы
    // только после возврата — вместе с продолжением, а в фоне звук продолжал бы играть.
    LifecycleWatch lifecycle{audio.get(), &flow};
    SDL_AddEventWatch(onAppLifecycle, &lifecycle);

    // Профайлер (решение 1 плана M6e) считает всегда: его строки и график — в панели отладки (F3).
    core::Profiler& profiler = core::profiler();
    profiler.setEnabled(true);

    // Горячая перезагрузка плейтеста (решение 4 плана M6e): команда приходит через ввод процесса и
    // выполняется, когда на карте ничего не идёт (нет события, боя, меню, затемнения).
    std::unique_ptr<player::CommandInput> commands;
    if (options.stdinCommands) {
        commands = std::make_unique<player::CommandInput>();
    }
    std::optional<std::vector<std::string>> pendingReload; // изменённые файлы (могут прийти несколькими командами)
    bool reloadWaitLogged = false;
    std::optional<std::string> pendingRecord; // команда редактора "record": файл записи ввода (M16c)
    bool saveRecording = false; // F4: сохранить запись ввода
    const auto reloadGame = [&](const std::vector<std::string>& files, const gameplay::MapScene& map) {
        const gameplay::GameSnapshot at = map.snapshot();
        // Новые данные проверяются целиком до замены: с ошибкой игра идёт со старыми.
        data::LoadResult<gameplay::GameData> fresh = gameplay::loadGameData(gameFile);
        std::string reloadError = fresh ? std::string() : fresh.error;
        std::unique_ptr<script::ExpressionEngine> freshFormulas;
        if (fresh) {
            freshFormulas = compileFormulas(*fresh.value, reloadError);
        }
        if (!reloadError.empty()) {
            RCCFRG_LOG_ERROR("player", "Перезагрузка не удалась — игра идёт со старыми данными: %s",
                             reloadError.c_str());
            return;
        }
        const std::string font = project.font;
        // Старые сцены держат указатели на старые данные — их нет до замены.
        scenes.replaceNow(nullptr);
        mapContext.reservedCommonEvents.clear();
        *game.value = std::move(*fresh.value); // тот же объект: ссылки на данные игры остаются верными
        formulas.reset(std::move(freshFormulas));

        // Картинки, звуки и исходники плагинов, изменённые на диске, перечитываются (реестр ресурсов): текстуры — на
        // месте прежних; листы, атласы и документы карт собираются заново.
        const int images = resources.refresh();
        pluginShaders.load(resources, gameData); // шейдеры плагинов: список мог измениться, фильтры остаются по ID
        portraits.clear();
        if (icons && !system.icons.image.empty()) {
            if (core::Handle<render::Texture> image = loadUiTexture(registry, gameData.paths, system.icons.image);
                image.ready()) {
                *icons = ui::IconSheet{std::move(image), system.icons.size};
            }
        }
        if (windowSkin && !project.windowSkin.empty()) {
            if (auto skin = ui::loadWindowSkin(registry, gameData.paths, project.windowSkin)) {
                *windowSkin = std::move(*skin.value);
                mapContext.titleOutline = ui::toColor(windowSkin->def.outlineColor);
                mapContext.titleOutlineWidth = windowSkin->def.outlineWidth;
            } else {
                RCCFRG_LOG_WARN("player", "Перезагрузка: скин окна: %s — остаётся прежний", skin.error.c_str());
            }
        }
        if (project.font != font) {
            RCCFRG_LOG_WARN("player", "Перезагрузка: шрифт сменится после перезапуска игры");
        }
        audio->forgetFiles();
        uiContext.sounds = {soundPath(project.sounds.cursor), soundPath(project.sounds.ok),
                            soundPath(project.sounds.cancel), soundPath(system.sounds.error),
                            soundPath(system.sounds.buy),     soundPath(system.sounds.use),
                            soundPath(system.sounds.equip)};
        if (messageWindow) {
            messageWindow->setSounds(audio.get(), {soundPath(project.sounds.cursor), soundPath(project.sounds.ok),
                                                   soundPath(project.sounds.cancel)});
            messageWindow->setHintLabels(flow.term("hint.next", "Дальше"), flow.term("hint.select", "Выбрать"),
                                         flow.term("hint.cancel", "Отмена"));
        }
        loadPromptSheet();

        // Плагины — новым контекстом, их хранилище остаётся. Партия — по новой базе данных. Действия раскладки и
        // раскладка (M16d) — по новым данным: манифесты и "controls" могли измениться.
        scripts.restart(gameData.paths, pluginList());
        gameActions = gameplay::gameActions(gameData);
        scripts.setInput(&input, gameActions);
        input.setBindings(gameplay::gameBindings(gameData, gameActions, flow.settings().controls));
        input.setLongPressSteps(gameplay::longPressSteps(project.controls));
        const int removed = gameplay::Party(gameState, gameData.database).reconcile();

        if (!flow.reenterMap(at.mapId, at.x, at.y, at.direction)) {
            flow.showTitle();
            return;
        }
        const auto* entered = dynamic_cast<const gameplay::MapScene*>(scenes.bottom());
        const scene::GridPosition* hero =
            entered != nullptr ? entered->world().registry().try_get<scene::GridPosition>(entered->player()) : nullptr;
        RCCFRG_LOG_INFO("player", "Перезагрузка: %s, карта %s заново, герой (%d, %d); файлов ресурсов перечитано %d%s",
                        files.empty() ? "данные проекта" : countFiles(files.size()).c_str(),
                        entered != nullptr ? entered->world().map().id.c_str() : "?", hero != nullptr ? hero->x : -1,
                        hero != nullptr ? hero->y : -1, images,
                        removed > 0 ? (", из партии убрано: " + std::to_string(removed)).c_str() : "");
    };

    // Окно из записи (воспроизведение, M16c): размер, масштаб интерфейса, безопасная область и экранная клавиатура,
    // которые видит логика, — как при записи; окно — того же размера в пикселях.
    const auto applyRecordWindow = [&](const gameplay::RecordWindow& recorded) {
        input.setWindowMetrics(recorded.width, recorded.height, window->pixelDensity());
        uiMetrics.scale = recorded.uiScale;
        uiMetrics.screenKeyboardTop =
            recorded.keyboardTop >= 0 ? std::optional<int>(recorded.keyboardTop) : std::nullopt;
        if (recorded.safeArea) {
            const std::array<int, 4>& safe = *recorded.safeArea;
            uiMetrics.deviceSafeArea = render::PixelRect{safe[0], safe[1], safe[2], safe[3]};
        } else {
            uiMetrics.deviceSafeArea.reset();
        }
        if (std::make_pair(recorded.width, recorded.height) != replayWindowSize) {
            replayWindowSize = {recorded.width, recorded.height};
            resizeForReplay(recorded.width, recorded.height);
        }
    };
    // Размер окна, который видят плагины (событие windowResized — на шаге игры, M16c).
    std::optional<std::pair<int, int>> stepWindowSize;
    bool replayEnded = false; // --replay-check: запись кончилась — последний кадр

    core::ResourceStats resourceStats = registry.stats();
    std::optional<std::uint64_t> sentResourceList;
    while (running) {
        profiler.frameBoundary();
        // Временная память прошлого кадра (M12d) — после границы: профайлер уже посчитал её.
        core::frameArena().reset();
        RCCFRG_PROFILE_FRAME();
        if (std::optional<core::ProfileSummary> summary = profiler.takeSummary()) {
            // Реестр ресурсов — раз в секунду, вместе со сводкой: строка F3 и "##profile" (список — когда изменился).
            resourceStats = registry.stats();
            if (options.profile) {
                summary->resources = resourceStats;
                if (sentResourceList != registry.listChanges()) {
                    sentResourceList = registry.listChanges();
                    summary->resourceList = registry.list();
                }
                core::logText(core::LogLevel::Info, "player", "##profile " + core::profileSummaryJson(*summary));
            }
        }
        SDL_Event event;
        std::optional<core::ProfileZone> inputZone(std::in_place, core::ProfilePhase::Input);
        while (SDL_PollEvent(&event)) {
            input.handleEvent(event);
            switch (event.type) {
            case SDL_EVENT_MOUSE_MOTION:
                if (!cursorShown && event.motion.which != SDL_TOUCH_MOUSEID) {
                    cursorShown = SDL_ShowCursor();
                }
                break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (cursorShown && !core::Platform::isMobile()) {
                    cursorShown = !SDL_HideCursor();
                }
                // F4 при панели отладки — сохранить запись ввода (M16c: в плейтесте она идёт всегда).
                if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_F4 && !event.key.repeat &&
                    mapContext.showDebug) {
                    saveRecording = true;
                }
                break;
            case SDL_EVENT_QUIT:
            case SDL_EVENT_TERMINATING:
                running = false;
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                // Событие плагинов WindowResized — на шаге игры, где окно уже другое (M16c), а не здесь.
                renderer->onWindowResized();
                break;
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
                if (!inBackground) {
                    inBackground = true;
                    renderer->onSurfaceLost();
                }
                break;
            case SDL_EVENT_DID_ENTER_FOREGROUND:
                if (inBackground) {
                    inBackground = false;
                    renderer->onSurfaceRestored();
                    clock.resetAccumulator();
                    lastTime = core::monotonicTime();
                }
                break;
            default:
                break;
            }
        }
        inputZone.reset();
        if (!running) {
            break;
        }
        if (saveRecording) {
            saveRecording = false;
            if (recording.recording()) {
                char name[64];
                const std::time_t now = std::time(nullptr);
                std::tm local{};
#if defined(_WIN32)
                localtime_s(&local, &now);
#else
                localtime_r(&now, &local);
#endif
                std::strftime(name, sizeof(name), "playtest-%Y%m%d-%H%M%S.rccrec", &local);
                (void)recording.saveCopy(std::string("user://recordings/") + name);
            } else {
                RCCFRG_LOG_INFO("record", "F4: записи ввода нет — она начинается со старта игры");
            }
        }
        {
            // Результаты фонового чтения и разбора (шаг M12b): колбэки — в начале кадра, в главном потоке.
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Logic, "Колбэки чтения");
            (void)core::pumpCompletions();
        }
        {
            // Между кадрами: изменённые на диске файлы — перечитать, неиспользуемые ресурсы сверх бюджета — выгрузить
            // (шаг M12c). Прежние объекты уже никто не рисует.
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Logic, "Ресурсы");
            registry.update();
        }

        if (commands) {
            for (const std::string& line : commands->take()) {
                if (const std::optional<player::PlayerCommand> command = player::parsePlayerCommand(line)) {
                    if (command->kind == player::PlayerCommand::Kind::Record) {
                        pendingRecord = command->files.front();
                        continue;
                    }
                    std::vector<std::string>& files = pendingReload ? *pendingReload : pendingReload.emplace();
                    for (const std::string& file : command->files) {
                        if (std::find(files.begin(), files.end(), file) == files.end()) {
                            files.push_back(file);
                        }
                    }
                }
            }
        }
        if (pendingReload) {
            if (const gameplay::MapScene* map = flow.idleMap()) {
                const std::vector<std::string> files = std::move(*pendingReload);
                pendingReload.reset();
                reloadWaitLogged = false;
                // Горячая перезагрузка заканчивает запись ввода (решение 7 плана M16): дальше данные другие. Плейтест
                // пишет дальше — с этого места.
                recording.finish("горячая перезагрузка — дальше данные другие");
                reloadGame(files, *map);
                if (playtestRecording) {
                    recording.arm({});
                    recording.hashData(gameplay::dataHashFiles(gameData, gameFile));
                    (void)flow.restartFromHere();
                }
            } else if (!reloadWaitLogged) {
                reloadWaitLogged = true;
                RCCFRG_LOG_INFO("player", "Перезагрузка — когда на карте закончатся событие, бой или меню");
            }
        }
        // «Игра → Записать ввод» при идущем плейтесте (M16c): запись — с этого места, когда на карте ничего не идёт.
        if (pendingRecord && !pendingReload && flow.idleMap() != nullptr) {
            recording.arm(*pendingRecord);
            recording.hashData(gameplay::dataHashFiles(gameData, gameFile));
            pendingRecord.reset();
            if (!flow.restartFromHere()) {
                RCCFRG_LOG_WARN("record", "Запись ввода начнётся со следующего старта игры: здесь нельзя сохраниться");
            }
        }

        // Через 60 шагов логики (секунда игры), а не секунду по часам: первый снимок для автосохранения — на шаге 30,
        // и под нагрузкой (санитайзеры, медленный CI) уход в фон не обгоняет его.
        if (options.simulateBackground && !simulatedBackground && logicSteps >= 60) {
            // Как на Android: событие ухода в фон ставится в очередь, и главный поток сразу
            // блокируется до возврата — до цикла событий оба события доходят только после него.
            // Звук должен замолчать ещё до блокировки (его ставит на паузу наблюдатель событий).
            simulatedBackground = true;
            SDL_Event fake{};
            fake.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
            SDL_PushEvent(&fake);
            RCCFRG_LOG_INFO("player", "Имитация фона: главный поток заблокирован, звук %s",
                            audio->paused() ? "на паузе" : "ИГРАЕТ");
            SDL_Delay(500);
            fake.type = SDL_EVENT_DID_ENTER_FOREGROUND;
            SDL_PushEvent(&fake);
        }

        const core::PixelSize size = window->pixelSize();
        input.setWindowMetrics(size.width, size.height, window->pixelDensity());
        // Масштаб интерфейса: из --ui-scale, на телефоне — чтобы пункты были не меньше 7 мм.
        const std::optional<render::PixelRect> previousSafe = uiMetrics.deviceSafeArea;
        if (const std::optional<core::PixelBounds> safe = window->safeArea()) {
            uiMetrics.deviceSafeArea = render::PixelRect{safe->x, safe->y, safe->width, safe->height};
        } else {
            uiMetrics.deviceSafeArea.reset();
        }
        if (uiMetrics.deviceSafeArea != previousSafe && uiMetrics.deviceSafeArea) {
            const render::PixelRect& safe = *uiMetrics.deviceSafeArea;
            RCCFRG_LOG_INFO("player", "Системная безопасная область: %d,%d %d×%d (окно %d×%d)", safe.x, safe.y,
                            safe.width, safe.height, size.width, size.height);
        }
        // Экранная клавиатура телефона (M16b): высота — от Java-обвязки Android, с --screen-keyboard — заглушка.
        int keyboardHeight = player::screenKeyboardHeight();
        if (options.screenKeyboard > 0.0 && input.text().active() && input.text().options().screenKeyboard) {
            keyboardHeight =
                static_cast<int>(std::lround(static_cast<double>(size.height) * options.screenKeyboard / 100.0));
        }
        keyboardHeight = std::clamp(keyboardHeight, 0, size.height);
        const std::optional<int> keyboardTop =
            keyboardHeight > 0 ? std::optional<int>(size.height - keyboardHeight) : std::nullopt;
        if (keyboardTop != uiMetrics.screenKeyboardTop) {
            if (keyboardTop) {
                RCCFRG_LOG_INFO("player", "Экранная клавиатура закрывает %d пикселей снизу (окно %d×%d)",
                                keyboardHeight, size.width, size.height);
            } else {
                RCCFRG_LOG_INFO("player", "Экранная клавиатура спрятана");
            }
            uiMetrics.screenKeyboardTop = keyboardTop;
        }
        double automaticScale = 1.0;
        if (options.uiScale > 0.0) {
            automaticScale = options.uiScale;
        } else if (core::Platform::isMobile()) {
            automaticScale =
                render::defaultUiScale(render::computeViewport(size.width, size.height).scale, window->estimatedDpi());
        }
        // Настройка игрока важнее; флаг --ui-scale — важнее всего (проверки).
        uiMetrics.scale = options.uiScale > 0.0 ? options.uiScale : flow.uiScale(automaticScale);
        if (uiMetrics.scale != reportedUiScale) {
            reportedUiScale = uiMetrics.scale;
            RCCFRG_LOG_INFO("player", "Масштаб интерфейса ×%.2f (плотность ≈%.0f dpi)", uiMetrics.scale,
                            window->estimatedDpi());
        }
        // Окно этого кадра для записи ввода (M16c); воспроизведение ставит окно из записи — и на каждом шаге.
        gameplay::RecordWindow frameWindow{size.width, size.height, uiMetrics.scale,
                                           uiMetrics.screenKeyboardTop.value_or(-1), std::nullopt};
        if (uiMetrics.deviceSafeArea) {
            const render::PixelRect& safe = *uiMetrics.deviceSafeArea;
            frameWindow.safeArea = std::array<int, 4>{safe.x, safe.y, safe.width, safe.height};
        }
        if (const std::optional<gameplay::RecordWindow> recorded = recording.replayWindow()) {
            applyRecordWindow(*recorded);
            frameWindow = *recorded;
        }

        if (virtualGamepad) {
            // Раскладка экранного геймпада: миллиметры экрана, вырез камеры, настройки игрока; «≡» —
            // когда «меню» что-то делает (открывает меню на карте, закрывает его).
            const render::Viewport view = render::computeViewport(size.width, size.height);
            const render::UiArea area = render::computeUiArea(view, uiMetrics);
            const double dpi = window->estimatedDpi();
            const double pixelsPerMm = options.virtualGamepad || dpi <= 0.0
                                           ? static_cast<double>(size.height) / ui::kDesktopPadScreenMm
                                           : dpi / 25.4;
            constexpr float kMenuMargin = 12.0f; // лп интерфейса — как у прежней кнопки «≡»
            virtualGamepad->setScreen({.bounds = view.output,
                                       .deviceSafeArea = uiMetrics.deviceSafeArea,
                                       .pixelsPerMm = pixelsPerMm,
                                       .menuX = static_cast<float>(view.output.x) + area.x + area.px(kMenuMargin),
                                       .menuY = static_cast<float>(view.output.y) + area.y + area.px(kMenuMargin)});
            input::PadLayout layout = virtualGamepad->layout(flow.settings().virtualGamepad);
            input::PadCircle& menu = layout[static_cast<std::size_t>(input::PadElement::Menu)];
            const scene::Scene* top = scenes.top();
            if (top == nullptr || !top->acceptsMenu()) {
                menu.radius = 0.0f;
            }
            input.setVirtualPadLayout(layout);
            // Карта: панель отладки — правее «≡» (проход UI — от угла области вывода).
            if (input.virtualPadVisible() && menu.radius > 0.0f) {
                mapContext.menuButton = render::RectF{menu.x - menu.radius - static_cast<float>(view.output.x),
                                                      menu.y - menu.radius - static_cast<float>(view.output.y),
                                                      menu.radius * 2.0f, menu.radius * 2.0f};
            } else {
                mapContext.menuButton.reset();
            }
        }

        const auto now = core::monotonicTime();
        core::FrameTick tick;
        if (options.fixedStep) {
            tick.steps = 1; // --fixed-step: кадр — шаг, без интерполяции
        } else if (options.frameRate > 0) {
            // --frame-rate: кадр — 1/N секунды игры, сколько бы он ни шёл (проверка записи на 30 и 144 Гц).
            tick = clock.advance(std::chrono::nanoseconds(1'000'000'000LL / options.frameRate));
        } else {
            tick = clock.advance(now - lastTime);
        }
        lastTime = now;

        if (inBackground) {
            SDL_Delay(50);
            continue;
        }

        std::optional<core::ProfileZone> logicZone(std::in_place, core::ProfilePhase::Logic);
        for (int step = 0; step < tick.steps && running; ++step) {
            if (options.steps > 0 && logicSteps >= options.steps) {
                break; // дальше не считаем: снимок — ровно после заданного шага
            }
            for (const ScriptedInput& press : options.presses) {
                const bool down = press.step == logicSteps;
                const bool up = press.step + press.hold == logicSteps;
                if (!down && !up) {
                    continue;
                }
                switch (press.kind) {
                case ScriptedInput::Kind::Tap:
                    if (down) {
                        input.injectTouch(press.x, press.y);
                    }
                    break;
                case ScriptedInput::Kind::Key:
                    if (down) {
                        input.injectKey(static_cast<SDL_Scancode>(press.code), true);
                    }
                    if (up) {
                        input.injectKey(static_cast<SDL_Scancode>(press.code), false);
                    }
                    break;
                case ScriptedInput::Kind::Button:
                    if (down) {
                        input.injectButton(static_cast<input::PadButton>(press.code), true);
                    }
                    if (up) {
                        input.injectButton(static_cast<input::PadButton>(press.code), false);
                    }
                    break;
                case ScriptedInput::Kind::PluginAction:
                    if (const auto action = gameplay::findAction(gameActions, press.name); action && down) {
                        input.injectPress(*action, options.device);
                    } else if (down) {
                        RCCFRG_LOG_WARN("player", "--press: действия «%s» нет", press.name.c_str());
                    }
                    break;
                case ScriptedInput::Kind::Action:
                    if (down) {
                        input.injectPress(press.action, options.device);
                    }
                    break;
                }
            }
            for (const ScriptedText& typed : options.texts) {
                if (typed.step != logicSteps) {
                    continue;
                }
                if (input.context() != input::Context::Text) {
                    RCCFRG_LOG_WARN("player", "--text на шаге %ld: поля ввода нет — текст пропущен", typed.step);
                    continue;
                }
                for (const ScriptedText::Item& item : typed.items) {
                    if (item.composition) {
                        input.injectComposition({item.edit.text, item.edit.text.size()});
                    } else {
                        input.injectText(item.edit);
                    }
                }
            }
            input.beginStep();
            // Воспроизведение: ввод шага — из записи, поверх устройств (M16c).
            recording.beforeStep(static_cast<std::uint64_t>(logicSteps), input);
            gameplay::RecordWindow stepWindow = frameWindow;
            if (const std::optional<gameplay::RecordWindow> recorded = recording.replayWindow()) {
                applyRecordWindow(*recorded);
                stepWindow = *recorded;
            }
            if (!stepWindowSize) {
                stepWindowSize = std::make_pair(stepWindow.width, stepWindow.height);
            } else if (*stepWindowSize != std::make_pair(stepWindow.width, stepWindow.height)) {
                stepWindowSize = std::make_pair(stepWindow.width, stepWindow.height);
                core::events().enqueue(gameplay::WindowResized{stepWindow.width, stepWindow.height});
            }
            // Ввод шага для записи — до обновления: правки поля сцена забирает.
            const input::StepInput stepInput = recording.armed() ? input.stepInput() : input::StepInput{};
            // «Подсказки кнопок» (M16e): видна ли строка внизу экранов — от настройки (она записывается), вид значков —
            // от устройства (только картинка).
            prompts.setHints(flow.settings().buttonHints);
            scenes.update();
            if (scenes.waiting()) {
                // Шаг ушёл на ожидание сцены из фона или снимка мира — не шаг игры (M16c): --press, --steps, запись,
                // часы плагинов и звук не сдвигаются; события шины ждут шага игры.
                continue;
            }
            // Шаг игры: джинглы считают шаги, часы плагинов идут (M16c).
            mapContext.gameAudio.step();
            scripts.tick();
            // Сменилось последнее устройство (M16d) — событие плагинов на этом шаге игры (при воспроизведении —
            // устройство из записи, то есть на том же шаге).
            if (gameStepDevice && *gameStepDevice != input.lastDevice()) {
                core::events().enqueue(gameplay::DeviceChanged{std::string(gameplay::deviceName(input.lastDevice()))});
            }
            gameStepDevice = input.lastDevice();
            {
                // Фаза «Шина»: события, поставленные в очередь за шаг (состояние игры, сохранения, плагины) — в конце
                // каждого шага игры, а не кадра (M16c): плагин видит одно и то же на 30 и на 144 Гц.
                RCCFRG_PROFILE_ZONE(core::ProfilePhase::Logic, "Шина");
                core::events().dispatchQueued();
            }
            if (recording.armed() || recording.replaying()) {
                std::optional<gameplay::StateHash> hash;
                if (recording.hashDue()) {
                    const auto* map = dynamic_cast<const gameplay::MapScene*>(scenes.bottom());
                    hash = gameplay::hashState(gameState, map, scripts.randomState());
                }
                recording.afterStep(stepInput, stepWindow, hash ? &*hash : nullptr);
                if (recording.replayDone() && options.replayCheck && !replayEnded) {
                    replayEnded = true; // --replay-check: последний кадр — и выход
                }
            }
            ++logicSteps;
            // Раз в секунду — снимок для автосохранения при уходе в фон (первый — через 0,5 с).
            if (logicSteps % 60 == 30) {
                flow.prepareBackgroundSave();
            }
            if (replayEnded) {
                break;
            }
        }
        logicZone.reset();

        const bool series = options.screenshotSeries > 0 && options.steps > 0 && !options.screenshot.empty();
        if (!lastFrame &&
            (replayEnded || (options.frames > 0 && renderedFrames >= options.frames - 1) ||
             (options.steps > 0 && logicSteps >= options.steps) ||
             (options.seconds > 0.0 && std::chrono::duration<double>(now - startTime).count() >= options.seconds))) {
            lastFrame = true;
            if (!options.screenshot.empty()) {
                renderer->requestScreenshot(series ? seriesPath(options.screenshot, seriesIndex++)
                                                   : options.screenshot);
            }
        } else if (series && !lastFrame && logicSteps > options.steps - options.screenshotSeries) {
            renderer->requestScreenshot(seriesPath(options.screenshot, seriesIndex++)); // --screenshot-series
        }
        bool frameBegun = false;
        {
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Wait, "Ожидание кадра");
            frameBegun = renderer->beginFrame({0.0f, 0.0f, 0.0f, 1.0f});
        }
        if (frameBegun) {
            {
                RCCFRG_PROFILE_ZONE(core::ProfilePhase::Draw, "Кадр");
                // Качество эффектов — из настроек (меняются в меню); снимки — до сцен: фон меню берёт мир кадра.
                snapshots.setQuality(mapContext.effectsQuality);
                snapshots.prepare(*renderer);
                // Шейдеры плагинов (M13e): блок кадра — время и час (карта добавит окружение и солнце), фильтры кадра
                // — поверх мира и окон в любой сцене игры.
                renderer->setShaderFrame(gameplay::shaderFrame(
                    static_cast<double>(gameState.playFrames()) + tick.alpha,
                    gameplay::clockHour(gameState.clock(), gameData.database.system.time), nullptr));
                pluginScreenFilters.clear();
                pluginShaders.appendFilters(data::PluginShaderTarget::Screen, pluginScreenFilters);
                renderer->setScreenFilters(pluginScreenFilters);
                scenes.draw(*renderer, tick.alpha);
                if (text && scenes.loadingSteps() > 0) {
                    drawLoading(*renderer, *text, uiMetrics, loadingLabel, scenes.loadingSteps());
                }
                if (virtualGamepad) {
                    virtualGamepad->draw(*renderer, input, flow.settings().virtualGamepad.transparency);
                }
                if (text && options.screenKeyboard > 0.0 && uiMetrics.screenKeyboardTop) {
                    drawScreenKeyboard(*renderer, *text, uiMetrics, *uiMetrics.screenKeyboardTop);
                }
                if (glyphStress) {
                    glyphStress->draw();
                }
            }
            {
                RCCFRG_PROFILE_ZONE(core::ProfilePhase::Submit, "Отправка");
                renderer->endFrame();
            }
            const render::FrameStats stats = renderer->frameStats();
            const auto* shownMap = dynamic_cast<const gameplay::MapScene*>(scenes.bottom());
            profiler.setCounters({.drawCalls = stats.drawCalls,
                                  .vertices = stats.vertices,
                                  .textures = stats.textures,
                                  .textureBytes = stats.textureBytes,
                                  .bufferBytes = stats.bufferBytes,
                                  .gpuMs = stats.gpuMs,
                                  .lightingGpuMs = stats.sectionGpuMs,
                                  .entities = shownMap != nullptr ? shownMap->entityCount() : 0u});
            ++renderedFrames;
            ++fpsFrames;
            if (renderedFrames == 1) {
                core::logTiming("startup",
                                std::chrono::duration<double, std::milli>(core::monotonicTime() - launchTime).count());
            }
            if (lastFrame) {
                running = false;
            }
        } else {
            SDL_Delay(16); // окно свёрнуто — не крутим цикл впустую
        }

        audio->update();

        // Текущая карта — нижняя сцена (над ней может быть меню): после переноса это уже другая карта.
        const auto* currentMap = dynamic_cast<const gameplay::MapScene*>(scenes.bottom());
        if (currentMap != nullptr && now - fpsTime >= std::chrono::seconds{1}) {
            const render::Viewport& vp = renderer->viewport();
            char debug[512];
            const bool pixelArtWorld = renderer->worldScaling() == render::WorldScaling::PixelArt;
            std::snprintf(debug, sizeof(debug),
                          "%s\nЭкран %d×%d · масштаб ×%.2f · видно %.0f×%.0f лп\nМир: %s, сетка ×%.2f\n%d FPS · ввод: "
                          "%s\n%s",
                          currentMap->statusText().c_str(), vp.output.width, vp.output.height, vp.scale,
                          vp.visibleWidth, vp.visibleHeight, pixelArtWorld ? "пиксель-арт" : "гладкий",
                          renderer->worldSnapScale(), fpsFrames, deviceName(input.lastDevice()),
                          renderer->deviceName().c_str());
            // Состояние игры: переменные и включённые переключатели.
            std::string state = "Переменные:";
            // Имя из names.json, если есть, иначе номер.
            const auto label = [](const std::map<int, std::string>& names, int id) {
                const auto it = names.find(id);
                return it != names.end() ? it->second : std::to_string(id);
            };
            for (const auto& [id, value] : gameState.variables()) {
                state += " " + label(gameData.database.names.variables, id) + "=" + std::to_string(value);
            }
            state += " · переключатели:";
            for (const auto& [id, on] : gameState.switches()) {
                state += " " + label(gameData.database.names.switches, id);
            }
            // Партия, золото и инвентарь.
            const gameplay::Party party(gameState, gameData.database);
            if (gameState.party().empty()) {
                state += "\nПартия пуста";
            }
            for (const int id : gameState.party()) {
                const data::ActorDef* def = gameData.database.actor(id);
                const gameplay::ActorState* actor = gameState.actor(id);
                if (def == nullptr || actor == nullptr) {
                    continue;
                }
                char member[256];
                const std::string name = gameplay::actorDisplayName(
                    gameState, gameData.database, id, [&gameData](std::string_view key) { return gameData.text(key); });
                std::snprintf(member, sizeof(member), "\n%s · ур. %d (опыт %d) · HP %d/%d · MP %d/%d", name.c_str(),
                              actor->level, actor->exp, actor->hp, party.maxHp(*actor), actor->mp, party.maxMp(*actor));
                state += member;
                for (const auto& [slot, worn] : actor->equipment) {
                    if (const data::EquipmentDef* equipment = gameData.database.equipmentDef(worn.kind, worn.id)) {
                        state += " · " + gameData.text(equipment->name);
                    }
                }
            }
            state += "\nЗолото: " + std::to_string(gameState.gold()) + " · предметы:";
            for (const auto& [id, count] : gameState.items()) {
                const data::ItemDef* item = gameData.database.item(id);
                state += " " + (item != nullptr ? gameData.text(item->name) : "#" + std::to_string(id)) + "×" +
                         std::to_string(count);
            }
            for (const data::ItemKind kind : data::kEquipmentKinds) {
                for (const auto& [id, count] : gameState.items(kind)) {
                    const data::EquipmentDef* equipment = gameData.database.equipmentDef(kind, id);
                    state += " " + (equipment != nullptr ? gameData.text(equipment->name) : "#" + std::to_string(id)) +
                             "×" + std::to_string(count);
                }
            }
            if (!scripts.plugins().empty()) {
                state += "\nПлагины:";
                for (const script::PluginInfo& plugin : scripts.plugins()) {
                    state += " " + plugin.id + (plugin.loaded ? "" : " (ошибка)");
                }
                state += " · команд: " + std::to_string(scripts.commandIds().size());
            }
            // Перед героем (шаг M12e): компоненты сущности на клетке, куда он смотрит, — по описаниям; последние
            // события шины.
            const scene::World& entities = currentMap->world().registry();
            const scene::Entity hero = currentMap->player();
            if (const auto* grid = entities.try_get<scene::GridPosition>(hero)) {
                // На зацикленной карте (M13c) клетка перед героем у края — с другой стороны карты.
                const physics::Cell front =
                    currentMap->world().collision().grid().next({grid->x, grid->y}, grid->direction);
                const scene::Entity ahead = scene::entityAt(entities, front.x, front.y, hero);
                if (entities.valid(ahead)) {
                    state += "\nПеред героем:";
                    for (const scene::ComponentView& view : scene::inspectEntity(entities, ahead)) {
                        state += "\n  " + scene::describeComponent(view);
                    }
                }
            }
            const core::EventBus& bus = core::events();
            state += "\nШина: событий " + std::to_string(bus.publishedCount()) + " · подписок " +
                     std::to_string(bus.subscriptionCount()) + " · в очереди " + std::to_string(bus.queued());
            for (const std::string& line : bus.recentEvents()) {
                state += "\n  " + line;
            }
            std::string profileText = profileLines(profiler.lastSummary());
            if (const std::string memory = memoryLines(profiler.lastSummary()); !memory.empty()) {
                profileText += (profileText.empty() ? "" : "\n") + memory;
            }
            profileText += (profileText.empty() ? "" : "\n") + resourceLine(resourceStats);
            profileText += "\n" + renderLine(renderer->frameStats(), currentMap->particleCount(), text.get());
            profileText += "\n" + timeLine(gameState.clock(), currentMap->lighting(), renderer->frameStats());
            profileText += "\n" + audioLine(audio->stats());
            if (const std::string logFile = core::logFilePath(); !logFile.empty()) {
                state += "\nЛог: " + core::utf8Path(core::fsPath(logFile).filename());
            }
            // Запись ввода (M16c): сколько записано и как сохранить; воспроизведение — где оно.
            std::string recordLine;
            const auto minutes = [](std::uint64_t steps) {
                char time[32];
                std::snprintf(time, sizeof(time), "%llu:%02llu", static_cast<unsigned long long>(steps / 3600),
                              static_cast<unsigned long long>(steps / 60 % 60));
                return std::string(time);
            };
            if (recording.recording()) {
                recordLine = "\nЗапись ввода: " + minutes(recording.steps()) + " · F4 — сохранить";
            } else if (recording.armed()) {
                recordLine = "\nЗапись ввода начнётся со старта игры";
            } else if (recording.replaying()) {
                recordLine = "\nВоспроизведение записи (" + minutes(recording.record().header.steps) +
                             ") · расхождений: " + std::to_string(recording.divergences());
            }
            mapContext.debugText =
                std::string(debug) + recordLine + "\n" + (profileText.empty() ? "" : profileText + "\n") + state;

            char title[512];
            std::snprintf(title, sizeof(title),
                          "%s · %s · Raccoon RPG Forge %s · %dx%d · ×%.2f · %.0fx%.0f лп · %d FPS · %s",
                          gameTitle.c_str(), currentMap->statusText().c_str(), core::versionString(), vp.output.width,
                          vp.output.height, vp.scale, vp.visibleWidth, vp.visibleHeight, fpsFrames,
                          deviceName(input.lastDevice()));
            window->setTitle(title);
            if (core::Platform::isMobile()) {
                RCCFRG_LOG_INFO("player", "%s", title);
            }
            fpsFrames = 0;
            fpsTime = now;
        }
    }

    SDL_RemoveEventWatch(onAppLifecycle, &lifecycle);
    // Запись ввода — в файл до остановки фоновых задач (хеш данных и прежняя запись файла — задачи планировщика).
    recording.finish("выход");
    int exitCode = flow.fatalError() ? 1 : 0;
    if (options.replayCheck && !options.replay.empty()) {
        if (!recording.replayDone()) {
            RCCFRG_LOG_ERROR("replay", "Воспроизведение не дошло до конца записи");
            exitCode = 1;
        } else if (recording.divergences() > 0) {
            exitCode = 1;
        }
    }
    // Цели снимков — до рендера; ждущая миниатюры автозапись уходит без неё (до остановки фоновых задач).
    snapshots.shutdown(*renderer);
    // Фоновое чтение и разбор (шаг M12b) останавливаются до удаления сцен и данных игры: работа на фоновых потоках
    // читает их (база данных при разборе карты).
    core::stopAsync();
    RCCFRG_LOG_INFO("player", "Завершение, отрисовано кадров: %ld", renderedFrames);
    // Файл лога закрывается при выходе из программы — после деструкторов: рендер пишет снимок кадра в своём.
    return exitCode;
}
