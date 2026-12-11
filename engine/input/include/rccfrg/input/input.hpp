#pragma once

#include <rccfrg/input/text_input.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_video.h>

namespace rccfrg::input {

// Игровые действия. Игра работает с ними, а не с конкретными клавишами и кнопками.
enum class Action : std::uint8_t {
    Up,
    Down,
    Left,
    Right,
    Ok,
    Cancel,
    Menu,
    Dash,
    PageUp,
    PageDown,
    Debug, // панель отладки (F3); не игровое действие, геймпадом не вызывается
    Count
};

inline constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);

// Устройство, которым игрок пользовался последним (для подсказок на экране). Touch — экранный геймпад.
enum class Device : std::uint8_t { Keyboard, Gamepad, Touch };

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

// Элементы экранного геймпада (M8): крестовина, кнопки «действие», «отмена», «бег» и «≡» (меню).
enum class PadElement : std::uint8_t { DPad, Ok, Cancel, Dash, Menu, Count };

inline constexpr std::size_t kPadElementCount = static_cast<std::size_t>(PadElement::Count);

// Круг элемента экранного геймпада: середина и радиус в физических пикселях окна. radius == 0 —
// элемента сейчас нет на экране (например, «≡», когда меню не открыть).
struct PadCircle {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.0f;
};

using PadLayout = std::array<PadCircle, kPadElementCount>;

// Касание при правке расположения экранного геймпада: первый палец (на компьютере — мышь).
// Координаты — в физических пикселях окна.
struct EditTouch {
    bool pressed = false; // палец на экране (или было короткое касание за этот шаг)
    bool triggered = false; // касание началось в этом шаге
    bool released = false; // касание закончилось в этом шаге
    float x = 0.0f;
    float y = 0.0f;

    friend bool operator==(const EditTouch&, const EditTouch&) = default;
};

// Контекст ввода (M16a): кто сейчас читает ввод. Контексты образуют стек (сцены и окна кладут и снимают свои,
// ContextScope), верхний решает, что делают устройства. Карта, меню и бой видят все действия. «Текст» — поле ввода —
// забирает клавиатуру: буквы, цифры, пробел, Backspace, Delete, ←/→, Home и End набирают и правят текст (TextInput), а
// действия дают только системные клавиши — Enter (и цифрового блока) — Ok, Esc и «Назад» Android — Cancel, ↑/↓ — Up
// и Down, F3 — Debug. Геймпад и экранный геймпад в «тексте» нажимают действия как прежде. Пустой стек — как карта.
enum class Context : std::uint8_t { Map, Menu, Battle, Text };

// Номер записи стека контекстов (Input::pushContext); 0 — нет записи.
using ContextId = std::uint32_t;

// Ввод шага логики (M16c, решение 6 плана M16): всё, что логика видит после beginStep, — действия (по биту на
// действие: нажато, нажато в этом шаге, отпущено, автоповтор), вектор движения (по байту на ось, −127…127 —
// одинаково на всех платформах), последнее устройство, касание правки экранного геймпада, правки и строка составления
// поля ввода, видна ли экранная клавиатура. Не клавиши и не кнопки: запись ввода от раскладки и устройства не зависит.
// Запись ввода пишет изменения по шагам, воспроизведение кладёт его обратно (Input::applyStep).
struct StepInput {
    std::uint16_t pressed = 0;
    std::uint16_t triggered = 0;
    std::uint16_t released = 0;
    std::uint16_t repeated = 0;
    std::int8_t moveX = 0;
    std::int8_t moveY = 0;
    Device lastDevice = Device::Keyboard;
    bool screenKeyboardShown = false;
    EditTouch editTouch;
    std::vector<TextEdit> edits;
    TextComposition composition;

    friend bool operator==(const StepInput&, const StepInput&) = default;
};

static_assert(kActionCount <= 16, "StepInput: бит действия — в 16 битах");

struct RepeatSettings {
    int firstDelaySteps = 24; // задержка перед автоповтором при удержании
    int intervalSteps = 6; // интервал автоповтора
};

namespace detail {
class VirtualPad;
}

