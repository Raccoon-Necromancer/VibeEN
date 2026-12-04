// Группы врагов (M6b, решения 1–3 плана M6b): форма группы — фон боя, музыка, расстановка врагов
// перетаскиванием по фону боя в кадре 1280×720 (те же размеры и места, что в бою: ui::battleFieldRect,
// ui::battleEnemyRect), сводка страниц боевых событий. Сами страницы — в панели «Событие» (вид открытого
// EventTarget::Kind::Troop): вкладки, условия и охват, список команд с палитрой без команд, которые бой
// пропускает.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/editor/battle_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/ui/screens.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

constexpr float kFrameWidth = 1280.0f;
constexpr float kFrameHeight = 720.0f;
constexpr double kDefaultY = 0.85;
constexpr std::string_view kMemberOrder[] = {"enemy", "x", "y"};
constexpr const char* kSpans[] = {"battle", "turn", "moment"};

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);

// Где стоит враг (как разбирает движок: без "x" — поровну по ширине, без "y" — 0.85).
std::pair<double, double> memberPlace(const JsonDocument& member, std::size_t index, std::size_t count) {
    const JsonDocument* x = fieldOf(member, "x");
    const JsonDocument* y = fieldOf(member, "y");
    const double fx = x != nullptr && x->is_number()
                          ? x->get<double>()
                          : (static_cast<double>(index) + 0.5) / static_cast<double>(std::max<std::size_t>(1, count));
    const double fy = y != nullptr && y->is_number() ? y->get<double>() : kDefaultY;
    return {fx, fy};
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Форма группы

bool EditorApp::drawBattleBack(const char* label, JsonDocument& object, const std::string& key,
                               std::span<const std::string_view> order) {
    std::string file = stringOr(object, key);
    if (!imageCombo(label, "assets/battlebacks", file, true, false)) {
        if (file.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("troop.systemBackground"));
        }
        return false;
    }
    if (file.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, file, order);
    }
    return true;
}

std::string EditorApp::enemyImageOf(int enemy) {
    const JsonDocument* enemies = m_project->document(sectionPath(DbSection::Enemies));
    const int index = enemies != nullptr ? recordIndex(*enemies, DbSection::Enemies, enemy) : -1;
    return index < 0 ? std::string() : stringOr((*enemies)["enemies"][static_cast<std::size_t>(index)], "image");
}

std::string EditorApp::enemyNameOf(int enemy) {
    const JsonDocument* enemies = m_project->document(sectionPath(DbSection::Enemies));
    const int index = enemies != nullptr ? recordIndex(*enemies, DbSection::Enemies, enemy) : -1;
    return index < 0 ? "#" + std::to_string(enemy) + " ?"
                     : m_project->text(stringOr((*enemies)["enemies"][static_cast<std::size_t>(index)], "name"));
}

