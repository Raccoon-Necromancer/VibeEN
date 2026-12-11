// Список команд события (решение 2 плана M5b): плоский список строк с отступами, выделение
// диапазона команд одного списка, клавиши (стрелки, Enter — изменить, Insert — добавить, Delete,
// Ctrl+C/X/V), перетаскивание. Палитра команд с группами и поиском; форма команды — рабочая копия,
// которая записывается одним шагом истории (формы — command_forms.cpp).

#include "editor_app.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstring>

namespace rccfrg::editor {

namespace {

constexpr const char* kCommandPayload = "RCCFRG_COMMANDS";

ImU32 groupColor(CommandGroup group) {
    switch (group) {
    case CommandGroup::Message:
        return IM_COL32(235, 235, 235, 255);
    case CommandGroup::Flow:
        return IM_COL32(150, 200, 255, 255);
    case CommandGroup::Variables:
        return IM_COL32(255, 160, 150, 255);
    case CommandGroup::Party:
        return IM_COL32(150, 230, 160, 255);
    case CommandGroup::Map:
        return IM_COL32(120, 220, 230, 255);
    case CommandGroup::Screens:
        return IM_COL32(210, 170, 255, 255);
    case CommandGroup::Battle:
        return IM_COL32(255, 190, 120, 255);
    case CommandGroup::Audio:
        return IM_COL32(255, 170, 210, 255);
    case CommandGroup::Advanced:
        return IM_COL32(190, 190, 190, 255);
    }
    return IM_COL32(235, 235, 235, 255);
}

// Номер команды в её списке и сам список — по указателю команды.
std::pair<JsonPointer, std::size_t> splitCommand(const JsonPointer& command) {
    return {command.parent_pointer(), static_cast<std::size_t>(std::stoul(command.back()))};
}

std::size_t listSize(const JsonDocument& root, const JsonPointer& list) {
    const JsonDocument* array = resolve(root, list);
    return array != nullptr && array->is_array() ? array->size() : 0;
}

// Список внутри тела цикла (там можно "break").
bool insideLoop(const JsonDocument& root, const JsonPointer& list) {
    std::vector<std::string> tokens = pointerTokens(list);
    while (!tokens.empty()) {
        if (tokens.back() == "commands") {
            tokens.pop_back();
            const JsonDocument* owner = resolve(root, pointerFromTokens(tokens));
            if (owner != nullptr && stringOr(*owner, "cmd") == "loop") {
                return true;
            }
            continue;
        }
        tokens.pop_back();
    }
    return false;
}

} // namespace

bool EditorApp::rowSelected(const CommandRow& row) const {
    const CommandSelection& selection = m_commandSelection;
    if (!selection.valid) {
        return false;
    }
    if (row.kind == CommandRow::Kind::Insert && row.list == selection.list && row.index == selection.first) {
        return true;
    }
    const JsonPointer& pointer = row.kind == CommandRow::Kind::Insert ? row.list : row.command;
    for (std::size_t k = selection.first; k <= selection.last; ++k) {
        if (pointerStartsWith(pointer, selection.list / k)) {
            return true;
        }
    }
    return false;
}

void EditorApp::selectRow(const CommandRow& row, bool extend) {
    CommandSelection& selection = m_commandSelection;
    if (row.kind == CommandRow::Kind::Insert) {
        selection = {row.list, row.index, row.index, true};
        m_selectionAnchor = row.index;
        return;
    }
    const auto [list, index] =
        row.kind == CommandRow::Kind::Command ? std::make_pair(row.list, row.index) : splitCommand(row.command);
    if (extend && selection.valid && selection.list == list) {
        selection.first = std::min(m_selectionAnchor, index);
        selection.last = std::max(m_selectionAnchor, index);
        return;
    }
    selection = {list, index, index, true};
    m_selectionAnchor = index;
}

void EditorApp::drawCommandList(const std::string& path, const JsonPointer& root, const std::string& errorPath) {
    const JsonDocument* document = m_project->document(path);
    if (document == nullptr) {
        return;
    }
    if (m_listPath != path || m_listRoot != root) {
        m_listPath = path;
        m_listRoot = root;
        m_commandSelection = {};
        m_commandCursor = -1;
    }
    const std::vector<CommandRow>& rows = cachedCommandRows(path, root, *document);
    const int errorRow = errorPath.empty() ? -1 : rowForEnginePath(rows, errorPath);
    if (m_commandCursor >= static_cast<int>(rows.size())) {
        m_commandCursor = static_cast<int>(rows.size()) - 1;
    }
    // Выделение задано снаружи (переход из панели «Проверка»): курсор — на его строку, прокрутка к ней.
    if (m_scrollToCursor && m_commandCursor < 0 && m_commandSelection.valid) {
        const JsonPointer first = m_commandSelection.list / m_commandSelection.first;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].kind == CommandRow::Kind::Command && rows[i].command == first) {
                m_commandCursor = static_cast<int>(i);
            }
        }
    }
    const CommandSelection& selection = m_commandSelection;
    const bool hasCommands = selection.valid && selection.first < listSize(*document, selection.list);

    // Панель кнопок.
    if (ImGui::SmallButton(tr("commands.add"))) {
        openPalette(path);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasCommands);
    if (ImGui::SmallButton(tr("commands.edit"))) {
        const JsonPointer pointer = selection.list / selection.first;
        if (const JsonDocument* command = resolve(*document, pointer)) {
            openCommandForm(path, selection.list, selection.first, *command, false);
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("commands.copy"))) {
        copyCommands(path, false);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("commands.delete"))) {
        deleteCommands(path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!clipboardHas(ClipboardKind::Commands));
    if (ImGui::SmallButton(tr("commands.paste"))) {
        pasteCommands(path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("commands.keysHint"));
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(20, 22, 26, 255));
    // Клавиши списка — свои (commandListKeys), без навигации ImGui: она двигала бы свой курсор.
    ImGui::BeginChild("list", ImVec2(0, 0), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    const SummaryContext context = summaryContext();
    const float indentWidth = ImGui::GetFontSize() * 1.4f;
    std::optional<std::pair<std::size_t, std::pair<JsonPointer, std::size_t>>> drop; // строка и куда
    // Рисуются только видимые строки (M7b: в событии бывают тысячи команд); строка курсора, к которой нужна
    // прокрутка, — всегда.
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    if (m_scrollToCursor && m_commandCursor >= 0) {
        clipper.IncludeItemByIndex(m_commandCursor);
    }
    while (clipper.Step()) {
        for (int visible = clipper.DisplayStart; visible < clipper.DisplayEnd; ++visible) {
            const auto i = static_cast<std::size_t>(visible);
            const CommandRow& row = rows[i];
            ImGui::PushID(static_cast<int>(i));
            std::string text;
            ImU32 color = IM_COL32(235, 235, 235, 255);
            if (row.kind == CommandRow::Kind::Command) {
                const JsonDocument* command = resolve(*document, row.command);
                text = "◆ " + (command != nullptr ? commandSummary(*command, context) : std::string("?"));
                const CommandDesc* desc = command != nullptr ? findCommand(stringOr(*command, "cmd")) : nullptr;
                color = desc != nullptr ? groupColor(desc->group) : IM_COL32(255, 200, 120, 255);
                if (desc != nullptr && desc->id == "comment") {
                    color = IM_COL32(140, 200, 140, 255);
                }
                // Боевые события: команда, которую бой пропускает, — бледная (решение 3 плана M6b).
                if (m_listBattle && desc != nullptr && skippedInBattle(desc->id)) {
                    color = IM_COL32(120, 120, 125, 255);
                }
                // Команда выключенной возможности (M14b) — бледная, с пометкой, где выключатель.
                if (const data::FeatureInfo* feature = desc != nullptr ? data::commandFeature(desc->id) : nullptr;
                    feature != nullptr && !featureOn(feature->id)) {
                    color = IM_COL32(120, 120, 125, 255);
                    text += "  " + trf("commands.featureOff", data::featureAreaTitle(feature->area));
                }
            } else if (row.kind == CommandRow::Kind::Branch) {
                text = ": " + std::string(tr(row.term.c_str()));
                if (!row.label.empty()) {
                    text += " " + trf("commands.quoted", m_project->text(row.label));
                }
                color = IM_COL32(170, 170, 190, 255);
            } else if (row.kind == CommandRow::Kind::End) {
                text = ": " + std::string(tr(row.term.c_str()));
                color = IM_COL32(170, 170, 190, 255);
            } else {
                text = "◆";
                color = IM_COL32(110, 110, 120, 255);
            }
            if (row.indent > 0) {
                ImGui::Indent(indentWidth * static_cast<float>(row.indent));
            }
            const bool selected = rowSelected(row);
            if (static_cast<int>(i) == errorRow) {
                const ImVec2 min = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddRectFilled(
                    min,
                    ImVec2(min.x + ImGui::GetContentRegionAvail().x, min.y + ImGui::GetTextLineHeightWithSpacing()),
                    IM_COL32(150, 40, 40, 160));
            }
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            if (ImGui::Selectable(text.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                selectRow(row, ImGui::GetIO().KeyShift);
                m_commandCursor = static_cast<int>(i);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if (row.kind == CommandRow::Kind::Insert) {
                        openPalette(path);
                    } else {
                        const JsonPointer command = row.command;
                        const auto [list, index] = splitCommand(command);
                        if (const JsonDocument* value = resolve(*document, command)) {
                            openCommandForm(path, list, index, *value, false);
                        }
                    }
                }
            }
            ImGui::PopStyleColor();
            if (row.kind == CommandRow::Kind::Command && ImGui::IsItemHovered()) {
                const JsonDocument* command = resolve(*document, row.command);
                const std::string cmd = command != nullptr ? stringOr(*command, "cmd") : std::string();
                const data::FeatureInfo* feature = data::commandFeature(cmd);
                if (feature != nullptr && !featureOn(feature->id)) {
                    ImGui::SetTooltip("%s", trf("commands.featureOffHint", data::featureTitle(*feature),
                                                data::featureAreaTitle(feature->area))
                                                .c_str());
                } else if (m_listBattle && skippedInBattle(cmd)) {
                    ImGui::SetTooltip("%s", tr("commands.skippedInBattle"));
                }
            }
            if (static_cast<int>(i) == m_commandCursor && m_scrollToCursor) {
                ImGui::SetScrollHereY();
                m_scrollToCursor = false;
            }
            // Перетаскивание: выделенные команды переносятся перед строкой, на которую их отпустили.
            if (row.kind == CommandRow::Kind::Command && ImGui::BeginDragDropSource()) {
                if (!selected) {
                    selectRow(row, false);
                }
                ImGui::SetDragDropPayload(kCommandPayload, "", 1);
                ImGui::TextUnformatted(text.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (ImGui::AcceptDragDropPayload(kCommandPayload)) {
                    switch (row.kind) {
                    case CommandRow::Kind::Command:
                    case CommandRow::Kind::Insert:
                        drop = std::make_pair(i, std::make_pair(row.list, row.index));
                        break;
                    case CommandRow::Kind::Branch:
                        drop = std::make_pair(i, std::make_pair(row.list, std::size_t{0}));
                        break;
                    case CommandRow::Kind::End:
                        drop = std::make_pair(i, std::make_pair(row.list, row.index + 1));
                        break;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("row")) {
                if (!selected) {
                    selectRow(row, false);
                    m_commandCursor = static_cast<int>(i);
                }
                const bool commands = m_commandSelection.first < listSize(*document, m_commandSelection.list);
                if (ImGui::MenuItem(tr("commands.edit"), "Enter", false, commands)) {
                    const JsonPointer pointer = m_commandSelection.list / m_commandSelection.first;
                    if (const JsonDocument* command = resolve(*document, pointer)) {
                        openCommandForm(path, m_commandSelection.list, m_commandSelection.first, *command, false);
                    }
                }
                if (ImGui::MenuItem(tr("commands.add"), "Insert")) {
                    openPalette(path);
                }
                ImGui::Separator();
                if (ImGui::MenuItem(tr("menu.edit.cut"), "Ctrl+X", false, commands)) {
                    copyCommands(path, true);
                }
                if (ImGui::MenuItem(tr("menu.edit.copy"), "Ctrl+C", false, commands)) {
                    copyCommands(path, false);
                }
                if (ImGui::MenuItem(tr("menu.edit.paste"), "Ctrl+V", false, clipboardHas(ClipboardKind::Commands))) {
                    pasteCommands(path);
                }
                if (ImGui::MenuItem(tr("menu.edit.delete"), "Delete", false, commands)) {
                    deleteCommands(path);
                }
                ImGui::EndPopup();
            }
            if (row.indent > 0) {
                ImGui::Unindent(indentWidth * static_cast<float>(row.indent));
            }
            ImGui::PopID();
        }
    }
    if (drop && m_commandSelection.valid) {
        const CommandSelection from = m_commandSelection;
        const std::size_t count = from.last - from.first + 1;
        JsonPointer list;
        std::size_t index = 0;
        bool moved = false;
        editDocument(path, tr("history.moveCommands"), [&](JsonDocument& target) {
            moved = moveCommands(target, from.list, from.first, count, drop->second.first, drop->second.second, &list,
                                 &index);
        });
        if (moved) {
            m_commandSelection = {list, index, index + count - 1, true};
            m_selectionAnchor = index;
        }
    }
    commandListKeys(path, rows);
    ImGui::EndChild();
}

const std::vector<CommandRow>& EditorApp::cachedCommandRows(const std::string& path, const JsonPointer& root,
                                                            const JsonDocument& document) {
    const std::uint64_t revision = m_project->revision(path);
    std::string key = path + '#' + root.to_string();
    auto it = m_commandRowsCache.find(key);
    if (it == m_commandRowsCache.end()) {
        if (m_commandRowsCache.size() >= 8) {
            m_commandRowsCache.clear();
        }
        it = m_commandRowsCache.emplace(std::move(key), CommandRowsCache{}).first;
    } else if (it->second.revision == revision) {
        return it->second.rows;
    }
    it->second.revision = revision;
    it->second.rows = commandRows(document, root);
    return it->second.rows;
}

void EditorApp::commandListKeys(const std::string& path, const std::vector<CommandRow>& rows) {
    if (!ImGui::IsWindowFocused() || ImGui::GetIO().WantTextInput || rows.empty() || m_form.open || m_paletteOpen) {
        return;
    }
    const bool shift = ImGui::GetIO().KeyShift;
    int cursor = m_commandCursor;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        cursor = std::min(cursor + 1, static_cast<int>(rows.size()) - 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        cursor = std::max(cursor - 1, 0);
    }
    if (cursor != m_commandCursor && cursor >= 0) {
        m_commandCursor = cursor;
        selectRow(rows[static_cast<std::size_t>(cursor)], shift);
        m_scrollToCursor = true;
    }
    const JsonDocument* document = m_project->document(path);
    if (document == nullptr) {
        return;
    }
    const bool commands =
        m_commandSelection.valid && m_commandSelection.first < listSize(*document, m_commandSelection.list);
    if ((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) &&
        m_commandSelection.valid) {
        if (commands) {
            const JsonPointer pointer = m_commandSelection.list / m_commandSelection.first;
            if (const JsonDocument* command = resolve(*document, pointer)) {
                openCommandForm(path, m_commandSelection.list, m_commandSelection.first, *command, false);
            }
        } else {
            openPalette(path);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Insert)) {
        openPalette(path);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) && commands) {
        deleteCommands(path);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C) && commands) {
        copyCommands(path, false);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X) && commands) {
        copyCommands(path, true);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V)) {
        pasteCommands(path);
    }
}

