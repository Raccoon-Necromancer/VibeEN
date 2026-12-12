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
        return m_rect;
    }
    const float padX = std::round(screen.ui().paddingX() / 2.0f);
    const float padY = screen.ui().paddingY();
    return {m_rect.x + padX, m_rect.y + padY, m_rect.width - padX * 2.0f, m_rect.height - padY * 2.0f};
}

ListResult ListWindow::update(ScreenScene& screen, bool active) {
    const ListResult result = m_list.update(screen.input(), active);
    if (result.moved) {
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
        if (showCursor && i == m_list.index()) {
            painter.cursor(*item, screen.pulse(), !active);
        }
        drawItem(i, *item);
    }
    if (!m_scrollable) {
        return;
    }
    // Стрелки прокрутки посередине верхнего и нижнего края окна — список длиннее, чем видно.
    const RectF rect = painter.toPixels(m_rect);
    const float inset = painter.px(m_framed ? screen.ui().paddingY() / 2.0f : 8.0f);
    const float centerX = std::round(rect.x + rect.width / 2.0f);
    if (m_list.canScrollUp()) {
        painter.arrow(centerX, rect.y + inset, 16.0f, true);
    }
    if (m_list.canScrollDown()) {
        painter.arrow(centerX, rect.y + rect.height - inset, 16.0f, false);
    }
}

// --- подсказки (M16e) ---

void Page::hints(const ScreenScene& screen, std::vector<HintItem>& out) const {
    out.push_back(hint(screen, input::Action::Ok, "hint.select", "Выбрать"));
    out.push_back(hint(screen, input::Action::Cancel, "hint.back", "Назад"));
}

HintItem hint(const ScreenScene& screen, input::Action action, std::string_view key, std::string_view fallback) {
    return {{input::actionId(action)}, screen.term(key, fallback)};
}

HintItem hint(const ScreenScene& screen, std::initializer_list<input::Action> actions, std::string_view key,
              std::string_view fallback) {
    HintItem item;
    for (const input::Action action : actions) {
        item.actions.push_back(input::actionId(action));
    }
    item.label = screen.term(key, fallback);
    return item;
}

// --- ScreenScene ---

void ScreenScene::start() {
    m_inputContext.enter(m_env.ui.input, m_inputContextKind);
    onStart();
}

void ScreenScene::stop() {
    m_inputContext.leave();
}

void ScreenScene::update() {
    checkBackdrop();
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
    Page* top = m_pages.back().get();
    if (m_closeOnMenu && !top->blocksMenu() && input().isTriggered(input::Action::Menu)) {
        playCancel();
        close();
        return;
    }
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

ScreenScene::~ScreenScene() {
    if (m_backdrop && m_env.snapshots != nullptr) {
        m_env.snapshots->release();
    }
}

void ScreenScene::checkBackdrop() {
    if (m_backdropChecked) {
        return;
    }
    m_backdropChecked = true;
    if (!m_opaque && m_env.snapshots != nullptr) {
        m_env.snapshots->acquire();
        m_backdrop = true;
    }
}

bool ScreenScene::backdropShown() const noexcept {
    return m_backdrop && m_env.snapshots->ready();
}

void ScreenScene::draw(render::Renderer& renderer, double /*alpha*/) {
    checkBackdrop();
    if (isOpaque()) {
        // Под непрозрачным экраном (титул, фон-снимок) нет карты, которая начала бы проход интерфейса.
        renderer.beginUi();
    }
    m_area = ui().area(renderer.viewport());
    // Строка подсказок (M16e) — полоса внизу области: страницы раскладываются над ней. Видна ли — по настройке игрока
    // (не по устройству): раскладка окон и число строк списков от устройства не зависят.
    const bool hintBar = m_hintBar && ui().prompts != nullptr && ui().prompts->barVisible() && m_area.unit > 0.0f;
    float hintBarHeight = 0.0f;
    if (hintBar) {
        hintBarHeight = std::round(kHintBarHeight * m_area.unit);
        m_area.height = std::max(0.0f, m_area.height - hintBarHeight);
    }
    m_drawn = true;
    m_keyboardTop.reset();
    if (ui().metrics != nullptr && ui().metrics->screenKeyboardTop && m_area.unit > 0.0f) {
        // Верх клавиатуры — в пикселях окна, проход UI — от угла области вывода.
        const auto top = static_cast<float>(*ui().metrics->screenKeyboardTop - renderer.viewport().output.y);
        m_keyboardTop = (top - m_area.y) / m_area.unit;
    }
    m_padGap.reset();
    const input::Input& in = ui().input;
    if (in.virtualPadVisible() && m_area.unit > 0.0f) {
        // Круги — в пикселях окна: слева от середины окна — крестовина, справа — кнопки («≡» — вверху, не мешает).
        const render::PixelRect& output = renderer.viewport().output;
        const float middle = static_cast<float>(output.x) + static_cast<float>(output.width) / 2.0f;
        float left = 0.0f;
        float right = m_area.logicalWidth();
        for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
            const input::PadCircle& circle = in.virtualPadLayout()[i];
            if (circle.radius <= 0.0f || static_cast<input::PadElement>(i) == input::PadElement::Menu) {
                continue;
            }
            const auto toLogical = [&](float x) { return (x - static_cast<float>(output.x) - m_area.x) / m_area.unit; };
            if (circle.x < middle) {
                left = std::max(left, toLogical(circle.x + circle.radius));
            } else {
                right = std::min(right, toLogical(circle.x - circle.radius));
            }
        }
        m_padGap = std::make_pair(left, right);
    }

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
    for (std::size_t i = first; i < m_pages.size(); ++i) {
        if (i > first) {
            // Окно поверх страницы: страница под ним приглушается, чтобы окно читалось.
            renderer.drawRect({m_area.x, m_area.y, m_area.width, m_area.height},
                              {0.02f, 0.03f, 0.06f, 0.45f * opacity});
        }
        m_pages[i]->draw(painter, *this);
    }
    if (hintBar && !m_closing) {
        std::vector<HintItem> items;
        m_pages.back()->hints(*this, items);
        // Пункты — между крестовиной и кнопками экранного геймпада, если он виден; от края — отступ окон.
        const float margin = std::round(kMargin * m_area.unit);
        float left = m_area.x + margin;
        float right = m_area.x + m_area.width - margin;
        if (m_padGap) {
            left = std::max(left, m_area.x + m_padGap->first * m_area.unit + margin);
            right = std::min(right, m_area.x + m_padGap->second * m_area.unit - margin);
        }
        const std::vector<HintEntry> entries = hintEntries(*ui().prompts, ui().input, items);
        (void)drawHintBar(renderer, ui().text, *ui().prompts, entries,
                          {left, m_area.y + m_area.height, right - left, hintBarHeight}, m_area.unit, opacity);
    }
}

