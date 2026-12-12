#pragma once

// Раскладки клавиатуры и геймпада (M16d, решение 10 плана M16).
//
// У каждого действия — две переназначаемые клавиши (ячейки) и одна кнопка геймпада. Кроме них есть системные клавиши
// и кнопки: они не переназначаются и не участвуют в конфликтах, поэтому без клавиши и кнопки Ok, Cancel, Menu и
// направления не остаются:
//
//   клавиатура: стрелки — направления, Enter (и цифрового блока) — Ok, Esc — Cancel и Menu, «Назад» Android — Cancel,
//               Menu — Menu, F3 — Debug;
//   геймпад:    крестовина и левый стик — направления, Start — Menu.
//
// Переназначаемые по умолчанию (встроенная раскладка): W, S, A, D — направления; пробел и Z — Ok; X и Backspace —
// Cancel; Tab и M — Menu; оба Shift — Dash; Q и PageUp, E и PageDown — листание. Кнопки геймпада — по положению:
// нижняя — Ok, правая — Cancel, верхняя — Menu, левая — Dash, плечевые — листание. У направлений своей кнопки нет
// (крестовина — системная), Back свободна. Debug переназначить нельзя.
//
// За встроенными действиями (Action) идут действия плагинов (ActionId от kActionCount): у них клавиши и кнопка — из
// манифеста, проекта и настроек игрока (gameplay/controls.hpp).
//
// Имена клавиш и кнопок — свои, постоянные (в файле проекта и в settings.json): "a"…"z", "0"…"9", "space", "lshift",
// "f5", "kp1"…; кнопки — по положению, как в SDL3: "south", "east", "west", "north", "leftshoulder", "lefttrigger"…
// Подписи SDL (SDL_GetScancodeName) для этого не годятся: они разные на разных системах.

#include <rccfrg/input/action.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_scancode.h>

namespace rccfrg::input {

// Клавиш на действие в раскладке.
inline constexpr std::size_t kKeySlots = 2;

// Кнопка геймпада в раскладке: кнопка SDL (SDL_GamepadButton) или курок как кнопка (нажат дальше половины хода).
using PadButton = std::int16_t;
inline constexpr PadButton kNoButton = -1;
inline constexpr PadButton kLeftTrigger = SDL_GAMEPAD_BUTTON_COUNT;
inline constexpr PadButton kRightTrigger = SDL_GAMEPAD_BUTTON_COUNT + 1;
inline constexpr std::size_t kPadButtonCount = SDL_GAMEPAD_BUTTON_COUNT + 2;

// --- имена ---

// ID встроенного действия: "up", "down", "left", "right", "ok", "cancel", "menu", "dash", "pageUp", "pageDown",
// "debug".
[[nodiscard]] std::string_view actionName(Action action) noexcept;
// nullopt — не встроенное действие. Регистр букв не важен ("pageup" — тоже PageUp).
[[nodiscard]] std::optional<Action> actionFromName(std::string_view name) noexcept;
// Можно ли переназначить действие (все встроенные, кроме Debug; действия плагинов — да).
[[nodiscard]] bool remappable(ActionId action) noexcept;
// Можно ли дать действию кнопку геймпада (направлениям — нет: у них системная крестовина).
[[nodiscard]] bool buttonRemappable(ActionId action) noexcept;

// Имя клавиши ("space") — пусто, если у клавиши имени нет (её нельзя назначить или записать).
[[nodiscard]] std::string_view keyName(SDL_Scancode key) noexcept;
// SDL_SCANCODE_UNKNOWN — нет такого имени.
[[nodiscard]] SDL_Scancode keyFromName(std::string_view name) noexcept;
// Системная клавиша: стрелки, Enter, Enter цифрового блока, Esc, «Назад» Android, Menu, F3.
[[nodiscard]] bool systemKey(SDL_Scancode key) noexcept;
// Клавиши, которые можно назначить, по порядку (для списков редактора).
[[nodiscard]] std::span<const SDL_Scancode> bindableKeys() noexcept;
// Системные клавиши — все (стрелки, Enter, Esc, «Назад», Menu, F3).
[[nodiscard]] std::span<const SDL_Scancode> systemKeyList() noexcept;
// Подпись клавиши на экране: буквы, цифры и знаки — по раскладке клавиатуры (SDL_GetKeyName), остальные — по-английски,
// как на клавишах ("Space", "Left Shift", "Page Up", "Num 1").
[[nodiscard]] std::string keyLabel(SDL_Scancode key);

[[nodiscard]] std::string_view buttonName(PadButton button) noexcept;
[[nodiscard]] PadButton buttonFromName(std::string_view name) noexcept;
// Системная кнопка: крестовина, Start (и Guide — его забирает система).
[[nodiscard]] bool systemButton(PadButton button) noexcept;
[[nodiscard]] std::span<const PadButton> bindableButtons() noexcept;
// Подпись кнопки — по положению, как у геймпада Xbox: «A», «B», «X», «Y», «LB», «RT», «L3», «Back»… (значки по
// семейству геймпада — M16e).
[[nodiscard]] std::string_view buttonLabel(PadButton button) noexcept;

// --- раскладка ---

class Bindings {
public:
    // Встроенная раскладка для actionCount действий (действия плагинов — без клавиш и кнопок).
    explicit Bindings(std::size_t actionCount = kActionCount);