void EditorApp::copyCommands(const std::string& path, bool cut) {
    const JsonDocument* document = m_project->document(path);
    const CommandSelection selection = m_commandSelection;
    if (document == nullptr || !selection.valid) {
        return;
    }
    const std::size_t count = selection.last - selection.first + 1;
    const JsonDocument items = editor::copyCommands(*document, selection.list, selection.first, count);
    if (items.empty()) {
        return;
    }
    ImGui::SetClipboardText(clipboardText(ClipboardKind::Commands, items).c_str());
    if (cut) {
        deleteCommands(path);
    }
}

void EditorApp::deleteCommands(const std::string& path) {
    const CommandSelection selection = m_commandSelection;
    if (!selection.valid) {
        return;
    }
    const std::size_t count = selection.last - selection.first + 1;
    editDocument(path, tr("history.deleteCommands"),
                 [&](JsonDocument& document) { removeCommands(document, selection.list, selection.first, count); });
    m_commandSelection = {selection.list, selection.first, selection.first, true};
    m_selectionAnchor = selection.first;
}

void EditorApp::pasteCommands(const std::string& path) {
    const char* text = ImGui::GetClipboardText();
    const std::optional<ClipboardContent> content = text != nullptr ? parseClipboard(text) : std::nullopt;
    if (!content || content->kind != ClipboardKind::Commands || content->items.empty()) {
        return;
    }
    const JsonDocument* document = m_project->document(path);
    if (document == nullptr) {
        return;
    }
    const JsonPointer list = m_commandSelection.valid ? m_commandSelection.list : m_listRoot;
    const std::size_t index = m_commandSelection.valid ? m_commandSelection.first : listSize(*document, list);
    editDocument(path, tr("history.pasteCommands"),
                 [&](JsonDocument& target) { insertCommands(target, list, index, content->items); });
    m_commandSelection = {list, index, index + content->items.size() - 1, true};
    m_selectionAnchor = index;
}

