#include <rccfrg/ui/message_window.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace rccfrg::ui {

namespace {

constexpr float kSafeWidth = 1280.0f;
constexpr float kSafeHeight = 720.0f;

// Встроенные цвета на случай проекта без скина.
const render::Color kDefaultText = render::Color::rgba8(244, 241, 232);
const render::Color kDefaultAccent = render::Color::rgba8(255, 215, 94);
const render::Color kDefaultShadow = render::Color::rgba8(0, 0, 0, 150);

render::Color withOpacity(render::Color color, float opacity) {
    color.a *= opacity;
    return color;
}

void logWarnings(const MarkedText& text, std::string_view source) {
    for (const std::string& warning : text.warnings) {
        RCCFRG_LOG_WARN("ui", "Разметка «%.*s»: %s", static_cast<int>(source.size()), source.data(), warning.c_str());
    }
}

} // namespace

MarkupContext makeMarkupContext(const gameplay::GameData& game, const gameplay::GameState& state,
                                const WindowSkin* skin, gameplay::PluginHost* plugins) {
    MarkupContext context;
    context.namedColor = [skin](std::string_view name) -> std::optional<render::Color> {
        if (skin != nullptr) {
            const auto it = skin->def.colors.find(name);
            if (it != skin->def.colors.end()) {
                return toColor(it->second);
            }
        }
        if (name == "accent") {
            return kDefaultAccent;
        }
        return std::nullopt;
    };
    context.variable = [&state](int id) -> std::optional<std::string> { return std::to_string(state.variable(id)); };
    context.variableId = [&game](std::string_view name) { return game.database.names.variableId(name); };
    context.lookup = [&game, &state, plugins](std::string_view key,
                                              std::string_view arg) -> std::optional<std::string> {
        // Тег плагина: {p:weather} или {p:weather:завтра}.
        if (key == "p") {
            if (plugins == nullptr || arg.empty()) {
                return std::nullopt;
            }
            const std::size_t colon = arg.find(':');
            return plugins->markupTag(arg.substr(0, colon),
                                      colon == std::string_view::npos ? std::string_view{} : arg.substr(colon + 1));
        }
        if (arg.empty()) {
            if (key == "gold") {
                return std::to_string(state.gold());
            }
            if (key == "currency") {
                return game.text(game.database.system.currency);
            }
            return std::nullopt;
        }
        int id = 0;
        const auto [end, error] = std::from_chars(arg.data(), arg.data() + arg.size(), id);
        if (error != std::errc{} || end != arg.data() + arg.size()) {
            return std::nullopt;
        }
        const data::Database& db = game.database;
        if (key == "actor") {
            const data::ActorDef* actor = db.actor(id);
            return actor != nullptr ? std::optional(game.text(actor->name)) : std::nullopt;
        }
        if (key == "item") {
            const data::ItemDef* item = db.item(id);
            return item != nullptr ? std::optional(game.text(item->name)) : std::nullopt;
        }
        // Снаряжение — по виду: {weapon:1}, {armor:2}, {accessory:3} (решение 2 плана M5d).
        if (const std::optional<data::ItemKind> kind = data::itemKindByKey(key); kind && data::isEquipment(*kind)) {
            const data::EquipmentDef* equipment = db.equipmentDef(*kind, id);
            return equipment != nullptr ? std::optional(game.text(equipment->name)) : std::nullopt;
        }
        return std::nullopt;
    };
    // Нет ключа — строка "str:ключ", как и в остальных данных: пропуск заметен в игре.
    context.translate = [&game](std::string_view key) -> std::optional<std::string> {
        return game.text(std::string(data::kStringKeyPrefix) + std::string(key));
    };
    return context;
}

MessageWindow::MessageWindow(input::Input& input, render::TextRenderer& text, const WindowSkin* skin,
                             MarkupContext markup, std::function<std::string(std::string_view)> resolveText,
                             MessageWindowSettings settings)
    : m_input(input), m_textRenderer(text), m_skin(skin), m_markup(std::move(markup)),
      m_resolve(std::move(resolveText)), m_settings(settings) {}

render::Color MessageWindow::skinColor(std::string_view name, render::Color fallback) const {
    if (m_skin == nullptr) {
        return fallback;
    }
    const auto it = m_skin->def.colors.find(name);
    return it == m_skin->def.colors.end() ? fallback : toColor(it->second);
}

void MessageWindow::play(const std::string& sound, float volume) {
    if (m_audio != nullptr && !sound.empty()) {
        m_audio->playSound(sound, volume);
    }
}

