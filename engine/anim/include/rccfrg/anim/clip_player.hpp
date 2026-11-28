#pragma once

#include <rccfrg/data/character_sheet.hpp>

#include <cstdint>
#include <string>

namespace rccfrg::anim {

// Проигрыватель клипа покадровой анимации (docs/architecture/06-animation.md, 6.1).
// Время считается в логических шагах; скорость задаётся в процентах, поэтому расчёт целочисленный
// и одинаковый на всех платформах.
class ClipPlayer {
public:
    // Начать клип. Тот же клип не перезапускается, если restart == false.
    void play(const data::ClipDef* clip, bool restart = false);
    void stop() noexcept { m_clip = nullptr; }

    // Один логический шаг. speedPercent = 200 — вдвое быстрее (бег).
    void advance(int speedPercent = 100);

    [[nodiscard]] const data::ClipDef* clip() const noexcept { return m_clip; }
    // Столбец листа для текущего кадра (0, если клипа нет).
    [[nodiscard]] int frame() const noexcept;
    // Позиция в списке кадров клипа.
    [[nodiscard]] int position() const noexcept { return m_position; }
    // Клип без зацикливания дошёл до последнего кадра.
    [[nodiscard]] bool finished() const noexcept { return m_finished; }
    // Событие кадра, на который перешли в последнем advance() (или nullptr).
    [[nodiscard]] const std::string* event() const noexcept { return m_event; }

private:
    void enterPosition(int position);

    const data::ClipDef* m_clip = nullptr;
    int m_position = 0;
    int m_step = 1;        // направление в режиме «маятник»
    std::int64_t m_time = 0; // время текущего кадра в сотых долях шага
    bool m_finished = false;
    const std::string* m_event = nullptr;
};

} // namespace rccfrg::anim
