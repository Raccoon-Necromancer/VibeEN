// «Вид → Освещение и тени» (шаг M13d): свет и тени движка (gameplay::MapLighting — тот же, что у MapScene) в окне карты
// в час ползунка, без плейтеста. Источники — тайлы со светом, свет первых страниц событий (и их тайлов); тени —
// персонажи событий с флажком «тень» и тенетайлы (доработка M13d), от солнца и от источников. Цели (маска теней,
// атлас теней от источников и карта освещения) рисуются до прохода интерфейса (renderLightingPreview), на мир
// накладываются в drawMapWorld — в окне карты и в цели «Вида → Тон экрана». Качество — высокое: полное разрешение и
// мягкие тени.
//
// Здесь же — время суток «Системы» (drawDayTime): поля блока "time" («Геймплей → Время суток») или кривая суток
// ключами и полоса суток («Графика → Освещение и сутки», M14a).

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace rccfrg::editor {

namespace {

std::string clockText(int minute) {
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", minute / 60, minute % 60);
    return text;
}

ImU32 ambientColor(const data::DaySample& sample) {
    const auto byte = [](float channel) {
        return static_cast<int>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
    };
    return IM_COL32(byte(sample.red), byte(sample.green), byte(sample.blue), 255);
}

} // namespace

void EditorApp::setLightingPreview(std::string_view option) {
    // "Ч:ММ" (или "Ч") — час предпросмотра; окно меню включено.
    int hour = 12;
    int minute = 0;
    std::sscanf(std::string(option).c_str(), "%d:%d", &hour, &minute);
    m_lightingPreview.minute = std::clamp(hour, 0, 23) * 60 + std::clamp(minute, 0, 59);
    m_lightingPreview.shown = true;
}

bool EditorApp::lightingPreviewShown() const noexcept {
    return m_lightingPreview.shown && m_lightingPreview.ready && m_map.def.has_value();
}

void EditorApp::destroyLightingPreview() {
    m_lightingPreview.lighting.release(m_renderer);
    m_lightingPreview.lighting.clear();
    m_lightingPreview.pieces.clear();
    m_lightingPreview.built = false;
    m_lightingPreview.ready = false;
}

void EditorApp::drawLightingMenu() {
    LightingPreview& p = m_lightingPreview;
    if (!ImGui::BeginMenu(tr("menu.view.lighting"), m_project != nullptr && featureOn("lighting"))) {
        return;
    }
    ImGui::MenuItem(tr("menu.view.lightingShow"), nullptr, &p.shown);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    const std::string text = clockText(p.minute);
    ImGui::SliderInt(tr("menu.view.lightingHour"), &p.minute, 0, data::kMinutesPerDay - 1, text.c_str(),
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActive() || ImGui::IsItemEdited()) {
        p.shown = true; // ползунок — сразу с предпросмотром
    }
    if (m_map.def && m_map.def->lighting.mode == data::LightingMode::None) {
        ImGui::TextDisabled("%s", tr("menu.view.lightingNone"));
    }
    ImGui::EndMenu();
}

void EditorApp::renderLightingPreview() {
    LightingPreview& p = m_lightingPreview;
    p.ready = false;
    // Свет и тени выключены (M14b) — предпросмотра нет.
    if (!p.shown || !m_project || !featureOn("lighting") || !m_map.def || m_map.tiles.empty() ||
        m_canvasSize.x < 8.0f || m_canvasSize.y < 8.0f) {
        if (!p.shown && p.built) {
            destroyLightingPreview(); // выключен — цели не нужны (создать их снова — дело одного кадра)
        }
        return;
    }
    const data::MapDef& def = *m_map.def;
    const float tile = MapSession::tileSize();
    // Источники тайлов и части тенетайлов — по разбору карты: правка карты или тайлмапа (свет тайла) — новый разбор
    // и сбор заново.
    if (!p.built || p.map != m_map.id || !(p.key == m_map.key)) {
        p.lighting.build(def, m_map.table, tile);
        p.pieces.build(def, m_map.table, tile);
        p.map = m_map.id;
        p.key = m_map.key;
        p.built = true;
    }
    const data::DayTimeDef& dayTime = m_project->game().database.system.time;
    const render::RectF view{m_scroll.x, m_scroll.y, m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom};
    gameplay::MapLighting& lighting = p.lighting;
    lighting.beginFrame(gameplay::lightingSetup(def.lighting, dayTime, static_cast<double>(p.minute) / 60.0), view,
                        static_cast<double>(m_time) / 60.0, m_time);
    if (!lighting.enabled()) {
        return; // у карты освещения нет — мир как есть
    }
    const float mapWidth = static_cast<float>(def.width) * tile;
    const float mapHeight = static_cast<float>(def.height) * tile;
    const render::WorldCopies copies =
        render::worldCopies(lighting.targetView(), mapWidth, mapHeight, def.loopsX(), def.loopsY());
    lighting.addTileLights(copies, mapWidth, mapHeight);
    const gameplay::TileAtlas& atlas = m_map.atlas.get();
    for (const MapSession::EventSprite& event : m_map.events) {
        const float x = static_cast<float>(event.x) * tile;
        const float y = static_cast<float>(event.y) * tile;
        // Свой свет событие не затеняет (у игры хозяин — сущность события).
        const std::uint64_t owner = gameplay::entityOwner(static_cast<std::uint32_t>(event.id));
        if (event.light) {
            for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
                for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                    lighting.addLight(*event.light, x + tile / 2.0f + static_cast<float>(copyX) * mapWidth,
                                      y + tile / 2.0f + static_cast<float>(copyY) * mapHeight,
                                      static_cast<std::uint32_t>(event.id) * 2654435761u, owner);
                }
            }
        }
        if (!event.shadow) {
            continue;
        }
        // Тень — там же, где событие рисует drawMapWorld (кадр 0 листа, тайл — с кадром по времени).
        if (event.sheet == nullptr) {
            const data::TableTile* tableTile = m_map.table.tile(event.tile);
            const int cell = tableTile != nullptr ? tableTile->frameCell(tableTile->frameAt(m_time)) : -1;
            const int page = atlas.pageOf(cell);
            if (page < 0 || static_cast<std::size_t>(page) >= atlas.pages.size()) {
                continue;
            }
            const render::Texture& texture = atlas.pages[static_cast<std::size_t>(page)];
            const render::RectF source = atlas.cellRect(cell);
            const auto width = static_cast<float>(std::max(texture.width, 1));
            const auto height = static_cast<float>(std::max(texture.height, 1));
            lighting.addTileShadow(texture, {x, y, tile, tile},
                                   {source.x / width, source.y / height, source.width / width, source.height / height},
                                   owner);
            continue;
        }
        const data::CharacterSheetDef& sheet = event.sheet->def;
        const anim::FrameRect frame = anim::characterFrame(sheet, event.direction, 0);
        const render::Texture& texture = event.sheet->texture();
        const auto width = static_cast<float>(std::max(texture.width, 1));
        const auto height = static_cast<float>(std::max(texture.height, 1));
        const float groundX = x + tile / 2.0f;
        const float groundY = y + tile;
        lighting.addCharacterShadow(
            texture,
            {groundX - static_cast<float>(sheet.anchorX), groundY - static_cast<float>(sheet.anchorY),
             static_cast<float>(frame.width), static_cast<float>(frame.height)},
            {static_cast<float>(frame.x) / width, static_cast<float>(frame.y) / height,
             static_cast<float>(frame.width) / width, static_cast<float>(frame.height) / height},
            groundX, groundY, owner);
    }
    // Тенетайлы, автотайлы и анитайлы с тенью (скрытые в «Слоях» — без тени: их не видно) — во всех копиях карты.
    std::array<gameplay::PieceSprite, 4> sprites;
    for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
        for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
            const float offsetX = static_cast<float>(copyX) * mapWidth;
            const float offsetY = static_cast<float>(copyY) * mapHeight;
            const render::RectF& target = lighting.targetView();
            p.pieces.forEachIn(
                {target.x - offsetX, target.y - offsetY, target.width, target.height}, [&](std::size_t index) {
                    const gameplay::ShadowtilePiece& piece = p.pieces[index];
                    if (!piece.shadow || (piece.layer < m_layerHidden.size() && m_layerHidden[piece.layer])) {
                        return; // тенетайл без тени, скрытый слой
                    }
                    const data::TableTile* part = m_map.table.tile(piece.tile);
                    const int count =
                        part != nullptr ? gameplay::pieceSprites(atlas, *part, piece, m_time, tile, sprites) : 0;
                    for (int i = 0; i < count; ++i) {
                        // Автотайл с тенью — силуэт на четвертинку, пятно — одно (как в игре).
                        const gameplay::PieceSprite& sprite = sprites[static_cast<std::size_t>(i)];
                        const auto width = static_cast<float>(std::max(sprite.texture->width, 1));
                        const auto height = static_cast<float>(std::max(sprite.texture->height, 1));
                        lighting.addShadowtileShadow(*sprite.texture,
                                                     {sprite.target.x + offsetX, sprite.target.y + offsetY,
                                                      sprite.target.width, sprite.target.height},
                                                     {sprite.source.x / width, sprite.source.y / height,
                                                      sprite.source.width / width, sprite.source.height / height},
                                                     piece, offsetX, offsetY, i == 0);
                    }
                });
        }
    }
    lighting.render(m_renderer, m_resources->defaultTexture(render::DefaultTexture::Light),
                    m_resources->defaultTexture(render::DefaultTexture::SoftDot), 1, true);
    p.ready = true;
}