// ---------------------------------------------------------------------------------------------
// Палитра команд

void EditorApp::openPalette(const std::string& path) {
    const JsonDocument* document = m_project->document(path);
    if (document == nullptr) {
        return;
    }
    m_form = {};
    m_form.path = path;
    m_form.list = m_commandSelection.valid ? m_commandSelection.list : m_listRoot;
    m_form.index = m_commandSelection.valid ? m_commandSelection.first : listSize(*document, m_form.list);
    m_paletteOpen = true;
    m_palettePath = path;
    m_paletteBattle = m_listBattle;
    m_paletteSearch.clear();
    m_paletteFocus = true;
}

void EditorApp::drawPalette() {
    if (m_paletteOpen) {
        // Открывается каждый кадр — поверх другого окна-вопроса не открывается: иначе закрывала бы его
        // (вопрос о несохранённом при выходе, окно ошибки), и они сменяли бы друг друга каждый кадр.
        ImGui::OpenPopup("###commandPalette", ImGuiPopupFlags_NoOpenOverExistingPopup);
    }
    const ImVec2 size(ImGui::GetFontSize() * 30.0f, ImGui::GetFontSize() * 32.0f);
    ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
    const std::string title = std::string(tr("palette.commands")) + "###commandPalette";
    bool open = true;
    if (!ImGui::BeginPopupModal(title.c_str(), &open)) {
        m_paletteOpen = false;
        return;
    }
    if (!open || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_paletteOpen = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    if (m_paletteFocus) {
        ImGui::SetKeyboardFocusHere();
        m_paletteFocus = false;
    }
    ImGui::SetNextItemWidth(-1.0f);
    const bool enter = ImGui::InputTextWithHint("##search", tr("palette.search"), &m_paletteSearch,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    const JsonDocument* document = m_project->document(m_palettePath);
    const bool loop = document != nullptr && insideLoop(*document, m_form.list);
    // Поиск — по названию команды (без учёта регистра латиницы) и по её ID.
    std::string needle = m_paletteSearch;
    std::transform(needle.begin(), needle.end(), needle.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
    std::string chosen;
    std::string firstMatch;
    ImGui::BeginChild("commands");
    for (std::size_t group = 0; group < std::size(kCommandGroupNames); ++group) {
        bool header = false;
        for (const CommandDesc& desc : commandTable()) {
            if (static_cast<std::size_t>(desc.group) != group) {
                continue;
            }
            // Палитра боевых событий не предлагает команд, которые бой пропускает; ни одна — команд выключенных
            // возможностей (M14b).
            if (m_paletteBattle && skippedInBattle(desc.id)) {
                continue;
            }
            if (const data::FeatureInfo* feature = data::commandFeature(desc.id);
                feature != nullptr && !featureOn(feature->id)) {
                continue;
            }
            const std::string key = "cmd." + std::string(desc.id);
            std::string name = tr(key.c_str());
            std::string haystack = name + " " + std::string(desc.id);
            std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                           [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
            if (!needle.empty() && haystack.find(needle) == std::string::npos) {
                continue;
            }
            if (!header) {
                const std::string groupKey = "cmdgroup." + std::string(kCommandGroupNames[group]);
                ImGui::SeparatorText(tr(groupKey.c_str()));
                header = true;
            }
            const bool allowed = !desc.loopOnly || loop;
            if (allowed && firstMatch.empty()) {
                firstMatch = std::string(desc.id);
            }
            ImGui::BeginDisabled(!allowed);
            if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                chosen = std::string(desc.id);
            }
            ImGui::EndDisabled();
            const std::string hintKey = "cmdhint." + std::string(desc.id);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", allowed ? tr(hintKey.c_str()) : tr("palette.breakOnlyInLoop"));
            }
        }
    }
    // Команды включённых плагинов — из их манифестов (решение 4 плана M6c); бой их пропускает.
    const PluginCommandItem* chosenPlugin = nullptr;
    const PluginCommandItem* firstPlugin = nullptr;
    const gameplay::GameData& game = m_project->game();
    const std::vector<PluginCommandItem> pluginItems =
        m_paletteBattle || !featureOn("plugins")
            ? std::vector<PluginCommandItem>{}
            : pluginPalette(game.project.plugins, [&game](std::string_view id) { return game.plugin(id); });
    bool pluginHeader = false;
    for (const PluginCommandItem& item : pluginItems) {
        const std::string name = item.command->label + " (" + item.plugin->name + ")";
        std::string haystack = name + " " + item.command->id;
        std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                       [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
        if (!needle.empty() && haystack.find(needle) == std::string::npos) {
            continue;
        }
        if (!pluginHeader) {
            ImGui::SeparatorText(tr("cmdgroup.plugins"));
            pluginHeader = true;
        }
        if (firstMatch.empty() && firstPlugin == nullptr) {
            firstPlugin = &item;
        }
        ImGui::PushID(item.command->id.c_str());
        if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
            chosenPlugin = &item;
        }
        ImGui::PopID();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s",
                              (item.command->description.empty() ? item.command->id
                                                                 : item.command->description + "\n" + item.command->id)
                                  .c_str());
        }
    }
    ImGui::EndChild();
    if (enter && !firstMatch.empty()) {
        chosen = firstMatch;
    } else if (enter && firstPlugin != nullptr) {
        chosenPlugin = firstPlugin;
    }
    if (chosenPlugin != nullptr) {
        m_paletteOpen = false;
        ImGui::CloseCurrentPopup();
        JsonDocument command = newPluginCommand(*chosenPlugin->command);
        if (!chosenPlugin->command->args.empty()) {
            openCommandForm(m_palettePath, m_form.list, m_form.index, std::move(command), true);
        } else {
            insertCommand(m_palettePath, m_form.list, m_form.index, std::move(command));
        }
    }
    if (!chosen.empty()) {
        m_paletteOpen = false;
        ImGui::CloseCurrentPopup();
        const CommandDesc* desc = findCommand(chosen);
        JsonDocument command = defaultCommand(chosen, commandDefaults());
        if (desc != nullptr && desc->hasForm()) {
            openCommandForm(m_palettePath, m_form.list, m_form.index, std::move(command), true);
        } else {
            insertCommand(m_palettePath, m_form.list, m_form.index, std::move(command));
        }
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------------------------
// Форма команды

void EditorApp::openCommandForm(std::string path, JsonPointer list, std::size_t index, JsonDocument command,
                                bool insert) {
    // Аргументы — копии: их часто передают из самой m_form (палитра запомнила, куда вставлять).
    m_form = {};
    m_form.open = true;
    m_form.insert = insert;
    m_form.path = std::move(path);
    m_form.list = std::move(list);
    m_form.index = index;
    m_form.command = std::move(command);
}

void EditorApp::insertCommand(const std::string& path, const JsonPointer& list, std::size_t index,
                              JsonDocument command) {
    const std::string id = stringOr(command, "cmd");
    const std::string key = "cmd." + id;
    editDocument(path, trf("history.addCommand", tr(key.c_str())), [&](JsonDocument& document) {
        insertCommands(document, list, index, JsonDocument::array({std::move(command)}));
    });
    m_commandSelection = {list, index, index, true};
    m_selectionAnchor = index;
}

void EditorApp::applyCommandForm() {
    CommandForm form = std::move(m_form);
    m_form = {};
    const std::string id = stringOr(form.command, "cmd");
    const std::string key = "cmd." + id;
    const std::string label = trf(form.insert ? "history.addCommand" : "history.editCommand", tr(key.c_str()));
    editDocument(form.path, label, [&](JsonDocument& document) {
        // Тексты по ключам "str:" — в таблицу строк (решение 3 плана M5): ключ в данных остаётся.
        for (const auto& [pointer, text] : form.texts) {
            const JsonDocument* value = resolve(form.command, JsonPointer(pointer));
            if (value != nullptr && value->is_string() &&
                value->get<std::string>().starts_with(data::kStringKeyPrefix) &&
                m_project->text(value->get<std::string>()) != text) {
                m_project->setText(value->get<std::string>(), text);
            }
        }
        if (form.insert) {
            insertCommands(document, form.list, form.index, JsonDocument::array({form.command}));
        } else if (JsonDocument* target = resolve(document, form.list / form.index)) {
            *target = form.command;
        }
    });
    m_commandSelection = {form.list, form.index, form.index, true};
    m_selectionAnchor = form.index;
}

void EditorApp::drawCommandForm() {
    if (!m_form.open) {
        return;
    }
    const std::string id = stringOr(m_form.command, "cmd");
    const std::string nameKey = "cmd." + id;
    const CommandDesc* desc = findCommand(id);
    // Команда плагина, описанная в манифесте, — своя форма по аргументам (решение 4 плана M6c).
    const auto [plugin, pluginCommand] = pluginCommandOf(m_form.command);
    const std::string title = (pluginCommand != nullptr ? plugin->name + ": " + pluginCommand->label
                               : desc != nullptr        ? std::string(tr(nameKey.c_str()))
                                                        : std::string(tr("form.json"))) +
                              "###commandForm";
    ImGui::OpenPopup("###commandForm", ImGuiPopupFlags_NoOpenOverExistingPopup); // см. drawPalette
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40.0f, 0.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(ImGui::GetFontSize() * 26.0f, 0.0f),
        ImVec2(ImGui::GetIO().DisplaySize.x * 0.95f, ImGui::GetIO().DisplaySize.y * 0.92f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_None)) {
        return;
    }
    if (pluginCommand != nullptr) {
        drawPluginCommandForm(*plugin, *pluginCommand);
    } else if (desc != nullptr) {
        const std::string hintKey = "cmdhint." + id;
        ImGui::TextDisabled("%s", tr(hintKey.c_str()));
        ImGui::Spacing();
        switch (desc->form) {
        case CustomForm::Text:
            drawTextForm(m_form.command);
            break;
        case CustomForm::Choice:
            drawChoiceForm(m_form.command);
            break;
        case CustomForm::If: {
            JsonDocument condition = valueOr(m_form.command, "cond", JsonDocument::object());
            ImGui::SeparatorText(tr("form.condition"));
            if (drawConditionEditor(condition, false)) {
                setOrdered(m_form.command, "cond", condition, desc->keyOrder);
            }
            if (condition.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", tr("form.conditionEmpty"));
            }
            bool hasElse = m_form.command.contains("else");
            if (ImGui::Checkbox(tr("form.elseBranch"), &hasElse)) {
                if (hasElse) {
                    setOrdered(m_form.command, "else", JsonDocument::array(), desc->keyOrder);
                } else {
                    m_form.command.erase("else");
                }
            }
            break;
        }
        case CustomForm::Transfer:
            drawTransferForm(m_form.command);
            break;
        case CustomForm::MoveRoute:
            drawMoveRouteForm(m_form.command);
            break;
        case CustomForm::Shop:
            drawShopForm(m_form.command);
            break;
        case CustomForm::NameInput:
            drawFields(*desc, m_form.command);
            drawNameInputPreview(m_form.command);
            break;
        case CustomForm::None:
            drawFields(*desc, m_form.command);
            break;
        }
    } else {
        // Команда, которой нет в таблице (плагинная или с опечаткой): правка JSON целиком.
        ImGui::TextWrapped("%s", tr("form.jsonHint"));
        std::string& text = m_form.jsonTexts["/"];
        if (text.empty()) {
            text = data::writeJson(m_form.command, data::JsonStyle::Expanded);
        }
        ImGui::InputTextMultiline("##json", &text, ImVec2(-1.0f, ImGui::GetFontSize() * 16.0f));
        std::string error;
        if (auto parsed =
                data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error);
            parsed && parsed->is_object()) {
            m_form.command = std::move(*parsed);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s",
                               error.empty() ? tr("form.jsonObject") : error.c_str());
        }
    }

    // Проверка движком: команда в странице временной карты (в цикле, если команда стоит в цикле).
    {
        const JsonDocument* document = m_project->document(m_form.path);
        JsonDocument list = JsonDocument::array({m_form.command});
        if (document != nullptr && insideLoop(*document, m_form.list)) {
            list = JsonDocument::array({JsonDocument::object({{"cmd", "loop"}, {"commands", list}})});
        }
        // Карта формата M11 (тайлмапы): карта версии 2 с тайлсетом — «проект старого формата».
        JsonDocument map = JsonDocument::parse(R"({ "format": "rccfrg.map", "version": 3, "id": "check", "width": 1,
            "height": 1, "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
            "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [] } ] } ] })");
        map["events"][0]["pages"][0]["commands"] = std::move(list);
        const std::string text = data::writeJson(map, data::JsonStyle::Map);
        const data::LoadResult<data::MapDef> parsed = data::parseMap(
            {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "", &m_project->game().database);
        if (!parsed.ok()) {
            std::string message = parsed.error;
            const std::string marker = "events[0].pages[0].commands[0]";
            if (const std::size_t at = message.find(marker); at != std::string::npos) {
                message.replace(at, marker.size(), tr("form.thisCommand"));
            }
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
            ImGui::TextWrapped("%s", message.c_str());
            ImGui::PopStyleColor();
        }
    }

    ImGui::Separator();
    const bool ctrlEnter = ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter);
    if (ImGui::Button(tr("modal.ok"), ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f)) || ctrlEnter) {
        ImGui::CloseCurrentPopup();
        applyCommandForm();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel"), ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f)) ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::GetIO().WantTextInput)) {
        ImGui::CloseCurrentPopup();
        m_form = {};
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("form.okHint"));
    ImGui::EndPopup();
}

} // namespace rccfrg::editor
