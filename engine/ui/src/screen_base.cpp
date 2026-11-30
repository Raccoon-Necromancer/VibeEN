#include "screen_base.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui::detail {

using render::Color;
using render::RectF;

namespace {

constexpr int kOpenSteps = 8;

struct ParamTerm {
    data::Param param;
    std::string_view key;
    std::string_view fallback;
};

constexpr ParamTerm kParamTerms[] = {
    {data::Param::MaxHp, "param.maxHp", "Макс. HP"},
    {data::Param::MaxMp, "param.maxMp", "Макс. MP"},
    {data::Param::Attack, "param.attack", "Атака"},
    {data::Param::Defense, "param.defense", "Защита"},
    {data::Param::MagicAttack, "param.magicAttack", "Маг. атака"},
    {data::Param::MagicDefense, "param.magicDefense", "Маг. защита"},
    {data::Param::Agility, "param.agility", "Ловкость"},
    {data::Param::Luck, "param.luck", "Удача"},
};

} // namespace

// --- ListWindow ---

void ListWindow::layout(const ScreenScene& screen, const RectF& rect, int count, float rowHeight, int columns) {
    m_rect = rect;
    m_rowHeight = rowHeight;
    m_scrollable = false;
    const RectF inner = content(screen);
    const int visible = std::max(1, static_cast<int>(std::floor(inner.height / rowHeight + 0.001f)));
    columns = std::max(1, columns);
    m_scrollable = (count + columns - 1) / columns > visible;
    m_list.setColumns(columns);
    m_list.setVisibleRows(visible);
    m_list.setCount(count);
}

RectF ListWindow::content(const ScreenScene& screen) const {
    if (!m_framed) {
        return {m_rect.x, m_rect.y, m_rect.width - (m_scrollable ? kScrollColumn : 0.0f), m_rect.height};
    }
    const float padX = std::round(screen.ui().paddingX() / 2.0f);
    const float padY = screen.ui().paddingY();
    const float buttons = m_scrollable ? kScrollColumn : 0.0f;
    return {m_rect.x + padX, m_rect.y + padY, m_rect.width - padX * 2.0f - buttons, m_rect.height - padY * 2.0f};
}

RectF ListWindow::upButton(const ScreenScene& screen) const {
    const RectF inner = content(screen);
    const float size = std::min(kScrollColumn - 8.0f, inner.height / 2.0f);
    return {inner.x + inner.width + 6.0f, inner.y, size, size};
}

RectF ListWindow::downButton(const ScreenScene& screen) const {
    const RectF inner = content(screen);
    const float size = std::min(kScrollColumn - 8.0f, inner.height / 2.0f);
    return {inner.x + inner.width + 6.0f, inner.y + inner.height - size, size, size};
}

ListResult ListWindow::update(ScreenScene& screen, bool active) {
    if (active && m_scrollable) {
        // Кнопки ▲/▼ листают на страницу.
        const int page = std::max(1, m_list.visibleRows() - 1);
        int scroll = 0;
        if (screen.tapped(upButton(screen))) {
            scroll = -page;
        } else if (screen.tapped(downButton(screen))) {
            scroll = page;
        }
        if (scroll != 0) {
            m_list.cancelTouch();
            ListResult result;
            result.scrolled = m_list.scrollBy(scroll);
            if (result.scrolled) {
                screen.playCursor();
            }
            return result;
        }
    }
    const ListResult result = m_list.update(screen.input(), screen.geometry(content(screen), m_rowHeight), active);
    // Тап, который сразу выбирает пункт, звучит звуком действия, а не курсора.
    if (result.moved && !(result.event == ListEvent::Ok && result.touch)) {
        screen.playCursor();
    }
    return result;
}

void ListWindow::draw(const UiPainter& painter, ScreenScene& screen, bool active,
                      const std::function<void(int, const RectF&)>& drawItem, bool showCursor) const {
    if (m_framed) {
        painter.frame(painter.toPixels(m_rect));
    }
    const ListGeometry geometry = screen.geometry(content(screen), m_rowHeight);
    const int first = m_list.topRow() * m_list.columns();
    const int last = std::min(m_list.count(), first + m_list.visibleRows() * m_list.columns());
    for (int i = first; i < last; ++i) {
        const std::optional<RectF> item = m_list.itemRect(geometry, i);
        if (!item) {
            continue;
        }
        if (showCursor && i == m_list.index() && !m_list.cursorHidden()) {
            painter.cursor(*item, screen.pulse(), !active);
        }
        drawItem(i, *item);
    }
    if (!m_scrollable) {
        return;
    }
    // Кнопки ▲/▼: приглушённые, если дальше листать некуда.
    const auto button = [&](const RectF& logical, bool up, bool enabled) {
        const RectF rect = painter.toPixels(logical);
        painter.fill(rect, {0.12f, 0.14f, 0.22f, enabled ? 0.9f : 0.4f});
        painter.cursor(rect, 0.0f, true);
        if (enabled) {
            painter.arrow(rect.x + rect.width / 2.0f, rect.y + rect.height / 2.0f, 18.0f, up);
        }
    };
    button(upButton(screen), true, m_list.canScrollUp());
    button(downButton(screen), false, m_list.canScrollDown());
}

