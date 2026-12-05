#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>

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
};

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
    // Длина вектора не больше 1.
    [[nodiscard]] Vec2 moveVector() const noexcept { return m_moveVector; }

    [[nodiscard]] Device lastDevice() const noexcept { return m_lastDevice; }
    [[nodiscard]] int connectedGamepads() const noexcept { return static_cast<int>(m_gamepads.size()); }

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
    // короткое касание экрана в точке окна (физические пиксели). Видны в следующем шаге.
    void injectPress(Action action) noexcept;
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

    void onKey(SDL_Scancode scancode, bool down, bool repeat);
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
    std::vector<std::pair<SDL_Scancode, Action>> m_keyBindings;
    std::vector<Gamepad> m_gamepads;
    std::array<ActionState, kActionCount> m_actions{};
    RepeatSettings m_repeat;
    Vec2 m_moveVector;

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

// Раскладка клавиатуры по умолчанию: стрелки и WASD, Enter/Пробел/Z — ok, Esc/X/Backspace — отмена,
// Esc/Tab/M/Menu — меню (Esc — и то и другое: на карте открывает меню, в окнах отменяет), Shift — бег,
// F3 — панель отладки. На Android «Назад» — отмена, центр крестовины пульта — Enter.
void applyDefaultKeyBindings(Input& input);

} // namespace rccfrg::input
