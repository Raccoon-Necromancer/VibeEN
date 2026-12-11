#pragma once

#include <rccfrg/input/text_input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/ui/text_field.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <cstdint>
#include <string>

namespace rccfrg::ui {

// Вид экрана «Ввод имени» (M16a, команда "name-input"): его рисует экран игры (createNameInputScene) и предпросмотр
// формы команды в редакторе. Окно с портретом персонажа, заголовком, полем ввода и счётчиком букв — в верхней части
// экрана (снизу на телефоне встаёт экранная клавиатура, M16b), под ним — окно команд «Готово» и «По умолчанию».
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
};

// Нарисовать экран на области painter (лп интерфейса — от её угла). Возвращает место поля для окна кандидатов IME
// (пиксели).
input::TextArea drawNameInput(const UiPainter& painter, const NameInputView& view);

} // namespace rccfrg::ui
