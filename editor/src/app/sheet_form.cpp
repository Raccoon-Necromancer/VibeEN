// Форма метаданных листа персонажа (решение 3 плана M6e): размер кадра (сетка поверх листа; «по столбцам
// и строкам» — подбор размера по их числу), порядок направлений (строки листа), клипы — имя, кадры щелчками
// по столбцам листа, шагов на кадр, «по кругу», «маятник» или «один раз», события кадров; в свёрнутом
// «Дополнительно» — необязательная опора (решение 2 плана M9): без неё кадр стоит на клетке низом по центру,
// своя — перетаскиванием на кадре (рамка клетки карты), «Сбросить» её убирает. Предпросмотр — проигрыватель
// клипов движка (anim::ClipPlayer) в четырёх направлениях на клетке тайлсета, в масштабе игры. Ряды кадров
// шире формы прокручиваются по горизонтали (лист 2048 px — 42 кадра по 48). Правка — шаг истории документа
// <лист>.meta.json, проверка — разборщиком движка.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rccfrg::editor {

namespace {

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);

constexpr data::Direction kDirections[] = {data::Direction::Down, data::Direction::Left, data::Direction::Right,
                                           data::Direction::Up};
constexpr const char* kDirectionTerms[] = {"sheet.dirDown", "sheet.dirLeft", "sheet.dirRight", "sheet.dirUp"};

// Масштаб предпросмотра: мир в игре на экране 1920×1080 — ×1,5; целый ×2 — ближе всего и без мыла.
constexpr float kGameScale = 2.0f;

JsonDocument& objectField(JsonDocument& object, std::string_view key, std::span<const std::string_view> order) {
    if (!object.contains(key) || !object[std::string(key)].is_object()) {
        setOrdered(object, key, JsonDocument::object(), order);
    }
    return object[std::string(key)];
}

// Ряд из count миниатюр размером item (с рамкой кнопки): шире формы — в области с горизонтальной прокруткой
// (план M9: лист 2048 px — 42 кадра по 48), полоса прокрутки — только когда ряд не помещается. После ряда —
// ImGui::EndChild().
void beginStrip(const char* id, std::size_t count, ImVec2 item) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = static_cast<float>(count) * (item.x + style.ItemSpacing.x) - style.ItemSpacing.x;
    const bool overflow = width > ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild(id, ImVec2(0.0f, item.y + (overflow ? style.ScrollbarSize : 0.0f)), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
}

int loopIndex(const JsonDocument& clip) {
    const JsonDocument* loop = fieldOf(clip, "loop");
    if (loop != nullptr && loop->is_string() && loop->get<std::string>() == "pingpong") {
        return 1;
    }
    if (loop != nullptr && loop->is_boolean() && !loop->get<bool>()) {
        return 2;
    }
    return 0;
}

} // namespace

