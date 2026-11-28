#include <rccfrg/ui/typewriter.hpp>

#include <algorithm>

namespace rccfrg::ui {

namespace {

// Начало следующего символа UTF-8 после offset.
std::size_t nextCodepoint(const std::string& text, std::size_t offset) noexcept {
    ++offset;
    while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80) {
        ++offset;
    }
    return offset;
}

} // namespace

void Typewriter::start(const MarkedText* text, float charactersPerStep) {
    m_text = text;
    m_speed = std::max(0.01f, charactersPerStep);
    m_carry = 0.0f;
    m_revealed = 0;
    m_nextStop = 0;
    m_waitSteps = 0;
    m_paused = false;
}

bool Typewriter::done() const noexcept {
    return m_text == nullptr ||
           (m_revealed >= m_text->text.size() && m_nextStop >= m_text->stops.size() && m_waitSteps == 0 && !m_paused);
}

bool Typewriter::processStops() {
    // Остановка внутри мгновенного фрагмента срабатывает в его конце.
    if (m_nextStop < m_text->stops.size() && m_text->stops[m_nextStop].offset <= m_revealed) {
        const TextStop& stop = m_text->stops[m_nextStop++];
        if (stop.kind == TextStopKind::Pause) {
            m_paused = true;
        } else {
            m_waitSteps = stop.frames;
        }
        return true;
    }
    return false;
}

void Typewriter::revealNext() {
    const std::size_t instantEnd = m_text->instantEnd(m_revealed);
    m_revealed = instantEnd > m_revealed ? instantEnd : nextCodepoint(m_text->text, m_revealed);
}

void Typewriter::step() {
    if (m_text == nullptr || m_paused) {
        return;
    }
    if (m_waitSteps > 0) {
        --m_waitSteps;
        return;
    }
    m_carry += m_speed;
    while (true) {
        if (processStops()) {
            m_carry = 0.0f;
            return;
        }
        if (m_revealed >= m_text->text.size()) {
            m_carry = 0.0f;
            return;
        }
        // Мгновенный фрагмент не тратит скорость.
        if (m_text->instantEnd(m_revealed) > m_revealed) {
            revealNext();
            continue;
        }
        if (m_carry < 1.0f) {
            return;
        }
        revealNext();
        m_carry -= 1.0f;
    }
}

void Typewriter::advance() {
    if (m_text == nullptr) {
        return;
    }
    if (m_paused) {
        m_paused = false;
        return;
    }
    m_waitSteps = 0;
    m_carry = 0.0f;
    // Показать всё до следующего [pause]; паузы [wait] пропускаются.
    while (m_nextStop < m_text->stops.size()) {
        const TextStop& stop = m_text->stops[m_nextStop++];
        if (stop.kind == TextStopKind::Pause) {
            m_revealed = std::max(m_revealed, stop.offset);
            m_paused = true;
            return;
        }
    }
    m_revealed = m_text->text.size();
}

} // namespace rccfrg::ui