void MessageWindow::sync(const gameplay::MessageModel& model) {
    if (!model.isOpen() || model.serial() == m_serial) {
        return;
    }
    m_serial = model.serial();
    const gameplay::MessageRequest& request = model.request();
    m_speaker = request.speaker.empty() ? std::string() : m_resolve(request.speaker);

    const std::string source = request.text.empty() ? std::string() : m_resolve(request.text);
    m_text = parseMarkup(source, m_markup);
    if (!m_preview) { // предпросмотр показывает ошибки разметки сам, пока автор печатает
        logWarnings(m_text, source);
    }
    m_typewriter.start(&m_text, m_settings.charactersPerStep);

    m_choices.clear();
    for (const std::string& option : request.choices) {
        const std::string optionSource = m_resolve(option);
        MarkedText marked = parseMarkup(optionSource, m_markup);
        if (!m_preview) {
            logWarnings(marked, optionSource);
        }
        m_choices.push_back(std::move(marked.text));
    }
    m_cancelChoice = request.cancelChoice;
    m_cursor = 0;
    m_layoutValid = false;
}

void MessageWindow::update(gameplay::MessageModel& model) {
    ++m_ticks;
    if (!model.isOpen()) {
        m_openness = std::max(0, m_openness - 1);
        return;
    }
    sync(model);
    if (m_openness < m_settings.openSteps) {
        ++m_openness;
        return; // ввод — когда окно открылось
    }

    m_typewriter.step();

    const input::PointerState& pointer = m_input.pointer();
    const bool ok = m_input.isTriggered(input::Action::Ok);
    const bool cancel = m_input.isTriggered(input::Action::Cancel);
    const bool tap = pointer.triggered;
    const bool hasChoices = !m_choices.empty();

    if (!m_typewriter.done()) {
        if (ok || tap || (cancel && !hasChoices)) {
            m_typewriter.advance();
        }
        return;
    }
    if (!hasChoices) {
        if (ok || tap || cancel) {
            play(m_sounds.cursor, 0.6f); // тихий щелчок при листании
            model.answer(-1);
        }
        return;
    }

    const int count = static_cast<int>(m_choices.size());
    const int before = m_cursor;
    if (m_input.isRepeated(input::Action::Down)) {
        m_cursor = (m_cursor + 1) % count;
    }
    if (m_input.isRepeated(input::Action::Up)) {
        m_cursor = (m_cursor + count - 1) % count;
    }
    // Мышь: курсор следует за указателем, когда тот двигается над пунктами.
    if (pointer.device == input::Device::Mouse && (pointer.x != m_lastPointerX || pointer.y != m_lastPointerY)) {
        m_lastPointerX = pointer.x;
        m_lastPointerY = pointer.y;
        if (const int hovered = choiceAt(pointer.x, pointer.y); hovered >= 0) {
            m_cursor = hovered;
        }
    }
    if (m_cursor != before) {
        play(m_sounds.cursor);
    }
    if (tap && m_layoutValid && m_layout.back.width > 0.0f && m_typewriter.done()) {
        const float x = pointer.x - static_cast<float>(m_layoutViewport.output.x);
        const float y = pointer.y - static_cast<float>(m_layoutViewport.output.y);
        const render::RectF& back = m_layout.back;
        if (x >= back.x && y >= back.y && x < back.x + back.width && y < back.y + back.height) {
            m_cursor = m_cancelChoice;
            play(m_sounds.cancel);
            model.answer(m_cancelChoice);
            return;
        }
    }
    if (tap) {
        if (const int item = choiceAt(pointer.x, pointer.y); item >= 0) {
            m_cursor = item;
            play(item == m_cancelChoice ? m_sounds.cancel : m_sounds.ok);
            model.answer(item);
        }
        return;
    }
    if (ok) {
        play(m_sounds.ok);
        model.answer(m_cursor);
    } else if (cancel && m_cancelChoice >= 0) {
        m_cursor = m_cancelChoice;
        play(m_sounds.cancel);
        model.answer(m_cancelChoice);
    }
}

