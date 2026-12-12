#include <rccfrg/ui/markup.hpp>

#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/render/text.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>

namespace rccfrg::ui {

namespace {

std::optional<render::Color> spanAt(const std::vector<ColorSpan>& spans, std::size_t offset) noexcept {
    for (const ColorSpan& span : spans) {
        if (offset < span.range.begin) {
            break;
        }
        if (offset < span.range.end) {
            return span.color;
        }
    }
    return std::nullopt;
}

// Ближайшая граница отрезков spans после offset (не дальше end).
std::size_t nextBoundary(const std::vector<ColorSpan>& spans, std::size_t offset, std::size_t end) noexcept {
    for (const ColorSpan& span : spans) {
        if (span.range.begin > offset) {
            return std::min(end, span.range.begin);
        }
        if (span.range.end > offset) {
            return std::min(end, span.range.end);
        }
    }
    return end;
}

} // namespace

std::optional<render::Color> MarkedText::colorAt(std::size_t offset) const noexcept {
    return spanAt(colors, offset);
}

std::optional<render::Color> MarkedText::outlineAt(std::size_t offset) const noexcept {
    return spanAt(outlines, offset);
}

std::size_t MarkedText::pieceEnd(std::size_t offset, std::size_t end) const noexcept {
    std::size_t result = std::min(nextBoundary(colors, offset, end), nextBoundary(outlines, offset, end));
    for (const InlineImage& image : images) {
        if (image.offset == offset) {
            return std::min(end, offset + render::kInlineObject.size());
        }
        if (image.offset > offset) {
            result = std::min(result, image.offset);
            break;
        }
    }
    return result;
}

const InlineImage* MarkedText::imageAt(std::size_t offset) const noexcept {
    for (const InlineImage& image : images) {
        if (image.offset == offset) {
            return &image;
        }
        if (image.offset > offset) {
            break;
        }
    }
    return nullptr;
}

std::size_t MarkedText::instantEnd(std::size_t offset) const noexcept {
    for (const TextRange& range : instant) {
        if (offset >= range.begin && offset < range.end) {
            return range.end;
        }
    }
    return offset;
}

namespace {

constexpr int kMaxWaitFrames = 60 * 60 * 10;

enum class TokenKind {
    Text,
    ColorOpen,
    ColorClose,
    OutlineOpen,
    OutlineClose,
    InstantOpen,
    InstantClose,
    Wait,
    Pause,
    Image
};

// Виды значков после запятой в [key=…] (ui::promptStyleName).
constexpr std::string_view kKeyStyles[] = {"keyboard", "xbox", "playstation", "nintendo", "generic", "touch"};

// Обводка [outline] без цвета, если у скина его нет.
const render::Color kDefaultOutline = render::Color::rgba8(0, 0, 0, 220);

struct Token {
    TokenKind kind = TokenKind::Text;
    std::string text; // для Text — сам текст, для тегов — исходная запись (на случай ошибки)
    render::Color color;
    int frames = 0;
    InlineImage image; // для Image
};

bool sameColor(const render::Color& a, const render::Color& b) noexcept {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

std::optional<int> parseInt(std::string_view text, int min, int max) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < min || value > max) {
        return std::nullopt;
    }
    return value;
}

class Tokenizer {
public:
    Tokenizer(std::string_view source, const MarkupContext& context, std::vector<std::string>& warnings)
        : m_source(source), m_context(context), m_warnings(warnings) {}

    std::vector<Token> run() {
        std::size_t i = 0;
        while (i < m_source.size()) {
            const char c = m_source[i];
            if (c == '[' || c == '{') {
                const char close = c == '[' ? ']' : '}';
                if (i + 1 < m_source.size() && m_source[i + 1] == c) {
                    text(std::string(1, c)); // «[[» → «[»
                    i += 2;
                    continue;
                }
                const std::size_t end = m_source.find(close, i + 1);
                if (end == std::string_view::npos) {
                    warn("нет закрывающей «" + std::string(1, close) + "»: " + std::string(m_source.substr(i)));
                    text(std::string(m_source.substr(i)));
                    break;
                }
                const std::string_view raw = m_source.substr(i, end - i + 1);
                const std::string_view inner = m_source.substr(i + 1, end - i - 1);
                if (c == '[') {
                    tag(inner, raw);
                } else {
                    insert(inner, raw);
                }
                i = end + 1;
                continue;
            }
            const std::size_t next = m_source.find_first_of("[{", i);
            const std::size_t end = next == std::string_view::npos ? m_source.size() : next;
            text(std::string(m_source.substr(i, end - i)));
            i = end;
        }
        return std::move(m_tokens);
    }

private:
    void warn(std::string message) { m_warnings.push_back(std::move(message)); }

