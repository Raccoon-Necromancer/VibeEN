// Поля файла проекта game.rccfrg в разделах окон «Технологии», «Геймплей» и «Графика» (шаг M14a): ID и язык проекта,
// стартовая точка (карта и клетка на мини-карте — как у команды «Перенос»), шрифт, скин окон, значок и сборка.
// Остальные поля проекта — обычные виды описаний полей (database_fields.cpp): название — текст с ключом строк,
// лист героя, звуки окон и титул.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "message_preview.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace rccfrg::editor {

namespace {

// ID проекта — как у data::parseProject: латинские буквы, цифры, «-» и «_».
bool validProjectId(std::string_view id) {
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

constexpr std::string_view kFontExtensions[] = {".ttf", ".otf"};
constexpr std::string_view kMetaExtensions[] = {".meta.json"};
constexpr std::string_view kStringsExtensions[] = {".json"};
constexpr std::string_view kStartOrder[] = {"map", "x", "y", "direction"};

// Выбор файла из списка (без превью): пусто — «нет файла».
bool fileListCombo(const char* label, const std::vector<std::string>& files, std::string& file, bool allowNone) {
    bool changed = false;
    if (ImGui::BeginCombo(label, file.empty() ? tr("form.noFile") : file.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (allowNone && ImGui::Selectable(tr("form.noFile"), file.empty()) && !file.empty()) {
            file.clear();
            changed = true;
        }
        for (const std::string& candidate : files) {
            if (ImGui::Selectable(candidate.c_str(), candidate == file) && candidate != file) {
                file = candidate;
                changed = true;
            }
        }
        if (files.empty()) {
            ImGui::TextDisabled("%s", tr("section.noFiles"));
        }
        ImGui::EndCombo();
    }
    return changed;
}

} // namespace

bool EditorApp::drawProjectField(const DbField& field, const char* label, JsonDocument& object,
                                 std::span<const std::string_view> order) {
    const std::string key(field.key);
    bool changed = false;
    const auto setFile = [&](const std::string& file) {
        if (file.empty() && field.optional) {
            object.erase(key);
        } else {
            setOrdered(object, key, file, order);
        }
        changed = true;
    };
    switch (field.kind) {
    case DbFieldKind::ProjectId: {
        std::string edited;
        const std::string current = stringOr(object, key);
        if (textField(label, current, edited)) {
            if (validProjectId(edited)) {
                m_badProjectId.clear();
                setFile(edited);
            } else {
                m_badProjectId = edited;
            }
        }
        helpMarker(tr("dbhint.projectId"));
        if (!m_badProjectId.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.4f, 1.0f), "%s",
                               trf("section.badProjectId", m_badProjectId, current).c_str());
            ImGui::PopTextWrapPos();
        }
        break;
    }
    case DbFieldKind::Language: {
        // Язык игры — таблица строк, которая есть в проекте (data/strings/<язык>.json).
        std::vector<std::string> languages;
        for (const std::string& file : listFolderFiles(*m_project, "data/strings", kStringsExtensions, false)) {
            const std::size_t slash = file.rfind('/');
            languages.push_back(file.substr(slash + 1, file.size() - slash - 1 - 5));
        }
        std::string language = stringOr(object, key, "ru");
        if (fileListCombo(label, languages, language, false)) {
            setFile(language);
        }
        helpMarker(tr("dbhint.gameLanguage"));
        break;
    }
    case DbFieldKind::StartPoint:
        ImGui::SeparatorText(label);
        changed = drawStartPoint(object, key, order);
        break;
    case DbFieldKind::Font: {
        std::string font = stringOr(object, key);
        if (fileListCombo(label, listFolderFiles(*m_project, "assets/fonts", kFontExtensions, true), font, true)) {
            setFile(font);
        }
        helpMarker(tr("dbhint.font"));
        break;
    }
    case DbFieldKind::WindowSkin: {
        std::string skin = stringOr(object, key);
        if (fileListCombo(label, listFolderFiles(*m_project, "assets/system", kMetaExtensions, true), skin, true)) {
            setFile(skin);
        }
        helpMarker(tr("dbhint.windowSkin"));
        break;
    }
    case DbFieldKind::GameIcon:
        changed = drawGameIcon(label, object, order);
        break;
    case DbFieldKind::Features:
        changed = drawFeatures(field, object, order);
        break;
    case DbFieldKind::LetterPages:
        changed = drawLetterPages(label, object, order);
        break;
    case DbFieldKind::KeyBindings:
        changed = drawKeyBindings(label, object, order);
        break;
    case DbFieldKind::ButtonPrompts:
        changed = drawButtonPrompts(label, object, order);
        break;
    case DbFieldKind::Build:
        ImGui::SeparatorText(label);
        changed = drawBuildFields(object, false);
        ImGui::SeparatorText(tr("build.android"));
        changed = drawBuildFields(object, true) || changed;
        if (ImGui::Button(tr("section.openBuild"))) {
            openBuildWindow();
        }
        break;
    default:
        break;
    }
    return changed;
}

