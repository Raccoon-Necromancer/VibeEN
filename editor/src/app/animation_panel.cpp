// Анимации (M6b, решения 4 и 5 плана M6b): ячейка листа, таймлайн кадров (миниатюры, выбор,
// перетаскивание, кадр удара, метки событий), ячейки кадра (клетка — щелчком по листу с сеткой, сдвиг —
// мышью прямо в предпросмотре, масштаб и прозрачность), события кадров (звук, вспышки, тряска) и
// предпросмотр: кадр 1280×720 с фоном боя и целью, анимацию проигрывает anim::EffectPlayer движка
// (60 шагов в секунду, как бой), со звуком, вспышками и тряской; место ячеек — тот же расчёт, что у экрана
// боя (ui::battleEffectCellRect).

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/editor/battle_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/ui/screens.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rccfrg::editor {

namespace {

constexpr float kFrameWidth = 1280.0f;
constexpr float kFrameHeight = 720.0f;
constexpr double kStepSeconds = 1.0 / 60.0;
constexpr int kPopupSteps = 56; // цифра урона видна столько же, сколько в бою
constexpr int kMaxOffset = 4096;
constexpr const char* kEventTypes[] = {"sound", "flash-target", "flash-screen", "shake"};
constexpr std::string_view kCellOrder[] = {"cell", "x", "y", "scale", "opacity"};
constexpr const char* kFramePayload = "rccfrg.animationFrame";

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);

ImU32 eventColor(std::string_view type) {
    if (type == "sound") {
        return IM_COL32(110, 170, 255, 255);
    }
    if (type == "flash-target") {
        return IM_COL32(255, 220, 90, 255);
    }
    if (type == "flash-screen") {
        return IM_COL32(245, 245, 245, 255);
    }
    return IM_COL32(255, 140, 70, 255);
}

ImTextureRef textureRef(const render::Texture& texture) {
    return ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture)));
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Ячейка листа