void MessageWindow::drawBackButton(render::Renderer& renderer, float opacity) {
    const render::RectF& rect = m_layout.back;
    renderer.drawRect(rect, {0.05f, 0.06f, 0.09f, 0.7f * opacity});
    const float line = std::max(1.0f, std::round(m_layout.scale * 2.0f));
    const render::Color frame{1.0f, 0.86f, 0.3f, 0.85f * opacity};
    renderer.drawRect({rect.x, rect.y, rect.width, line}, frame);
    renderer.drawRect({rect.x, rect.y + rect.height - line, rect.width, line}, frame);
    renderer.drawRect({rect.x, rect.y, line, rect.height}, frame);
    renderer.drawRect({rect.x + rect.width - line, rect.y, line, rect.height}, frame);
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(28.0f, m_layout.scale);
    style.align = render::TextAlign::Center;
    style.color = {1.0f, 0.95f, 0.8f, opacity};
    const render::FontMetrics metrics = m_textRenderer.metrics(style.pixelSize);
    const float height = metrics.ascender + metrics.descender;
    m_textRenderer.draw("←", rect.x + rect.width / 2.0f, std::round(rect.y + (rect.height - height) / 2.0f), style);
}

int MessageWindow::choiceAt(float windowX, float windowY) const {
    if (!m_layoutValid || m_choices.empty() || !m_typewriter.done()) {
        return -1;
    }
    // Указатель — в пикселях окна, раскладка — в координатах области вывода.
    const float x = windowX - static_cast<float>(m_layoutViewport.output.x);
    const float y = windowY - static_cast<float>(m_layoutViewport.output.y);
    const render::RectF& box = m_layout.choices;
    if (x < box.x || x >= box.x + box.width) {
        return -1;
    }
    const float top = box.y + m_layout.padY;
    if (y < top) {
        return -1;
    }
    const int index = static_cast<int>((y - top) / m_layout.itemHeight);
    return index < static_cast<int>(m_choices.size()) ? index : -1;
}

void MessageWindow::computeLayout(const render::Viewport& viewport) {
    // Область интерфейса: безопасная область, вырез камеры и масштаб UI (11.2).
    const render::UiArea area =
        m_area ? *m_area
               : render::computeUiArea(viewport, m_metrics != nullptr ? *m_metrics : render::UiMetrics{}, kSafeWidth,
                                       kSafeHeight);
    if (m_layoutValid && area == m_layoutArea && m_layoutSerial == m_serial) {
        return;
    }
    m_layoutArea = area;
    m_layoutViewport = viewport;
    m_layoutSerial = m_serial;
    m_layoutValid = true;

    Layout& l = m_layout;
    const double scale = area.unit;
    l.scale = area.unit;
    const auto px = [scale](double logical) { return static_cast<float>(std::round(logical * scale)); };

    // Координаты ниже — в лп интерфейса от угла области вывода.
    const double safeWidth = area.logicalWidth();
    const double safeHeight = area.logicalHeight();
    const double safeX = area.x / scale;
    const double safeY = area.y / scale;
    const double margin = m_settings.margin;
    const double bottom = safeY + safeHeight - margin;

    l.padX = px(m_skin != nullptr ? m_skin->def.paddingX : 24);
    l.padY = px(m_skin != nullptr ? m_skin->def.paddingY : 16);
    l.pixelSize = render::TextRenderer::pixelSizeFor(m_settings.fontSize, scale);
    const render::FontMetrics metrics = m_textRenderer.metrics(l.pixelSize);
    l.lineHeight = std::round(metrics.lineHeight);
    const float textTop = std::round(metrics.ascender + metrics.descender); // высота первой строки

    // Окно сообщения: по ширине безопасной области (не шире maxWidth), прижато к низу.
    const double widthLp = std::min<double>(safeWidth - margin * 2.0, m_settings.maxWidth);
    const float windowWidth = px(widthLp);
    const float windowX = px(safeX + (safeWidth - widthLp) / 2.0);
    l.lines = m_text.text.empty() ? std::vector<render::TextLineRange>{}
                                  : m_textRenderer.wrap(m_text.text, l.pixelSize, windowWidth - l.padX * 2.0f);
    const int lineCount = std::max(m_settings.minLines, static_cast<int>(l.lines.size()));
    const float windowHeight = textTop + l.lineHeight * static_cast<float>(lineCount - 1) + l.padY * 2.0f;
    l.window = {windowX, px(bottom) - windowHeight, windowWidth, windowHeight};

    // Имя говорящего — плашка над левым краем окна.
    l.speaker = {};
    if (!m_speaker.empty()) {
        const float nameWidth = m_textRenderer.lineWidth(m_speaker, l.pixelSize);
        const float height = textTop + px(10.0) * 2.0f;
        l.speaker = {l.window.x, l.window.y - height - px(6.0), std::round(nameWidth + l.padX * 2.0f), height};
    }

    // Выбор — над правым краем окна (или у низа экрана, если сообщения нет).
    l.choices = {};
    l.itemHeight = px(m_settings.choiceItemHeight);
    if (!m_choices.empty()) {
        float widest = 0.0f;
        for (const std::string& choice : m_choices) {
            widest = std::max(widest, m_textRenderer.lineWidth(choice, l.pixelSize));
        }
        const float width = std::max(px(200.0), std::round(widest + l.padX * 2.0f + px(24.0)));
        const float height = l.itemHeight * static_cast<float>(m_choices.size()) + l.padY * 2.0f;
        const float right = l.window.x + l.window.width;
        const float boxBottom = m_text.text.empty() ? px(bottom) : l.window.y - px(8.0);
        l.choices = {right - width, boxBottom - height, width, height};
    }
    // Кнопка «←» — слева от выбора, по нижнему краю.
    l.back = {};
    if (m_backButton && !m_choices.empty() && m_cancelChoice >= 0) {
        const float width = px(64.0);
        const float height = px(44.0);
        l.back = {l.choices.x - px(10.0) - width, l.choices.y + l.choices.height - height, width, height};
    }
}

