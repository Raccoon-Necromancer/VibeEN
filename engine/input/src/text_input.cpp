#include <rccfrg/core/log.hpp>
#include <rccfrg/input/text_input.hpp>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::input {

std::size_t utf8Advance(std::string_view text, int count) noexcept {
    std::size_t offset = 0;
    for (int i = 0; i < count && offset < text.size(); ++i) {
        ++offset;
        // Байты продолжения 10xxxxxx — часть той же кодовой точки.
        while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0U) == 0x80U) {
            ++offset;
        }
    }
    return offset;
}

TextInput::~TextInput() {
    if (m_active) {
        stopSdl();
    }
}

void TextInput::setWindow(SDL_Window* window) noexcept {
    m_window = window;
}

void TextInput::setActive(bool active) {
    if (active == m_active) {
        return;
    }
    m_active = active;
    m_pending.clear();
    m_edits.clear();
    m_pendingComposition = {};
    m_composition = {};
    m_areaApplied = false;
    if (active) {
        startSdl();
        applyArea();
    } else {
        stopSdl();
        m_options = {}; // у следующего поля — свои свойства
    }
}

void TextInput::setOptions(const TextInputOptions& options) {
    if (options == m_options) {
        return;
    }
    m_options = options;
    if (m_active) {
        // Свойства и экранную клавиатуру SDL берёт в начале набора: набор начинается заново, правки шага остаются.
        stopSdl();
        startSdl();
        m_areaApplied = false;
        applyArea();
    }
}

void TextInput::startSdl() {
    if (m_window == nullptr) {
        return;
    }
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                          m_options.kind == TextKind::Name ? SDL_TEXTINPUT_TYPE_TEXT_NAME : SDL_TEXTINPUT_TYPE_TEXT);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN, false);
    // Экранную клавиатуру SDL показывает в начале набора, если подсказка её не запрещает (читает подсказку каждый раз).
    if (m_options.screenKeyboard) {
        SDL_ResetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
    } else {
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
    }
    if (!SDL_StartTextInputWithProperties(m_window, props)) {
        RCCFRG_LOG_WARN("input", "Ввод текста не включился: %s", SDL_GetError());
    }
    SDL_DestroyProperties(props);
}

void TextInput::stopSdl() {
    if (m_window == nullptr) {
        return;
    }
    // Прячет клавиатуру SDL тоже по подсказке: запрет снимается до конца набора, иначе клавиатура осталась бы на
    // экране.
    SDL_ResetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
    SDL_StopTextInput(m_window);
}

bool TextInput::handleEvent(const SDL_Event& event) {
    if (event.type == SDL_EVENT_SCREEN_KEYBOARD_SHOWN || event.type == SDL_EVENT_SCREEN_KEYBOARD_HIDDEN) {
        m_screenKeyboardShown = event.type == SDL_EVENT_SCREEN_KEYBOARD_SHOWN;
        return true;
    }
    if (!m_active) {
        return false;
    }
    if (event.type == SDL_EVENT_TEXT_INPUT) {
        if (event.text.text != nullptr && event.text.text[0] != '\0') {
            m_pending.push_back({TextEditKind::Insert, event.text.text});
        }
        // Принятый текст заканчивает составление (IME пришлёт и пустое составление, но не всегда сразу).
        m_pendingComposition = {};
        return true;
    }
    if (event.type == SDL_EVENT_TEXT_EDITING) {
        TextComposition composition;
        if (event.edit.text != nullptr) {
            composition.text = event.edit.text;
        }
        // Каретка SDL — в символах (-1 — не задана: в конце).
        composition.caret =
            event.edit.start >= 0 ? utf8Advance(composition.text, event.edit.start) : composition.text.size();
        m_pendingComposition = std::move(composition);
        return true;
    }
    return false;
}

bool TextInput::handleKey(SDL_Scancode scancode) {
    TextEditKind kind{};
    switch (scancode) {
    case SDL_SCANCODE_BACKSPACE:
        kind = TextEditKind::Backspace;
        break;
    case SDL_SCANCODE_DELETE:
        kind = TextEditKind::Delete;
        break;
    case SDL_SCANCODE_LEFT:
        kind = TextEditKind::Left;
        break;
    case SDL_SCANCODE_RIGHT:
        kind = TextEditKind::Right;
        break;
    case SDL_SCANCODE_HOME:
        kind = TextEditKind::Home;
        break;
    case SDL_SCANCODE_END:
        kind = TextEditKind::End;
        break;
    default:
        return false;
    }
    if (m_active && !composing()) {
        m_pending.push_back({kind, {}});
    }
    return true;
}

void TextInput::beginStep() {
    m_edits.clear();
    m_edits.swap(m_pending);
    m_composition = m_pendingComposition;
}

void TextInput::applyStep(std::vector<TextEdit> edits, TextComposition composition, bool screenKeyboardShown) {
    m_edits = std::move(edits);
    m_composition = std::move(composition);
    m_screenKeyboardShown = screenKeyboardShown;
}

void TextInput::setArea(const TextArea& area, float pixelDensity) {
    const float density = pixelDensity > 0.0f ? pixelDensity : 1.0f;
    if (m_areaSet && area == m_area && density == m_pixelDensity) {
        return;
    }
    m_area = area;
    m_pixelDensity = density;
    m_areaSet = true;
    m_areaApplied = false;
    applyArea();
}

void TextInput::applyArea() {
    if (!m_active || !m_areaSet || m_areaApplied || m_window == nullptr) {
        return;
    }
    // SDL ждёт координаты окна (точки), а не пиксели.
    const auto toWindow = [this](float pixels) { return static_cast<int>(std::lround(pixels / m_pixelDensity)); };
    const SDL_Rect rect{toWindow(m_area.x), toWindow(m_area.y), std::max(1, toWindow(m_area.width)),
                        std::max(1, toWindow(m_area.height))};
    SDL_SetTextInputArea(m_window, &rect, toWindow(m_area.caretX));
    m_areaApplied = true;
}

void TextInput::inject(TextEdit edit) {
    if (!m_active) {
        return;
    }
    if (edit.kind == TextEditKind::Insert) {
        m_pendingComposition = {}; // как событие набора: принятый текст заканчивает составление
    }
    m_pending.push_back(std::move(edit));
}

void TextInput::injectComposition(TextComposition composition) {
    if (m_active) {
        composition.caret = std::min(composition.caret, composition.text.size());
        m_pendingComposition = std::move(composition);
    }
}

} // namespace rccfrg::input