// ---------------------------------------------------------------------------------------------
// Время суток «Системы»

void EditorApp::drawDayStrip(std::span<const data::DayKey> curve) {
    const float width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 12.0f);
    const float height = ImGui::GetFontSize() * 2.2f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##dayStrip", ImVec2(width, height + ImGui::GetFontSize() + 10.0f));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& list = *ImGui::GetWindowDrawList();
    // Цвет окружения — по четверти часа; высота солнца — линия (середина полосы — горизонт).
    constexpr int kSteps = 96;
    const float step = width / static_cast<float>(kSteps);
    std::array<ImVec2, kSteps + 1> sun{};
    for (int i = 0; i <= kSteps; ++i) {
        const double hour = 24.0 * static_cast<double>(i) / kSteps;
        const data::DaySample sample = data::sampleDayCurve(curve, hour);
        const float x = origin.x + step * static_cast<float>(i);
        if (i < kSteps) {
            list.AddRectFilled({x, origin.y}, {x + step + 1.0f, origin.y + height}, ambientColor(sample));
        }
        sun[static_cast<std::size_t>(i)] = {x, origin.y + height * (0.5f - sample.sunElevation / 180.0f)};
    }
    list.AddLine({origin.x, origin.y + height * 0.5f}, {origin.x + width, origin.y + height * 0.5f},
                 IM_COL32(0, 0, 0, 70));
    list.AddPolyline(sun.data(), static_cast<int>(sun.size()), IM_COL32(255, 220, 90, 230), 2.0f);
    list.AddRect(origin, {origin.x + width, origin.y + height}, IM_COL32(0, 0, 0, 160));
    // Ключи — метки снизу; подписи часов — 0, 6, 12, 18, 24.
    const std::span<const data::DayKey> keys = curve.empty() ? data::defaultDayCurve() : curve;
    for (const data::DayKey& key : keys) {
        const float x = origin.x + width * static_cast<float>(std::clamp(key.hour, 0.0, 24.0) / 24.0);
        list.AddTriangleFilled({x, origin.y + height - 1.0f}, {x - 4.0f, origin.y + height + 6.0f},
                               {x + 4.0f, origin.y + height + 6.0f}, IM_COL32(230, 230, 240, 255));
    }
    for (int hour = 0; hour <= 24; hour += 6) {
        const float x = origin.x + width * static_cast<float>(hour) / 24.0f;
        char label[8];
        std::snprintf(label, sizeof(label), "%d", hour);
        const float shift = hour == 24  ? ImGui::CalcTextSize(label).x
                            : hour == 0 ? 0.0f
                                        : ImGui::CalcTextSize(label).x / 2;
        list.AddText({x - shift, origin.y + height + 8.0f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
    }
    // Час предпросмотра «Вида → Освещение и тени» — чертой; щелчок по полосе ставит его.
    if (m_lightingPreview.shown) {
        const float x = origin.x + width * static_cast<float>(m_lightingPreview.minute) / data::kMinutesPerDay;
        list.AddLine({x, origin.y - 2.0f}, {x, origin.y + height + 2.0f}, IM_COL32(255, 255, 255, 255), 2.0f);
    }
    if (hovered) {
        const float fraction = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / width, 0.0f, 1.0f);
        const int minute = std::min(static_cast<int>(fraction * data::kMinutesPerDay), data::kMinutesPerDay - 1);
        const data::DaySample sample = data::sampleDayCurve(curve, static_cast<double>(minute) / 60.0);
        ImGui::SetTooltip("%s", trf("day.stripTip", clockText(minute), std::to_string(std::lround(sample.sunElevation)),
                                    std::to_string(std::lround(sample.shadow * 100.0f)))
                                    .c_str());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_lightingPreview.minute = minute;
            m_lightingPreview.shown = true;
        }
    }
}