void EditorApp::drawSheetMetaForm(const std::string& sheet) {
    const std::string metaPath = sheetMetaPath(sheet);
    const std::string imagePath = std::string(kCharactersDir) + sheet + ".png";
    const data::LoadResult<render::Texture> texture = m_resources->texture(imagePath);
    if (!texture) {
        ImGui::TextColored(kErrorColor, "%s", texture.error.c_str());
        return;
    }
    const JsonDocument* document = m_project->document(metaPath);
    // Метаданные с ошибкой JSON (правка вручную) — не «метаданных нет»: новые затёрли бы их при сохранении.
    if (document == nullptr && drawBrokenFile(metaPath)) {
        return;
    }
    if (document == nullptr) {
        // Лист без метаданных: создать — кадр по размеру картинки, четыре строки направлений.
        ImGui::TextWrapped("%s", trf("sheet.noMeta", metaPath).c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        ImGui::InputInt(tr("sheet.columns"), &m_sheetForm.columns);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        ImGui::InputInt(tr("sheet.rows"), &m_sheetForm.rows);
        m_sheetForm.columns = std::clamp(m_sheetForm.columns, 1, std::max(1, texture.value->width));
        m_sheetForm.rows = std::clamp(m_sheetForm.rows, 1, 4);
        if (ImGui::Button(tr("sheet.create"))) {
            Transaction edit(*m_project, trf("history.sheetMeta", sheet), {metaPath});
            std::string error;
            if (m_project->createDocument(metaPath,
                                          newCharacterMeta(texture.value->width, texture.value->height,
                                                           m_sheetForm.columns, m_sheetForm.rows),
                                          error)) {
                edit.commit(m_history);
                m_sheetsScanned = false;
            } else {
                edit.cancel();
                showError(error);
            }
        }
        return;
    }

    // Разбор движком — заново, когда документ изменился.
    if (m_sheetForm.sheet != sheet || m_sheetForm.json != document->dump()) {
        if (m_sheetForm.sheet != sheet) {
            m_sheetForm.sheet = sheet;
            m_sheetForm.clip = "walk";
            m_sheetForm.dragging = false;
        }
        m_sheetForm.json = document->dump();
        const auto parsed = parseCharacterMeta(*document, metaPath);
        m_sheetForm.def = parsed.value;
        m_sheetForm.error = parsed ? std::string() : parsed.error;
        m_sheetForm.player.stop();
    }

    JsonDocument meta = *document;
    bool changed = false;
    const std::span<const std::string_view> order = characterMetaOrder();
    const int imageWidth = texture.value->width;
    const int imageHeight = texture.value->height;

    // --- предпросмотр (наверху: видно, как правка меняет персонажа)
    ImGui::SeparatorText(tr("sheet.preview"));
    if (m_sheetForm.def) {
        drawSheetPreview(*m_sheetForm.def, *texture.value);
    }
    if (!m_sheetForm.error.empty()) {
        ImGui::TextColored(kErrorColor, "%s", m_sheetForm.error.c_str());
    }

    // --- кадр
    ImGui::SeparatorText(tr("sheet.frame"));
    {
        JsonDocument& frame = objectField(meta, "frame", order);
        const int width = intOr(frame, "width", 0);
        const int height = intOr(frame, "height", 0);
        int value = 0;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (intField(tr("sheet.frameWidth"), width, value)) {
            frame["width"] = std::clamp(value, 1, std::min(imageWidth, data::kMaxFrameSide));
            changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (intField(tr("sheet.frameHeight"), height, value)) {
            frame["height"] = std::clamp(value, 1, std::min(imageHeight, data::kMaxFrameSide));
            changed = true;
        }
        ImGui::TextDisabled("%s",
                            trf("sheet.imageSize", std::to_string(imageWidth), std::to_string(imageHeight)).c_str());
        // По столбцам и строкам.
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::InputInt(tr("sheet.columns"), &m_sheetForm.columns);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::InputInt(tr("sheet.rows"), &m_sheetForm.rows);
        m_sheetForm.columns = std::clamp(m_sheetForm.columns, 1, imageWidth);
        m_sheetForm.rows = std::clamp(m_sheetForm.rows, 1, 4);
        ImGui::SameLine();
        if (ImGui::Button(tr("sheet.fit"))) {
            frame["width"] = std::clamp(imageWidth / m_sheetForm.columns, 1, data::kMaxFrameSide);
            frame["height"] = std::clamp(imageHeight / m_sheetForm.rows, 1, data::kMaxFrameSide);
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("sheet.fitHint"));
        }
    }

    // --- направления
    ImGui::SeparatorText(tr("sheet.directions"));
    {
        if (!meta.contains("directions") || !meta["directions"].is_array()) {
            setOrdered(meta, "directions", JsonDocument::array(), order);
        }
        JsonDocument& directions = meta["directions"];
        for (std::size_t row = 0; row < directions.size(); ++row) {
            ImGui::PushID(static_cast<int>(row));
            const std::string current = directions[row].is_string() ? directions[row].get<std::string>() : "";
            int index = -1;
            for (int i = 0; i < 4; ++i) {
                index = current == data::directionName(kDirections[i]) ? i : index;
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            if (ImGui::BeginCombo(trf("sheet.row", std::to_string(row)).c_str(),
                                  index >= 0 ? tr(kDirectionTerms[index]) : current.c_str())) {
                for (int i = 0; i < 4; ++i) {
                    if (ImGui::Selectable(tr(kDirectionTerms[i]), i == index) && i != index) {
                        directions[row] = data::directionName(kDirections[i]);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        if (directions.size() < 4 && ImGui::SmallButton(tr("sheet.addRow"))) {
            for (const data::Direction direction : kDirections) {
                const bool used = std::any_of(directions.begin(), directions.end(), [&](const JsonDocument& d) {
                    return d.is_string() && d.get<std::string>() == data::directionName(direction);
                });
                if (!used) {
                    directions.push_back(data::directionName(direction));
                    changed = true;
                    break;
                }
            }
        }
        if (directions.size() > 1) {
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("sheet.removeRow"))) {
                directions.erase(directions.size() - 1);
                changed = true;
            }
        }
        ImGui::TextDisabled("%s", tr("sheet.directionsHint"));
    }

    // --- клипы
    ImGui::SeparatorText(tr("sheet.clips"));
    if (m_sheetForm.def) {
        changed = drawSheetClips(meta, *m_sheetForm.def, *texture.value) || changed;
    } else {
        ImGui::TextDisabled("%s", tr("sheet.fixFirst"));
    }

    // --- дополнительно: опора (необязательная, решение 2 плана M9)
    ImGui::Spacing();
    if (ImGui::CollapsingHeader(tr("sheet.advanced"))) {
        if (m_sheetForm.def) {
            changed = drawSheetAnchor(meta, *m_sheetForm.def, *texture.value) || changed;
        } else {
            ImGui::TextDisabled("%s", tr("sheet.fixFirst"));
        }
    }

    if (changed && meta != *document) {
        editDocument(metaPath, trf("history.sheetMeta", sheet), [&](JsonDocument& target) { target = meta; });
    }
}

bool EditorApp::drawSheetAnchor(JsonDocument& meta, const data::CharacterSheetDef& def,
                                const render::Texture& texture) {
    bool changed = false;
    // Своя опора — поле "anchor"; без него — середина нижнего края кадра (так считает и разборщик движка). Поле
    // создаётся только правкой: пустой объект "anchor" движок не разберёт.
    const JsonDocument* own = fieldOf(meta, "anchor");
    const bool hasOwn = own != nullptr && own->is_object();
    const int anchorX = def.anchorX;
    const int anchorY = def.anchorY;
    const auto setAnchor = [&](int x, int y) {
        JsonDocument& anchor = objectField(meta, "anchor", characterMetaOrder());
        anchor["x"] = std::clamp(x, 0, def.frameWidth);
        anchor["y"] = std::clamp(y, 0, def.frameHeight);
        changed = true;
    };
    ImGui::TextUnformatted(tr("sheet.anchor"));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", hasOwn ? trf("sheet.anchorAt", std::to_string(anchorX), std::to_string(anchorY)).c_str()
                                     : tr("sheet.anchorDefault"));
    int value = 0;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (intField(tr("sheet.anchorX"), anchorX, value)) {
        setAnchor(value, anchorY);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (intField(tr("sheet.anchorY"), anchorY, value)) {
        setAnchor(anchorX, value);
    }
    if (hasOwn) {
        ImGui::SameLine();
        if (ImGui::Button(tr("sheet.anchorReset"))) {
            meta.erase("anchor");
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("sheet.anchorResetHint"));
        }
    }
    hintText(tr("sheet.anchorHint"));

    // Кадр 0 первой строки, крупно — но не шире формы (кадр 2048 — мельче ×1); рамка — клетка карты, опора —
    // середина её нижнего края.
    const float tile = m_map.def ? m_map.tileSize() : 48.0f;
    const float wanted =
        std::max(1.0f, std::floor(ImGui::GetFontSize() * 10.0f / static_cast<float>(std::max(def.frameHeight, 1))));
    const float fit = std::max(1.0f, ImGui::GetContentRegionAvail().x - 2.0f) / static_cast<float>(def.frameWidth);
    const float scale = std::min(wanted, fit);
    const int shownX = m_sheetForm.dragging ? m_sheetForm.dragX : anchorX;
    const int shownY = m_sheetForm.dragging ? m_sheetForm.dragY : anchorY;
    const float frameW = static_cast<float>(def.frameWidth) * scale;
    const float frameH = static_cast<float>(def.frameHeight) * scale;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("anchor", ImVec2(std::max(frameW, 1.0f), std::max(frameH, 1.0f)));
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(origin, ImVec2(origin.x + frameW, origin.y + frameH), IM_COL32(45, 48, 56, 255));
    const anim::FrameRect frame =
        anim::characterFrame(def, def.directions.empty() ? data::Direction::Down : def.directions.front(), 0);
    const auto tw = static_cast<float>(texture.width);
    const auto th = static_cast<float>(texture.height);
    draw.AddImage(
        ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture))), origin,
        ImVec2(origin.x + frameW, origin.y + frameH),
        ImVec2(static_cast<float>(frame.x) / tw, static_cast<float>(frame.y) / th),
        ImVec2(static_cast<float>(frame.x + frame.width) / tw, static_cast<float>(frame.y + frame.height) / th));
    draw.AddRect(origin, ImVec2(origin.x + frameW, origin.y + frameH), IM_COL32(255, 255, 255, 60));
    const ImVec2 point(origin.x + static_cast<float>(shownX) * scale, origin.y + static_cast<float>(shownY) * scale);
    draw.AddRect(ImVec2(point.x - tile / 2.0f * scale, point.y - tile * scale),
                 ImVec2(point.x + tile / 2.0f * scale, point.y), IM_COL32(120, 200, 255, 200), 0.0f, 2.0f);
    draw.AddLine(ImVec2(point.x - 8.0f, point.y), ImVec2(point.x + 8.0f, point.y), IM_COL32(255, 80, 80, 255), 2.0f);
    draw.AddLine(ImVec2(point.x, point.y - 8.0f), ImVec2(point.x, point.y + 8.0f), IM_COL32(255, 80, 80, 255), 2.0f);
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        m_sheetForm.dragging = true;
        m_sheetForm.dragX = std::clamp(static_cast<int>(std::lround((mouse.x - origin.x) / scale)), 0, def.frameWidth);
        m_sheetForm.dragY = std::clamp(static_cast<int>(std::lround((mouse.y - origin.y) / scale)), 0, def.frameHeight);
    } else if (m_sheetForm.dragging) {
        m_sheetForm.dragging = false;
        if (m_sheetForm.dragX != anchorX || m_sheetForm.dragY != anchorY) {
            setAnchor(m_sheetForm.dragX, m_sheetForm.dragY);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("sheet.anchorAt", std::to_string(shownX), std::to_string(shownY)).c_str());
    }
    return changed;
}

