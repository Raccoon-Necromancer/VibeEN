#pragma once

// События движка на шине (шаг M12e, core/event_bus.hpp). Модуль публикует, что случилось, и не знает, кто слушает:
// звук, плагины, панель отладки, автосохранение подписываются сами.
//
// Имя события для плагинов (rccfrg.events.on) — атрибут core::name или имя типа с маленькой буквы; поля — по
// описанию. Прежние хуки плагинов — события с прежними именами и аргументами: frame, mapEnter (обработчик получает
// ID карты), battleStart, battleEnd. Атрибут core::since — уровень API плагинов, с которого событие видно плагинам
// (0 — только внутри движка), core::permission — разрешение манифеста.
//
// События состояния игры (золото, вещи, переключатели, переменные) GameState ставит в очередь до конца кадра
// (enqueue, если включено setPublishEvents): их меняют и плагины, а обработчик плагина не должен вызываться из
// вызова другого плагина.

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>

#include <span>
#include <string>

namespace rccfrg::gameplay {

// Логический шаг карты (FrameInfo — plugin_host.hpp): 60 в секунду, в лог и список F3 не попадает.
RCCFRG_REFLECT(FrameInfo, core::name("frame"), core::quiet(), core::since(1),
               core::hint("каждый логический шаг карты (60 в секунду)"), RCCFRG_FIELD(frame), RCCFRG_FIELD(mapId),
               RCCFRG_FIELD(playerX), RCCFRG_FIELD(playerY))

// Герой вошёл на карту (новая игра, переход, загрузка). Плагин получает ID карты (прежний хук mapEnter).
struct MapEntered {
    std::string mapId;
    bool transfer = false; // переходом с другой карты — после входа автосохранение
};
RCCFRG_REFLECT(MapEntered, core::name("mapEnter"), core::unwrap(), core::since(1), core::hint("герой вошёл на карту"),
               RCCFRG_FIELD(mapId), RCCFRG_FIELD(transfer, core::hidden()))

// Герой уходит с карты переходом.
struct MapLeft {
    std::string mapId;
    std::string target; // куда
};
RCCFRG_REFLECT(MapLeft, core::since(3), core::hint("герой уходит с карты переходом"), RCCFRG_FIELD(mapId),
               RCCFRG_FIELD(target))

RCCFRG_REFLECT(BattleStartInfo, core::name("battleStart"), core::since(2), core::permission("battle"),
               core::hint("начало боя"), RCCFRG_FIELD(troopId), RCCFRG_FIELD(canEscape), RCCFRG_FIELD(canLose))

RCCFRG_REFLECT(BattleEndInfo, core::name("battleEnd"), core::since(2), core::permission("battle"),
               core::hint("конец боя: исход, награды, потери"), RCCFRG_FIELD(troopId), RCCFRG_FIELD(outcome),
               RCCFRG_FIELD(turns), RCCFRG_FIELD(partyKnockouts), RCCFRG_FIELD(exp), RCCFRG_FIELD(gold))

// Враг побеждён в бою (HP — 0).
struct EnemyKilled {
    int enemyId = 0; // враг базы данных
    int index = 0; // номер в группе
    int troopId = 0;
};
RCCFRG_REFLECT(EnemyKilled, core::since(3), core::permission("battle"), core::hint("враг побеждён в бою"),
               RCCFRG_FIELD(enemyId), RCCFRG_FIELD(index), RCCFRG_FIELD(troopId))

// Персонаж партии получил урон в бою (после хука damage).
struct ActorDamaged {
    int actorId = 0;
    int value = 0; // сколько HP или MP отнято
    bool mp = false;
    bool critical = false;
    int hp = 0; // HP после урона
};
RCCFRG_REFLECT(ActorDamaged, core::since(3), core::permission("battle"),
               core::hint("персонаж партии получил урон в бою"), RCCFRG_FIELD(actorId), RCCFRG_FIELD(value),
               RCCFRG_FIELD(mp), RCCFRG_FIELD(critical), RCCFRG_FIELD(hp))

// Вещей в инвентаре стало больше.
struct ItemGained {
    data::ItemKind kind = data::ItemKind::Item;
    int id = 0;
    int count = 0; // сколько прибавилось
    int total = 0; // сколько теперь
};
RCCFRG_REFLECT(ItemGained, core::since(3), core::hint("вещей в инвентаре стало больше"), RCCFRG_FIELD(kind),
               RCCFRG_FIELD(id), RCCFRG_FIELD(count), RCCFRG_FIELD(total))

struct GoldChanged {
    int gold = 0; // сколько теперь
    int delta = 0;
};
RCCFRG_REFLECT(GoldChanged, core::since(3), core::hint("золото изменилось"), RCCFRG_FIELD(gold), RCCFRG_FIELD(delta))

struct SwitchChanged {
    int id = 0;
    bool value = false;
};
RCCFRG_REFLECT(SwitchChanged, core::since(3), core::hint("переключатель изменился"), RCCFRG_FIELD(id),
               RCCFRG_FIELD(value))

struct VariableChanged {
    int id = 0;
    int value = 0;
};
RCCFRG_REFLECT(VariableChanged, core::since(3), core::hint("переменная изменилась"), RCCFRG_FIELD(id),
               RCCFRG_FIELD(value))

// Игрок изменил настройки (rccfrg.settings — новые значения).
struct SettingsChanged {};
RCCFRG_REFLECT(SettingsChanged, core::since(3), core::hint("игрок изменил настройки"))

struct GameSaved {
    int slot = 0; // 0 — автосохранение
};
RCCFRG_REFLECT(GameSaved, core::since(3), core::hint("игра сохранена (слот 0 — автосохранение)"), RCCFRG_FIELD(slot))

struct GameLoaded {
    int slot = 0;
};
RCCFRG_REFLECT(GameLoaded, core::since(3), core::hint("сохранение загружено"), RCCFRG_FIELD(slot))

// Размер области вывода изменился (окно, поворот телефона), физические пиксели.
struct WindowResized {
    int width = 0;
    int height = 0;
};
RCCFRG_REFLECT(WindowResized, core::since(3), core::hint("размер окна изменился"), RCCFRG_FIELD(width),
               RCCFRG_FIELD(height))

// Погода изменилась (M13b): команда «Погода», плагин, вход на карту с другой погодой, загрузка.
struct WeatherChanged {
    data::WeatherKind kind = data::WeatherKind::None;
    int power = data::kDefaultWeatherPower; // 1–9
    int effect = 0; // эффект частиц ("effect")
    int frames = 0; // за сколько шагов меняется (0 — сразу)
};
RCCFRG_REFLECT(WeatherChanged, core::since(4), core::hint("погода изменилась"), RCCFRG_FIELD(kind), RCCFRG_FIELD(power),
               RCCFRG_FIELD(effect), RCCFRG_FIELD(frames))

// Сменился час на часах игры (M13d, gameplay/day_time.hpp): ход часов, команда «Время суток», плагин.
struct HourChanged {
    int hour = 0; // 0–23
    int day = 1;
};
RCCFRG_REFLECT(HourChanged, core::since(4), core::hint("сменился час на часах игры"), RCCFRG_FIELD(hour),
               RCCFRG_FIELD(day))

// Начался новый день (M13d).
struct DayChanged {
    int day = 1;
};
RCCFRG_REFLECT(DayChanged, core::since(4), core::hint("начался новый день"), RCCFRG_FIELD(day))

// Сменилось последнее устройство (M16d): "keyboard", "gamepad" или "touch" (экранный геймпад). Ставит плеер на шаге
// игры, где устройство шага другое (при воспроизведении записи — то же, что при записи).
struct DeviceChanged {
    std::string device;
};
RCCFRG_REFLECT(DeviceChanged, core::since(7), core::hint("сменилось последнее устройство ввода"), RCCFRG_FIELD(device))

// Игрок ввёл текст (M16d): экран «Ввод имени» принят — персонаж и новое имя. Ставит экран на шаге игры, где игрок
// нажал «Готово».
struct TextEntered {
    int actorId = 0;
    std::string text;
};
RCCFRG_REFLECT(TextEntered, core::since(7), core::hint("игрок ввёл имя персонажа («Ввод имени»)"),
               RCCFRG_FIELD(actorId), RCCFRG_FIELD(text))

// Вибрация (M16e): команда «Вибрация» (событие на карте и в бою), удар по бойцу партии в бою, input.rumble плагинов.
// Сила — проценты (1–100), время — шаги логики. Трясёт плеер, подписавшись: геймпад, которым играют, или телефон
// (input::Input::rumble), если вибрация не выключена в настройках игрока. Только отклик — на логику не влияет. Только
// внутри движка.
struct RumbleRequested {
    int power = 60;
    int frames = 20;
};
RCCFRG_REFLECT(RumbleRequested, RCCFRG_FIELD(power), RCCFRG_FIELD(frames))

// Бой просит звук или музыку (команды боевых событий): играет экран боя, подписавшись. Только внутри движка.
struct BattleSound {
    data::PlaySoundCommand command;
};
RCCFRG_REFLECT(BattleSound, RCCFRG_FIELD(command))

struct BattleMusic {
    data::PlayMusicCommand command;
};
RCCFRG_REFLECT(BattleMusic, RCCFRG_FIELD(command))

// События движка по порядку (для шины и списка API плагинов): ResourceReloaded (core/resources.hpp), MusicChanged и
// JingleEnded (audio/audio.hpp, M15a) — тоже.
[[nodiscard]] std::span<const core::TypeInfo* const> engineEvents();

// События движка — в шину (findEvent по имени), описания — в реестр типов. Звать при запуске (плеер, тесты).
void registerEvents(core::EventBus& bus = core::events());

} // namespace rccfrg::gameplay
