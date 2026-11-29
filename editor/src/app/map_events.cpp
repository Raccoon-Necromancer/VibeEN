// События на карте: создание, открытие в панели «Событие», копирование и вставка через системный
// буфер обмена (решение 8 плана M5b), перенос и удаление. Каждое действие — один шаг истории.

#include "editor_app.hpp"
#include "terms.hpp"

#include <rccfrg/core/log.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace rccfrg::editor {

namespace {

std::string threeDigits(int number) {
    char text[16];
    std::snprintf(text, sizeof(text), "%03d", number);
    return text;
}

} // namespace

void EditorApp::openMapEvent(int id) {
    if (m_map.id.empty() || id <= 0) {
        return;
    }
    m_event = {EventTarget::Kind::Map, m_map.id, id, 0};
    m_selectedEvent = id;
    m_showEvent = true;
    m_focusEvent = 3;
    m_selectPage = true;
    m_commandSelection = {};
    m_commandCursor = -1;
}

int EditorApp::createMapEvent(int x, int y) {
    if (!m_map.def || !m_map.def->contains(x, y)) {
        return 0;
    }
    int id = 0;
    editDocument(m_map.path, tr("history.newEvent"), [&](JsonDocument& map) {
        const int next = nextEventId(map);
        id = addEvent(map, newEvent(next, trf("event.defaultName", threeDigits(next)), x, y), x, y);
    });
    m_selectedEvent = id;
    return id;
}

void EditorApp::copyMapEvent(int id) {
    const JsonDocument* map = m_project->document(m_map.path);
    const int index = map != nullptr ? eventIndex(*map, id) : -1;
    if (index < 0) {
        return;
    }
    const JsonDocument items = JsonDocument::array({(*map)["events"][static_cast<std::size_t>(index)]});
    ImGui::SetClipboardText(clipboardText(ClipboardKind::Events, items).c_str());
    RCCFRG_LOG_INFO("editor", "Событие %d скопировано в буфер обмена", id);
}

bool EditorApp::clipboardHas(ClipboardKind kind) const {
    const char* text = ImGui::GetClipboardText();
    if (text == nullptr || std::strstr(text, "rccfrg.clipboard") == nullptr) {
        return false;
    }
    const std::optional<ClipboardContent> content = parseClipboard(text);
    return content && content->kind == kind && !content->items.empty();
}

void EditorApp::pasteMapEvents(int x, int y) {
    const char* text = ImGui::GetClipboardText();
    const std::optional<ClipboardContent> content = text != nullptr ? parseClipboard(text) : std::nullopt;
    if (!content || content->kind != ClipboardKind::Events || content->items.empty() || !m_map.def) {
        return;
    }
    const data::MapDef& def = *m_map.def;
    // События встают вокруг клетки (x, y) так же, как стояли относительно первого из них.
    const int baseX = intOr(content->items[0], "x", 0);
    const int baseY = intOr(content->items[0], "y", 0);
    int first = 0;
    editDocument(m_map.path, tr("history.pasteEvent"), [&](JsonDocument& map) {
        for (const JsonDocument& item : content->items) {
            const int cellX = std::clamp(x + intOr(item, "x", baseX) - baseX, 0, def.width - 1);
            const int cellY = std::clamp(y + intOr(item, "y", baseY) - baseY, 0, def.height - 1);
            const int id = addEvent(map, item, cellX, cellY);
            first = first == 0 ? id : first;
        }
    });
    m_selectedEvent = first;
}

void EditorApp::deleteMapEvent(int id) {
    if (id <= 0) {
        return;
    }
    editDocument(m_map.path, trf("history.deleteEvent", std::to_string(id)),
                 [&](JsonDocument& map) { removeEvent(map, id); });
    if (m_selectedEvent == id) {
        m_selectedEvent = 0;
    }
    if (m_event.kind == EventTarget::Kind::Map && m_event.mapId == m_map.id && m_event.id == id) {
        m_event = {};
    }
}

void EditorApp::moveMapEvent(int id, int x, int y) {
    if (!m_map.def || !m_map.def->contains(x, y)) {
        return;
    }
    editDocument(m_map.path, tr("history.moveEvent"), [&](JsonDocument& map) { moveEvent(map, id, x, y); });
}

} // namespace rccfrg::editor