    void text(std::string value) {
        if (!m_tokens.empty() && m_tokens.back().kind == TokenKind::Text) {
            m_tokens.back().text += value;
        } else {
            m_tokens.push_back({TokenKind::Text, std::move(value), {}, 0, {}});
        }
    }

    void push(TokenKind kind, std::string_view raw, render::Color color = {}, int frames = 0) {
        m_tokens.push_back({kind, std::string(raw), color, frames, {}});
    }

    void tag(std::string_view inner, std::string_view raw) {
        const std::size_t eq = inner.find('=');
        const std::string_view name = inner.substr(0, eq);
        const bool hasValue = eq != std::string_view::npos;
        const std::string_view value = hasValue ? inner.substr(eq + 1) : std::string_view{};

        if (name == "color" && hasValue) {
            if (const std::optional<render::Color> color = resolveColor(value)) {
                push(TokenKind::ColorOpen, raw, *color);
            } else {
                warn("неизвестный цвет: " + std::string(raw));
                text(std::string(raw));
            }
        } else if (name == "/color" && !hasValue) {
            push(TokenKind::ColorClose, raw);
        } else if (name == "outline") {
            std::optional<render::Color> color;
            if (hasValue) {
                color = resolveColor(value);
            } else {
                color = m_context.namedColor ? m_context.namedColor("outline") : std::nullopt;
                color = color.value_or(kDefaultOutline);
            }
            if (color) {
                push(TokenKind::OutlineOpen, raw, *color);
            } else {
                warn("неизвестный цвет: " + std::string(raw));
                text(std::string(raw));
            }
        } else if (name == "/outline" && !hasValue) {
            push(TokenKind::OutlineClose, raw);
        } else if (name == "instant" && !hasValue) {
            push(TokenKind::InstantOpen, raw);
        } else if (name == "/instant" && !hasValue) {
            push(TokenKind::InstantClose, raw);
        } else if (name == "pause" && !hasValue) {
            push(TokenKind::Pause, raw);
        } else if (name == "key" && hasValue) {
            // [key=ok] или [key=ok,keyboard] (M16e).
            const std::size_t comma = value.find(',');
            InlineImage image;
            image.action = std::string(value.substr(0, comma));
            image.style = comma == std::string_view::npos ? std::string() : std::string(value.substr(comma + 1));
            const bool styleOk = image.style.empty() || std::find(std::begin(kKeyStyles), std::end(kKeyStyles),
                                                                  image.style) != std::end(kKeyStyles);
            const bool actionOk =
                !image.action.empty() && (!m_context.actionExists || m_context.actionExists(image.action));
            if (!actionOk) {
                warn("неизвестное действие: " + std::string(raw));
                text(std::string(raw));
            } else if (!styleOk) {
                warn("неизвестный вид значков (есть: keyboard, xbox, playstation, nintendo, generic, touch): " +
                     std::string(raw));
                text(std::string(raw));
            } else {
                m_tokens.push_back({TokenKind::Image, std::string(raw), {}, 0, std::move(image)});
            }
        } else if (name == "wait" && hasValue) {
            if (const std::optional<int> frames = parseInt(value, 1, kMaxWaitFrames)) {
                push(TokenKind::Wait, raw, {}, *frames);
            } else {
                warn("неверная пауза: " + std::string(raw));
                text(std::string(raw));
            }
        } else {
            warn("неизвестный тег: " + std::string(raw));
            text(std::string(raw));
        }
    }

    void insert(std::string_view inner, std::string_view raw) {
        std::optional<std::string> value;
        if (inner.starts_with("var:")) {
            const std::string_view arg = inner.substr(4);
            std::optional<int> id = parseInt(arg, 1, 9999);
            if (!id && m_context.variableId) {
                id = m_context.variableId(arg);
            }
            if (id && m_context.variable) {
                value = m_context.variable(*id);
            }
        } else if (inner.starts_with("t:") && inner.size() > 2) {
            if (m_context.translate) {
                value = m_context.translate(inner.substr(2));
            }
        } else if (m_context.lookup && !inner.empty()) {
            const std::size_t colon = inner.find(':');
            const std::string_view key = inner.substr(0, colon);
            const std::string_view arg = colon == std::string_view::npos ? std::string_view{} : inner.substr(colon + 1);
            value = m_context.lookup(key, arg);
        }
        if (value) {
            text(std::move(*value));
        } else {
            warn("неверная вставка: " + std::string(raw));
            text(std::string(raw));
        }
    }

    std::optional<render::Color> resolveColor(std::string_view value) const {
        if (value.starts_with('#')) {
            const std::optional<data::Rgba8> rgba = data::parseHexColor(value);
            if (!rgba) {
                return std::nullopt;
            }
            return render::Color::rgba8(rgba->r, rgba->g, rgba->b, rgba->a);
        }
        return m_context.namedColor ? m_context.namedColor(value) : std::nullopt;
    }

