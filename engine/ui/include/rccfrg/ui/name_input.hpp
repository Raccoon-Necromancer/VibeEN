#pragma once

#include <rccfrg/input/input.hpp>
#include <rccfrg/input/text_input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/ui/letter_grid.hpp>
#include <rccfrg/ui/text_field.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace rccfrg::ui {

// Вид экрана «Ввод имени» (M16a, команда "name-input"): его рисует экран игры (createNameInputScene) и предпросмотр
// формы команды в редакторе. Окно с портретом персонажа, заголовком, полем ввода и счётчиком букв — в верхней части
// экрана, под ним — окно команд «Готово» и «По умолчанию» или (M16b) сетка букв с командами.
struct NameInputView {
    const render::Texture* portrait = nullptr; // nullptr — подложка вместо портрета
    std::string title; // «Введите имя»
    std::string done; // «Готово»
    std::string reset; // «По умолчанию»
    const TextField* field = nullptr;
    input::TextComposition composition; // строка составления IME
    int selected = 0; // курсор команд: 0 — «Готово», 1 — «По умолчанию»
    bool focused = true; // поле с фокусом: видна каретка
    std::uint64_t caretTicks = 0; // шагов с последней правки: каретка мигает (видна сразу после правки)
    float pulse = 0.0f; // «дыхание» курсора, 0…1
    // Сетка букв вместо окна команд (M16b; набор с геймпада); nullptr — набор с клавиатуры. Видимые строки сетки
    // раскладка задаёт при рисовании.
    LetterGrid* grid = nullptr;
    GridLabels gridLabels;
    // Верх экранной клавиатуры телефона в лп от верха области (M16b): окна встают над ней. Нет — клавиатуры нет.
    std::optional<float> keyboardTop;
    // Полоса между крестовиной и кнопками экранного геймпада в лп (M16b): сетка букв встаёт в неё, если помещается.
    // Нет — геймпада не видно.
    std::optional<std::pair<float, float>> padGap;
};

// Раскладка экрана в лп интерфейса (от угла области): окно имени, окно команд (набор с клавиатуры; пустое — не
// помещается над экранной клавиатурой, Enter клавиатуры — «Готово»), окно сетки букв и её видимые строки.
struct NameInputLayout {
    render::RectF window;
    render::RectF commands;
    render::RectF grid;
    int gridRows = 0;
};

[[nodiscard]] NameInputLayout layoutNameInput(const UiPainter& painter, const NameInputView& view);

// Нарисовать экран на области painter (лп интерфейса — от её угла). Возвращает место поля для окна кандидатов IME
// (пиксели).
input::TextArea drawNameInput(const UiPainter& painter, const NameInputView& view);

// Как вводится имя (M16b, решение 4 плана M16): набор с клавиатуры (на телефоне — экранной) или сетка букв.
enum class NameInputMode : std::uint8_t { Typing, Grid };

// Способ ввода по устройству, которым играют: геймпад — сетка; экранный геймпад — сетка, а на телефоне (есть экранная
// клавиатура) — набор экранной клавиатурой; клавиатура — набор. Без сетки (у языка её нет) — всегда набор.
[[nodiscard]] NameInputMode nameInputModeFor(input::Device device, bool screenKeyboard, bool hasGrid) noexcept;

} // namespace rccfrg::ui