    [[nodiscard]] std::size_t actionCount() const noexcept { return m_entries.size(); }
    [[nodiscard]] const std::array<SDL_Scancode, kKeySlots>& keys(ActionId action) const;
    [[nodiscard]] PadButton button(ActionId action) const;

    // Игрок ставит клавишу в ячейку (экран «Управление»): клавиша уже на другом действии или в другой ячейке —
    // обмен (туда встаёт прежняя клавиша этой ячейки). false — нельзя: системная клавиша, клавиши без имени, Debug.
    bool setKey(ActionId action, std::size_t slot, SDL_Scancode key);
    // Игрок ставит кнопку: она на другом действии — обмен. false — нельзя: системная кнопка, направление, Debug, или
    // у действия кнопки нет, а нужная занята (обмен оставил бы другое действие без кнопки) — taken (если задан) —
    // чья она.
    bool setButton(ActionId action, PadButton button, ActionId* taken = nullptr);

    // Слой раскладки (проект, игрок): клавиши действия целиком — эти клавиши снимаются с других действий; системные
    // и без имени пропускаются. false — что-то пропущено.
    bool assignKeys(ActionId action, std::span<const SDL_Scancode> keys);
    // Кнопка слоя: на другом действии — обмен; у этого кнопки не было — она общая (кнопка нажимает оба).
    // kNoButton — снять. false — нельзя (как setButton).
    bool assignButton(ActionId action, PadButton button);
    // Клавиша и кнопка, если они свободны (значения по умолчанию действий плагинов): занятые пропускаются.
    void assignIfFree(ActionId action, std::span<const SDL_Scancode> keys, PadButton button);

    // Действия клавиши и кнопки — по биту на действие (системные не входят).
    [[nodiscard]] std::uint64_t keyActions(SDL_Scancode key) const noexcept;
    [[nodiscard]] std::uint64_t buttonActions(PadButton button) const noexcept;

    friend bool operator==(const Bindings&, const Bindings&) = default;

private:
    struct Entry {
        std::array<SDL_Scancode, kKeySlots> keys{};
        PadButton button = kNoButton;
        friend bool operator==(const Entry&, const Entry&) = default;
    };
    std::vector<Entry> m_entries;
};

// Действия системной клавиши и кнопки — по биту на действие (вне контекста «текст»).
[[nodiscard]] std::uint64_t systemKeyActions(SDL_Scancode key) noexcept;
[[nodiscard]] std::uint64_t systemButtonActions(PadButton button) noexcept;

// Системные клавиши и кнопки действия (для подписей экрана «Управление»): по порядку.
[[nodiscard]] std::vector<SDL_Scancode> systemKeys(Action action);
[[nodiscard]] std::vector<PadButton> systemButtons(Action action);

} // namespace rccfrg::input