// --- ScreenScene ---

void ScreenScene::update() {
    ++m_ticks;
    if (m_closing) {
        if (m_openness > 0) {
            --m_openness;
        }
        if (m_openness == 0 && !m_popped) {
            m_popped = true;
            scenes().pop();
        }
        return;
    }
    if (m_openness < kOpenSteps) {
        ++m_openness;
    }
    if (!m_drawn || m_pages.empty()) {
        return; // раскладка известна только после первой отрисовки
    }
    if (m_closeOnMenu && input().isTriggered(input::Action::Menu)) {
        playCancel();
        close();
        return;
    }
    // Кнопка «←» — то же, что «отмена»: в следующем шаге страница получит Cancel. В этом шаге
    // страницы ввод не видят — тап по кнопке не должен попасть ни во что ещё.
    if (hasBackButton()) {
        const input::PointerState& pointer = input().pointer();
        const RectF back = backButton();
        const float x = pointer.x - m_outputX;
        const float y = pointer.y - m_outputY;
        if (pointer.triggered && x >= back.x && y >= back.y && x < back.x + back.width && y < back.y + back.height) {
            m_env.ui.input.injectPress(input::Action::Cancel);
            return;
        }
    }
    Page* top = m_pages.back().get();
    top->update(*this);
    if (!m_removed.empty()) {
        for (const Page* page : m_removed) {
            std::erase_if(m_pages, [page](const std::unique_ptr<Page>& p) { return p.get() == page; });
        }
        m_removed.clear();
        if (m_pages.empty()) {
            close();
        } else if (m_pages.back().get() != top) {
            m_pages.back()->resume(*this);
        }
    }
}

void ScreenScene::draw(render::Renderer& renderer, double /*alpha*/) {
    if (m_opaque) {
        // Под непрозрачным экраном (титул) нет карты, которая начала бы проход интерфейса.
        renderer.beginUi();
    }
    const render::Viewport& viewport = renderer.viewport();
    m_fullArea = ui().area(viewport);
    m_area = m_fullArea;
    if (hasBackButton()) {
        // Окна — правее кнопки «←».
        const float shift = std::round(kBackShift * m_area.unit);
        m_area.x += shift;
        m_area.width = std::max(0.0f, m_area.width - shift);
    }
    m_outputX = static_cast<float>(viewport.output.x);
    m_outputY = static_cast<float>(viewport.output.y);
    m_drawn = true;

    const float t = static_cast<float>(m_openness) / static_cast<float>(kOpenSteps);
    const float opacity = t * t * (3.0f - 2.0f * t);
    drawBackground(renderer, opacity);
    if (m_pages.empty() || m_area.width <= 0.0f) {
        return;
    }
    // Рисуются верхняя страница и те, над которыми она лежит окном.
    std::size_t first = m_pages.size() - 1;
    while (first > 0 && m_pages[first]->overlay()) {
        --first;
    }
    const UiPainter painter(renderer, ui(), m_area, opacity);
    if (hasBackButton()) {
        UiPainter(renderer, ui(), m_fullArea, opacity).button(backButton(), "←", 28.0f);
    }
    for (std::size_t i = first; i < m_pages.size(); ++i) {
        if (i > first) {
            // Окно поверх страницы: страница под ним приглушается, чтобы окно читалось.
            renderer.drawRect({m_area.x, m_area.y, m_area.width, m_area.height}, {0.02f, 0.03f, 0.06f, 0.45f * opacity});
        }
        m_pages[i]->draw(painter, *this);
    }
}

void ScreenScene::drawBackground(render::Renderer& renderer, float opacity) {
    // Карта под экраном темнеет.
    const render::Viewport& viewport = renderer.viewport();
    renderer.drawRect({0.0f, 0.0f, static_cast<float>(viewport.output.width), static_cast<float>(viewport.output.height)},
                      {0.02f, 0.03f, 0.06f, 0.5f * opacity});
}

