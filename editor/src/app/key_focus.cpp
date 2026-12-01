// Фокус клавиатуры у кадра (решение 8 плана M6c): кадр расстановки врагов и предпросмотр анимации —
// не поля формы, а «холсты» со своими клавишами. Щелчок по кадру даёт ему фокус (вокруг — рамка);
// пока фокус у кадра, стрелки, Tab и Esc принадлежат ему (ImGui::SetKeyOwner) — навигация ImGui с
// клавиатуры их не получает и не уводит фокус на соседние поля. Esc, щелчок вне кадра, ввод текста или
// кадр, который перестали рисовать (другая запись, панель закрыта), — фокус уходит.

#include "editor_app.hpp"

#include <imgui_internal.h>

namespace rccfrg::editor {

namespace {

constexpr ImGuiKey kFrameKeys[] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow,
                                   ImGuiKey_DownArrow, ImGuiKey_Tab,        ImGuiKey_Escape};

} // namespace

bool EditorApp::frameKeyFocus() {
    KeyFrameFocus& focus = m_keyFocus;
    const ImGuiID id = ImGui::GetItemID();
    const int frame = ImGui::GetFrameCount();
    if (focus.id == id && focus.lastFrame < frame - 1) {
        focus.id = 0; // кадр не рисовался — фокус потерян
    }
    if (ImGui::IsItemActivated()) {
        if (focus.id != id) {
            focus.id = id;
            ++focus.series;
        }
    } else if (focus.id == id && !ImGui::IsItemHovered() &&
               (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        focus.id = 0;
    }
    if (focus.id == id &&
        (ImGui::GetIO().WantTextInput || ImGui::IsKeyPressed(ImGuiKey_Escape, ImGuiInputFlags_None, id))) {
        focus.id = 0;
    }
    if (focus.id != id) {
        return false;
    }
    focus.lastFrame = frame;
    for (const ImGuiKey key : kFrameKeys) {
        ImGui::SetKeyOwner(key, id);
    }
    return true;
}

bool EditorApp::frameKeyPressed(ImGuiKey key) const {
    return m_keyFocus.id != 0 && ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, m_keyFocus.id);
}

void EditorApp::drawFocusRing(ImDrawList& draw, ImVec2 min, ImVec2 max) {
    // Внутри кадра: снаружи рамку срезает край прокручиваемой формы.
    draw.AddRect(ImVec2(min.x + 1.5f, min.y + 1.5f), ImVec2(max.x - 1.5f, max.y - 1.5f), IM_COL32(40, 120, 255, 255), 0.0f,
                 3.0f);
}

} // namespace rccfrg::editor
