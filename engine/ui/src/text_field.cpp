#include <rccfrg/render/graphemes.hpp>
#include <rccfrg/ui/text_field.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui {

using render::Color;
using render::RectF;

std::string sanitizeFieldText(std::string_view utf8) {
    std::string clean;
    clean.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 0;
        char32_t value = 0;
        char32_t minimum = 0;
        if (lead < 0x80U) {
            length = 1;
            value = lead;
        } else if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
            value = lead & 0x1FU;
            minimum = 0x80;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
            value = lead & 0x0FU;
            minimum = 0x800;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
            value = lead & 0x07U;
            minimum = 0x10000;
        } else {
            ++i; // неверный байт
            continue;
        }
        bool valid = i + length <= utf8.size();
        for (std::size_t k = 1; valid && k < length; ++k) {
            const auto next = static_cast<unsigned char>(utf8[i + k]);
            valid = (next & 0xC0U) == 0x80U;
            value = (value << 6U) | (next & 0x3FU);
        }
        valid = valid && value >= minimum && value <= 0x10FFFF && (value < 0xD800 || value > 0xDFFF);
        if (!valid) {
            ++i;
            continue;
        }
        // Управляющие C0, DEL, C1, разделители строк и абзацев — не текст имени.
        const bool control = value < 0x20 || (value >= 0x7F && value <= 0x9F) || value == 0x2028 || value == 0x2029;
        if (!control) {
            clean.append(utf8.substr(i, length));
        }
        i += length;
    }
    return clean;
}

TextField::TextField(int maxLength) : m_maxLength(std::clamp(maxLength, 1, kMaxLength)) {}

void TextField::setMaxLength(int maxLength) {
    m_maxLength = std::clamp(maxLength, 1, kMaxLength);
    setText(std::string(m_text));
}

void TextField::setText(std::string_view utf8) {
    const std::string clean = sanitizeFieldText(utf8);
    const std::vector<std::size_t> bounds = render::graphemeBoundaries(clean);
    const auto graphemes = static_cast<int>(bounds.size()) - 1;
    const int kept = std::min(graphemes, m_maxLength);
    m_text = clean.substr(0, bounds[static_cast<std::size_t>(kept)]);
    m_length = kept;
    m_caret = m_text.size();
}

bool TextField::insert(std::string_view utf8) {
    const std::string clean = sanitizeFieldText(utf8);
    if (clean.empty()) {
        return false;
    }
    // Сверх предела — столько графем вставки, сколько помещается. Знак, пристающий к букве у каретки, длины не
    // прибавляет — поэтому считается весь текст, а не вставка.
    const std::vector<std::size_t> bounds = render::graphemeBoundaries(clean);
    for (std::size_t take = bounds.size() - 1; take > 0; --take) {
        std::string candidate = m_text.substr(0, m_caret);
        candidate.append(clean, 0, bounds[take]);
        candidate.append(m_text, m_caret);
        const int count = render::graphemeCount(candidate);
        if (count <= m_maxLength) {
            m_caret += bounds[take];
            m_text = std::move(candidate);
            m_length = count;
            // Вставка могла пристать к графеме после каретки (знак без основы перед ней): каретка — на её границу.
            if (m_caret < m_text.size()) {
                const std::size_t start = render::previousGrapheme(m_text, m_caret + 1);
                if (start < m_caret) {
                    m_caret = render::nextGrapheme(m_text, start);
                }
            }
            return true;
        }
    }
    return false;
}

bool TextField::apply(const input::TextEdit& edit) {
    const std::size_t before = m_caret;
    switch (edit.kind) {
    case input::TextEditKind::Insert:
        return insert(edit.text);
    case input::TextEditKind::Backspace: {
        if (m_caret == 0) {
            return false;
        }
        const std::size_t start = render::previousGrapheme(m_text, m_caret);
        m_text.erase(start, m_caret - start);
        m_caret = start;
        m_length = render::graphemeCount(m_text);
        return true;
    }
    case input::TextEditKind::Delete: {
        if (m_caret >= m_text.size()) {
            return false;
        }
        const std::size_t end = render::nextGrapheme(m_text, m_caret);
        m_text.erase(m_caret, end - m_caret);
        m_length = render::graphemeCount(m_text);
        return true;
    }
    case input::TextEditKind::Left:
        m_caret = render::previousGrapheme(m_text, m_caret);
        break;
    case input::TextEditKind::Right:
        m_caret = render::nextGrapheme(m_text, m_caret);
        break;
    case input::TextEditKind::Home:
        m_caret = 0;
        break;
    case input::TextEditKind::End:
        m_caret = m_text.size();
        break;
    }
    return m_caret != before;
}

bool TextField::apply(std::span<const input::TextEdit> edits) {
    bool changed = false;
    for (const input::TextEdit& edit : edits) {
        changed = apply(edit) || changed;
    }
    return changed;
}

input::TextArea TextField::draw(const UiPainter& painter, const RectF& rect, float fontLogical,
                                const input::TextComposition& composition, bool focused, std::uint64_t ticks) const {
    // Поле — тёмная подложка с чертой снизу: у поля с фокусом черта цвета акцента.
    painter.fill(rect, {0.0f, 0.0f, 0.0f, 0.35f});
    const float line = std::max(1.0f, std::round(painter.px(2.0f)));
    const Color accent = painter.color("accent", colors::kAccent);
    const Color text = painter.color("text", colors::kText);
    painter.fill({rect.x, rect.y + rect.height - line, rect.width, line},
                 focused ? accent : painter.color("muted", colors::kMuted));

    const float pad = std::round(painter.px(12.0f));
    const RectF inner{rect.x + pad, rect.y, rect.width - pad * 2.0f, rect.height};
    const std::string_view head(m_text.data(), m_caret);
    std::string shown(head);
    shown += composition.text;
    shown.append(m_text, m_caret);
    painter.textIn(shown, inner, fontLogical, text);

    const float height = painter.lineHeight(fontLogical);
    const float top = std::round(inner.y + (inner.height - height) / 2.0f);
    const float headWidth = painter.textWidth(head, fontLogical);
    std::string toCaret(head);
    if (!composition.empty()) {
        // Строка составления — подчёркнута.
        const float composedWidth = painter.textWidth(std::string(head) + composition.text, fontLogical);
        painter.fill(
            {std::round(inner.x + headWidth), top + height + line, std::round(composedWidth - headWidth), line}, text);
        toCaret.append(composition.text, 0, std::min(composition.caret, composition.text.size()));
    }
    const float caretX = std::round(inner.x + painter.textWidth(toCaret, fontLogical));
    // Каретка мигает раз в секунду: полсекунды видна, полсекунды нет.
    if (focused && (ticks / 30) % 2 == 0) {
        painter.fill({caretX, top, line, height}, accent);
    }
    return {rect.x, rect.y, rect.width, rect.height, caretX - rect.x};
}

} // namespace rccfrg::ui
