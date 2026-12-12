#pragma once

#include <rccfrg/ui/markup.hpp>

#include <cstddef>

namespace rccfrg::ui {

// Посимвольный вывод текста с разметкой: сколько байтов готового текста уже видно.
// Учитывает [wait=N] (пауза в шагах), [pause] (ждать нажатия) и [instant]…[/instant]
// (фрагмент появляется сразу). Работает в логических шагах и не зависит от отрисовки.
class Typewriter {
public:
    // charactersPerStep — скорость: 1 — символ за шаг (60 в секунду).
    void start(const MarkedText* text, float charactersPerStep);

    // Один логический шаг.
    void step();
    // «Действие» во время вывода: снять ожидание нажатия или показать всё до следующего [pause].
    void advance();

    [[nodiscard]] std::size_t revealed() const noexcept { return m_revealed; }
    // Ждёт нажатия на [pause].
    [[nodiscard]] bool paused() const noexcept { return m_paused; }
    // Весь текст показан, остановок впереди нет.
    [[nodiscard]] bool done() const noexcept;

private:
    // Остановки в текущей позиции; true — началось ожидание.
    bool processStops();
    void revealNext();

    const MarkedText* m_text = nullptr;
    float m_speed = 1.0f;
    float m_carry = 0.0f;
    std::size_t m_revealed = 0;
    std::size_t m_nextStop = 0;
    int m_waitSteps = 0;
    bool m_paused = false;
};

} // namespace rccfrg::ui
