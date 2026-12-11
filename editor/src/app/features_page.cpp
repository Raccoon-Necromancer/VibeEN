// Выключатели возможностей (шаг M14b) в редакторе: разделы «Возможности» окон «Геймплей», «Технологии» и «Графика»
// (объект "features" файла проекта, таблица — data/features.hpp), серые блоки выключенных возможностей с кнопкой
// «Включить» и переходом к выключателю (разделы окон, свойства карты, страница события, окно «Плагины»).
//
// Выключатели читаются из документа файла проекта, а не из последней проверки: снятый флажок сразу прячет команды из
// палитры и делает поля серыми, не дожидаясь проверки проекта в фоне.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/data/features.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <string>

namespace rccfrg::editor {

namespace {

constexpr ImVec4 kOffColor{1.0f, 0.78f, 0.4f, 1.0f};

// Выключатели из объекта "features" (как data::parseProject, но без ошибок: не логическое значение — включено).
data::Features featuresOf(const JsonDocument* project) {
    data::Features features;
    if (project == nullptr || !project->is_object()) {
        return features;
    }
    const auto object = project->find("features");
    if (object == project->end() || !object->is_object()) {
        return features;
    }
    for (const auto& [key, value] : object->items()) {
        if (value.is_boolean()) {
            (void)data::setFeature(features, key, value.get<bool>());
        }
    }
    return features;
}

} // namespace

const data::Features& EditorApp::projectFeatures() {
    if (!m_project) {
        m_features = {};
        return m_features;
    }
    const std::string& path = m_project->projectFileName();
    const std::uint64_t revision = m_project->revision(path);
    if (revision != m_featuresRevision || m_featuresProject != m_project.get()) {
        m_features = featuresOf(m_project->document(path));
        m_featuresRevision = revision;
        m_featuresProject = m_project.get();
    }
    return m_features;
}

bool EditorApp::featureOn(std::string_view id) {
    const data::FeatureInfo* feature = data::findFeature(id);
    return feature == nullptr || data::featureEnabled(projectFeatures(), *feature);
}

void EditorApp::setFeature(std::string_view id, bool enabled) {
    const data::FeatureInfo* feature = data::findFeature(id);
    if (!m_project || feature == nullptr) {
        return;
    }
    const std::string title = data::featureTitle(*feature);
    editDocument(m_project->projectFileName(), trf(enabled ? "history.featureOn" : "history.featureOff", title),
                 [&](JsonDocument& project) { writeFeature(project, id, enabled, projectKeyOrder()); });
}

void EditorApp::writeFeature(JsonDocument& project, std::string_view id, bool enabled,
                             std::span<const std::string_view> order) {
    // Пишется только то, что не по умолчанию (по умолчанию всё включено, кроме записи ввода — M16c); незнакомые ключи
    // (возможности движка новее) остаются как были.
    JsonDocument features = valueOr(project, "features", JsonDocument::object());
    if (!features.is_object()) {
        features = JsonDocument::object();
    }
    const data::FeatureInfo* info = data::findFeature(id);
    const bool byDefault = info == nullptr || data::featureFlag(data::Features{}, *info);
    if (enabled == byDefault) {
        features.erase(std::string(id));
    } else {
        features[std::string(id)] = enabled;
    }
    if (features.empty()) {
        project.erase("features");
    } else {
        setOrdered(project, "features", std::move(features), order);
    }
}

bool EditorApp::beginFeatureBlock(std::string_view id) {
    const data::FeatureInfo* feature = data::findFeature(id);
    if (!m_project || feature == nullptr || data::featureEnabled(projectFeatures(), *feature)) {
        return false;
    }
    // Свой выключатель включён — выключена та, без которой эта не работает (встречи без боя): включается она.
    const data::FeatureInfo* off =
        data::featureFlag(projectFeatures(), *feature) ? data::findFeature(feature->needs) : feature;
    ImGui::PushID("featureBlock");
    ImGui::PushID(id.data(), id.data() + id.size());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(kOffColor, "%s",
                       trf("features.off", data::featureTitle(*off), data::featureAreaTitle(off->area)).c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::SmallButton(tr("features.enable"))) {
        setFeature(off->id, true);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("features.open"))) {
        (void)openSection(featureWindow(off->area), "features", 0, "features." + std::string(off->id));
    }
    ImGui::PopID();
    ImGui::PopID();
    ImGui::BeginDisabled();
    return true;
}

void EditorApp::endFeatureBlock(bool disabled) {
    if (disabled) {
        ImGui::EndDisabled();
    }
}

bool EditorApp::drawFeatures(const DbField& field, JsonDocument& object, std::span<const std::string_view> order) {
    hintText(tr("features.hint"));
    const data::Features features = featuresOf(&object);
    bool changed = false;
    for (const data::FeatureInfo& feature : data::featureTable()) {
        if (data::featureAreaId(feature.area) != field.values) {
            continue;
        }
        ImGui::PushID(feature.id.data(), feature.id.data() + feature.id.size());
        bool on = data::featureFlag(features, feature);
        // Подсветка выключателя из перехода («К выключателю», «Проверка»): путь "features.<ID>".
        const bool focused = m_win->focusField.ends_with("." + std::string(feature.id));
        if (focused) {
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(120, 50, 45, 255));
        }
        if (ImGui::Checkbox(data::featureTitle(feature).c_str(), &on)) {
            writeFeature(object, feature.id, on, order);
            changed = true;
        }
        if (focused) {
            ImGui::PopStyleColor();
        }
        // Что выключается — подсказкой под флажком; без той, от которой зависит, — пометка.
        ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        const std::string hint = "feature." + std::string(feature.id) + "Hint";
        hintText(tr(hint.c_str()));
        if (on && !feature.needs.empty() && !data::featureEnabled(features, feature.needs)) {
            const data::FeatureInfo* needed = data::findFeature(feature.needs);
            ImGui::TextColored(
                kOffColor, "%s",
                trf("features.needs", data::featureTitle(*needed), data::featureAreaTitle(needed->area)).c_str());
        }
        ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::Spacing();
        ImGui::PopID();
    }
    // Где выключенное этого окна ещё используется — по последней проверке.
    const std::size_t uses = m_project->warnings().size();
    if (uses > 0 && ImGui::Button(trf("features.showUses", std::to_string(uses)).c_str())) {
        m_showCheck = true;
        m_focusCheck = 3;
    }
    return changed;
}

} // namespace rccfrg::editor