    std::string_view m_source;
    const MarkupContext& m_context;
    std::vector<std::string>& m_warnings;
    std::vector<Token> m_tokens;
};

// Непарные открывающие и закрывающие теги превращаются в текст.
void matchPairs(std::vector<Token>& tokens, std::vector<std::string>& warnings) {
    std::vector<std::size_t> colors;
    std::vector<std::size_t> outlines;
    std::vector<std::size_t> instants;
    const auto demote = [&](std::size_t index, const char* why) {
        warnings.push_back(std::string(why) + ": " + tokens[index].text);
        tokens[index].kind = TokenKind::Text;
    };
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        switch (tokens[i].kind) {
        case TokenKind::ColorOpen:
            colors.push_back(i);
            break;
        case TokenKind::OutlineOpen:
            outlines.push_back(i);
            break;
        case TokenKind::InstantOpen:
            instants.push_back(i);
            break;
        case TokenKind::OutlineClose:
            if (outlines.empty()) {
                demote(i, "закрывающий тег без открывающего");
            } else {
                outlines.pop_back();
            }
            break;
        case TokenKind::ColorClose:
            if (colors.empty()) {
                demote(i, "закрывающий тег без открывающего");
            } else {
                colors.pop_back();
            }
            break;
        case TokenKind::InstantClose:
            if (instants.empty()) {
                demote(i, "закрывающий тег без открывающего");
            } else {
                instants.pop_back();
            }
            break;
        default:
            break;
        }
    }
    for (const std::size_t i : colors) {
        demote(i, "тег не закрыт");
    }
    for (const std::size_t i : outlines) {
        demote(i, "тег не закрыт");
    }
    for (const std::size_t i : instants) {
        demote(i, "тег не закрыт");
    }
}

} // namespace

MarkedText parseMarkup(std::string_view source, const MarkupContext& context) {
    MarkedText result;
    std::vector<Token> tokens = Tokenizer(source, context, result.warnings).run();
    matchPairs(tokens, result.warnings);

    std::vector<render::Color> colorStack;
    std::vector<render::Color> outlineStack;
    int instantDepth = 0;
    // Отрезок [begin, end) цвета color в spans: продолжает предыдущий того же цвета.
    const auto extend = [](std::vector<ColorSpan>& spans, std::size_t begin, std::size_t end,
                           const render::Color& color) {
        if (!spans.empty() && spans.back().range.end == begin && sameColor(spans.back().color, color)) {
            spans.back().range.end = end;
        } else {
            spans.push_back({{begin, end}, color});
        }
    };
    for (const Token& token : tokens) {
        switch (token.kind) {
        case TokenKind::Text: {
            if (token.text.empty()) {
                break;
            }
            const std::size_t begin = result.text.size();
            result.text += token.text;
            const std::size_t end = result.text.size();
            if (!colorStack.empty()) {
                extend(result.colors, begin, end, colorStack.back());
            }
            if (!outlineStack.empty()) {
                extend(result.outlines, begin, end, outlineStack.back());
            }
            if (instantDepth > 0) {
                if (!result.instant.empty() && result.instant.back().end == begin) {
                    result.instant.back().end = end;
                } else {
                    result.instant.push_back({begin, end});
                }
            }
            break;
        }
        case TokenKind::ColorOpen:
            colorStack.push_back(token.color);
            break;
        case TokenKind::ColorClose:
            colorStack.pop_back();
            break;
        case TokenKind::OutlineOpen:
            outlineStack.push_back(token.color);
            break;
        case TokenKind::OutlineClose:
            outlineStack.pop_back();
            break;
        case TokenKind::InstantOpen:
            ++instantDepth;
            break;
        case TokenKind::InstantClose:
            --instantDepth;
            break;
        case TokenKind::Wait:
            result.stops.push_back({result.text.size(), TextStopKind::Wait, token.frames});
            break;
        case TokenKind::Pause:
            result.stops.push_back({result.text.size(), TextStopKind::Pause, 0});
            break;
        case TokenKind::Image: {
            // Заместитель — как буква текста: цвет, обводка и мгновенный фрагмент его покрывают.
            InlineImage image = token.image;
            image.offset = result.text.size();
            result.images.push_back(std::move(image));
            const std::size_t begin = result.text.size();
            result.text += render::kInlineObject;
            const std::size_t end = result.text.size();
            if (!colorStack.empty()) {
                extend(result.colors, begin, end, colorStack.back());
            }
            if (!outlineStack.empty()) {
                extend(result.outlines, begin, end, outlineStack.back());
            }
            if (instantDepth > 0) {
                if (!result.instant.empty() && result.instant.back().end == begin) {
                    result.instant.back().end = end;
                } else {
                    result.instant.push_back({begin, end});
                }
            }
            break;
        }
        }
    }
    return result;
}

} // namespace rccfrg::ui
