#pragma once

// Список команд события на экране (решение 2 плана M5b). В данных команды — дерево (ветви "then" и
// "else", варианты "choice", тело "loop", исходы "battle"); на экране — плоский список строк с
// отступами, как код:
//
//   ◆ Сообщение: Огородница: Поможешь с грядками?
//   ◆ Выбор: Да / Нет
//   : Вариант «Да»
//       ◆ Переменная #1 = 1
//       ◆                         ← строка вставки в конце каждого списка
//   : Вариант «Нет»
//       ◆
//   : Конец выбора
//   ◆
//
// Строка знает, где в документе её команда (указатель JSON), — по нему правки меняют дерево, а
// ошибка разбора движка («events[2].pages[0].commands[3].text») находит строку.

#include <rccfrg/editor/json_utils.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace rccfrg::editor {

struct CommandRow {
    enum class Kind : std::uint8_t {
        Command, // команда
        Branch,  // начало ветви («Иначе», «Вариант «Да»», «Победа»)
        End,     // конец блока («Конец условия»)
        Insert,  // пустая строка в конце списка: вставка в конец
    };
    Kind kind = Kind::Command;
    int indent = 0;
    // Command, Insert — список, где стоит строка, и номер в нём (у Insert — длина списка).
    // Branch — список ветви, index 0. End — список владельца и номер владельца.
    JsonPointer list = JsonPointer();
    std::size_t index = 0;
    // Command — сама команда; Branch, End — команда-владелец блока.
    JsonPointer command = JsonPointer();
    // Branch: ключ ветви от команды ("else", "branches/1", "win"), термин строки и подпись (вариант выбора).
    std::string branch;
    std::string term;
    std::string label;
};

// Строки списка команд list (указатель на массив в root). Нет массива — одна строка вставки.
[[nodiscard]] std::vector<CommandRow> commandRows(const JsonDocument& root, const JsonPointer& list);

// Строка, к которой относится путь движка (самая глубокая команда, с которой путь начинается);
// -1 — такой нет.
[[nodiscard]] int rowForEnginePath(const std::vector<CommandRow>& rows, std::string_view enginePath);

// Правки дерева. Список, которого ещё нет (ветвь "else"), создаётся.
// Вставить команды items (массив) перед index.
void insertCommands(JsonDocument& root, const JsonPointer& list, std::size_t index, const JsonDocument& items);
// Удалить count команд с index. Возвращает число удалённых.
std::size_t removeCommands(JsonDocument& root, const JsonPointer& list, std::size_t index, std::size_t count);
// Копия count команд с index — массив.
[[nodiscard]] JsonDocument copyCommands(const JsonDocument& root, const JsonPointer& list, std::size_t index,
                                        std::size_t count);
// Перенести count команд с index списка from в список to перед toIndex. Указатель to — как до
// переноса. false — нельзя (перенос внутрь самих переносимых команд); тогда документ не меняется.
// В newIndex — где команды оказались (номер в списке to после переноса), в newList — список to
// после переноса (номера в пути могли сдвинуться).
bool moveCommands(JsonDocument& root, const JsonPointer& from, std::size_t index, std::size_t count,
                  const JsonPointer& to, std::size_t toIndex, JsonPointer* newList = nullptr,
                  std::size_t* newIndex = nullptr);

// Варианты выбора: задать список вариантов, ветви — по числу вариантов (лишние удаляются, новые —
// пустые); "cancel" за пределами — убирается.
void setChoiceOptions(JsonDocument& command, const std::vector<std::string>& options);

} // namespace rccfrg::editor