void ScreenScene::pushPage(std::unique_ptr<Page> page) {
    m_pages.push_back(std::move(page));
}

void ScreenScene::popPage() {
    if (m_keepRoot && m_pages.size() - m_removed.size() <= 1) {
        return; // корневая страница титула остаётся
    }
    if (!m_pages.empty()) {
        // Страница может убрать себя из своего же update(): удаляем после шага.
        for (auto it = m_pages.rbegin(); it != m_pages.rend(); ++it) {
            if (std::find(m_removed.begin(), m_removed.end(), it->get()) == m_removed.end()) {
                m_removed.push_back(it->get());
                break;
            }
        }
    }
}

void ScreenScene::close() {
    m_closing = true;
}

RectF ScreenScene::toPixels(const RectF& logical) const noexcept {
    const float x = std::round(m_area.x + logical.x * m_area.unit);
    const float y = std::round(m_area.y + logical.y * m_area.unit);
    const float right = std::round(m_area.x + (logical.x + logical.width) * m_area.unit);
    const float bottom = std::round(m_area.y + (logical.y + logical.height) * m_area.unit);
    return {x, y, right - x, bottom - y};
}

RectF ScreenScene::backButton() const {
    const render::UiArea& a = m_fullArea;
    return {a.x + a.px(kButtonMargin), a.y + a.px(kButtonMargin), a.px(kButtonWidth), a.px(kButtonHeight)};
}

ListGeometry ScreenScene::geometry(const RectF& contentLogical, float rowHeightLogical) const {
    ListGeometry geometry;
    geometry.content = toPixels(contentLogical);
    geometry.rowHeight = rowHeightLogical * m_area.unit;
    geometry.outputX = m_outputX;
    geometry.outputY = m_outputY;
    geometry.dragThreshold = 12.0f * m_area.unit;
    return geometry;
}