// Ввод с клавиатуры, геймпадов и экранного геймпада.
//
// Порядок работы: все события SDL передаются в handleEvent(), а в начале каждого
// логического шага вызывается beginStep(). После этого состояние действий одинаково
// для всех систем шага. Короткое нажатие, начавшееся и закончившееся между двумя
// шагами, не теряется: в шаге оно видно как triggered и pressed.
//
// Мышь и касания нажимают только кнопки экранного геймпада (он включён на телефоне и с флагом
// плеера --virtual-gamepad); без него игра их не видит.
//
// Что делает клавиатура, решает верхний контекст стека (Context, M16a): в поле ввода буквы набирают текст
// (text().edits()), а не нажимают действия.
class Input {
public:
    Input();
    ~Input();

    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    void handleEvent(const SDL_Event& event);
    void beginStep();

    // Размер окна в пикселях и плотность пикселей: нужны для перевода координат мыши и касаний.
    void setWindowMetrics(int pixelWidth, int pixelHeight, float pixelDensity) noexcept;

    [[nodiscard]] bool isPressed(Action action) const noexcept;
    [[nodiscard]] bool isTriggered(Action action) const noexcept;
    [[nodiscard]] bool isReleased(Action action) const noexcept;
    // Нажато в этом шаге или сработал автоповтор при удержании (для курсора в меню).
    [[nodiscard]] bool isRepeated(Action action) const noexcept;

    // Направление движения: стик геймпада (аналоговое) или клавиши и крестовина (8 направлений).
    // Длина вектора не больше 1. Оси — с шагом 1/127 (M16c): запись ввода хранит их байтами, и игра видит то же.
    [[nodiscard]] Vec2 moveVector() const noexcept { return m_moveVector; }

    // Ввод этого шага для записи (M16c) и воспроизведение: положить ввод шага из записи вместо того, что дали
    // устройства (после beginStep). Контексты ввода и набор SDL от этого не меняются.
    [[nodiscard]] StepInput stepInput() const;
    void applyStep(const StepInput& step);

    [[nodiscard]] Device lastDevice() const noexcept { return m_lastDevice; }
    // Последнее устройство задано извне: флаг плеера --device (M16b) и тесты.
    void setLastDevice(Device device) noexcept { m_lastDevice = device; }
    [[nodiscard]] int connectedGamepads() const noexcept { return static_cast<int>(m_gamepads.size()); }

    // --- контексты ввода (M16a) ---
    // Положить контекст на стек; снять его — removeContext (откуда угодно в стеке: сцены снимают свои в любом
    // порядке). Смена верхнего контекста на «текст» и обратно включает и выключает ввод текста, а клавиши, которые
    // держат в этот момент, не нажимают действий, пока их не отпустят: Enter, принявший имя, не нажмёт Ok на карте, а
    // буква, нажатая до поля, не набирается.
    [[nodiscard]] ContextId pushContext(Context context);
    void removeContext(ContextId id) noexcept;
    // Верхний контекст; пустой стек — Map.
    [[nodiscard]] Context context() const noexcept;
    [[nodiscard]] std::size_t contextDepth() const noexcept { return m_contexts.size(); }

    // --- ввод текста (M16a) ---
    // Включён, пока сверху — «текст». Окно SDL — для SDL_StartTextInput (плеер; без окна — только события).
    void setWindow(SDL_Window* window) noexcept { m_text.setWindow(window); }
    [[nodiscard]] const TextInput& text() const noexcept { return m_text; }
    // Место поля ввода для окна кандидатов IME, физические пиксели окна (поле сообщает его при отрисовке).
    void setTextArea(const TextArea& area) { m_text.setArea(area, m_pixelDensity); }
    // Автоматический ввод текста (--text, тесты): правка и строка составления видны в следующем шаге. Как события
    // набора SDL, они — от клавиатуры (последнее устройство).
    void injectText(TextEdit edit) {
        m_text.inject(std::move(edit));
        m_lastDevice = Device::Keyboard;
    }
    void injectComposition(TextComposition composition) {
        m_text.injectComposition(std::move(composition));
        m_lastDevice = Device::Keyboard;
    }
    // Свойства набора (M16b): что набирается и видна ли экранная клавиатура телефона — TextInput::setOptions.
    void setTextOptions(const TextInputOptions& options) { m_text.setOptions(options); }