void MessageWindow::drawFrame(render::Renderer& renderer, const render::RectF& rect, float opacity) {
    if (m_skin != nullptr) {
        drawNineSlice(renderer, m_skin->texture, m_skin->def.frame, rect,
                      m_layout.scale / static_cast<float>(m_skin->def.scale), withOpacity({}, opacity));
        return;
    }
    renderer.drawRect(rect, {0.07f, 0.09f, 0.16f, 0.88f * opacity});
    const float line = std::max(1.0f, std::round(2.0f * m_layout.scale));
    const render::Color border{0.9f, 0.86f, 0.7f, opacity};
    renderer.drawRect({rect.x, rect.y, rect.width, line}, border);
    renderer.drawRect({rect.x, rect.y + rect.height - line, rect.width, line}, border);
    renderer.drawRect({rect.x, rect.y, line, rect.height}, border);
    renderer.drawRect({rect.x + rect.width - line, rect.y, line, rect.height}, border);
}

void MessageWindow::drawText(render::Renderer& renderer, float opacity) {
    const Layout& l = m_layout;
    render::TextStyle style;
    style.pixelSize = l.pixelSize;
    style.shadow = true;
    style.shadowColor = withOpacity(skinColor("shadow", kDefaultShadow), opacity);
    const render::Color normal = withOpacity(skinColor("text", kDefaultText), opacity);

    if (!m_speaker.empty()) {
        style.color = withOpacity(skinColor("speaker", kDefaultAccent), opacity);
        drawFrame(renderer, l.speaker, opacity);
        m_textRenderer.draw(m_speaker, l.speaker.x + l.padX, l.speaker.y + std::round(10.0f * l.scale), style);
    }

    const std::size_t revealed = m_typewriter.revealed();
    const std::string& text = m_text.text;
    const float x0 = l.window.x + l.padX;
    float y = l.window.y + l.padY;
    for (const render::TextLineRange& line : l.lines) {
        const std::size_t end = std::min(line.end, revealed);
        if (end <= line.begin) {
            break;
        }
        // Строка рисуется кусками одного цвета; позиция куска — ширина всего, что левее.
        float x = x0;
        std::size_t pos = line.begin;
        while (pos < end) {
            const std::optional<render::Color> color = m_text.colorAt(pos);
            std::size_t next = end;
            for (const ColorSpan& span : m_text.colors) {
                if (span.range.begin > pos) {
                    next = std::min(next, span.range.begin);
                    break;
                }
                if (span.range.end > pos) {
                    next = std::min(next, span.range.end);
                }
            }
            const std::string_view piece(text.data() + pos, next - pos);
            style.color = color ? withOpacity(*color, opacity) : normal;
            m_textRenderer.draw(piece, x, y, style);
            x += m_textRenderer.lineWidth(piece, l.pixelSize);
            pos = next;
        }
        y += l.lineHeight;
    }
}