bool EditorApp::drawTroopMembers(JsonDocument& troop, const std::string& key, std::span<const std::string_view> order) {
    (void)order;
    const int troopId = intOr(troop, "id", 0);
    if (!troop.contains(key) || !troop[key].is_array()) {
        troop[key] = JsonDocument::array();
    }
    const JsonDocument before = troop;
    JsonDocument& members = troop[key];
    const std::size_t count = members.size();
    if (m_troopSelection.troop != troopId) {
        m_troopSelection = {troopId, 0};
        m_troopDrag = {};
    }
    m_troopSelection.member = std::clamp(m_troopSelection.member, 0, std::max(0, static_cast<int>(count) - 1));

    // Кадр 1280×720: фон группы (иначе — «Фон боя» системы), поле боя, враги — как в бою.
    const float width = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 34.0f);
    const float scale = width / kFrameWidth;
    const ImVec2 size(width, kFrameHeight * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##placement", size);
    // Щелчок по кадру даёт ему фокус клавиатуры: стрелки, Tab и Esc — его (решение 8 плана M6c).
    const bool focused = frameKeyFocus();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    const bool released = ImGui::IsItemDeactivated();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    draw.PushClipRect(origin, end, true);
    draw.AddRectFilled(origin, end, IM_COL32(10, 13, 20, 255));
    std::string background = stringOr(troop, "background");
    if (background.empty()) {
        background = m_project->game().database.system.battle.background;
    }
    if (!background.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(background); texture) {
            const auto w = static_cast<float>(texture.value->width);
            const auto h = static_cast<float>(texture.value->height);
            if (w > 0.0f && h > 0.0f) {
                const float cover = std::max(kFrameWidth / w, kFrameHeight / h);
                const float u = (1.0f - kFrameWidth / cover / w) / 2.0f;
                const float v = (1.0f - kFrameHeight / cover / h) / 2.0f;
                draw.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))), origin,
                              end, ImVec2(u, v), ImVec2(1.0f - u, 1.0f - v));
            }
        }
    }
    const render::RectF field = ui::battleFieldRect(kFrameWidth, kFrameHeight, 1);
    const auto toScreen = [&](float x, float y) { return ImVec2(origin.x + x * scale, origin.y + y * scale); };
    draw.AddRect(toScreen(field.x, field.y), toScreen(field.x + field.width, field.y + field.height),
                 IM_COL32(255, 255, 255, 40));

    // Места врагов (перетаскиваемый — по месту под мышью) и их прямоугольники в кадре.
    struct Placed {
        double x = 0.5;
        double y = kDefaultY;
        render::RectF rect;
        const render::Texture* texture = nullptr;
    };
    std::vector<Placed> placed(count);
    std::vector<render::Texture> textures(count);
    for (std::size_t i = 0; i < count; ++i) {
        Placed& p = placed[i];
        std::tie(p.x, p.y) = memberPlace(members[i], i, count);
        if (m_troopDrag.active && m_troopDrag.member == static_cast<int>(i)) {
            p.x = m_troopDrag.x;
            p.y = m_troopDrag.y;
        }
        int w = 0;
        int h = 0;
        if (const std::string image = enemyImageOf(intOr(members[i], "enemy", 0)); !image.empty()) {
            if (const data::LoadResult<render::Texture> texture = m_resources->texture(image); texture) {
                textures[i] = *texture.value;
                p.texture = &textures[i];
                w = texture.value->width;
                h = texture.value->height;
            }
        }
        p.rect = ui::battleEnemyRect(field, kFrameHeight, p.x, p.y, w, h);
    }
    // Мышь в кадре: нажатие — выбрать врага (верхнего под мышью) и начать перетаскивание.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float mx = (mouse.x - origin.x) / scale;
    const float my = (mouse.y - origin.y) / scale;
    if (activated) {
        for (std::size_t i = count; i-- > 0;) {
            const render::RectF& r = placed[i].rect;
            if (mx >= r.x && mx <= r.x + r.width && my >= r.y && my <= r.y + r.height) {
                m_troopSelection.member = static_cast<int>(i);
                const float ax = field.x + field.width * static_cast<float>(placed[i].x);
                const float ay = field.y + field.height * static_cast<float>(placed[i].y);
                m_troopDrag = {true, static_cast<int>(i), mx - ax, my - ay, placed[i].x, placed[i].y};
                break;
            }
        }
    }
    if (m_troopDrag.active && active) {
        m_troopDrag.x = roundFraction((mx - m_troopDrag.grabX - field.x) / field.width);
        m_troopDrag.y = roundFraction((my - m_troopDrag.grabY - field.y) / field.height);
    }
    bool moved = false;
    double movedX = 0.0;
    double movedY = 0.0;
    int movedMember = -1;
    if (m_troopDrag.active && released) {
        // Отпустили — место пишется в данные одним шагом истории.
        movedMember = m_troopDrag.member;
        movedX = m_troopDrag.x;
        movedY = m_troopDrag.y;
        moved = true;
        m_troopDrag = {};
    }
    // Кадр с фокусом: стрелки двигают выбранного врага на 0,01 (с Shift — на 0,05), Tab — следующий
    // враг (Shift+Tab — предыдущий). Серия нажатий у одного врага — один шаг истории.
    if (focused && !m_troopDrag.active && count > 0) {
        const bool shift = ImGui::GetIO().KeyShift;
        if (frameKeyPressed(ImGuiKey_Tab)) {
            const int n = static_cast<int>(count);
            m_troopSelection.member = (m_troopSelection.member + (shift ? n - 1 : 1)) % n;
        }
        const double step = shift ? 0.05 : 0.01;
        double dx = 0.0;
        double dy = 0.0;
        dx -= frameKeyPressed(ImGuiKey_LeftArrow) ? step : 0.0;
        dx += frameKeyPressed(ImGuiKey_RightArrow) ? step : 0.0;
        dy -= frameKeyPressed(ImGuiKey_UpArrow) ? step : 0.0;
        dy += frameKeyPressed(ImGuiKey_DownArrow) ? step : 0.0;
        if (dx != 0.0 || dy != 0.0) {
            const auto index = static_cast<std::size_t>(m_troopSelection.member);
            movedMember = m_troopSelection.member;
            movedX = roundFraction(placed[index].x + dx);
            movedY = roundFraction(placed[index].y + dy);
            moved = true;
            m_historySeries = "troop/" + std::to_string(troopId) + "/" + std::to_string(movedMember) + "/" +
                              std::to_string(m_keyFocus.series);
        }
    }
    // Враги: изображения, номер и имя; выбранный — в рамке.
    for (std::size_t i = 0; i < count; ++i) {
        const Placed& p = placed[i];
        const ImVec2 a = toScreen(p.rect.x, p.rect.y);
        const ImVec2 b = toScreen(p.rect.x + p.rect.width, p.rect.y + p.rect.height);
        if (p.texture != nullptr) {
            draw.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*p.texture))), a, b);
        } else {
            draw.AddRectFilled(a, b, IM_COL32(80, 80, 90, 160));
        }
        const bool selected = static_cast<int>(i) == m_troopSelection.member;
        draw.AddRect(a, b, selected ? IM_COL32(255, 210, 90, 255) : IM_COL32(255, 255, 255, 50), 0.0f,
                     selected ? 2.0f : 1.0f);
        const std::string tag = std::to_string(i + 1) + " " + enemyNameOf(intOr(members[i], "enemy", 0));
        const ImVec2 text = ImGui::CalcTextSize(tag.c_str());
        const ImVec2 at((a.x + b.x - text.x) / 2.0f, std::max(origin.y, b.y + 2.0f));
        draw.AddRectFilled(ImVec2(at.x - 3.0f, at.y), ImVec2(at.x + text.x + 3.0f, at.y + text.y),
                           IM_COL32(0, 0, 0, 150));
        draw.AddText(at, selected ? IM_COL32(255, 220, 120, 255) : IM_COL32(235, 235, 235, 255), tag.c_str());
    }
    draw.PopClipRect();
    draw.AddRect(origin, end, IM_COL32(255, 255, 255, 60));
    if (focused) {
        drawFocusRing(draw, origin, end);
    }
    if (moved && movedMember >= 0 && static_cast<std::size_t>(movedMember) < count) {
        JsonDocument& member = members[static_cast<std::size_t>(movedMember)];
        setOrdered(member, "x", movedX, kMemberOrder);
        if (std::abs(movedY - kDefaultY) < 1e-9) {
            member.erase("y");
        } else {
            setOrdered(member, "y", movedY, kMemberOrder);
        }
    }
    hintText(tr("troop.placementHint"));

    // Список врагов: враг БД, x и y, номер (◀ ▶ — с переписыванием ссылок страниц), убрать.
    std::optional<std::pair<std::size_t, std::size_t>> swap;
    std::optional<std::size_t> remove;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg;
    if (count > 0 && ImGui::BeginTable("members", 5, kFlags)) {
        ImGui::TableSetupColumn(tr("troop.colNumber"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 1.6f);
        ImGui::TableSetupColumn(tr("troop.enemy"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("x", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
        ImGui::TableSetupColumn("y", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
        ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < count; ++i) {
            JsonDocument& member = members[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(std::to_string(i + 1).c_str(), static_cast<int>(i) == m_troopSelection.member)) {
                m_troopSelection.member = static_cast<int>(i);
            }
            ImGui::TableNextColumn();
            int enemy = intOr(member, "enemy", 1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (dbRecordCombo("##enemy", DbSection::Enemies, enemy, false)) {
                setOrdered(member, "enemy", enemy, kMemberOrder);
            }
            const auto [x, y] = memberPlace(member, i, count);
            ImGui::TableNextColumn();
            double value = x;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (doubleField("##x", x, value)) {
                setOrdered(member, "x", roundFraction(value), kMemberOrder);
            }
            ImGui::TableNextColumn();
            value = y;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (doubleField("##y", y, value)) {
                setOrdered(member, "y", roundFraction(value), kMemberOrder);
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::ArrowButton("##up", ImGuiDir_Left)) {
                swap = std::make_pair(i, i - 1);
            }
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::BeginDisabled(i + 1 >= count);
            if (ImGui::ArrowButton("##down", ImGuiDir_Right)) {
                swap = std::make_pair(i, i + 1);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", tr("troop.orderHint"));
            }
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::BeginDisabled(count <= 1);
            if (removeButton()) {
                remove = i;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                const int refs = troopEnemyRefs(troop, static_cast<int>(i));
                ImGui::SetTooltip("%s", count <= 1 ? tr("troop.lastEnemy")
                                        : refs > 0 ? trf("troop.removeRefs", std::to_string(refs)).c_str()
                                                   : tr("troop.remove"));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (swap) {
        swapTroopMembers(troop, swap->first, swap->second);
        m_troopSelection.member = static_cast<int>(swap->second);
    }
    if (remove) {
        removeTroopMember(troop, *remove);
    }
    ImGui::BeginDisabled(troop[key].size() >= kMaxTroopMembers);
    if (ImGui::SmallButton(tr("troop.addEnemy"))) {
        // Тот же враг, что выбранный (или первый враг БД) — его легко сменить в списке.
        int enemy = 0;
        if (!troop[key].empty()) {
            enemy = intOr(troop[key][static_cast<std::size_t>(m_troopSelection.member)], "enemy", 0);
        }
        if (enemy <= 0) {
            const std::vector<std::pair<int, std::string>>& enemies = dbRecords(DbSection::Enemies);
            enemy = enemies.empty() ? 1 : enemies.front().first;
        }
        const int added = addTroopMember(troop, enemy);
        if (added >= 0) {
            m_troopSelection.member = added;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("troop.spread"))) {
        spreadTroopMembers(troop);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("troop.spreadHint"));
    }
    return troop != before;
}

std::string EditorApp::troopConditionSummary(const JsonDocument& conditions, const JsonDocument& troop) {
    std::vector<std::string> parts;
    if (const JsonDocument* turn = fieldOf(conditions, "turn"); turn != nullptr && turn->is_object()) {
        const int a = intOr(*turn, "a", 1);
        const int b = intOr(*turn, "b", 0);
        parts.push_back(b == 0 ? trf("db.condSumTurn", std::to_string(a))
                               : trf("db.condSumTurnEvery", std::to_string(a), std::to_string(b)));
    }
    if (const JsonDocument* hp = fieldOf(conditions, "enemyHp"); hp != nullptr && hp->is_object()) {
        const int enemy = intOr(*hp, "enemy", 0);
        std::string name = std::to_string(enemy + 1);
        if (const JsonDocument* members = fieldOf(troop, "members");
            members != nullptr && members->is_array() && enemy >= 0 &&
            static_cast<std::size_t>(enemy) < members->size()) {
            name += " " + enemyNameOf(intOr((*members)[static_cast<std::size_t>(enemy)], "enemy", 0));
        }
        parts.push_back(trf("troop.sumEnemyHp", name, std::to_string(intOr(*hp, "max", 100))));
    }
    if (const JsonDocument* hp = fieldOf(conditions, "actorHp"); hp != nullptr && hp->is_object()) {
        parts.push_back(trf("troop.sumActorHp", dbRecordName(DbSection::Actors, intOr(*hp, "actor", 1)),
                            std::to_string(intOr(*hp, "max", 100))));
    }
    if (const JsonDocument* sw = fieldOf(conditions, "switch")) {
        parts.push_back(trf("db.condSumSwitch", switchLabel(*sw, summaryContext())));
    }
    std::string text;
    for (const std::string& part : parts) {
        text += (text.empty() ? "" : ", ") + part;
    }
    return text;
}

bool EditorApp::drawTroopPages(JsonDocument& troop, const std::string& key, std::span<const std::string_view> order) {
    const int troopId = intOr(troop, "id", 0);
    const JsonDocument pages = troop.value(key, JsonDocument::array());
    bool changed = false;
    if (!pages.is_array() || pages.empty()) {
        hintText(tr("troop.noPages"));
    } else {
        for (std::size_t i = 0; i < pages.size(); ++i) {
            const JsonDocument& page = pages[i];
            const JsonDocument conditions = valueOr(page, "conditions", JsonDocument::object());
            const std::string summary = troopConditionSummary(conditions, troop);
            const std::string span = tr(("value.span." + stringOr(page, "span", "battle")).c_str());
            const JsonDocument* commands = fieldOf(page, "commands");
            const std::size_t count = commands != nullptr && commands->is_array() ? commands->size() : 0;
            std::string line = trf("troop.pageLine", std::to_string(i + 1),
                                   summary.empty() ? std::string(tr("troop.noConditions")) : summary, span) +
                               " · " + trf("troop.commandCount", std::to_string(count));
            ImGui::PushID(static_cast<int>(i));
            if (summary.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            }
            if (ImGui::Selectable(line.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                openTroopEvents(troopId, static_cast<int>(i));
            }
            if (summary.empty()) {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr(summary.empty() ? "troop.noConditionsHint" : "troop.pageHint"));
            }
            ImGui::PopID();
        }
    }
    if (ImGui::Button(tr("troop.openEvents"))) {
        openTroopEvents(troopId, 0);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("page.new"))) {
        JsonDocument list = pages.is_array() ? pages : JsonDocument::array();
        list.push_back(newTroopPage());
        setOrdered(troop, key, std::move(list), order);
        changed = true;
        openTroopEvents(troopId, static_cast<int>(pages.is_array() ? pages.size() : 0));
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Боевые события в панели «Событие»

void EditorApp::openTroopEvents(int troop, int page) {
    m_event = {EventTarget::Kind::Troop, {}, troop, std::max(0, page)};
    m_showEvent = true;
    m_focusEvent = 3;
    m_selectPage = true;
    m_commandSelection = {};
    m_commandCursor = -1;
}

void EditorApp::drawTroopEvents(const std::string& path, const JsonPointer& root, const JsonDocument& troop,
                                const std::string& errorPath) {
    const std::string troopLabel =
        recordLabel(troop, [this](std::string_view value) { return m_project->text(value); });
    ImGui::TextUnformatted(trf("troop.eventsTitle", troopLabel).c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("troop.toForm"))) {
        openDatabase(DbSection::Troops, m_event.id);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("db.testBattle"))) {
        openTestBattle(m_event.id);
    }
    const std::string label = trf("history.troopEvents", troopLabel);
    const auto edit = [&](auto&& change) {
        editDocument(path, label, [&](JsonDocument& document) {
            if (JsonDocument* target = resolve(document, root)) {
                change(*target);
            }
        });
    };
    const auto pagesOf = [&](JsonDocument& target) -> JsonDocument& {
        if (!target.contains("pages") || !target["pages"].is_array()) {
            setRecordField(target, DbSection::Troops, "pages", JsonDocument::array());
        }
        return target["pages"];
    };
    const JsonDocument* pagesValue = fieldOf(troop, "pages");
    const std::size_t pages = pagesValue != nullptr && pagesValue->is_array() ? pagesValue->size() : 0;
    if (ImGui::BeginTabBar("troopPages", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (std::size_t i = 0; i < pages; ++i) {
            const std::string name = std::to_string(i + 1) + "###page" + std::to_string(i);
            const ImGuiTabItemFlags flags = static_cast<int>(i) == m_event.page && m_selectPage
                                                ? ImGuiTabItemFlags_SetSelected
                                                : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(name.c_str(), nullptr, flags)) {
                if (m_event.page != static_cast<int>(i) && !m_selectPage) {
                    m_event.page = static_cast<int>(i);
                    m_commandSelection = {};
                    m_commandCursor = -1;
                }
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    m_selectPage = false;
    const auto page = static_cast<std::size_t>(m_event.page);
    // Правка страниц меняет документ: pagesValue и pages выше — от прежнего, и до следующего кадра страница
    // не рисуется (раньше после удаления последней страницы читался освобождённый массив).
    bool pagesEdited = false;
    if (ImGui::SmallButton(tr("page.new"))) {
        pagesEdited = true;
        edit([&](JsonDocument& target) {
            JsonDocument& list = pagesOf(target);
            list.insert(list.begin() + static_cast<std::ptrdiff_t>(std::min(page + 1, list.size())), newTroopPage());
        });
        m_event.page = pages == 0 ? 0 : static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::BeginDisabled(pages == 0);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("page.copy"))) {
        pagesEdited = true;
        const JsonDocument copy = (*pagesValue)[page];
        edit([&](JsonDocument& target) {
            JsonDocument& list = pagesOf(target);
            list.insert(list.begin() + static_cast<std::ptrdiff_t>(std::min(page + 1, list.size())), copy);
        });
        m_event.page = static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("page.delete"))) {
        pagesEdited = true;
        // У группы страниц может не остаться совсем — тогда боевых событий нет.
        edit([&](JsonDocument& target) {
            JsonDocument& list = pagesOf(target);
            if (page < list.size()) {
                list.erase(page);
            }
            if (list.empty()) {
                target.erase("pages");
            }
        });
        m_event.page = std::max(0, static_cast<int>(page) - 1);
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(page == 0 || pages == 0);
    if (ImGui::ArrowButton("##pageLeft", ImGuiDir_Left)) {
        pagesEdited = true;
        edit([&](JsonDocument& target) { movePage(target, page, -1); });
        m_event.page = static_cast<int>(page) - 1;
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(page + 1 >= pages);
    if (ImGui::ArrowButton("##pageRight", ImGuiDir_Right)) {
        pagesEdited = true;
        edit([&](JsonDocument& target) { movePage(target, page, 1); });
        m_event.page = static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    if (pagesEdited) {
        return;
    }
    if (pages == 0) {
        hintText(tr("troop.noPages"));
        return;
    }
    const JsonDocument& pageValue = (*pagesValue)[page];
    const JsonPointer pagePointer = root / "pages" / page;
    m_listBattle = true;
    const float width = ImGui::GetContentRegionAvail().x;
    if (width >= ImGui::GetFontSize() * 46.0f) {
        ImGui::BeginChild("page", ImVec2(ImGui::GetFontSize() * 21.0f, 0), ImGuiChildFlags_ResizeX);
        drawTroopPageSettings(path, troop, pageValue, pagePointer);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("commands", ImVec2(0, 0));
        drawCommandList(path, pagePointer / "commands", errorPath);
        ImGui::EndChild();
    } else {
        ImGui::BeginChild("page", ImVec2(0, ImGui::GetContentRegionAvail().y * 0.45f), ImGuiChildFlags_ResizeY);
        drawTroopPageSettings(path, troop, pageValue, pagePointer);
        ImGui::EndChild();
        drawCommandList(path, pagePointer / "commands", errorPath);
    }
}

void EditorApp::drawTroopPageSettings(const std::string& path, const JsonDocument& troop, const JsonDocument& page,
                                      const JsonPointer& pagePointer) {
    const std::string label =
        trf("history.troopEvents", recordLabel(troop, [this](std::string_view v) { return m_project->text(v); }));
    const auto edit = [&](auto&& change) {
        editDocument(path, label, [&](JsonDocument& document) {
            if (JsonDocument* target = resolve(document, pagePointer)) {
                change(*target);
            }
        });
    };
    if (ImGui::CollapsingHeader(tr("page.conditions"), ImGuiTreeNodeFlags_DefaultOpen)) {
        JsonDocument conditions = valueOr(page, "conditions", JsonDocument::object());
        if (!conditions.is_object()) {
            conditions = JsonDocument::object();
        }
        const JsonDocument before = conditions;
        const std::span<const std::string_view> order = troopConditionKeyOrder();
        const float numberWidth = ImGui::GetFontSize() * 3.5f;
        const auto field = [this](const char* l, int c, int& r) { return intField(l, c, r, 0); };
        // Ход: a, a + b, a + 2b…
        bool turnOn = conditions.contains("turn");
        if (ImGui::Checkbox(tr("db.condTurn"), &turnOn)) {
            if (turnOn) {
                setOrdered(conditions, "turn", JsonDocument::object({{"a", 1}}), order);
            } else {
                conditions.erase("turn");
            }
        }
        if (turnOn && conditions.contains("turn")) {
            JsonDocument turn = conditions["turn"].is_object() ? conditions["turn"] : JsonDocument::object({{"a", 1}});
            ImGui::Indent();
            int a = intOr(turn, "a", 1);
            ImGui::SetNextItemWidth(numberWidth);
            if (field("##a", a, a)) {
                setOrdered(turn, "a", std::clamp(a, 0, 9999), turnKeyOrder());
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("+");
            ImGui::SameLine();
            int b = intOr(turn, "b", 0);
            ImGui::SetNextItemWidth(numberWidth);
            if (field("##b", b, b)) {
                b = std::clamp(b, 0, 9999);
                if (b == 0) {
                    turn.erase("b");
                } else {
                    setOrdered(turn, "b", b, turnKeyOrder());
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("× n");
            helpMarker(tr("db.condTurnHint"));
            conditions["turn"] = std::move(turn);
            ImGui::Unindent();
        }
        // HP врага группы (номер — с 1 в списке, с 0 в данных).
        bool enemyOn = conditions.contains("enemyHp");
        if (ImGui::Checkbox(tr("troop.condEnemyHp"), &enemyOn)) {
            if (enemyOn) {
                setOrdered(conditions, "enemyHp", JsonDocument::object({{"enemy", 0}, {"max", 50}}), order);
            } else {
                conditions.erase("enemyHp");
            }
        }
        if (enemyOn && conditions.contains("enemyHp")) {
            JsonDocument hp =
                conditions["enemyHp"].is_object() ? conditions["enemyHp"] : JsonDocument::object({{"enemy", 0}});
            ImGui::Indent();
            const int enemy = intOr(hp, "enemy", 0);
            const JsonDocument* members = fieldOf(troop, "members");
            const std::size_t count = members != nullptr && members->is_array() ? members->size() : 0;
            const auto memberLabel = [&](int index) {
                return index >= 0 && static_cast<std::size_t>(index) < count
                           ? std::to_string(index + 1) + " " +
                                 enemyNameOf(intOr((*members)[static_cast<std::size_t>(index)], "enemy", 0))
                           : std::to_string(index + 1) + " ?";
            };
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
            if (ImGui::BeginCombo("##enemy", memberLabel(enemy).c_str())) {
                for (std::size_t i = 0; i < count; ++i) {
                    if (ImGui::Selectable(memberLabel(static_cast<int>(i)).c_str(), static_cast<int>(i) == enemy)) {
                        hp["enemy"] = static_cast<int>(i);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(tr("troop.hpNoMore"));
            ImGui::SameLine();
            int max = intOr(hp, "max", 100);
            ImGui::SetNextItemWidth(numberWidth);
            if (field("##max", max, max)) {
                setOrdered(hp, "max", std::clamp(max, 0, 100), std::span<const std::string_view>{});
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("%");
            conditions["enemyHp"] = std::move(hp);
            ImGui::Unindent();
        }
        // HP персонажа партии.
        bool actorOn = conditions.contains("actorHp");
        if (ImGui::Checkbox(tr("troop.condActorHp"), &actorOn)) {
            if (actorOn) {
                const std::vector<std::pair<int, std::string>>& actors = dbRecords(DbSection::Actors);
                setOrdered(conditions, "actorHp",
                           JsonDocument::object({{"actor", actors.empty() ? 1 : actors.front().first}, {"max", 50}}),
                           order);
            } else {
                conditions.erase("actorHp");
            }
        }
        if (actorOn && conditions.contains("actorHp")) {
            JsonDocument hp =
                conditions["actorHp"].is_object() ? conditions["actorHp"] : JsonDocument::object({{"actor", 1}});
            ImGui::Indent();
            int actor = intOr(hp, "actor", 1);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
            if (dbRecordCombo("##actor", DbSection::Actors, actor, false)) {
                hp["actor"] = actor;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(tr("troop.hpNoMore"));
            ImGui::SameLine();
            int max = intOr(hp, "max", 100);
            ImGui::SetNextItemWidth(numberWidth);
            if (field("##actorMax", max, max)) {
                setOrdered(hp, "max", std::clamp(max, 0, 100), std::span<const std::string_view>{});
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("%");
            conditions["actorHp"] = std::move(hp);
            ImGui::Unindent();
        }
        // Переключатель включён.
        bool switchOn = conditions.contains("switch");
        if (ImGui::Checkbox(tr("db.condSwitch"), &switchOn)) {
            if (switchOn) {
                setOrdered(conditions, "switch", 1, order);
            } else {
                conditions.erase("switch");
            }
        }
        if (switchOn && conditions.contains("switch")) {
            ImGui::Indent();
            JsonDocument value = conditions["switch"];
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
            if (switchCombo("##switch", value)) {
                conditions["switch"] = std::move(value);
            }
            ImGui::Unindent();
        }
        if (conditions.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            ImGui::TextWrapped("%s", tr("troop.noConditionsHint"));
            ImGui::PopStyleColor();
        }
        if (conditions != before) {
            edit([&](JsonDocument& target) {
                if (conditions.empty()) {
                    target.erase("conditions");
                } else {
                    setOrdered(target, "conditions", conditions, troopPageKeyOrder());
                }
            });
        }
    }
    if (ImGui::CollapsingHeader(tr("troop.span"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const std::string span = stringOr(page, "span", "battle");
        for (const char* value : kSpans) {
            const std::string key = std::string("value.span.") + value;
            if (ImGui::RadioButton(tr(key.c_str()), span == value) && span != value) {
                edit([&](JsonDocument& target) {
                    if (std::string_view(value) == "battle") {
                        target.erase("span");
                    } else {
                        setOrdered(target, "span", value, troopPageKeyOrder());
                    }
                });
            }
        }
        hintText(tr("troop.spanHint"));
    }
}

} // namespace rccfrg::editor
