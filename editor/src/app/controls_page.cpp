// «Технологии → Управление»: раскладка по умолчанию (M16d) — поле "controls.bindings" файла проекта (разница со
// встроенной раскладкой, gameplay/controls.hpp): таблица действий — свои и плагинов — с клавишами и кнопкой, порог
// долгого нажатия "controls.longPress", «Сбросить к встроенной»; страницы сетки букв (M16b) — поле
// "controls.letterPages" (data/controls.hpp): по языку игры или свои — встроенные страницы и свои (вкладка, колонки,
// буквы), их порядок; предпросмотр — экран «Ввод имени» с сеткой тем же шрифтом и скином, что в игре.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "message_preview.hpp"

#include <rccfrg/data/controls.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/input/bindings.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kControlsOrder[] = {"letterPages", "bindings", "longPress"};
constexpr std::string_view kBindingOrder[] = {"action", "keys", "button"};
constexpr std::string_view kLetterPageOrder[] = {"label", "columns", "letters"};
constexpr ImVec4 kWarnColor{1.0f, 0.78f, 0.35f, 1.0f};

// Название встроенной страницы: «кириллица».
std::string builtinTitle(std::string_view id) {
    return tr(("controls.page." + std::string(id)).c_str());
}

// Страницы для предпросмотра — как data::parseProject, но без ошибок: неверное пропускается.
std::vector<data::LetterPage> previewPages(const JsonDocument& project) {
    const std::string language = stringOr(project, "language", "ru");
    const auto controls = project.find("controls");
    if (controls == project.end() || !controls->is_object()) {
        return data::defaultLetterPages(language);
    }
    const auto list = controls->find("letterPages");
    if (list == controls->end() || !list->is_array()) {
        return data::defaultLetterPages(language);
    }
    std::vector<data::LetterPage> pages;
    for (const JsonDocument& entry : *list) {
        if (entry.is_string()) {
            if (const data::LetterPage* builtin = data::findBuiltinLetterPage(entry.get<std::string>())) {
                pages.push_back(*builtin);
            }
        } else if (entry.is_object() && !stringOr(entry, "letters").empty()) {
            pages.push_back({.id = {},
                             .label = stringOr(entry, "label"),
                             .columns = std::clamp(intOr(entry, "columns", 10), 1, data::kMaxLetterColumns),
                             .letters = stringOr(entry, "letters")});
        }
    }
    return pages;
}

// Слой "controls.bindings" из документа — как data::parseProject, но без ошибок: неверное пропускается.
std::vector<data::ActionBinding> layerOf(const JsonDocument& controls) {
    std::vector<data::ActionBinding> layer;
    const auto list = controls.find("bindings");
    if (list == controls.end() || !list->is_array()) {
        return layer;
    }
    for (const JsonDocument& entry : *list) {
        if (!entry.is_object() || stringOr(entry, "action").empty()) {
            continue;
        }
        data::ActionBinding binding;
        binding.action = stringOr(entry, "action");
        if (const auto keys = entry.find("keys"); keys != entry.end() && keys->is_array()) {
            std::vector<std::string> names;
            for (const JsonDocument& key : *keys) {
                if (key.is_string()) {
                    names.push_back(key.get<std::string>());
                }
            }
            binding.keys = std::move(names);
        }
        if (const auto button = entry.find("button"); button != entry.end() && button->is_string()) {
            binding.button = button->get<std::string>();
        }
        layer.push_back(std::move(binding));
    }
    return layer;
}

JsonDocument layerJson(const std::vector<data::ActionBinding>& layer) {
    JsonDocument list = JsonDocument::array();
    for (const data::ActionBinding& binding : layer) {
        JsonDocument entry = JsonDocument::object();
        setOrdered(entry, "action", binding.action, kBindingOrder);
        if (binding.keys) {
            JsonDocument keys = JsonDocument::array();
            for (const std::string& key : *binding.keys) {
                keys.push_back(key);
            }
            setOrdered(entry, "keys", std::move(keys), kBindingOrder);
        }
        if (binding.button) {
            setOrdered(entry, "button", *binding.button, kBindingOrder);
        }
        list.push_back(std::move(entry));
    }
    return list;
}

// Подпись действия в таблице: встроенное — термин, плагина — подпись манифеста (текст или ключ строки) и плагин.
std::string actionTitle(const gameplay::GameAction& action, EditorProject& project) {
    if (action.plugin.empty()) {
        return tr(("controls.action." + action.id).c_str());
    }
    const std::string label = action.label.empty() ? action.id : project.text(action.label);
    const auto plugin = project.game().plugins.find(action.plugin);
    const std::string owner = plugin != project.game().plugins.end() && plugin->second && !plugin->second->name.empty()
                                  ? project.text(plugin->second->name)
                                  : action.plugin;
    return trf("controls.pluginAction", label, owner);
}

} // namespace