bool EditorApp::drawCellSize(const char* label, JsonDocument& animation, std::span<const std::string_view> order) {
    bool changed = false;
    const float width = ImGui::GetFontSize() * 5.0f;
    const auto sizeField = [&](const char* id, const char* key) {
        int value = intOr(animation, key, 0);
        ImGui::SetNextItemWidth(width);
        if (intField(id, value, value, 0)) {
            value = std::clamp(value, 0, 4096);
            if (value == 0) {
                animation.erase(key);
            } else {
                setOrdered(animation, key, value, order);
            }
            changed = true;
        }
    };
    sizeField("##cellWidth", "cellWidth");
    ImGui::SameLine();
    ImGui::TextUnformatted("×");
    ImGui::SameLine();
    sizeField("##cellHeight", "cellHeight");
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    helpMarker(tr("anim.cellSizeHint"));
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Предпросмотр: шаги проигрывателя движка

void EditorApp::animationSeek(int step) {
    AnimationPreview& p = m_animPreview;
    p.player.play(p.def ? &*p.def : nullptr);
    p.targetFlash = {};
    p.screenFlash = {};
    p.shake = {};
    p.blink = 0;
    p.hitAge = -1;
    p.step = 0;
    const int target = std::max(0, step);
    for (int i = 0; i < target && p.def; ++i) {
        animationTick(false);
    }
}

void EditorApp::animationTick(bool sound) {
    AnimationPreview& p = m_animPreview;
    // Порядок — как шаг экрана боя: таймеры вспышек и тряски, затем шаг анимации и её события.
    p.targetFlash.advance();
    p.screenFlash.advance();
    p.shake.advance();
    p.blink = std::max(0, p.blink - 1);
    if (p.hitAge >= 0) {
        ++p.hitAge;
    }
    p.player.advance(1);
    for (const data::AnimationEvent* event : p.player.events()) {
        switch (event->type) {
        case data::AnimationEventType::Sound:
            if (sound && !event->file.empty()) {
                playAudio(event->file, false, static_cast<float>(event->volume) / 100.0f,
                          static_cast<float>(event->pitch) / 100.0f);
            }
            break;
        case data::AnimationEventType::FlashTarget:
            p.targetFlash.start(event->color, event->steps);
            p.blink = std::max(p.blink, event->steps); // враг в бою от вспышки мигает
            break;
        case data::AnimationEventType::FlashScreen:
            p.screenFlash.start(event->color, event->steps);
            break;
        case data::AnimationEventType::Shake:
            p.shake.start(event->power, event->steps);
            break;
        }
    }
    if (p.player.hitNow()) {
        p.hitAge = 0;
    }
    ++p.step;
}

// Кадр 1280×720: фон боя, цель (враг или ячейка бойца партии), ячейки текущего кадра, вспышки, цифра
// на кадре удара. Ячейки выбранного кадра тянутся мышью (когда анимация не играет).
bool EditorApp::drawAnimationPreview(JsonDocument& animation) {
    AnimationPreview& p = m_animPreview;
    const data::Database& db = m_project->game().database;
    const float width = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 30.0f);
    if (width < 32.0f) {
        return false;
    }
    const float scale = width / kFrameWidth;
    const ImVec2 size(width, kFrameHeight * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##preview", size);
    // Щелчок по кадру даёт ему фокус клавиатуры: стрелки двигают ячейку (решение 8 плана M6c).
    const bool focused = frameKeyFocus();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    const bool released = ImGui::IsItemDeactivated();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    const auto toScreen = [&](float x, float y) { return ImVec2(origin.x + x * scale, origin.y + y * scale); };
    draw.PushClipRect(origin, end, true);
    draw.AddRectFilled(origin, end, IM_COL32(10, 13, 20, 255));
    if (!db.system.battle.background.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(db.system.battle.background);
            texture) {
            const auto w = static_cast<float>(texture.value->width);
            const auto h = static_cast<float>(texture.value->height);
            if (w > 0.0f && h > 0.0f) {
                const float cover = std::max(kFrameWidth / w, kFrameHeight / h);
                const float u = (1.0f - kFrameWidth / cover / w) / 2.0f;
                const float v = (1.0f - kFrameHeight / cover / h) / 2.0f;
                draw.AddImage(textureRef(*texture.value), origin, end, ImVec2(u, v), ImVec2(1.0f - u, 1.0f - v));
            }
        }
    }
    // Цель: враг посередине поля (как в группе по умолчанию) или ячейка бойца партии.
    const render::RectF field = ui::battleFieldRect(kFrameWidth, kFrameHeight, 1);
    const float shake = p.shake.offset();
    render::RectF targetRect;
    if (p.targetEnemy) {
        const int enemy = p.enemy > 0 ? p.enemy : (db.enemies.empty() ? 0 : db.enemies.front().id);
        int w = 0;
        int h = 0;
        std::optional<render::Texture> image;
        if (const std::string file = enemyImageOf(enemy); !file.empty()) {
            if (const data::LoadResult<render::Texture> texture = m_resources->texture(file); texture) {
                image = *texture.value;
                w = image->width;
                h = image->height;
            }
        }
        targetRect = ui::battleEnemyRect(field, kFrameHeight, 0.5, 0.85, w, h);
        targetRect.x += shake;
        const bool hidden = p.blink > 0 && (p.blink / 3) % 2 == 0; // мигание от вспышки, как в бою
        if (!hidden) {
            const ImVec2 a = toScreen(targetRect.x, targetRect.y);
            const ImVec2 b = toScreen(targetRect.x + targetRect.width, targetRect.y + targetRect.height);
            if (image) {
                draw.AddImage(textureRef(*image), a, b);
            } else {
                draw.AddRectFilled(a, b, IM_COL32(100, 180, 130, 200));
            }
        }
    } else {
        // Полоса партии с одним бойцом.
        targetRect = ui::battlePartyCellRect(kFrameWidth, kFrameHeight, 1, 0);
        const ImVec2 a = toScreen(targetRect.x - 8.0f, targetRect.y - 8.0f);
        const ImVec2 b = toScreen(kFrameWidth - 16.0f, targetRect.y + targetRect.height + 8.0f);
        draw.AddRectFilled(a, b, IM_COL32(10, 13, 26, 180));
        const data::Rgba8 c = p.targetFlash.color();
        if (c.a > 0) {
            draw.AddRectFilled(toScreen(targetRect.x, targetRect.y),
                               toScreen(targetRect.x + targetRect.width, targetRect.y + targetRect.height),
                               IM_COL32(c.r, c.g, c.b, c.a));
        }
        const std::string name = db.actors.empty() ? std::string("?") : m_project->text(db.actors.front().name);
        draw.AddText(toScreen(targetRect.x + 8.0f, targetRect.y + 10.0f), IM_COL32(235, 235, 235, 255), name.c_str());
    }
    // Ячейки текущего кадра — на точке привязки, как в бою.
    bool changed = false;
    if (p.def && !p.def->image.empty()) {
        if (const data::LoadResult<render::Texture> sheet = m_resources->texture(p.def->image); sheet) {
            const ui::EffectAnchor anchor =
                p.def->position == data::AnimationPosition::Screen
                    ? ui::battleEffectAnchor(ui::EffectAnchorKind::Field, field)
                    : ui::battleEffectAnchor(p.targetEnemy ? ui::EffectAnchorKind::Enemy : ui::EffectAnchorKind::Party,
                                             targetRect);
            const float base = kFrameHeight / 720.0f * static_cast<float>(p.def->scale) / 100.0f * anchor.scale;
            std::vector<data::AnimationCell> cells = p.player.cells();
            // Перетаскиваемая ячейка — по месту под мышью.
            const bool editable = !p.playing && p.player.frame() == p.frame;
            if (editable && p.dragging && p.dragCell >= 0 && static_cast<std::size_t>(p.dragCell) < cells.size()) {
                cells[static_cast<std::size_t>(p.dragCell)].x = p.dragX;
                cells[static_cast<std::size_t>(p.dragCell)].y = p.dragY;
            }
            const auto sw = static_cast<float>(sheet.value->width);
            const auto sh = static_cast<float>(sheet.value->height);
            std::vector<render::RectF> rects;
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const data::AnimationCell& cell = cells[i];
                const render::RectF rect = ui::battleEffectCellRect(*p.def, cell, sheet.value->width,
                                                                    sheet.value->height, kFrameHeight, anchor);
                const render::RectF src =
                    ui::effectCellSource(*p.def, cell.cell, sheet.value->width, sheet.value->height);
                rects.push_back(rect);
                draw.AddImage(textureRef(*sheet.value), toScreen(rect.x, rect.y),
                              toScreen(rect.x + rect.width, rect.y + rect.height), ImVec2(src.x / sw, src.y / sh),
                              ImVec2((src.x + src.width) / sw, (src.y + src.height) / sh),
                              IM_COL32(255, 255, 255, std::clamp(cell.opacity, 0, 255)));
                if (editable && static_cast<int>(i) == p.cell) {
                    draw.AddRect(toScreen(rect.x, rect.y), toScreen(rect.x + rect.width, rect.y + rect.height),
                                 IM_COL32(255, 210, 90, 200));
                }
            }
            // Ячейку выбранного кадра можно перетащить мышью (сдвиг — в пикселях листа).
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float mx = (mouse.x - origin.x) / scale;
            const float my = (mouse.y - origin.y) / scale;
            if (editable && activated) {
                for (std::size_t i = rects.size(); i-- > 0;) {
                    const render::RectF& r = rects[i];
                    if (mx >= r.x && mx <= r.x + r.width && my >= r.y && my <= r.y + r.height) {
                        p.cell = static_cast<int>(i);
                        p.dragging = true;
                        p.dragCell = static_cast<int>(i);
                        p.grabX = mx - (anchor.x + static_cast<float>(cells[i].x) * base);
                        p.grabY = my - (anchor.y + static_cast<float>(cells[i].y) * base);
                        p.dragX = cells[i].x;
                        p.dragY = cells[i].y;
                        break;
                    }
                }
            }
            if (p.dragging && active && base > 0.0f) {
                p.dragX = std::clamp(static_cast<int>(std::lround((mx - p.grabX - anchor.x) / base)), -kMaxOffset,
                                     kMaxOffset);
                p.dragY = std::clamp(static_cast<int>(std::lround((my - p.grabY - anchor.y) / base)), -kMaxOffset,
                                     kMaxOffset);
            }
            // Кадр с фокусом: стрелки двигают выбранную ячейку выбранного кадра на 1 пиксель листа (с Shift —
            // на 10), Tab — следующая ячейка кадра. Серия нажатий у одной ячейки — один шаг истории.
            JsonDocument& framesJson = animation["frames"];
            if (focused && editable && !p.dragging && framesJson.is_array() && p.frame >= 0 &&
                static_cast<std::size_t>(p.frame) < framesJson.size()) {
                JsonDocument cellsJson = frameCells(framesJson[static_cast<std::size_t>(p.frame)]);
                const bool shift = ImGui::GetIO().KeyShift;
                const int n = static_cast<int>(cellsJson.size());
                if (n > 0 && frameKeyPressed(ImGuiKey_Tab)) {
                    p.cell = (std::clamp(p.cell, 0, n - 1) + (shift ? n - 1 : 1)) % n;
                }
                const int step = shift ? 10 : 1;
                int dx = 0;
                int dy = 0;
                dx -= frameKeyPressed(ImGuiKey_LeftArrow) ? step : 0;
                dx += frameKeyPressed(ImGuiKey_RightArrow) ? step : 0;
                dy -= frameKeyPressed(ImGuiKey_UpArrow) ? step : 0;
                dy += frameKeyPressed(ImGuiKey_DownArrow) ? step : 0;
                if ((dx != 0 || dy != 0) && p.cell >= 0 && p.cell < n) {
                    JsonDocument& cell = cellsJson[static_cast<std::size_t>(p.cell)];
                    setOrdered(cell, "x", std::clamp(intOr(cell, "x", 0) + dx, -kMaxOffset, kMaxOffset), kCellOrder);
                    setOrdered(cell, "y", std::clamp(intOr(cell, "y", 0) + dy, -kMaxOffset, kMaxOffset), kCellOrder);
                    framesJson[static_cast<std::size_t>(p.frame)] = compactFrame(cellsJson);
                    changed = true;
                    m_historySeries = "anim/" + std::to_string(p.animation) + "/" + std::to_string(p.frame) + "/" +
                                      std::to_string(p.cell) + "/" + std::to_string(m_keyFocus.series);
                }
            }
            if (p.dragging && released) {
                // Отпустили — сдвиг пишется в кадр одним шагом истории.
                JsonDocument& frames = animation["frames"];
                if (frames.is_array() && p.frame >= 0 && static_cast<std::size_t>(p.frame) < frames.size()) {
                    JsonDocument cellsJson = frameCells(frames[static_cast<std::size_t>(p.frame)]);
                    if (p.dragCell >= 0 && static_cast<std::size_t>(p.dragCell) < cellsJson.size()) {
                        cellsJson[static_cast<std::size_t>(p.dragCell)]["x"] = p.dragX;
                        cellsJson[static_cast<std::size_t>(p.dragCell)]["y"] = p.dragY;
                        frames[static_cast<std::size_t>(p.frame)] = compactFrame(cellsJson);
                        changed = true;
                    }
                }
                p.dragging = false;
                p.dragCell = -1;
            }
        }
    }
    // Цифра урона на кадре удара — над целью, как в бою.
    if (p.hitAge >= 0 && p.hitAge < kPopupSteps) {
        const char* text = "123";
        ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.6f);
        const ImVec2 textSize = ImGui::CalcTextSize(text);
        const float top = p.targetEnemy ? targetRect.y + targetRect.height * 0.3f : targetRect.y - 36.0f;
        const ImVec2 at = toScreen(targetRect.x + targetRect.width / 2.0f, top - 0.25f * static_cast<float>(p.hitAge));
        draw.AddText(ImVec2(at.x - textSize.x / 2.0f + 2.0f, at.y + 2.0f), IM_COL32(0, 0, 0, 190), text);
        draw.AddText(ImVec2(at.x - textSize.x / 2.0f, at.y), IM_COL32(255, 255, 255, 255), text);
        ImGui::PopFont();
    }
    // Вспышка экрана — поверх всего.
    if (const data::Rgba8 c = p.screenFlash.color(); c.a > 0) {
        draw.AddRectFilled(origin, end, IM_COL32(c.r, c.g, c.b, c.a));
    }
    draw.PopClipRect();
    draw.AddRect(origin, end, IM_COL32(255, 255, 255, 60));
    if (focused) {
        drawFocusRing(draw, origin, end);
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Таймлайн, ячейки кадра, события

bool EditorApp::drawAnimationFrames(JsonDocument& animation, std::span<const std::string_view> order) {
    AnimationPreview& p = m_animPreview;
    const int id = intOr(animation, "id", 0);
    if (!animation.contains("frames") || !animation["frames"].is_array() || animation["frames"].empty()) {
        setOrdered(animation, "frames", JsonDocument::array({-1}), order);
    }
    const JsonDocument before = animation;
    // Рабочая копия — движком: по ней играет предпросмотр (пересобирается, когда запись меняется).
    const std::string json = data::writeJson(animation, data::JsonStyle::Compact);
    const bool newRecord = p.animation != id;
    if (newRecord) {
        p = {};
        p.animation = id;
    }
    std::string parseError;
    if (json != p.json) {
        p.json = json;
        p.def = parseAnimationRecord(animation, parseError);
        p.parseError = parseError;
        // Новая запись — сразу первый кадр (кадр f виден после шага f × frameSteps + 1).
        animationSeek(newRecord ? 1 : p.step);
    }
    JsonDocument& frames = animation["frames"];
    const int frameCount = static_cast<int>(frames.size());
    p.frame = std::clamp(p.frame, 0, frameCount - 1);
    const int frameSteps = std::max(1, intOr(animation, "frameSteps", 4));
    const int duration = p.def ? std::max(1, p.def->durationSteps()) : frameCount * frameSteps;
    const auto selectFrame = [&](int frame) {
        p.frame = std::clamp(frame, 0, frameCount - 1);
        p.cell = 0;
        p.playing = false;
        animationSeek(p.frame * frameSteps + 1); // кадр f виден после шага f × frameSteps + 1
    };

    // Проигрывание: шаги по времени, 60 в секунду.
    if (p.playing && p.def) {
        p.clock += ImGui::GetIO().DeltaTime;
        while (p.clock >= kStepSeconds) {
            p.clock -= kStepSeconds;
            if (p.player.finished() && p.hitAge >= kPopupSteps) {
                if (p.loop) {
                    animationSeek(0);
                } else {
                    p.playing = false;
                    break;
                }
            }
            animationTick(true);
        }
    }

    // Цель предпросмотра.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("anim.target"));
    ImGui::SameLine();
    int target = p.targetEnemy ? 0 : 1;
    if (ImGui::RadioButton(tr("anim.targetEnemy"), &target, 0)) {
        p.targetEnemy = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    int enemy = p.enemy > 0
                    ? p.enemy
                    : (m_project->game().database.enemies.empty() ? 0 : m_project->game().database.enemies.front().id);
    if (dbRecordCombo("##targetEnemy", DbSection::Enemies, enemy, false)) {
        p.enemy = enemy;
        p.targetEnemy = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("anim.targetParty"), &target, 1)) {
        p.targetEnemy = false;
    }
    bool changed = drawAnimationPreview(animation);

    // Управление: ▶ / ⏸, в начало, кадр назад и вперёд, бегунок, «По кругу».
    if (ImGui::Button(p.playing ? tr("anim.pause") : tr("anim.play"))) {
        if (!p.playing && (p.player.finished() || p.step >= duration)) {
            animationSeek(0);
        }
        p.playing = !p.playing;
        p.clock = 0.0;
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##prevFrame", ImGuiDir_Left)) {
        selectFrame(p.frame - 1);
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##nextFrame", ImGuiDir_Right)) {
        selectFrame(p.frame + 1);
    }
    ImGui::SameLine();
    // После конца анимации шаги идут, пока гаснет цифра урона, — показывается конец.
    int step = std::min(p.step, duration);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    if (ImGui::SliderInt("##step", &step, 0, duration)) {
        p.playing = false;
        animationSeek(step);
        if (p.player.frame() >= 0) {
            p.frame = p.player.frame();
        }
    }
    ImGui::SameLine();
    ImGui::Checkbox(tr("anim.loop"), &p.loop);
    ImGui::TextDisabled("%s", trf("anim.stepInfo", std::to_string(std::min(p.step, duration)), std::to_string(duration),
                                  p.player.frame() >= 0 ? std::to_string(p.player.frame() + 1) : std::string("—"))
                                  .c_str());
    if (!p.parseError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", p.parseError.c_str());
        ImGui::PopStyleColor();
    }

    // Таймлайн: миниатюры кадров, под ними — кадр удара и метки событий.
    const int hit = intOr(animation, "hit", -1);
    const int hitFrame = hit >= 0 ? hit : (frameCount - 1) / 2;
    const JsonDocument* events = fieldOf(animation, "events");
    std::optional<render::Texture> sheet;
    if (const std::string image = stringOr(animation, "image"); !image.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(image); texture) {
            sheet = *texture.value;
        }
    }
    const float thumb = ImGui::GetFontSize() * 3.2f;
    std::optional<std::pair<int, int>> move;
    ImGui::BeginChild("timeline", ImVec2(0.0f, thumb + ImGui::GetFontSize() * 2.6f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = 0; i < frameCount; ++i) {
        ImGui::PushID(i);
        if (i > 0) {
            ImGui::SameLine(0.0f, 4.0f);
        }
        ImGui::BeginGroup();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##frame", ImVec2(thumb, thumb))) {
            selectFrame(i);
        }
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload(kFramePayload, &i, sizeof i);
            ImGui::TextUnformatted(trf("anim.frameN", std::to_string(i + 1)).c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kFramePayload)) {
                int from = 0;
                std::memcpy(&from, payload->Data, sizeof from);
                move = std::make_pair(from, i);
            }
            ImGui::EndDragDropTarget();
        }
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const ImVec2 b(at.x + thumb, at.y + thumb);
        draw.AddRectFilled(at, b, IM_COL32(28, 30, 36, 255));
        const JsonDocument cells = frameCells(frames[static_cast<std::size_t>(i)]);
        if (cells.empty()) {
            draw.AddText(ImVec2(at.x + thumb * 0.42f, at.y + thumb * 0.35f), IM_COL32(120, 120, 130, 255), "—");
        } else if (sheet && p.def) {
            const int cell = intOr(cells[0], "cell", 0);
            const render::RectF src = ui::effectCellSource(*p.def, cell, sheet->width, sheet->height);
            const auto sw = static_cast<float>(sheet->width);
            const auto sh = static_cast<float>(sheet->height);
            draw.AddImage(textureRef(*sheet), ImVec2(at.x + 2.0f, at.y + 2.0f), ImVec2(b.x - 2.0f, b.y - 2.0f),
                          ImVec2(src.x / sw, src.y / sh), ImVec2((src.x + src.width) / sw, (src.y + src.height) / sh));
        }
        const bool selected = i == p.frame;
        const bool playing = p.player.frame() == i;
        draw.AddRect(at, b,
                     selected  ? IM_COL32(255, 210, 90, 255)
                     : playing ? IM_COL32(120, 200, 255, 255)
                               : IM_COL32(80, 80, 90, 255),
                     0.0f, selected ? 2.0f : 1.0f);
        draw.AddText(ImVec2(at.x + 3.0f, at.y + 1.0f), IM_COL32(220, 220, 220, 200), std::to_string(i + 1).c_str());
        // Под кадром: удар и события.
        const ImVec2 marks = ImGui::GetCursorScreenPos();
        float x = marks.x + 2.0f;
        const float y = marks.y + ImGui::GetFontSize() * 0.5f;
        std::string tooltip;
        if (i == hitFrame) {
            draw.AddTriangleFilled(ImVec2(x, y + 5.0f), ImVec2(x + 10.0f, y + 5.0f), ImVec2(x + 5.0f, y - 4.0f),
                                   hit >= 0 ? IM_COL32(255, 90, 80, 255) : IM_COL32(255, 90, 80, 120));
            x += 14.0f;
            tooltip += std::string(tr(hit >= 0 ? "anim.hitMark" : "anim.hitDefault")) + "\n";
        }
        if (events != nullptr && events->is_array()) {
            for (const JsonDocument& event : *events) {
                if (intOr(event, "frame", 0) != i) {
                    continue;
                }
                const std::string type = stringOr(event, "type");
                draw.AddCircleFilled(ImVec2(x + 4.0f, y), 4.0f, eventColor(type));
                x += 11.0f;
                tooltip += std::string(tr(("dbvalue.animEvent." + type).c_str())) + "\n";
            }
        }
        ImGui::Dummy(ImVec2(thumb, ImGui::GetFontSize()));
        ImGui::EndGroup();
        if (ImGui::IsItemHovered() && !tooltip.empty()) {
            tooltip.pop_back();
            ImGui::SetTooltip("%s", tooltip.c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (move &&
        moveAnimationFrame(animation, static_cast<std::size_t>(move->first), static_cast<std::size_t>(move->second))) {
        p.frame = move->second;
    }

    // Кнопки кадров.
    const auto selectedCells = [&]() { return frameCells(animation["frames"][static_cast<std::size_t>(p.frame)]); };
    if (ImGui::SmallButton(tr("anim.addFrame"))) {
        // После выбранного — следующая клетка листа.
        const JsonDocument cells = selectedCells();
        const int next = cells.empty() ? 0 : intOr(cells[cells.size() - 1], "cell", 0) + 1;
        insertAnimationFrame(animation, static_cast<std::size_t>(p.frame) + 1, next);
        selectFrame(p.frame + 1);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("anim.copyFrame"))) {
        const JsonDocument copy = animation["frames"][static_cast<std::size_t>(p.frame)];
        insertAnimationFrame(animation, static_cast<std::size_t>(p.frame) + 1, copy);
        selectFrame(p.frame + 1);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("anim.emptyFrame"))) {
        insertAnimationFrame(animation, static_cast<std::size_t>(p.frame) + 1, -1);
        selectFrame(p.frame + 1);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(animation["frames"].size() <= 1);
    if (ImGui::SmallButton(tr("anim.removeFrame"))) {
        removeAnimationFrame(animation, static_cast<std::size_t>(p.frame));
        p.frame = std::min(p.frame, static_cast<int>(animation["frames"].size()) - 1);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("anim.hitHere"))) {
        setOrdered(animation, "hit", p.frame, order);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("anim.hitHint"));
    }
    if (animation.contains("hit")) {
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("anim.hitReset"))) {
            animation.erase("hit");
        }
    }
    hintText(tr("anim.timelineHint"));

    // Ячейки выбранного кадра.
    ImGui::SeparatorText(trf("anim.frameTitle", std::to_string(p.frame + 1)).c_str());
    JsonDocument cells = selectedCells();
    const JsonDocument cellsBefore = cells;
    p.cell = std::clamp(p.cell, 0, std::max(0, static_cast<int>(cells.size()) - 1));
    std::optional<std::size_t> removeCell;
    if (cells.empty()) {
        hintText(tr("anim.frameEmpty"));
    }
    for (std::size_t i = 0; i < cells.size(); ++i) {
        JsonDocument& cell = cells[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::RadioButton(trf("anim.cellN", std::to_string(intOr(cell, "cell", 0))).c_str(),
                               p.cell == static_cast<int>(i))) {
            p.cell = static_cast<int>(i);
        }
        ImGui::SameLine();
        const float number = ImGui::GetFontSize() * 3.5f;
        const auto value = [&](const char* label, const char* key, int min, int max) {
            int v = intOr(cell, key, 0);
            ImGui::SetNextItemWidth(number);
            if (intField(label, v, v, 0)) {
                setOrdered(cell, key, std::clamp(v, min, max), kCellOrder);
            }
            ImGui::SameLine();
        };
        value("x", "x", -kMaxOffset, kMaxOffset);
        value("y", "y", -kMaxOffset, kMaxOffset);
        if (removeButton()) {
            removeCell = i;
        }
        // Вторая строка: масштаб и прозрачность ячейки.
        ImGui::Indent(ImGui::GetFontSize() * 1.5f);
        int cellScale = intOr(cell, "scale", 100);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ImGui::SliderInt(tr("anim.cellScale"), &cellScale, 10, 400, "%d %%")) {
            setOrdered(cell, "scale", std::clamp(cellScale, 1, 1000), kCellOrder);
        }
        ImGui::SameLine();
        int opacity = intOr(cell, "opacity", 255);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ImGui::SliderInt(tr("anim.cellOpacity"), &opacity, 0, 255)) {
            setOrdered(cell, "opacity", opacity, kCellOrder);
        }
        ImGui::Unindent(ImGui::GetFontSize() * 1.5f);
        ImGui::PopID();
    }
    if (removeCell) {
        cells.erase(*removeCell);
    }
    if (ImGui::SmallButton(tr("anim.addCell"))) {
        JsonDocument cell = cells.empty() ? frameCells(0)[0] : cells[cells.size() - 1];
        cells.push_back(std::move(cell));
        p.cell = static_cast<int>(cells.size()) - 1;
    }

    // Лист с сеткой: щелчок — клетка выбранной ячейки (в пустом кадре — новая ячейка). Крупный лист (до 2048×2048
    // и больше) — «вписать», ×1 или ×2 в области с прокруткой; рисуются только видимые клетки, номера — если
    // помещаются в клетку.
    if (sheet && p.def) {
        const int cellWidth = p.def->cellWidth > 0 ? p.def->cellWidth : sheet->height;
        const int cellHeight = p.def->cellHeight > 0 ? p.def->cellHeight : sheet->height;
        const int columns = std::max(1, sheet->width / std::max(1, cellWidth));
        const int rows = std::max(1, sheet->height / std::max(1, cellHeight));
        const char* zooms[] = {tr("assets.zoomFit"), "×1", "×2"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        ImGui::Combo(tr("anim.sheetZoom"), &p.sheetZoom, zooms, 3);
        p.sheetZoom = std::clamp(p.sheetZoom, 0, 2);
        const float available = ImGui::GetContentRegionAvail().x;
        const float fit =
            std::min(1.0f, std::min(available, ImGui::GetFontSize() * 34.0f) / static_cast<float>(sheet->width));
        const float sheetScale = p.sheetZoom == 0 ? fit : static_cast<float>(p.sheetZoom);
        const ImVec2 sheetSize(static_cast<float>(sheet->width) * sheetScale,
                               static_cast<float>(sheet->height) * sheetScale);
        const float height = std::min(sheetSize.y, ImGui::GetFontSize() * 30.0f);
        const float scrollbar = sheetSize.x > available ? ImGui::GetStyle().ScrollbarSize : 0.0f;
        ImGui::BeginChild("sheet", ImVec2(0.0f, height + scrollbar), ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("##sheet", sheetSize);
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        draw.AddRectFilled(at, ImVec2(at.x + sheetSize.x, at.y + sheetSize.y), IM_COL32(24, 26, 32, 255));
        draw.AddImage(textureRef(*sheet), at, ImVec2(at.x + sheetSize.x, at.y + sheetSize.y));
        const float cw = static_cast<float>(cellWidth) * sheetScale;
        const float ch = static_cast<float>(cellHeight) * sheetScale;
        const bool numbers = cw >= ImGui::CalcTextSize(std::to_string(columns * rows - 1).c_str()).x + 6.0f &&
                             ch >= ImGui::GetFontSize() + 2.0f;
        const GridSpan span = visibleCells(draw, at, ImVec2(cw, ch), columns, rows);
        for (int row = span.firstRow; row < span.lastRow; ++row) {
            for (int column = span.firstColumn; column < span.lastColumn; ++column) {
                const int index = row * columns + column;
                const ImVec2 a(at.x + static_cast<float>(column) * cw, at.y + static_cast<float>(row) * ch);
                const ImVec2 b(a.x + cw, a.y + ch);
                bool used = false;
                bool chosen = false;
                for (std::size_t i = 0; i < cells.size(); ++i) {
                    if (intOr(cells[i], "cell", 0) == index) {
                        used = true;
                        chosen = chosen || static_cast<int>(i) == p.cell;
                    }
                }
                draw.AddRect(a, b,
                             chosen ? IM_COL32(255, 210, 90, 255)
                             : used ? IM_COL32(120, 200, 255, 220)
                                    : IM_COL32(255, 255, 255, 40),
                             0.0f, chosen ? 2.0f : 1.0f);
                if (numbers) {
                    draw.AddText(ImVec2(a.x + 3.0f, a.y + 1.0f), IM_COL32(220, 220, 220, 160),
                                 std::to_string(index).c_str());
                }
            }
        }
        if (ImGui::IsItemHovered()) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - at.x) / cw), 0, columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - at.y) / ch), 0, rows - 1);
            ImGui::SetTooltip("%s", trf("anim.cellN", std::to_string(row * columns + column)).c_str());
        }
        if (clicked) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - at.x) / cw), 0, columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - at.y) / ch), 0, rows - 1);
            const int index = row * columns + column;
            if (cells.empty()) {
                cells.push_back(frameCells(index)[0]);
                p.cell = 0;
            } else {
                setOrdered(cells[static_cast<std::size_t>(p.cell)], "cell", index, kCellOrder);
            }
        }
        ImGui::EndChild();
        hintText(tr("anim.sheetHint"));
    } else if (!stringOr(animation, "image").empty()) {
        hintText(tr("anim.noSheet"));
    }
    if (cells != cellsBefore) {
        animation["frames"][static_cast<std::size_t>(p.frame)] = compactFrame(cells);
    }

    // События кадров.
    ImGui::SeparatorText(tr("anim.events"));
    JsonDocument list = valueOr(animation, "events", JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument eventsBefore = list;
    const std::span<const std::string_view> eventOrder = animationEventKeyOrder();
    std::optional<std::size_t> removeEvent;
    const int framesNow = static_cast<int>(animation["frames"].size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& event = list[i];
        ImGui::PushID(static_cast<int>(i));
        const float number = ImGui::GetFontSize() * 3.5f;
        int frame = intOr(event, "frame", 0) + 1;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("anim.eventFrame"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(number);
        if (intField("##frame", frame, frame, 0)) {
            setOrdered(event, "frame", std::clamp(frame, 1, framesNow) - 1, eventOrder);
        }
        ImGui::SameLine();
        std::string type = stringOr(event, "type", "sound");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        if (valueCombo("##type", "dbvalue.animEvent.", kEventTypes, type)) {
            // Новый вид — поля по умолчанию, чтобы событие сразу разбиралось.
            JsonDocument fresh = JsonDocument::object({{"frame", intOr(event, "frame", 0)}, {"type", type}});
            if (type == "sound") {
                const std::vector<std::string> sounds = assetFiles("assets/audio/sounds", true);
                fresh["file"] = sounds.empty() ? std::string("assets/audio/sounds/") : sounds.front();
            } else if (type == "shake") {
                fresh["power"] = 5;
                fresh["steps"] = 12;
            } else {
                fresh["color"] = type == "flash-screen" ? "#ffffff60" : "#ffffffc0";
                fresh["steps"] = 8;
            }
            event = std::move(fresh);
        }
        ImGui::SameLine();
        if (removeButton()) {
            removeEvent = i;
        }
        // Вторая строка: поля вида события.
        ImGui::Indent(ImGui::GetFontSize() * 1.5f);
        if (type == "sound") {
            std::string file = stringOr(event, "file");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13.0f);
            if (audioCombo("##file", "assets/audio/sounds", file, false)) {
                setOrdered(event, "file", file, eventOrder);
            }
            int volume = intOr(event, "volume", 100);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            if (ImGui::SliderInt(tr("anim.volume"), &volume, 0, 100, "%d %%")) {
                setOrdered(event, "volume", volume, eventOrder);
            }
            ImGui::SameLine();
            int pitch = intOr(event, "pitch", 100);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            if (ImGui::SliderInt(tr("anim.pitch"), &pitch, 50, 200, "%d %%")) {
                setOrdered(event, "pitch", pitch, eventOrder);
            }
        } else if (type == "shake") {
            int power = intOr(event, "power", 5);
            ImGui::SetNextItemWidth(number);
            if (intField(tr("anim.power"), power, power, 0)) {
                setOrdered(event, "power", std::clamp(power, 1, 64), eventOrder);
            }
            ImGui::SameLine();
            int steps = intOr(event, "steps", 12);
            ImGui::SetNextItemWidth(number);
            if (intField(tr("anim.steps"), steps, steps, 0)) {
                setOrdered(event, "steps", std::clamp(steps, 1, 600), eventOrder);
            }
        } else {
            const data::Rgba8 color =
                data::parseHexColor(stringOr(event, "color", "#ffffffa0")).value_or(data::Rgba8{255, 255, 255, 160});
            float rgba[4] = {static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                             static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f};
            if (ImGui::ColorEdit4(tr("anim.color"), rgba,
                                  ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar |
                                      ImGuiColorEditFlags_AlphaPreviewHalf)) {
                const auto channel = [](float v) {
                    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
                };
                setOrdered(event, "color",
                           colorText({channel(rgba[0]), channel(rgba[1]), channel(rgba[2]), channel(rgba[3])}),
                           eventOrder);
            }
            ImGui::SameLine();
            int steps = intOr(event, "steps", 8);
            ImGui::SetNextItemWidth(number);
            if (intField(tr("anim.steps"), steps, steps, 0)) {
                setOrdered(event, "steps", std::clamp(steps, 1, 600), eventOrder);
            }
        }
        ImGui::Unindent(ImGui::GetFontSize() * 1.5f);
        ImGui::PopID();
    }
    if (removeEvent) {
        list.erase(*removeEvent);
    }
    if (ImGui::SmallButton(tr("anim.addEvent"))) {
        // На выбранном кадре — звук (первый файл звуков проекта).
        const std::vector<std::string> sounds = assetFiles("assets/audio/sounds", true);
        JsonDocument event = JsonDocument::object({{"frame", p.frame}, {"type", "sound"}});
        event["file"] = sounds.empty() ? std::string("assets/audio/sounds/") : sounds.front();
        list.push_back(std::move(event));
    }
    hintText(tr("anim.eventsHint"));
    if (list != eventsBefore) {
        if (list.empty()) {
            animation.erase("events");
        } else {
            setOrdered(animation, "events", std::move(list), order);
        }
    }
    return changed || animation != before;
}

} // namespace rccfrg::editor