bool EditorApp::drawButtonPrompts(const char* label, JsonDocument& project, std::span<const std::string_view> order) {
    // Свой лист значков (M16e): PNG из assets/system — ряды видов (Xbox, PlayStation, Nintendo, общий, экранный
    // геймпад, клавиатура), столбцы — кнопки; занятые клетки заменяют значки движка. Без листа — значки движка.
    static constexpr std::string_view kPngExtensions[] = {".png"};
    static constexpr std::string_view kSheetOrder[] = {"image", "cell"};
    const std::string key = "buttonPrompts";
    ImGui::SeparatorText(label);
    JsonDocument sheet =
        project.contains(key) && project[key].is_object() ? project[key] : JsonDocument(JsonDocument::object());
    const JsonDocument before = sheet;
    std::string image = stringOr(sheet, "image");
    if (fileListCombo(tr("dbfield.promptSheet"), listFolderFiles(*m_project, "assets/system", kPngExtensions, true),
                      image, true)) {
        setOrdered(sheet, "image", image, kSheetOrder);
    }
    helpMarker(tr("dbhint.promptSheet"));
    int cell = intOr(sheet, "cell", data::kDefaultPromptCell);
    if (!image.empty()) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::InputInt(tr("dbfield.promptCell"), &cell, 4, 16)) {
            cell = std::clamp(cell, data::kMinPromptCell, data::kMaxPromptCell);
            if (cell == data::kDefaultPromptCell) {
                sheet.erase("cell");
            } else {
                setOrdered(sheet, "cell", cell, kSheetOrder);
            }
        }
    }
    bool changed = false;
    if (sheet != before) {
        if (image.empty()) {
            project.erase(key);
        } else {
            setOrdered(project, key, std::move(sheet), order);
        }
        changed = true;
    }

    // Предпросмотр: ряд на вид значков — как в игре, со своим листом.
    ImGui::SeparatorText(tr("form.preview"));
    if (!m_preview) {
        m_preview = std::make_unique<MessagePreview>(m_renderer, *m_registry, m_project->game());
    }
    if (!m_preview->ready()) {
        ImGui::TextDisabled("%s", tr("form.previewNoFont"));
        return changed;
    }
    static constexpr const char* kRowTerms[] = {"prompts.xbox",    "prompts.playstation", "prompts.nintendo",
                                                "prompts.generic", "prompts.touch",       "prompts.keyboard"};
    static_assert(std::size(kRowTerms) == std::size(kPreviewPromptStyles));
    const float labelWidth = ImGui::GetFontSize() * 10.0f;
    const float lineHeight = ImGui::GetFontSize() * 2.2f;
    std::vector<std::array<float, 4>> rows;
    for (const char* term : kRowTerms) {
        // У геймпадов — по 23 значка: две строки; у экранного геймпада и клавиатуры — одна.
        const bool gamepad = rows.size() < 4;
        const float rowHeight = gamepad ? lineHeight * 2.0f : lineHeight;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr(term));
        ImGui::SameLine(labelWidth);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const float width = std::max(ImGui::GetContentRegionAvail().x, rowHeight);
        ImGui::PushID(term);
        ImGui::InvisibleButton("row", ImVec2(width, rowHeight));
        ImGui::PopID();
        rows.push_back({min.x, min.y, min.x + width, min.y + rowHeight});
    }
    m_preview->drawPrompts(*ImGui::GetWindowDrawList(), rows, image, cell);
    ImGui::TextDisabled("%s", tr("section.buttonPromptsHint"));
    return changed;
}

bool EditorApp::drawStartPoint(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    static const JsonDocument kEmpty = JsonDocument::object();
    const JsonDocument& current = object.contains(key) && object[key].is_object() ? object[key] : kEmpty;
    JsonDocument start = current;
    std::string map = stringOr(start, "map");
    if (mapCombo(tr("field.map"), map)) {
        setOrdered(start, "map", map, kStartOrder);
    }
    int x = intOr(start, "x", 0);
    int y = intOr(start, "y", 0);
    ImGui::TextDisabled("%s", tr("section.startHint"));
    drawMiniMap(map, x, y);
    const int width = m_miniMap.def ? m_miniMap.def->width : 1 << 16;
    const int height = m_miniMap.def ? m_miniMap.def->height : 1 << 16;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::InputInt(tr("field.x"), &x);
    ImGui::SameLine();
    ImGui::InputInt(tr("field.y"), &y);
    ImGui::PopItemWidth();
    x = std::clamp(x, 0, width - 1);
    y = std::clamp(y, 0, height - 1);
    if (x != intOr(start, "x", -1)) {
        setOrdered(start, "x", x, kStartOrder);
    }
    if (y != intOr(start, "y", -1)) {
        setOrdered(start, "y", y, kStartOrder);
    }
    static constexpr std::array<const char*, 4> kDirections = {"down", "left", "right", "up"};
    std::string direction = stringOr(start, "direction", "down");
    if (valueCombo(tr("field.direction"), "value.direction.", kDirections, direction)) {
        setOrdered(start, "direction", direction, kStartOrder);
    }
    if (start == current) {
        return false;
    }
    setOrdered(object, key, std::move(start), order);
    return true;
}

} // namespace rccfrg::editor