bool EditorApp::drawDayTime(JsonDocument& object, const std::string& key, std::span<const std::string_view> order,
                            bool clock) {
    static const JsonDocument kEmpty = JsonDocument::object();
    const JsonDocument& current = object.contains(key) && object[key].is_object() ? object[key] : kEmpty;
    data::DayTimeDef time = reflectedObject<data::DayTimeDef>(current).value_or(data::DayTimeDef{});
    bool changed = false;
    // Часы («Геймплей → Время суток») или кривая («Графика → Освещение и сутки», M14a): блок пишется целиком из
    // разобранного — другая часть остаётся, как была.
    for (const core::FieldInfo& field : core::typeInfo<data::DayTimeDef>().fields) {
        if (!clock) {
            break;
        }
        if (field.name == "hourVariable") {
            // Переменная часа — из имён проекта или номером; 0 — не писать.
            JsonDocument variable = time.hourVariable;
            if (variableCombo(tr("day.hourVariable"), variable)) {
                const data::NameTable& names = m_project->game().database.names;
                time.hourVariable = variable.is_string() ? names.variableId(variable.get<std::string>()).value_or(0)
                                                         : (variable.is_number_integer() ? variable.get<int>() : 0);
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("day.hourVariableHint"));
            }
            if (time.hourVariable != 0) {
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("day.noHourVariable"))) {
                    time.hourVariable = 0;
                    changed = true;
                }
            }
            continue;
        }
        if (field.get == nullptr || field.set == nullptr) {
            continue; // кривая — ниже
        }
        if (std::optional<core::Value> value = inspectorField(field, field.get(&time))) {
            changed = field.set(&time, *value).empty() || changed;
        }
    }

    // Другая часть блока — ссылкой на её раздел.
    if (ImGui::SmallButton(tr(clock ? "day.openCurve" : "day.openClock"))) {
        (void)openSection(clock ? SectionWindow::Graphics : SectionWindow::Gameplay, clock ? "lighting" : "time");
    }
    if (!clock) {
        ImGui::TextUnformatted(tr("day.curve"));
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("day.curveHint"));
        }
        drawDayStrip(time.curve);
    }
    if (!clock && time.curve.empty()) {
        ImGui::TextDisabled("%s", tr("day.defaultCurve"));
        if (ImGui::Button(tr("day.editCurve"))) {
            const std::span<const data::DayKey> defaults = data::defaultDayCurve();
            time.curve.assign(defaults.begin(), defaults.end());
            changed = true;
        }
    } else if (!clock) {
        std::optional<std::size_t> remove;
        const core::TypeInfo& keyType = core::typeInfo<data::DayKey>();
        for (std::size_t i = 0; i < time.curve.size(); ++i) {
            data::DayKey& dayKey = time.curve[i];
            ImGui::PushID(static_cast<int>(i));
            const int minute = static_cast<int>(std::lround(std::clamp(dayKey.hour, 0.0, 24.0) * 60.0));
            const std::string title = trf("day.key", clockText(std::min(minute, data::kMinutesPerDay)));
            // Цвет ключа — квадратиком перед узлом.
            const data::DaySample sample = data::sampleDayCurve(std::span(&dayKey, 1), dayKey.hour);
            ImGui::ColorButton("##ambient", ImVec4(sample.red, sample.green, sample.blue, 1.0f),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker,
                               ImVec2(ImGui::GetFontSize(), ImGui::GetFontSize()));
            ImGui::SameLine();
            if (ImGui::TreeNode("##key", "%s", title.c_str())) {
                changed = inspectObject(keyType, &dayKey) || changed;
                if (ImGui::SmallButton(tr("day.removeKey"))) {
                    remove = i;
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (remove) {
            time.curve.erase(time.curve.begin() + static_cast<std::ptrdiff_t>(*remove));
            changed = true;
        }
        ImGui::BeginDisabled(time.curve.size() >= data::kMaxDayKeys);
        if (ImGui::Button(tr("day.addKey"))) {
            // Новый ключ — посередине самого длинного промежутка между ключами, со значениями кривой в этот час.
            std::vector<double> hours;
            hours.reserve(time.curve.size());
            for (const data::DayKey& existing : time.curve) {
                hours.push_back(std::clamp(existing.hour, 0.0, 24.0));
            }
            std::sort(hours.begin(), hours.end());
            double best = 0.0;
            double at = 12.0;
            for (std::size_t i = 0; i < hours.size(); ++i) {
                const double next = i + 1 < hours.size() ? hours[i + 1] : hours.front() + 24.0;
                if (next - hours[i] > best) {
                    best = next - hours[i];
                    at = std::fmod((hours[i] + next) / 2.0, 24.0);
                }
            }
            at = std::round(at * 4.0) / 4.0;
            const data::DaySample sample = data::sampleDayCurve(time.curve, at);
            const auto byte = [](float channel) {
                return static_cast<unsigned>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
            };
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", byte(sample.red), byte(sample.green), byte(sample.blue));
            time.curve.push_back({at, hex, std::round(static_cast<double>(sample.sunAzimuth)),
                                  std::round(static_cast<double>(sample.sunElevation)),
                                  std::round(static_cast<double>(sample.shadow) * 100.0) / 100.0});
            changed = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", trf("day.addKeyHint", static_cast<int>(data::kMaxDayKeys)).c_str());
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("day.resetCurve"))) {
            time.curve.clear();
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("day.resetCurveHint"));
        }
    }
    if (!changed) {
        return false;
    }
    // Ключи — по часу; пустая кривая (по умолчанию) и поля по умолчанию в файл не пишутся.
    std::stable_sort(time.curve.begin(), time.curve.end(),
                     [](const data::DayKey& a, const data::DayKey& b) { return a.hour < b.hour; });
    JsonDocument written = reflectedDocument(time);
    if (time.curve.empty()) {
        written.erase("curve");
    }
    if (written.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(written), order);
    }
    return true;
}

} // namespace rccfrg::editor