void MessageWindow::drawChoices(render::Renderer& renderer, float opacity) {
    const Layout& l = m_layout;
    drawFrame(renderer, l.choices, opacity);
    const render::FontMetrics metrics = m_textRenderer.metrics(l.pixelSize);
    const float textHeight = std::round(metrics.ascender + metrics.descender);
    render::TextStyle style;
    style.pixelSize = l.pixelSize;
    style.shadow = true;
    style.shadowColor = withOpacity(skinColor("shadow", kDefaultShadow), opacity);
    const float inset = std::round(l.padX / 2.0f);
    for (std::size_t i = 0; i < m_choices.size(); ++i) {
        const float itemY = l.choices.y + l.padY + l.itemHeight * static_cast<float>(i);
        const render::RectF item{l.choices.x + inset, itemY, l.choices.width - inset * 2.0f, l.itemHeight};
        const bool selected = static_cast<int>(i) == m_cursor;
        if (selected) {
            // Курсор мягко «дышит», чтобы было видно, какой пункт выбран.
            const float pulse = 0.8f + 0.2f * static_cast<float>(std::sin(static_cast<double>(m_ticks) * 0.12));
            if (m_skin != nullptr) {
                drawNineSlice(renderer, m_skin->texture, m_skin->def.cursor, item,
                              l.scale / static_cast<float>(m_skin->def.scale), withOpacity({}, opacity * pulse));
            } else {
                renderer.drawRect(item, {1.0f, 0.9f, 0.5f, 0.25f * opacity * pulse});
            }
        }
        const bool isCancel = static_cast<int>(i) == m_cancelChoice;
        style.color = withOpacity(selected   ? skinColor("selected", kDefaultText)
                                  : isCancel ? skinColor("muted", kDefaultText)
                                             : skinColor("text", kDefaultText),
                                  opacity);
        m_textRenderer.draw(m_choices[i], item.x + l.padX - inset,
                            std::round(itemY + (l.itemHeight - textHeight) / 2.0f), style);
    }
}

void MessageWindow::drawNextArrow(render::Renderer& renderer, float opacity, double alpha) {
    const Layout& l = m_layout;
    const double time = static_cast<double>(m_ticks) + alpha;
    const float bob = std::round(static_cast<float>(std::sin(time * 0.15)) * 3.0f * l.scale);
    if (m_skin != nullptr) {
        const data::SkinRect& arrow = m_skin->def.nextArrow;
        const float k = l.scale / static_cast<float>(m_skin->def.scale);
        const float w = std::round(static_cast<float>(arrow.width) * k);
        const float h = std::round(static_cast<float>(arrow.height) * k);
        const float x = std::round(l.window.x + (l.window.width - w) / 2.0f);
        const float y = std::round(l.window.y + l.window.height - h - l.padY / 3.0f) + bob;
        renderer.drawSprite(m_skin->texture,
                            {static_cast<float>(arrow.x), static_cast<float>(arrow.y), static_cast<float>(arrow.width),
                             static_cast<float>(arrow.height)},
                            {x, y, w, h}, withOpacity({}, opacity));
        return;
    }
    const float size = std::round(10.0f * l.scale);
    renderer.drawRect({std::round(l.window.x + (l.window.width - size) / 2.0f),
                       l.window.y + l.window.height - size - l.padY / 3.0f + bob, size, size},
                      withOpacity(kDefaultAccent, opacity));
}

void MessageWindow::draw(render::Renderer& renderer, const gameplay::MessageModel& model, double alpha) {
    sync(model);
    if (m_preview && model.isOpen()) {
        m_openness = m_settings.openSteps;
        // Каждое «действие» показывает текст до следующей остановки [pause].
        for (int i = 0; i < 256 && !m_typewriter.done(); ++i) {
            m_typewriter.advance();
        }
    }
    if (m_openness <= 0) {
        return;
    }
    const render::Viewport& viewport = renderer.viewport();
    if (viewport.isEmpty()) {
        return;
    }
    computeLayout(viewport);

    // Появление: окно проявляется и чуть поднимается.
    const float opacity = static_cast<float>(m_openness) / static_cast<float>(std::max(1, m_settings.openSteps));
    const bool hasText = !m_text.text.empty();
    if (hasText) {
        const float slide = std::round((1.0f - opacity) * 12.0f * m_layout.scale);
        const render::RectF saved = m_layout.window;
        const render::RectF savedSpeaker = m_layout.speaker;
        m_layout.window.y += slide;
        m_layout.speaker.y += slide;
        drawFrame(renderer, m_layout.window, opacity);
        drawText(renderer, opacity);
        m_layout.window = saved;
        m_layout.speaker = savedSpeaker;
    }
    const bool complete = m_typewriter.done();
    if (!m_choices.empty() && complete && model.isOpen()) {
        drawChoices(renderer, opacity);
        if (m_layout.back.width > 0.0f) {
            drawBackButton(renderer, opacity);
        }
    } else if (hasText && model.isOpen() && (complete || m_typewriter.paused()) && opacity >= 1.0f) {
        drawNextArrow(renderer, opacity, alpha);
    }
}

} // namespace rccfrg::ui