bool EditorApp::drawSheetClips(JsonDocument& meta, const data::CharacterSheetDef& def, const render::Texture& texture) {
    bool changed = false;
    const std::span<const std::string_view> clipOrder = characterClipOrder();
    JsonDocument& clips = objectField(meta, "clips", characterMetaOrder());
    // Список клипов.
    std::vector<std::string> names;
    for (const auto& [name, clip] : clips.items()) {
        names.push_back(name);
    }
    if (std::find(names.begin(), names.end(), m_sheetForm.clip) == names.end() && !names.empty()) {
        m_sheetForm.clip = names.front();
    }
    for (const std::string& name : names) {
        if (name != names.front()) {
            ImGui::SameLine();
        }
        if (ImGui::RadioButton(name.c_str(), m_sheetForm.clip == name)) {
            m_sheetForm.clip = name;
            m_sheetForm.player.stop();
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("sheet.addClip"))) {
        std::string name = "clip";
        for (int n = 2; clips.contains(name); ++n) {
            name = "clip" + std::to_string(n);
        }
        JsonDocument clip = JsonDocument::object();
        clip["frames"] = JsonDocument::array({0});
        clip["frameTime"] = 8;
        clip["loop"] = true;
        clips[name] = clip;
        m_sheetForm.clip = name;
        changed = true;
    }
    if (!clips.contains(m_sheetForm.clip)) {
        return changed;
    }
    JsonDocument& clip = clips[m_sheetForm.clip];
    if (!clip.is_object()) {
        clip = JsonDocument::object();
    }
    ImGui::PushID(m_sheetForm.clip.c_str());
    // Имя.
    std::string renamed;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (textField(tr("sheet.clipName"), m_sheetForm.clip, renamed)) {
        if (!renamed.empty() && !clips.contains(renamed)) {
            JsonDocument copy = JsonDocument::object();
            for (auto& [name, value] : clips.items()) {
                copy[name == m_sheetForm.clip ? renamed : name] = value;
            }
            clips = copy;
            m_sheetForm.clip = renamed;
            ImGui::PopID();
            return true;
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("sheet.clipNameHint"));
    }
    if (m_sheetForm.clip != "idle") {
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("sheet.removeClip"))) {
            clips.erase(m_sheetForm.clip);
            ImGui::PopID();
            return true;
        }
    }

    // Кадры: столбцы листа — щелчок добавляет кадр в конец; кадры клипа — щелчок убирает.
    if (!clip.contains("frames") || !clip["frames"].is_array()) {
        setOrdered(clip, "frames", JsonDocument::array(), clipOrder);
    }
    JsonDocument& frames = clip["frames"];
    ImGui::TextUnformatted(tr("sheet.frames"));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("sheet.framesHint"));
    const auto tw = static_cast<float>(texture.width);
    const auto th = static_cast<float>(texture.height);
    const int columns = std::max(1, texture.width / std::max(1, def.frameWidth));
    const float thumb = ImGui::GetFontSize() * 2.6f;
    const float thumbScale = thumb / static_cast<float>(std::max(def.frameWidth, def.frameHeight));
    const ImVec2 thumbSize(static_cast<float>(def.frameWidth) * thumbScale,
                           static_cast<float>(def.frameHeight) * thumbScale);
    const data::Direction row0 = def.directions.empty() ? data::Direction::Down : def.directions.front();
    const auto frameButton = [&](const char* id, int column) {
        const anim::FrameRect rect = anim::characterFrame(def, row0, column);
        return ImGui::ImageButton(
            id, ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture))), thumbSize,
            ImVec2(static_cast<float>(rect.x) / tw, static_cast<float>(rect.y) / th),
            ImVec2(static_cast<float>(rect.x + rect.width) / tw, static_cast<float>(rect.y + rect.height) / th));
    };
    const ImVec2 buttonSize(thumbSize.x + ImGui::GetStyle().FramePadding.x * 2.0f,
                            thumbSize.y + ImGui::GetStyle().FramePadding.y * 2.0f);
    ImGui::TextDisabled("%s", tr("sheet.sheetColumns"));
    beginStrip("columns", static_cast<std::size_t>(columns), buttonSize);
    for (int column = 0; column < columns; ++column) {
        if (column > 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(column);
        if (frameButton("col", column)) {
            frames.push_back(column);
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", trf("sheet.addFrame", std::to_string(column)).c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::TextDisabled("%s", tr("sheet.clipFrames"));
    if (frames.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(kErrorColor, "%s", tr("sheet.noFrames"));
    }
    if (!frames.empty()) {
        beginStrip("clipFrames", frames.size(), buttonSize);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            if (i > 0) {
                ImGui::SameLine();
            }
            ImGui::PushID(1000 + static_cast<int>(i));
            const int column = frames[i].is_number_integer() ? frames[i].get<int>() : 0;
            if (frameButton("frame", std::clamp(column, 0, columns - 1))) {
                frames.erase(i);
                changed = true;
                ImGui::PopID();
                break;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", trf("sheet.removeFrame", std::to_string(i), std::to_string(column)).c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    // Шагов на кадр, повтор.
    int value = 0;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (intField(tr("sheet.frameTime"), intOr(clip, "frameTime", 1), value)) {
        setOrdered(clip, "frameTime", std::clamp(value, 1, 600), clipOrder);
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("sheet.frameTimeHint"));
    }
    ImGui::SameLine();
    const char* loops[] = {tr("sheet.loop"), tr("sheet.pingpong"), tr("sheet.once")};
    int loop = loopIndex(clip);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (ImGui::Combo("##loop", &loop, loops, 3)) {
        setOrdered(clip, "loop",
                   loop == 0   ? JsonDocument(true)
                   : loop == 1 ? JsonDocument("pingpong")
                               : JsonDocument(false),
                   clipOrder);
        changed = true;
    }

    // События кадров: позиция в списке кадров → имя ("footstep" — звук шага).
    if (ImGui::TreeNode(tr("sheet.events"))) {
        ImGui::TextDisabled("%s", tr("sheet.eventsHint"));
        JsonDocument events =
            clip.contains("events") && clip["events"].is_object() ? clip["events"] : JsonDocument::object();
        bool eventsChanged = false;
        // Число кадров — заново: «Шагов на кадр» и «Повтор» могли вставить новый ключ, вставка перестраивает
        // объект клипа (setOrdered), и ссылка frames выше указывала бы на освобождённую память.
        const JsonDocument* currentFrames = fieldOf(clip, "frames");
        const std::size_t frameCount =
            currentFrames != nullptr && currentFrames->is_array() ? currentFrames->size() : 0;
        for (std::size_t i = 0; i < frameCount; ++i) {
            const std::string key = std::to_string(i);
            const std::string current =
                events.contains(key) && events[key].is_string() ? events[key].get<std::string>() : "";
            std::string text;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
            if (textField(trf("sheet.eventAt", key).c_str(), current, text)) {
                if (text.empty()) {
                    events.erase(key);
                } else {
                    events[key] = text;
                }
                eventsChanged = true;
            }
        }
        if (eventsChanged) {
            if (events.empty()) {
                clip.erase("events");
            } else {
                setOrdered(clip, "events", events, clipOrder);
            }
            changed = true;
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}

void EditorApp::drawSheetPreview(const data::CharacterSheetDef& def, const render::Texture& texture) {
    const data::ClipDef* clip = def.clip(m_sheetForm.clip);
    if (clip == nullptr || clip->frames.empty()) {
        ImGui::TextDisabled("%s", tr("sheet.noClip"));
        return;
    }
    if (m_sheetForm.player.clip() != clip) {
        m_sheetForm.player.play(clip, true);
        m_sheetForm.lastTime = m_time;
    }
    if (ImGui::Button(m_sheetForm.playing ? tr("anim.pause") : tr("anim.play"))) {
        m_sheetForm.playing = !m_sheetForm.playing;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("sheet.restart"))) {
        m_sheetForm.player.play(clip, true);
    }
    // Крупный кадр (лист 2048 — кадр 512) — мельче масштаба игры: четыре направления стоят рядом, не наползая, и
    // по возможности помещаются в ширину формы.
    const float font = ImGui::GetFontSize();
    const float frameSide = static_cast<float>(std::max({def.frameWidth, def.frameHeight, 1}));
    float scale = kGameScale;
    if (frameSide * kGameScale > font * 16.0f) {
        const float fitWidth = (ImGui::GetContentRegionAvail().x - font * 3.0f) / 4.0f;
        scale = std::max(font * 4.0f, std::min(font * 16.0f, fitWidth)) / frameSide;
    }
    ImGui::SameLine();
    if (scale < kGameScale) {
        char shown[16];
        std::snprintf(shown, sizeof shown, "%.2g", static_cast<double>(scale));
        ImGui::TextDisabled(
            "%s", trf("sheet.previewInfoSmall", m_sheetForm.clip, std::to_string(m_sheetForm.player.position()), shown)
                      .c_str());
    } else {
        ImGui::TextDisabled(
            "%s", trf("sheet.previewInfo", m_sheetForm.clip, std::to_string(m_sheetForm.player.position())).c_str());
    }
    // Проигрыватель движка: шаги логики — по часам редактора (60 в секунду).
    const std::uint64_t steps = std::min<std::uint64_t>(m_time - std::min(m_time, m_sheetForm.lastTime), 10);
    m_sheetForm.lastTime = m_time;
    if (m_sheetForm.playing) {
        for (std::uint64_t i = 0; i < steps; ++i) {
            m_sheetForm.player.advance();
        }
    }

    // Клетки тайлсета текущей карты (тайл 0), иначе шахматка; персонаж — опорой на середину нижнего края.
    const bool tiles = m_map.def.has_value() && m_map.tilesetTexture.valid();
    const float tile = (tiles ? m_map.tileSize() : 48.0f) * scale;
    const float above = std::max(0.0f, static_cast<float>(def.anchorY) * scale - tile);
    const float gap = font;
    // Шаг между направлениями — по клетке или по кадру, что шире (кадр стоит опорой на середине клетки).
    const float column = std::max(tile, static_cast<float>(def.frameWidth) * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(column * 4.0f + gap * 3.0f, above + tile + ImGui::GetFontSize() * 1.5f));
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const auto tw = static_cast<float>(texture.width);
    const auto th = static_cast<float>(texture.height);
    for (int i = 0; i < 4; ++i) {
        const ImVec2 cell(origin.x + static_cast<float>(i) * (column + gap) + (column - tile) / 2.0f, origin.y + above);
        if (tiles) {
            const anim::FrameRect ground = anim::tileRect(m_map.tileset, 0);
            const auto gw = static_cast<float>(m_map.tilesetTexture.width);
            const auto gh = static_cast<float>(m_map.tilesetTexture.height);
            draw.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(m_map.tilesetTexture))), cell,
                          ImVec2(cell.x + tile, cell.y + tile),
                          ImVec2(static_cast<float>(ground.x) / gw, static_cast<float>(ground.y) / gh),
                          ImVec2(static_cast<float>(ground.x + ground.width) / gw,
                                 static_cast<float>(ground.y + ground.height) / gh));
        } else {
            draw.AddRectFilled(cell, ImVec2(cell.x + tile, cell.y + tile), IM_COL32(70, 110, 70, 255));
        }
        draw.AddRect(cell, ImVec2(cell.x + tile, cell.y + tile), IM_COL32(255, 255, 255, 50));
        const anim::FrameRect frame = anim::characterFrame(def, kDirections[i], m_sheetForm.player.frame());
        const float left = cell.x + tile / 2.0f - static_cast<float>(def.anchorX) * scale;
        const float top = cell.y + tile - static_cast<float>(def.anchorY) * scale;
        draw.AddImage(
            ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture))), ImVec2(left, top),
            ImVec2(left + static_cast<float>(frame.width) * scale, top + static_cast<float>(frame.height) * scale),
            ImVec2(static_cast<float>(frame.x) / tw, static_cast<float>(frame.y) / th),
            ImVec2(static_cast<float>(frame.x + frame.width) / tw, static_cast<float>(frame.y + frame.height) / th));
        draw.AddText(ImVec2(cell.x, cell.y + tile + 2.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                     tr(kDirectionTerms[i]));
    }
}

} // namespace rccfrg::editor
