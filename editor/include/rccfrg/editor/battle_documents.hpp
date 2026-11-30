#pragma once

// Группы врагов и анимации в редакторе (M6b): правки записей, которые формы делают одним шагом
// истории. Группа — враги ("members") и страницы боевых событий ("pages"); номер врага в группе (с 0)
// упоминают условие страницы "enemyHp" и команды "change-hp", "change-state", "enemy-escape"
// ("enemy": N) — при перестановке и удалении врагов ссылки переписываются (решение 2 плана M6b).
// Анимация — кадры ("frames": число, -1 или список ячеек), события кадров и кадр удара ("hit"):
// вставка, удаление и перестановка кадров сдвигают номера кадров событий и удара (решение 4).

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/animation.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

// --- группы врагов

inline constexpr std::size_t kMaxTroopMembers = 8;

// Ссылки на врагов в страницах группы: newIndex[старый номер] — новый номер, -1 — враг удалён: ссылка
// на него становится -1 — ошибкой с местом в проверке проекта (как ссылка на удалённую запись БД), а не
// молча указывает на другого врага.
void remapTroopEnemies(JsonDocument& troop, const std::vector<int>& newIndex);
// Сколько ссылок на врага index в страницах группы (условие «HP врага», команды с "enemy": N).
[[nodiscard]] int troopEnemyRefs(const JsonDocument& troop, int index);
// Поменять местами врагов from и to (номера и ссылки). false — номера вне списка.
bool swapTroopMembers(JsonDocument& troop, std::size_t from, std::size_t to);
// Убрать врага index; ссылки на следующих сдвигаются. false — нет такого.
bool removeTroopMember(JsonDocument& troop, std::size_t index);
// Добавить врага enemy в свободное место по ширине (y — 0.85, как без поля). Номер нового или -1 —
// в группе уже 8 врагов.
int addTroopMember(JsonDocument& troop, int enemy);
// Расставить врагов поровну по ширине — как без "x" (y не меняется).
void spreadTroopMembers(JsonDocument& troop);
// Доля поля с двумя знаками (как пишет форма): 0.3649 → 0.36.
[[nodiscard]] double roundFraction(double value);
// Новая страница боевого события: ход 1, один раз за бой, без команд.
[[nodiscard]] JsonDocument newTroopPage();

// --- анимации

// Ячейки кадра — список объектов { "cell", "x", "y", "scale", "opacity" } (все поля). -1 — пустой список.
[[nodiscard]] JsonDocument frameCells(const JsonDocument& frame);
// Кадр для записи: пустой — -1, одна ячейка без сдвига, масштаба и прозрачности — числом клетки,
// иначе — список ячеек только с полями не по умолчанию.
[[nodiscard]] JsonDocument compactFrame(const JsonDocument& cells);
// Вставить кадр frame перед номером at (at == числу кадров — в конец); события и удар на кадрах с
// номером ≥ at сдвигаются на 1.
void insertAnimationFrame(JsonDocument& animation, std::size_t at, JsonDocument frame);
// Убрать кадр at (последний не убирается: в анимации хотя бы один кадр). События и удар этого кадра
// остаются на том же номере (следующий кадр; у последнего — предыдущий), дальше — сдвигаются на −1.
bool removeAnimationFrame(JsonDocument& animation, std::size_t at);
// Перенести кадр from на место to; события и удар идут за своими кадрами.
bool moveAnimationFrame(JsonDocument& animation, std::size_t from, std::size_t to);
// Запись анимации (рабочая копия формы), разобранная движком — для предпросмотра; nullopt — не
// разбирается (текст — в error).
[[nodiscard]] std::optional<data::AnimationDef> parseAnimationRecord(const JsonDocument& record, std::string& error);
// Цвет вспышки "#rrggbbaa" (прозрачность 255 — "#rrggbb").
[[nodiscard]] std::string colorText(data::Rgba8 color);

} // namespace rccfrg::editor
