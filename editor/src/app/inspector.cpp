// Инспектор по описанию типа (шаг M12e): виджет поля выбирают вид поля и атрибуты описания (core/reflect.hpp).

#include "editor_app.hpp"

#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rccfrg::editor {

std::optional<core::Value> EditorApp::inspectorField(const core::FieldInfo& field, const core::Value& current) {
    const core::Attributes& attributes = field.attributes;
    if (attributes.hidden) {
        return std::nullopt;
    }
    const std::string name(field.publicName());
    const char* label = attributes.label.empty() ? name.c_str() : tr(std::string(attributes.label).c_str());
    std::optional<core::Value> result;
    ImGui::PushID(name.c_str());
    ImGui::BeginDisabled(attributes.readOnly);
    switch (field.kind) {
    case core::ValueKind::Bool: {
        bool value = std::holds_alternative<bool>(current) && std::get<bool>(current);
        if (ImGui::Checkbox(label, &value)) {
            result = value;
        }
        break;
    }
    case core::ValueKind::Int: {
        const auto* integer = std::get_if<std::int64_t>(&current);
        const int value = integer != nullptr ? static_cast<int>(*integer) : 0;
        const int step = attributes.step > 0.0 ? std::max(1, static_cast<int>(attributes.step)) : 1;
        int edited = 0;
        if (intField(label, value, edited, step)) {
            if (attributes.hasRange) {
                edited = std::clamp(edited, static_cast<int>(attributes.min), static_cast<int>(attributes.max));
            }
            result = static_cast<std::int64_t>(edited);
        }
        break;
    }
    case core::ValueKind::Double: {
        const auto* real = std::get_if<double>(&current);
        double edited = 0.0;
        if (doubleField(label, real != nullptr ? *real : 0.0, edited)) {
            if (attributes.hasRange) {
                edited = std::clamp(edited, attributes.min, attributes.max);
            }
            if (attributes.step > 0.0) {
                edited = std::round(edited / attributes.step) * attributes.step;
            }
            result = edited;
        }
        break;
    }
    case core::ValueKind::String: {
        const auto* text = std::get_if<std::string>(&current);
        std::string value = text != nullptr ? *text : std::string();
        if (attributes.color) {
            // Цвет "#rrggbb" или "#rrggbbaa" — выбор цвета с прозрачностью; пишется всегда "#rrggbbaa".
            const data::Rgba8 rgba = data::parseHexColor(value).value_or(data::Rgba8{255, 255, 255, 255});
            float color[4] = {static_cast<float>(rgba.r) / 255.0f, static_cast<float>(rgba.g) / 255.0f,
                              static_cast<float>(rgba.b) / 255.0f, static_cast<float>(rgba.a) / 255.0f};
            if (ImGui::ColorEdit4(label, color, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
                const auto byte = [](float channel) {
                    return static_cast<unsigned>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
                };
                char hex[10];
                std::snprintf(hex, sizeof(hex), "#%02x%02x%02x%02x", byte(color[0]), byte(color[1]), byte(color[2]),
                              byte(color[3]));
                result = std::string(hex);
            }
        } else if (!attributes.asset.empty()) {
            // Файл проекта: звук — список с прослушиванием, картинка — список с миниатюрами; «+» добавляет файл.
            const std::string folder(attributes.asset);
            const bool changed = folder.find("audio") != std::string::npos
                                     ? audioCombo(label, folder, value, true)
                                     : imageCombo(label, folder, value, true, false, false);
            if (changed) {
                result = value;
            }
        } else {
            std::string edited;
            if (textField(label, value, edited)) {
                result = edited;
            }
        }
        break;
    }
    case core::ValueKind::Enum: {
        const auto* text = std::get_if<std::string>(&current);
        const std::string value = text != nullptr ? *text : std::string();
        // Имя значения — термин "<надпись поля>.<значение>", если он есть в таблице языка (иначе — само значение).
        const auto optionLabel = [&](const std::string& option) {
            if (attributes.label.empty()) {
                return option;
            }
            const std::string key = std::string(attributes.label) + "." + option;
            const char* term = tr(key.c_str());
            return key == term ? option : std::string(term);
        };
        if (ImGui::BeginCombo(label, optionLabel(value).c_str())) {
            for (const core::EnumInfo& option : field.enumValues) {
                const std::string optionName(option.name);
                const std::string shown = optionLabel(optionName);
                if (ImGui::Selectable(shown.c_str(), optionName == value) && optionName != value) {
                    result = optionName;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    default:
        ImGui::LabelText(label, "%s", "…");
        break;
    }
    ImGui::EndDisabled();
    if (!attributes.hint.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr(std::string(attributes.hint).c_str()));
    }
    ImGui::PopID();
    return result;
}

std::optional<EditorApp::InspectorEdit> EditorApp::drawInspector(const core::TypeInfo& type,
                                                                 const JsonDocument& document, const void* defaults,
                                                                 const std::string& prefix) {
    std::optional<InspectorEdit> edit;
    for (const core::FieldInfo& field : type.fields) {
        if (field.attributes.hidden) {
            continue;
        }
        const std::string path = prefix + std::string(field.jsonKey());
        if (field.kind == core::ValueKind::Struct && field.type != nullptr) {
            // Вложенная структура — раскрывающийся узел; полей нет в документе — значения по умолчанию.
            const std::string name(field.publicName());
            const char* label =
                field.attributes.label.empty() ? name.c_str() : tr(std::string(field.attributes.label).c_str());
            if (ImGui::TreeNode(name.c_str(), "%s", label)) {
                static const JsonDocument kEmpty = JsonDocument::object();
                const JsonDocument* nested = documentObject(document, field);
                const void* nestedDefaults =
                    defaults != nullptr && field.nested != nullptr ? field.nested(defaults) : nullptr;
                if (auto inner =
                        drawInspector(*field.type, nested != nullptr ? *nested : kEmpty, nestedDefaults, path + ".")) {
                    edit = std::move(inner);
                }
                ImGui::TreePop();
            }
            continue;
        }
        if (field.get == nullptr) {
            continue; // списки и необязательные значения инспектор не рисует
        }
        if (std::optional<core::Value> value = inspectorField(field, documentValue(document, field, defaults))) {
            edit = InspectorEdit{path, &field, std::move(*value)};
        }
    }
    return edit;
}

bool EditorApp::inspectObject(const core::TypeInfo& type, void* object) {
    bool changed = false;
    for (const core::FieldInfo& field : type.fields) {
        if (field.attributes.hidden || field.get == nullptr || field.set == nullptr) {
            continue;
        }
        if (std::optional<core::Value> value = inspectorField(field, field.get(object))) {
            changed = field.set(object, *value).empty() || changed;
        }
    }
    return changed;
}

bool EditorApp::soundSourceFields(std::optional<data::SoundSource>& sound) {
    bool changed = false;
    bool on = sound.has_value();
    ImGui::PushID("sound");
    if (ImGui::Checkbox(tr("source.enabled"), &on)) {
        if (!on) {
            sound.reset();
            changed = true;
        } else {
            // Источник без файла не разбирается: сразу — первый файл фона (или любой звук проекта).
            std::vector<std::string> files = assetFiles("assets/audio/ambience", true);
            if (files.empty()) {
                files = assetFiles("assets/audio", true, true);
            }
            if (!files.empty()) {
                sound.emplace().file = files.front();
                changed = true;
            }
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("source.pageHint"));
    }
    if (sound) {
        ImGui::Indent();
        changed = inspectObject(core::typeInfo<data::SoundSource>(), &*sound) || changed;
        ImGui::Unindent();
        if (sound->file.empty()) {
            sound.reset(); // «нет файла» — источника нет
        }
    }
    ImGui::PopID();
    return changed;
}

bool EditorApp::lightFields(std::optional<data::LightSource>& light, const char* hint) {
    bool changed = false;
    bool on = light.has_value();
    ImGui::PushID("light");
    if (ImGui::Checkbox(tr("light.enabled"), &on)) {
        if (on) {
            light.emplace();
        } else {
            light.reset();
        }
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr(hint));
    }
    if (light) {
        ImGui::Indent();
        changed = inspectObject(core::typeInfo<data::LightSource>(), &*light) || changed;
        ImGui::Unindent();
    }
    ImGui::PopID();
    return changed;
}

} // namespace rccfrg::editor