void ScreenScene::drawBackground(render::Renderer& renderer, float opacity) {
    const render::Viewport& viewport = renderer.viewport();
    const RectF output{0.0f, 0.0f, static_cast<float>(viewport.output.width),
                       static_cast<float>(viewport.output.height)};
    if (backdropShown()) {
        // Снимок карты, поверх — размытый с прозрачностью открытия: открытие и закрытие — плавная смена резкого
        // и размытого, карта под экраном не рисуется.
        const Snapshots& shots = *m_env.snapshots;
        const auto whole = [](const render::Texture& texture) {
            return RectF{0.0f, 0.0f, static_cast<float>(texture.width), static_cast<float>(texture.height)};
        };
        renderer.drawRect(output, {0.0f, 0.0f, 0.0f, 1.0f});
        if (const render::Texture* sharp = shots.sharp()) {
            renderer.drawSprite(*sharp, whole(*sharp), output);
        }
        if (const render::Texture* blurred = shots.blurred()) {
            renderer.drawSprite(*blurred, whole(*blurred), output, {1.0f, 1.0f, 1.0f, opacity});
        }
        renderer.drawRect(output, {0.02f, 0.03f, 0.06f, 0.35f * opacity});
        return;
    }
    // Карта под экраном темнеет.
    renderer.drawRect(output, {0.02f, 0.03f, 0.06f, 0.5f * opacity});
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

ListGeometry ScreenScene::geometry(const RectF& contentLogical, float rowHeightLogical) const {
    ListGeometry geometry;
    geometry.content = toPixels(contentLogical);
    geometry.rowHeight = rowHeightLogical * m_area.unit;
    return geometry;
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
    return gameplay::actorDisplayName(m_env.state, db(), actorId, [this](std::string_view name) { return text(name); });
}

void ScreenScene::drawBacking(const UiPainter& painter, const RectF& rect) const {
    const float inset = 4.0f;
    painter.fill(
        painter.toPixels({rect.x + inset, rect.y + inset, rect.width - inset * 2.0f, rect.height - inset * 2.0f}),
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

std::vector<std::string> ScreenScene::wrapText(const std::string& source, float widthPixels, float sizeLogical) const {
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
    painter.textIn(std::to_string(m_env.state.gold()),
                   {inner.x, inner.y, inner.width - unitWidth - painter.px(10.0f), inner.height}, kFont,
                   ui().color("text", colors::kText), render::TextAlign::Right);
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
        const render::Texture* portrait = !def->portrait.empty() && m_env.image ? m_env.image(def->portrait) : nullptr;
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
    const auto row = [&](int index) {
        return RectF{x, rect.y + inset + line * static_cast<float>(index), width, line};
    };

    const Color text = ui().color("text", colors::kText);
    const Color muted = ui().color("muted", colors::kMuted);
    const std::string level = term("menu.level", "Ур.") + " " + std::to_string(actor->level);
    painter.textIn(actorName(actorId), row(0), kFont, ui().color("accent", colors::kAccent));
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
            drawStateIcons(painter, icons, r.x + r.width - iconsWidth,
                           std::round(r.y + (r.height - painter.px(size)) / 2.0f), size, 4);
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
    icons.reserve(states.size());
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
