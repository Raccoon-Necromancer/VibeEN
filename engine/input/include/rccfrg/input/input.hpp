#pragma once

#include <array>
#include <cstdint>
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

// Устройство, которым игрок пользовался последним (для подсказок на экране).
enum class Device : std::uint8_t { Keyboard, Mouse, Touch, Gamepad };

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

// Указатель: мышь или основной палец. Координаты — в физических пикселях окна.
struct PointerState {
    bool pressed = false;   // кнопка мыши или палец сейчас нажаты (или было короткое нажатие за этот шаг)
    bool triggered = false; // нажатие началось в этом шаге
    bool released = false;  // нажатие закончилось в этом шаге
    float x = 0.0f;
    float y = 0.0f;
    Device device = Device::Mouse;
    // Колесо мыши за шаг, в «щелчках»: больше нуля — от себя (прокрутка вверх).
    float wheel = 0.0f;
};

struct RepeatSettings {
    int firstDelaySteps = 24; // задержка перед автоповтором при удержании
    int intervalSteps = 6;    // интервал автоповтора
};

// Ввод с клавиатуры, мыши, касаний и геймпадов.
//
// Порядок работы: все события SDL передаются в handleEvent(), а в начале каждого
// логического шага вызывается beginStep(). После этого состояние действий одинаково
// для всех систем шага. Короткое нажатие, начавшееся и закончившееся между двумя
// шагами, не теряется: в шаге оно видно как triggered и pressed.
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

    [[nodiscard]] const PointerState& pointer() const noexcept { return m_pointer; }
    [[nodiscard]] Device lastDevice() const noexcept { return m_lastDevice; }
    [[nodiscard]] int connectedGamepads() const noexcept { return static_cast<int>(m_gamepads.size()); }

    void bindKey(Action action, SDL_Scancode scancode);
    void clearKeyBindings();
    void setRepeatSettings(RepeatSettings settings) noexcept { m_repeat = settings; }

    // Отпустить всё (например, при потере фокуса окна), чтобы клавиши не «залипали».
    void releaseAll() noexcept;

    // Автоматический ввод (проверки без человека, плеер --press): короткое нажатие действия
    // и короткое касание в точке окна (физические пиксели). Видны в следующем шаге.
    void injectPress(Action action) noexcept;
    void injectTap(float x, float y) noexcept;
    // Поворот колеса мыши (щелчки, больше нуля — от себя) в точке окна.
    void injectWheel(float x, float y, float clicks) noexcept;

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

    struct PointerRaw {
        bool down = false;
        bool pendingPress = false;
        bool pendingRelease = false;
        float x = 0.0f;
        float y = 0.0f;
        Device device = Device::Mouse;
        SDL_FingerID finger = 0;
        bool fingerActive = false;
        float wheel = 0.0f;
    };

    void onKey(SDL_Scancode scancode, bool down, bool repeat);
    void onGamepadButton(SDL_JoystickID id, int button, bool down);
    void onGamepadAxis(SDL_JoystickID id, int axis, std::int16_t value);
    void onGamepadAdded(SDL_JoystickID id);
    void onGamepadRemoved(SDL_JoystickID id);
    void notePress(Action action) noexcept;
    Gamepad& gamepad(SDL_JoystickID id);

    [[nodiscard]] bool keyboardHeld(Action action) const noexcept;
    [[nodiscard]] bool gamepadButtonHeld(Action action) const noexcept;
    [[nodiscard]] bool stickHeld(Action action) const noexcept;
    [[nodiscard]] bool digitalHeld(Action action) const noexcept; // клавиатура или кнопки геймпада
    [[nodiscard]] Vec2 stickVector() const noexcept;

    std::array<bool, SDL_SCANCODE_COUNT> m_keys{};
    std::vector<std::pair<SDL_Scancode, Action>> m_keyBindings;
    std::vector<Gamepad> m_gamepads;
    std::array<ActionState, kActionCount> m_actions{};
    RepeatSettings m_repeat;
    Vec2 m_moveVector;

    PointerRaw m_pointerRaw;
    PointerState m_pointer;

    int m_pixelWidth = 1;
    int m_pixelHeight = 1;
    float m_pixelDensity = 1.0f;
    Device m_lastDevice = Device::Keyboard;
};

// Раскладка клавиатуры по умолчанию: стрелки и WASD, Enter/Пробел/Z — ok, Esc/X/Backspace — отмена,
// Esc/Tab/M — меню (Esc — и то и другое: на карте открывает меню, в окнах отменяет), Shift — бег,
// F3 — панель отладки…
void applyDefaultKeyBindings(Input& input);

} // namespace rccfrg::input
