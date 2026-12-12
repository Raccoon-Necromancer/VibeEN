#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_video.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::input {

// Правка текста за шаг логики (M16a): набранный текст или клавиша правки поля.
enum class TextEditKind : std::uint8_t {
    Insert, // text — набранный текст UTF-8 (буква, слово из IME, вставка)
    Backspace, // стереть графему перед кареткой
    Delete, // стереть графему после каретки
    Left, // каретка на графему влево
    Right, // на графему вправо
    Home, // в начало
    End // в конец
};

struct TextEdit {
    TextEditKind kind = TextEditKind::Insert;
    std::string text; // только у Insert

    friend bool operator==(const TextEdit&, const TextEdit&) = default;
};

// Строка составления IME (японский, китайский, корейский ввод): текст, который ещё набирается и не принят, и каретка
// в нём (байт text). Поле рисует её подчёркнутой на месте каретки; пустая — составления нет.
struct TextComposition {
    std::string text;
    std::size_t caret = 0;

    [[nodiscard]] bool empty() const noexcept { return text.empty(); }
    friend bool operator==(const TextComposition&, const TextComposition&) = default;
};

// Место поля ввода для системного окна кандидатов IME (решение 3 плана M16): прямоугольник поля и каретка — в
// физических пикселях окна.
struct TextArea {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float caretX = 0.0f; // от левого края поля

    friend bool operator==(const TextArea&, const TextArea&) = default;
};

// Что набирается (M16b): у экранной клавиатуры телефона — своя раскладка. Имя — с заглавной буквы каждого слова.
enum class TextKind : std::uint8_t { Text, Name };

// Как набирать (M16b): что набирается и показывать ли экранную клавиатуру телефона. Сетка букв (набор с геймпада) её
// прячет: набор остаётся включённым — буквы с настоящей клавиатуры по-прежнему набираются, — но клавиатура на экране не
// появляется. Автозамены и подсказок слов у клавиатуры нет: в имени они только мешают.
struct TextInputOptions {
    TextKind kind = TextKind::Text;
    bool screenKeyboard = true;

    friend bool operator==(const TextInputOptions&, const TextInputOptions&) = default;
};

// Ввод текста SDL3 (M16a, docs/architecture/09-input-network.md, 9.5). Включается, пока сверху стека контекстов —
// «текст» (input::Context::Text): тогда окно получает события набора (SDL_EVENT_TEXT_INPUT) и составления IME
// (SDL_EVENT_TEXT_EDITING), а на телефоне появляется экранная клавиатура (M16b: со свойствами options, её можно
// спрятать — setOptions). Окно кандидатов IME — системное; игра рисует только строку составления (подсказка
// SDL_HINT_IME_IMPLEMENTED_UI = "composition" ставит плеер до SDL_Init) и сообщает системе место поля (setArea →
// SDL_SetTextInputArea).
//
// Правки, как и действия, — по шагам логики: события между шагами копятся и в beginStep становятся правками шага
// (edits), по порядку; строка составления — какой она была к началу шага. Так ввод текста — событие шага логики, как
// нажатие действия (запись ввода M16c пишет правки шага).
class TextInput {
public:
    TextInput() = default;
    ~TextInput();
    TextInput(const TextInput&) = delete;
    TextInput& operator=(const TextInput&) = delete;

    // Окно, в котором включается набор (плеер). Без окна (тесты, редактор) набор включается только для игры: события и
    // правки идут, а SDL не трогается.
    void setWindow(SDL_Window* window) noexcept;
    // Включить или выключить набор. Выключение забывает правки и строку составления (и закрывает окно IME), а свойства
    // набора возвращает к обычным: у каждого поля — свои.
    void setActive(bool active);
    [[nodiscard]] bool active() const noexcept { return m_active; }

    // Свойства набора (M16b): поле задаёт их до включения или во время набора — включённый набор SDL начинается заново
    // (так экранная клавиатура появляется и прячется). Правки и строка составления при этом не забываются.
    void setOptions(const TextInputOptions& options);
    [[nodiscard]] const TextInputOptions& options() const noexcept { return m_options; }
    // Видна ли экранная клавиатура (события SDL_EVENT_SCREEN_KEYBOARD_SHOWN и HIDDEN — на телефоне). Игрок прячет её и
    // сам (жест «назад»): набор при этом не выключается.
    [[nodiscard]] bool screenKeyboardShown() const noexcept { return m_screenKeyboardShown; }

    // Событие набора или составления, показ и прятанье экранной клавиатуры; true — взято. Без включённого набора
    // события набора и составления не берутся.
    bool handleEvent(const SDL_Event& event);
    // Нажатие клавиши (и её автоповтор системы — так Backspace, удержанный, стирает дальше): клавиши правки поля —
    // Backspace, Delete, ←, →, Home, End. true — клавиша правки (её правка добавлена).
    bool handleKey(SDL_Scancode scancode);
    void beginStep();

    // Правки этого шага по порядку.
    [[nodiscard]] std::span<const TextEdit> edits() const noexcept { return m_edits; }
    // Строка составления IME на начало шага.
    [[nodiscard]] const TextComposition& composition() const noexcept { return m_composition; }
    // Идёт составление (с последнего события): клавиши тогда — у IME, они не нажимают действий и не правят поле.
    [[nodiscard]] bool composing() const noexcept { return !m_pendingComposition.empty(); }

    // Место поля для окна кандидатов (физические пиксели окна) и плотность пикселей окна: SDL ждёт координаты окна.
    // SDL сообщается только изменившееся место.
    void setArea(const TextArea& area, float pixelDensity);
    [[nodiscard]] const TextArea& area() const noexcept { return m_area; }

    // Автоматический ввод (флаг плеера --text, тесты): правка и строка составления — в следующем шаге, как события.
    void inject(TextEdit edit);
    void injectComposition(TextComposition composition);
    // Воспроизведение записи ввода (M16c): правки шага, строка составления и видна ли экранная клавиатура — из записи,
    // вместо того, что пришло от устройств (Input::applyStep). Набор SDL при этом идёт как обычно.
    void applyStep(std::vector<TextEdit> edits, TextComposition composition, bool screenKeyboardShown);

private:
    void applyArea();
    // Начать и закончить набор SDL окна со свойствами m_options (экранная клавиатура — по m_options.screenKeyboard).
    void startSdl();
    void stopSdl();

    SDL_Window* m_window = nullptr;
    bool m_active = false;
    TextInputOptions m_options;
    bool m_screenKeyboardShown = false;
    std::vector<TextEdit> m_pending;
    std::vector<TextEdit> m_edits;
    TextComposition m_pendingComposition;
    TextComposition m_composition;
    TextArea m_area;
    float m_pixelDensity = 1.0f;
    bool m_areaSet = false; // место задано (после включения набора — ещё не сообщено SDL)
    bool m_areaApplied = false;
};

// Байт UTF-8 после count кодовых точек text от начала (не дальше конца) — каретка SDL в строке составления считается
// в символах.
[[nodiscard]] std::size_t utf8Advance(std::string_view text, int count) noexcept;

} // namespace rccfrg::input