    void bindKey(Action action, SDL_Scancode scancode);
    void clearKeyBindings();
    void setRepeatSettings(RepeatSettings settings) noexcept { m_repeat = settings; }

    // Отпустить всё (например, при потере фокуса окна), чтобы клавиши не «залипали».
    void releaseAll() noexcept;

    // --- экранный геймпад ---
    // Есть ли он вообще (телефон, --virtual-gamepad). Выключенный не видит касаний и мыши.
    void setVirtualPadEnabled(bool enabled) noexcept;
    [[nodiscard]] bool virtualPadEnabled() const noexcept { return m_padEnabled; }
    // Виден ли: прячется от клавиши или кнопки геймпада (и когда геймпад подключили), появляется от
    // касания экрана — это касание ничего не нажимает.
    [[nodiscard]] bool virtualPadVisible() const noexcept { return m_padEnabled && m_padVisible; }
    // Где элементы: раскладку считает интерфейс (миллиметры, вырез камеры, настройки игрока).
    void setVirtualPadLayout(const PadLayout& layout) noexcept;
    [[nodiscard]] const PadLayout& virtualPadLayout() const noexcept;
    // Для рисования: нажат ли элемент сейчас и куда нажата крестовина (-1, 0 или 1 по осям).
    [[nodiscard]] bool virtualPadPressed(PadElement element) const noexcept;
    [[nodiscard]] Vec2 virtualPadDirection() const noexcept;
    // Правка расположения: касания не нажимают кнопки, первый палец приходит в editTouch().
    void setVirtualPadEditing(bool editing) noexcept;
    [[nodiscard]] bool virtualPadEditing() const noexcept { return m_padEditing; }
    [[nodiscard]] const EditTouch& editTouch() const noexcept { return m_editTouch; }

    // Автоматический ввод (проверки без человека, плеер --press): короткое нажатие действия и
    // короткое касание экрана в точке окна (физические пиксели). Видны в следующем шаге. device — устройство, которым
    // будто бы нажали (--device, M16b): оно становится последним, геймпад прячет экранный; без него последнее
    // устройство не меняется.
    void injectPress(Action action, std::optional<Device> device = std::nullopt) noexcept;
    void injectTouch(float x, float y);

private:
    struct Gamepad {
        SDL_JoystickID id = 0;
        SDL_Gamepad* handle = nullptr;
        std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> buttons{};
        float leftX = 0.0f;
        float leftY = 0.0f;
    };

    struct ActionState {
        bool pressed = false;
        bool triggered = false;
        bool released = false;
        bool repeated = false;
        bool pendingPress = false; // было событие нажатия после прошлого шага
        int heldSteps = 0;
    };

    // Палец правки расположения (как прежний указатель: нажатие между шагами не теряется).
    struct EditRaw {
        bool active = false;
        std::uint64_t touch = 0;
        std::uint64_t finger = 0;
        bool down = false;
        bool pendingPress = false;
        bool pendingRelease = false;
        float x = 0.0f;
        float y = 0.0f;
    };

    struct ContextEntry {
        ContextId id = 0;
        Context context = Context::Map;
    };

    void onKey(SDL_Scancode scancode, bool down, bool repeat);
    // Верхний контекст сменился с previous: ввод текста и клавиши, которые держат.
    void onContextChanged(Context previous);
    // Действие клавиши в контексте «текст» (системные клавиши); false — клавиша действий не даёт.
    [[nodiscard]] static bool textContextAction(SDL_Scancode scancode, Action& action) noexcept;
    [[nodiscard]] bool keyActive(SDL_Scancode scancode) const noexcept;
    void onGamepadButton(SDL_JoystickID id, int button, bool down);
    void onGamepadAxis(SDL_JoystickID id, int axis, std::int16_t value);
    void onGamepadAdded(SDL_JoystickID id);
    void onGamepadRemoved(SDL_JoystickID id);
    void onFingerDown(std::uint64_t touch, std::uint64_t finger, float x, float y);
    void onFingerMove(std::uint64_t touch, std::uint64_t finger, float x, float y);
    void onFingerUp(std::uint64_t touch, std::uint64_t finger, float x, float y);
    void hideVirtualPad() noexcept;
    void notePress(Action action) noexcept;
    void notePresses(std::uint32_t actions) noexcept;
    Gamepad& gamepad(SDL_JoystickID id);