bool EditorApp::drawKeyBindings(const char* label, JsonDocument& project, std::span<const std::string_view> order) {
    ImGui::SeparatorText(label);
    hintText(tr("controls.bindingsHint"));
    JsonDocument controls = valueOr(project, "controls", JsonDocument::object());
    if (!controls.is_object()) {
        controls = JsonDocument::object();
    }
    const JsonDocument before = controls;
    const std::vector<gameplay::GameAction> actions = gameplay::gameActions(m_project->game());
    const input::Bindings builtin = gameplay::builtinBindings(actions);
    std::vector<gameplay::LayerProblem> problems;
    input::Bindings bindings = gameplay::projectBindings(actions, layerOf(controls), &problems);
    bool edited = false;

    // Порог долгого нажатия.
    float seconds = static_cast<float>(numberOr(controls, "longPress", data::kDefaultLongPress));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::SliderFloat(tr("controls.longPress"), &seconds, static_cast<float>(data::kMinLongPress),
                           static_cast<float>(data::kMaxLongPress), "%.2f")) {
        const double rounded = std::round(static_cast<double>(seconds) * 20.0) / 20.0;
        if (std::abs(rounded - data::kDefaultLongPress) < 1e-9) {
            controls.erase("longPress");
        } else {
            setOrdered(controls, "longPress", rounded, kControlsOrder);
        }
    }
    helpMarker(tr("controls.longPressHint"));

    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                       ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
    if (ImGui::BeginTable("##bindings", 4, kFlags)) {
        ImGui::TableSetupColumn(tr("controls.actionColumn"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn(tr("controls.key1"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("controls.key2"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("controls.gamepad"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        const ImVec4 changedColor = kWarnColor;
        for (const gameplay::GameAction& action : actions) {
            const input::ActionId id = action.index;
            if (!input::remappable(id)) {
                continue;
            }
            ImGui::PushID(static_cast<int>(id));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(actionTitle(action, *m_project).c_str());
            if (id < input::kActionCount) {
                // Системные клавиши и кнопки — подсказкой.
                std::string system;
                for (const SDL_Scancode key : input::systemKeys(static_cast<input::Action>(id))) {
                    system += (system.empty() ? "" : ", ") + input::keyLabel(key);
                }
                for (const input::PadButton button : input::systemButtons(static_cast<input::Action>(id))) {
                    system += (system.empty() ? "" : ", ") + std::string(input::buttonLabel(button));
                }
                if (!system.empty()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%s)", trf("controls.always", system).c_str());
                }
            } else if (!action.description.empty()) {
                helpMarker(m_project->text(action.description).c_str());
            }
            // Две клавиши.
            for (std::size_t slot = 0; slot < input::kKeySlots; ++slot) {
                ImGui::TableNextColumn();
                const SDL_Scancode key = bindings.keys(id)[slot];
                const bool changed = key != builtin.keys(id)[slot];
                const std::string preview = key == SDL_SCANCODE_UNKNOWN ? std::string("—") : input::keyLabel(key);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (changed) {
                    ImGui::PushStyleColor(ImGuiCol_Text, changedColor);
                }
                const bool open = ImGui::BeginCombo(slot == 0 ? "##key1" : "##key2", preview.c_str());
                if (changed) {
                    ImGui::PopStyleColor();
                }
                if (open) {
                    if (ImGui::Selectable("—", key == SDL_SCANCODE_UNKNOWN)) {
                        edited = bindings.setKey(id, slot, SDL_SCANCODE_UNKNOWN) || edited;
                    }
                    for (const SDL_Scancode candidate : input::bindableKeys()) {
                        const std::string item =
                            input::keyLabel(candidate) + "##" + std::string(input::keyName(candidate));
                        if (ImGui::Selectable(item.c_str(), candidate == key)) {
                            edited = bindings.setKey(id, slot, candidate) || edited;
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            // Кнопка геймпада.
            ImGui::TableNextColumn();
            if (!input::buttonRemappable(id)) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", tr("controls.dpad"));
            } else {
                const input::PadButton button = bindings.button(id);
                const bool changed = button != builtin.button(id);
                const std::string preview =
                    button == input::kNoButton
                        ? std::string("—")
                        : std::string(input::buttonLabel(button)) + " · " + std::string(input::buttonName(button));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (changed) {
                    ImGui::PushStyleColor(ImGuiCol_Text, changedColor);
                }
                const bool open = ImGui::BeginCombo("##button", preview.c_str());
                if (changed) {
                    ImGui::PopStyleColor();
                }
                if (open) {
                    // Кнопку встроенного действия не снять (только поменять); у действия плагина — можно.
                    if (id >= input::kActionCount && ImGui::Selectable("—", button == input::kNoButton)) {
                        edited = bindings.assignButton(id, input::kNoButton) || edited;
                    }
                    for (const input::PadButton candidate : input::bindableButtons()) {
                        const std::string item = std::string(input::buttonLabel(candidate)) + " · " +
                                                 std::string(input::buttonName(candidate));
                        if (ImGui::Selectable(item.c_str(), candidate == button)) {
                            input::ActionId taken = 0;
                            if (bindings.setButton(id, candidate, &taken)) {
                                edited = true;
                            } else if (taken < actions.size()) {
                                showError(trf("controls.buttonTaken", input::buttonLabel(candidate),
                                              actionTitle(actions[taken], *m_project)));
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (edited) {
        const std::vector<data::ActionBinding> layer = gameplay::bindingLayer(bindings, builtin, actions);
        if (layer.empty()) {
            controls.erase("bindings");
        } else {
            setOrdered(controls, "bindings", layerJson(layer), kControlsOrder);
        }
    }
    const bool own = controls.contains("bindings");
    if (!own) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button(tr("controls.resetBuiltin"))) {
        controls.erase("bindings");
    }
    if (!own) {
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("controls.changedHint"));
    // Ошибки слоя (то же покажет «Проверка»): неизвестное действие, клавиша, системная — пропускаются в игре.
    if (!problems.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        for (const gameplay::LayerProblem& problem : problems) {
            ImGui::TextColored(kWarnColor, "controls.bindings[%zu]: %s", problem.index, problem.message.c_str());
        }
        ImGui::PopTextWrapPos();
    }

    bool changed = false;
    if (controls != before) {
        if (controls.empty()) {
            project.erase("controls");
        } else {
            setOrdered(project, "controls", std::move(controls), order);
        }
        changed = true;
    }
    return changed;
}

bool EditorApp::drawLetterPages(const char* label, JsonDocument& project, std::span<const std::string_view> order) {
    ImGui::SeparatorText(label);
    hintText(tr("controls.letterHint"));
    JsonDocument controls = valueOr(project, "controls", JsonDocument::object());
    if (!controls.is_object()) {
        controls = JsonDocument::object();
    }
    const JsonDocument before = controls;
    const std::string language = stringOr(project, "language", "ru");
    const bool own = controls.contains("letterPages") && controls["letterPages"].is_array();
    if (ImGui::RadioButton(tr("controls.byLanguage"), !own) && own) {
        controls.erase("letterPages");
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("controls.ownPages"), own) && !own) {
        // Свои страницы начинаются со страниц языка.
        JsonDocument pages = JsonDocument::array();
        for (const data::LetterPage& page : data::defaultLetterPages(language)) {
            pages.push_back(page.id);
        }
        setOrdered(controls, "letterPages", std::move(pages), kControlsOrder);
    }

    if (!controls.contains("letterPages") || !controls["letterPages"].is_array()) {
        const std::vector<data::LetterPage> pages = data::defaultLetterPages(language);
        std::string titles;
        for (const data::LetterPage& page : pages) {
            titles += (titles.empty() ? "" : ", ") + builtinTitle(page.id);
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", pages.empty() ? trf("controls.noGridLanguage", language).c_str()
                                                : trf("controls.defaultPages", language, titles).c_str());
        ImGui::PopTextWrapPos();
    } else {
        JsonDocument& pages = controls["letterPages"];
        int moveUp = -1;
        int moveDown = -1;
        int remove = -1;
        for (std::size_t i = 0; i < pages.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            JsonDocument& entry = pages[i];
            const int index = static_cast<int>(i);
            if (ImGui::ArrowButton("##up", ImGuiDir_Up) && i > 0) {
                moveUp = index;
            }
            ImGui::SameLine();
            if (ImGui::ArrowButton("##down", ImGuiDir_Down) && i + 1 < pages.size()) {
                moveDown = index;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("controls.remove"))) {
                remove = index;
            }
            ImGui::SameLine();
            if (entry.is_string()) {
                const std::string id = entry.get<std::string>();
                const data::LetterPage* builtin = data::findBuiltinLetterPage(id);
                ImGui::Text("%d. %s — %s", index + 1, builtin != nullptr ? builtin->label.c_str() : id.c_str(),
                            builtin != nullptr ? builtinTitle(id).c_str() : tr("controls.unknownPage"));
            } else if (entry.is_object()) {
                ImGui::Text("%d. %s", index + 1, tr("controls.customPage"));
                ImGui::Indent(ImGui::GetFontSize() * 2.0f);
                std::string edited;
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                if (textField(tr("controls.label"), stringOr(entry, "label"), edited) && !edited.empty()) {
                    setOrdered(entry, "label", edited, kLetterPageOrder);
                }
                ImGui::SameLine();
                int columns = 0;
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                if (intField(tr("controls.columns"), intOr(entry, "columns", 10), columns)) {
                    setOrdered(entry, "columns", std::clamp(columns, 1, data::kMaxLetterColumns), kLetterPageOrder);
                }
                if (textField(tr("controls.letters"), stringOr(entry, "letters"), edited) && !edited.empty()) {
                    if (edited.size() > data::kMaxLetterPageBytes) {
                        showError(trf("controls.tooLong", data::kMaxLetterPageBytes));
                    } else {
                        setOrdered(entry, "letters", edited, kLetterPageOrder);
                    }
                }
                helpMarker(tr("controls.lettersHint"));
                ImGui::Unindent(ImGui::GetFontSize() * 2.0f);
            } else {
                ImGui::Text("%d. %s", index + 1, tr("controls.unknownPage"));
            }
            ImGui::PopID();
        }
        if (moveUp > 0) {
            const auto at = static_cast<std::size_t>(moveUp);
            std::swap(pages[at], pages[at - 1]);
        } else if (moveDown >= 0) {
            const auto at = static_cast<std::size_t>(moveDown);
            std::swap(pages[at], pages[at + 1]);
        } else if (remove >= 0) {
            pages.erase(static_cast<std::size_t>(remove));
        }
        if (pages.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(kWarnColor, "%s", tr("controls.noGrid"));
            ImGui::PopTextWrapPos();
        }
        // Добавить: встроенные, которых ещё нет, и своя.
        if (pages.size() < data::kMaxLetterPages && ImGui::BeginCombo("##add", tr("controls.add"))) {
            for (const data::LetterPage& builtin : data::builtinLetterPages()) {
                const bool present = std::any_of(pages.begin(), pages.end(), [&](const JsonDocument& entry) {
                    return entry.is_string() && entry.get<std::string>() == builtin.id;
                });
                if (!present && ImGui::Selectable((builtin.label + " — " + builtinTitle(builtin.id)).c_str(), false)) {
                    pages.push_back(builtin.id);
                }
            }
            if (ImGui::Selectable(tr("controls.addCustom"), false)) {
                JsonDocument page = JsonDocument::object();
                page["label"] = "ÄÖÜ";
                page["columns"] = 7;
                page["letters"] = "ÄÖÜäöüß";
                pages.push_back(std::move(page));
            }
            ImGui::EndCombo();
        }
    }

    bool changed = false;
    if (controls != before) {
        if (controls.empty()) {
            project.erase("controls");
        } else {
            setOrdered(project, "controls", std::move(controls), order);
        }
        changed = true;
    }
    drawLetterGridPreview(previewPages(project));
    return changed;
}

void EditorApp::drawLetterGridPreview(const std::vector<data::LetterPage>& pages) {
    if (!m_preview) {
        m_preview = std::make_unique<MessagePreview>(m_renderer, *m_registry, m_project->game());
    }
    ImGui::SeparatorText(tr("form.preview"));
    if (!m_preview->ready()) {
        ImGui::TextDisabled("%s", tr("form.previewNoFont"));
        return;
    }
    if (pages.empty()) {
        return;
    }
    // Страница предпросмотра — вкладками, как в игре (там их листают плечевые кнопки).
    m_letterPreviewPage = std::clamp(m_letterPreviewPage, 0, static_cast<int>(pages.size()) - 1);
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::RadioButton(pages[i].label.c_str(), m_letterPreviewPage == static_cast<int>(i))) {
            m_letterPreviewPage = static_cast<int>(i);
        }
        ImGui::PopID();
    }
    // В поле — имя первого персонажа базы данных.
    const data::Database& db = m_project->game().database;
    const data::ActorDef* actor = db.actors.empty() ? nullptr : &db.actors.front();
    const std::string name = actor != nullptr ? m_project->text(actor->name) : std::string();
    std::optional<render::Texture> portrait;
    if (actor != nullptr && !actor->portrait.empty()) {
        if (const data::LoadResult<render::Texture> texture = textureFor(actor->portrait); texture) {
            portrait = *texture.value;
        }
    }
    float width = ImGui::GetContentRegionAvail().x;
    float height = width * 9.0f / 16.0f;
    const float maxHeight = ImGui::GetFontSize() * 20.0f;
    if (height > maxHeight) {
        height = maxHeight;
        width = height * 16.0f / 9.0f;
    }
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("gridPreview", ImVec2(width, height));
    m_preview->drawNameInput(*ImGui::GetWindowDrawList(), min.x, min.y, min.x + width, min.y + height, name,
                             data::kDefaultNameLength, portrait ? &*portrait : nullptr, &pages, m_letterPreviewPage);
}

} // namespace rccfrg::editor