bool ScreenScene::tapped(const RectF& logical) const {
    const input::PointerState& pointer = input().pointer();
    if (!pointer.triggered || !m_drawn) {
        return false;
    }
    const RectF rect = toPixels(logical);
    const float x = pointer.x - m_outputX;
    const float y = pointer.y - m_outputY;
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

void ScreenScene::playError() const {
    RCCFRG_LOG_INFO("ui", "Нельзя: звук ошибки");
    ui().play(!ui().sounds.error.empty() ? ui().sounds.error : ui().sounds.cancel);
}

float ScreenScene::pulse() const noexcept {
    return 0.5f + 0.5f * static_cast<float>(std::sin(static_cast<double>(m_ticks) * 0.12));
}

std::string ScreenScene::term(std::string_view key, std::string_view fallback) const {
    if (m_env.game.strings.has(key)) {
        return m_env.game.text(std::string(data::kStringKeyPrefix) + std::string(key));
    }
    return std::string(fallback);
}

std::string ScreenScene::paramName(data::Param param) const {
    for (const ParamTerm& entry : kParamTerms) {
        if (entry.param == param) {
            return term(entry.key, entry.fallback);
        }
    }
    return std::string(data::paramKey(param));
}

std::string ScreenScene::currency() const {
    const std::string& key = db().system.currency;
    return key.empty() ? term("term.currency", "G") : text(key);
}

ItemInfo ScreenScene::item(data::ItemKind kind, int id) const {
    ItemInfo info;
    if (kind == data::ItemKind::Item) {
        if (const data::ItemDef* def = db().item(id)) {
            info = {text(def->name), text(def->description), def->icon, def->price, true};
        }
    } else if (const data::EquipmentDef* def = db().equipmentDef(kind, id)) {
        info = {text(def->name), text(def->description), def->icon, def->price, true};
    }
    if (!info.exists) {
        info.name = "#" + std::to_string(id);
    }
    return info;
}

std::string ScreenScene::setNote(data::ItemRef item, const gameplay::ActorState* actor) const {
    const data::SetDef* set = db().setOf(item);
    if (set == nullptr) {
        return {};
    }
    const int total = static_cast<int>(set->items.size());
    const int worn = actor != nullptr ? party().setProgress(*actor, item).worn : 0;
    const std::string pattern = actor != nullptr ? term("menu.setProgress", "Набор «{set}»: {worn}/{total}")
                                                 : term("menu.setItems", "Набор «{set}»: вещей {total}");
    std::string note = pattern;
    const auto fill = [&note](std::string_view key, const std::string& value) {
        const std::string marker = "{" + std::string(key) + "}";
        for (std::size_t at = note.find(marker); at != std::string::npos; at = note.find(marker, at + value.size())) {
            note.replace(at, marker.size(), value);
        }
    };
    fill("set", text(set->name));
    fill("worn", std::to_string(worn));
    fill("total", std::to_string(total));
    return note;
}

std::string ScreenScene::itemHelp(data::ItemRef item, const gameplay::ActorState* actor) const {
    std::string help = this->item(item.kind, item.id).description;
    if (const std::string note = setNote(item, actor); !note.empty()) {
        help += help.empty() ? note : " · " + note;
    }
    return help;
}

std::string ScreenScene::actorName(int actorId) const {
    const data::ActorDef* def = db().actor(actorId);
    return def != nullptr ? text(def->name) : "#" + std::to_string(actorId);
}

void ScreenScene::drawBacking(const UiPainter& painter, const RectF& rect) const {
    const float inset = 4.0f;
    painter.fill(painter.toPixels({rect.x + inset, rect.y + inset, rect.width - inset * 2.0f, rect.height - inset * 2.0f}),
                 {0.06f, 0.07f, 0.13f, 0.94f});
}

float ScreenScene::windowHeight(int rows, float rowHeight) const {
    return static_cast<float>(rows) * rowHeight + ui().paddingY() * 2.0f;
}

void ScreenScene::drawHelp(const UiPainter& painter, const RectF& rect, const std::string& helpText, int lines) const {
    const RectF frame = painter.toPixels(rect);
    painter.frame(frame);
    if (ui().text == nullptr || helpText.empty()) {
        return;
    }
    const int pixelSize = render::TextRenderer::pixelSizeFor(kSmallFont + 2.0f, m_area.unit);
    const float padX = painter.px(ui().paddingX());
    const float padY = painter.px(ui().paddingY());
    const std::vector<render::TextLineRange> wrapped = ui().text->wrap(helpText, pixelSize, frame.width - padX * 2.0f);
    const float lineHeight = std::round(ui().text->metrics(pixelSize).lineHeight);
    const Color color = ui().color("text", colors::kText);
    for (std::size_t i = 0; i < wrapped.size() && static_cast<int>(i) < lines; ++i) {
        const std::string_view line =
            std::string_view(helpText).substr(wrapped[i].begin, wrapped[i].end - wrapped[i].begin);
        painter.text(line, frame.x + padX, frame.y + padY + lineHeight * static_cast<float>(i), kSmallFont + 2.0f,
                     color);
    }
}

std::vector<std::string> ScreenScene::wrapText(const std::string& source, float widthPixels,
                                               float sizeLogical) const {
    std::vector<std::string> lines;
    if (ui().text == nullptr || source.empty()) {
        return lines;
    }
    const int pixelSize = render::TextRenderer::pixelSizeFor(sizeLogical, m_area.unit);
    for (const render::TextLineRange& range : ui().text->wrap(source, pixelSize, widthPixels)) {
        lines.push_back(source.substr(range.begin, range.end - range.begin));
    }
    return lines;
}

void ScreenScene::drawGold(const UiPainter& painter, const RectF& rect) const {
    const RectF frame = painter.toPixels(rect);
    painter.frame(frame);
    const float padX = painter.px(ui().paddingX());
    const RectF inner{frame.x + padX, frame.y, frame.width - padX * 2.0f, frame.height};
    const std::string unit = currency();
    const float unitWidth = painter.textWidth(unit, kFont);
    painter.textIn(unit, inner, kFont, ui().color("accent", colors::kAccent), render::TextAlign::Right);
    painter.textIn(std::to_string(m_env.state.gold()), {inner.x, inner.y, inner.width - unitWidth - painter.px(10.0f),
                                                        inner.height},
                   kFont, ui().color("text", colors::kText), render::TextAlign::Right);
}

void ScreenScene::drawActor(const UiPainter& painter, int actorId, const RectF& rect, bool compact) const {
    const data::ActorDef* def = db().actor(actorId);
    const gameplay::ActorState* actor = m_env.state.actor(actorId);
    if (def == nullptr || actor == nullptr) {
        return;
    }
    const gameplay::Party rules = party();
    const float inset = painter.px(8.0f);
    float x = rect.x + inset;
    if (!compact) {
        const float size = std::min(rect.height - inset * 2.0f, painter.px(96.0f));
        const render::Texture* portrait =
            !def->portrait.empty() && m_env.image ? m_env.image(def->portrait) : nullptr;
        const RectF box{x, std::round(rect.y + (rect.height - size) / 2.0f), size, size};
        if (portrait != nullptr) {
            painter.image(*portrait, box);
        } else {
            painter.fill(box, {0.2f, 0.22f, 0.3f, 0.6f});
        }
        x += size + painter.px(14.0f);
    }
    const float right = rect.x + rect.width - inset;
    const float width = right - x;
    // Строки: имя и класс, уровень, HP, MP; в компактном виде уровень — в строке имени.
    const int lines = compact ? 3 : 4;
    const float line = (rect.height - inset * 2.0f) / static_cast<float>(lines);
    const auto row = [&](int index) { return RectF{x, rect.y + inset + line * static_cast<float>(index), width, line}; };

    const Color text = ui().color("text", colors::kText);
    const Color muted = ui().color("muted", colors::kMuted);
    const std::string level = term("menu.level", "Ур.") + " " + std::to_string(actor->level);
    painter.textIn(this->text(def->name), row(0), kFont, ui().color("accent", colors::kAccent));
    if (compact) {
        painter.textIn(level, row(0), kSmallFont, text, render::TextAlign::Right);
    } else {
        if (const data::ClassDef* classDef = db().classDef(def->classId)) {
            painter.textIn(this->text(classDef->name), row(0), kSmallFont, muted, render::TextAlign::Right);
        }
        painter.textIn(level, row(1), kSmallFont, text);
        // Состояния — справа в строке уровня.
        const std::vector<int> icons = stateIcons(*actor);
        if (!icons.empty()) {
            const float size = 22.0f;
            const int shown = std::min(4, static_cast<int>(icons.size()));
            const RectF r = row(1);
            const float iconsWidth = painter.px(size + 2.0f) * static_cast<float>(shown);
            drawStateIcons(painter, icons, r.x + r.width - iconsWidth, std::round(r.y + (r.height - painter.px(size)) / 2.0f),
                           size, 4);
        }
    }
    const int hpRow = compact ? 1 : 2;

    const auto bar = [&](int index, std::string_view label, int value, int maximum, Color from, Color to) {
        const RectF r = row(index);
        const float barHeight = std::max(4.0f, painter.px(8.0f));
        painter.gauge({r.x, std::round(r.y + r.height - barHeight - painter.px(2.0f)), r.width, barHeight},
                      maximum > 0 ? static_cast<float>(value) / static_cast<float>(maximum) : 0.0f, from, to);
        const RectF label_{r.x, r.y, r.width, r.height - barHeight};
        painter.textIn(label, label_, kSmallFont - 2.0f, muted);
        painter.textIn(std::to_string(value) + " / " + std::to_string(maximum), label_, kSmallFont - 2.0f, text,
                       render::TextAlign::Right);
    };
    bar(hpRow, "HP", actor->hp, rules.maxHp(*actor), colors::kHpFrom, colors::kHpTo);
    bar(hpRow + 1, "MP", actor->mp, rules.maxMp(*actor), colors::kMpFrom, colors::kMpTo);
}

void ScreenScene::drawStateIcons(const UiPainter& painter, const std::vector<int>& icons, float x, float y,
                                 float sizeLogical, int max) const {
    if (ui().icons == nullptr) {
        return;
    }
    const float step = painter.px(sizeLogical + 2.0f);
    for (std::size_t i = 0; i < icons.size() && static_cast<int>(i) < max; ++i) {
        painter.icon(icons[i], x + step * static_cast<float>(i), y, sizeLogical);
    }
}

std::vector<int> ScreenScene::stateIcons(const gameplay::ActorState& actor) const {
    std::vector<const data::StateDef*> states;
    for (const gameplay::StateInstance& state : actor.states) {
        if (const data::StateDef* def = db().state(state.id); def != nullptr && def->icon >= 0) {
            states.push_back(def);
        }
    }
    std::stable_sort(states.begin(), states.end(),
                     [](const data::StateDef* a, const data::StateDef* b) { return a->priority > b->priority; });
    std::vector<int> icons;
    for (const data::StateDef* def : states) {
        icons.push_back(def->icon);
    }
    return icons;
}

void ScreenScene::drawItemName(const UiPainter& painter, const ItemInfo& info, const RectF& rect, bool enabled) const {
    const float inset = painter.px(8.0f);
    float x = rect.x + inset;
    if (ui().icons != nullptr && info.icon >= 0) {
        const float size = painter.px(kIcon);
        painter.icon(info.icon, x, std::round(rect.y + (rect.height - size) / 2.0f), kIcon);
        x += size + painter.px(10.0f);
    }
    painter.textIn(info.name, {x, rect.y, rect.x + rect.width - x, rect.height}, kFont,
                   enabled ? ui().color("text", colors::kText) : colors::kDisabled);
}

} // namespace rccfrg::ui::detail