    [[nodiscard]] bool keyboardHeld(Action action) const noexcept;
    [[nodiscard]] bool gamepadButtonHeld(Action action) const noexcept;
    [[nodiscard]] bool stickHeld(Action action) const noexcept;
    // Клавиатура, кнопки геймпада или экранный геймпад.
    [[nodiscard]] bool digitalHeld(Action action) const noexcept;
    [[nodiscard]] Vec2 stickVector() const noexcept;

    std::array<bool, SDL_SCANCODE_COUNT> m_keys{};
    // Клавиши, которые держали при смене «текста» на стеке контекстов: действий не нажимают, пока их не отпустят.
    std::array<bool, SDL_SCANCODE_COUNT> m_suppressedKeys{};
    std::vector<ContextEntry> m_contexts;
    ContextId m_nextContext = 1;
    TextInput m_text;
    std::vector<std::pair<SDL_Scancode, Action>> m_keyBindings;
    std::vector<Gamepad> m_gamepads;
    std::array<ActionState, kActionCount> m_actions{};
    RepeatSettings m_repeat;
    Vec2 m_moveVector;
    std::int8_t m_moveX = 0; // вектор движения байтами (M16c)
    std::int8_t m_moveY = 0;

    std::unique_ptr<detail::VirtualPad> m_pad;
    bool m_padEnabled = false;
    bool m_padVisible = true;
    bool m_padEditing = false;
    EditRaw m_editRaw;
    EditTouch m_editTouch;
    bool m_mouseDown = false; // левая кнопка мыши — палец экранного геймпада
    std::uint64_t m_injectedTouches = 0;

    int m_pixelWidth = 1;
    int m_pixelHeight = 1;
    float m_pixelDensity = 1.0f;
    Device m_lastDevice = Device::Keyboard;
};

// Контекст ввода на время жизни: кладёт его на стек в конструкторе (или enter) и снимает в деструкторе (или leave).
// Input должен жить дольше.
class ContextScope {
public:
    ContextScope() = default;
    ContextScope(Input& input, Context context) { enter(input, context); }
    ~ContextScope() { leave(); }
    ContextScope(const ContextScope&) = delete;
    ContextScope& operator=(const ContextScope&) = delete;
    ContextScope(ContextScope&& other) noexcept
        : m_input(std::exchange(other.m_input, nullptr)), m_id(std::exchange(other.m_id, 0)) {}
    ContextScope& operator=(ContextScope&& other) noexcept {
        if (this != &other) {
            leave();
            m_input = std::exchange(other.m_input, nullptr);
            m_id = std::exchange(other.m_id, 0);
        }
        return *this;
    }

    // Положить контекст (прежний, если был, снимается).
    void enter(Input& input, Context context) {
        leave();
        m_input = &input;
        m_id = input.pushContext(context);
    }
    void leave() noexcept {
        if (m_input != nullptr) {
            m_input->removeContext(m_id);
            m_input = nullptr;
            m_id = 0;
        }
    }
    [[nodiscard]] bool active() const noexcept { return m_input != nullptr; }

private:
    Input* m_input = nullptr;
    ContextId m_id = 0;
};

// Раскладка клавиатуры по умолчанию: стрелки и WASD, Enter/Пробел/Z — ok, Esc/X/Backspace — отмена,
// Esc/Tab/M/Menu — меню (Esc — и то и другое: на карте открывает меню, в окнах отменяет), Shift — бег,
// F3 — панель отладки. На Android «Назад» — отмена, центр крестовины пульта — Enter.
void applyDefaultKeyBindings(Input& input);

} // namespace rccfrg::input
