// Эффекты звука в редакторе (шаг M15c): пресеты «Технологии → Звук → Эффекты» с прослушиванием, акустика проекта
// по умолчанию и выбор пресета в форме команды «Эффект звука» (акустика карты — panels.cpp, рядом с фоном карты).

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/editor/command_table.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/game_audio.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace rccfrg::editor {

namespace {

std::string termText(std::string_view key) {
    return std::string(tr(std::string(key).c_str()));
}

// Пресеты автора из списка "audio.effects"; запись, которая не разбирается, пропускается (её покажет «Проверка»).
std::vector<data::EffectPresetDef> ownPresets(const JsonDocument& list) {
    std::vector<data::EffectPresetDef> presets;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (auto preset = data::fromJson<data::EffectPresetDef>(list[i], "effects"); preset) {
            presets.push_back(std::move(*preset.value));
        }
    }
    return presets;
}

// Новый ID своего пресета: preset1, preset2…
std::string freePresetId(const std::vector<data::EffectPresetDef>& presets) {
    for (int i = 1;; ++i) {
        std::string id = "preset" + std::to_string(i);
        const bool taken = std::any_of(presets.begin(), presets.end(),
                                       [&](const data::EffectPresetDef& preset) { return preset.id == id; });
        if (!taken) {
            return id;
        }
    }
}

// Записать пресет в список правок: у стандартного без отличий — запись убирается.
void storePreset(JsonDocument& list, const data::EffectPresetDef& preset) {
    const data::EffectPresetDef* standard = data::defaultEffectPreset(preset.id);
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].is_object() && stringOr(list[i], "id") == preset.id) {
            if (standard != nullptr && preset == *standard) {
                list.erase(i);
            } else {
                list[i] = data::toJson(preset);
            }
            return;
        }
    }
    if (standard == nullptr || preset != *standard) {
        list.push_back(data::toJson(preset));
    }
}

} // namespace

std::optional<std::string> EditorApp::effectPresetCombo(const char* label, const std::string& current,
                                                        const char* noneTerm) {
    const data::AudioSystemDef& audio = m_project->game().database.system.audio;
    const data::EffectPresetDef* selected = current.empty() ? nullptr : audio.effectPreset(current);
    const std::string shown = current.empty()       ? std::string(noneTerm != nullptr ? tr(noneTerm) : "")
                              : selected != nullptr ? effectPresetName(*selected, termText)
                                                    : trf("fx.unknown", current);
    std::optional<std::string> chosen;
    if (ImGui::BeginCombo(label, shown.c_str())) {
        if (noneTerm != nullptr && ImGui::Selectable(tr(noneTerm), current.empty()) && !current.empty()) {
            chosen = std::string();
        }
        for (const data::EffectPresetDef& preset : audio.effectPresets()) {
            ImGui::PushID(preset.id.c_str());
            if (ImGui::Selectable(effectPresetName(preset, termText).c_str(), preset.id == current) &&
                preset.id != current) {
                chosen = preset.id;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return chosen;
}

void EditorApp::listenEffect(const std::string& file, const data::EffectPresetDef* preset) {
    if (file.empty()) {
        return;
    }
    audio::AudioSystem& audio = editorAudio();
    audio.stopSounds();
    if (preset != nullptr) {
        audio.setEffect(audio::EffectBus::World, gameplay::effectPreset(*preset), 1.0f, 0.0f);
    } else {
        audio.setEffect(audio::EffectBus::World, audio.effect(audio::EffectBus::World).preset, 0.0f, 0.0f);
    }
    audio.playSound(m_project->paths().resolve(file), 1.0f, 1.0f, 0.0f, audio::SoundBus::World);
    m_effectListening = preset != nullptr;
}

// Пресеты (решение 9 плана M15): слева — стандартные (с правками автора — «*») и свои, справа — выбранный: название,
// узлы и параметры по описанию data::EffectPresetDef, «Вернуть стандартный» или «Удалить», «Копия»; ниже —
// прослушивание выбранного звука через пресет и без него. Правка во время прослушивания слышна сразу.
bool EditorApp::drawSoundEffects(JsonDocument& audio, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = audio.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    const bool off = beginFeatureBlock("soundEffects");
    hintText(tr("fx.hint"));

    data::AudioSystemDef effective;
    effective.effects = ownPresets(list);
    const std::vector<data::EffectPresetDef> all = effective.effectPresets();
    auto selected = std::find_if(all.begin(), all.end(),
                                 [&](const data::EffectPresetDef& preset) { return preset.id == m_effectPreset; });
    if (selected == all.end()) {
        selected = all.begin();
        m_effectPreset = selected->id;
    }

    const float font = ImGui::GetFontSize();
    ImGui::BeginChild("##fxList", ImVec2(font * 12.0f, font * 17.0f), ImGuiChildFlags_Borders);
    for (const data::EffectPresetDef& preset : all) {
        const data::EffectPresetDef* standard = data::defaultEffectPreset(preset.id);
        std::string name = effectPresetName(preset, termText);
        if (standard != nullptr && preset != *standard) {
            name += " *";
        }
        ImGui::PushID(preset.id.c_str());
        if (ImGui::Selectable(name.c_str(), preset.id == m_effectPreset)) {
            m_effectPreset = preset.id;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", trf(standard != nullptr ? "fx.standardTip" : "fx.ownTip", preset.id).c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginGroup();
    data::EffectPresetDef preset = *selected;
    const data::EffectPresetDef* standard = data::defaultEffectPreset(preset.id);
    bool edited = false;
    if (standard != nullptr) {
        ImGui::TextDisabled("%s", trf("fx.standardId", preset.id).c_str());
    } else {
        // ID своего пресета — по Enter, если он свободен и из допустимых знаков; ссылки на прежний не переписываются.
        std::string id = preset.id;
        if (ImGui::InputText(tr("fx.id"), &id, ImGuiInputTextFlags_EnterReturnsTrue) && id != preset.id) {
            const bool taken =
                std::any_of(all.begin(), all.end(), [&](const data::EffectPresetDef& other) { return other.id == id; });
            if (data::validEffectPresetId(id) && !taken) {
                for (std::size_t i = 0; i < list.size(); ++i) {
                    if (list[i].is_object() && stringOr(list[i], "id") == preset.id) {
                        list[i]["id"] = id;
                    }
                }
                m_effectPreset = id;
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("fx.idHint"));
        }
    }
    std::string name = preset.name;
    const std::string placeholder = standard != nullptr ? effectPresetName(*standard, termText) : std::string();
    if (ImGui::InputTextWithHint(tr("fx.name"), placeholder.c_str(), &name)) {
        preset.name = name;
        edited = true;
    }
    for (const core::FieldInfo& field : core::typeInfo<data::EffectPresetDef>().fields) {
        if (std::optional<core::Value> value = inspectorField(field, field.get(&preset))) {
            edited = field.set(&preset, *value).empty() || edited;
        }
    }
    if (standard != nullptr) {
        ImGui::BeginDisabled(preset == *standard);
        if (ImGui::Button(tr("fx.reset"))) {
            preset = *standard;
            edited = true;
        }
        ImGui::EndDisabled();
    } else if (ImGui::Button(tr("fx.remove"))) {
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (list[i].is_object() && stringOr(list[i], "id") == preset.id) {
                list.erase(i);
                break;
            }
        }
        m_effectPreset = all.front().id;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(all.size() >= static_cast<std::size_t>(data::defaultEffectPresets().size()) +
                                           static_cast<std::size_t>(data::kMaxEffectPresets));
    if (ImGui::Button(tr("fx.copy"))) {
        data::EffectPresetDef copy = preset;
        copy.id = freePresetId(all);
        copy.name = trf("fx.copyName", effectPresetName(preset, termText));
        list.push_back(data::toJson(copy));
        m_effectPreset = copy.id;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("fx.copyHint"));
    }

    // Прослушивание: любой звук проекта — один раз, по шине звуков мира редактора.
    ImGui::SeparatorText(tr("fx.listen"));
    const std::vector<std::string> files = assetFiles("assets/audio", true, true);
    if (m_effectListenFile.empty() && !files.empty()) {
        const auto sound = std::find_if(files.begin(), files.end(), [](const std::string& file) {
            return file.find("/sounds/") != std::string::npos;
        });
        m_effectListenFile = sound != files.end() ? *sound : files.front();
    }
    ImGui::SetNextItemWidth(font * 18.0f);
    if (ImGui::BeginCombo("##listenFile",
                          m_effectListenFile.empty() ? tr("form.noFile") : m_effectListenFile.c_str())) {
        for (const std::string& file : files) {
            if (ImGui::Selectable(file.c_str(), file == m_effectListenFile)) {
                m_effectListenFile = file;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(m_effectListenFile.empty());
    if (ImGui::Button(tr("fx.play"))) {
        listenEffect(m_effectListenFile, &preset);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("fx.playDry"))) {
        listenEffect(m_effectListenFile, nullptr);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("■", ImVec2(ImGui::GetFrameHeight(), 0.0f)) && m_audio) {
        m_audio->stopSounds();
        m_effectListening = false;
    }
    ImGui::EndGroup();

    if (edited) {
        storePreset(list, preset);
        // Слушают этот пресет — правка слышна сразу.
        if (m_effectListening && m_audio && m_audio->activeSounds() > 0) {
            m_audio->setEffect(audio::EffectBus::World, gameplay::effectPreset(preset), 1.0f, 0.1f);
        }
    }
    endFeatureBlock(off);
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        audio.erase(key);
    } else {
        setOrdered(audio, key, std::move(list), order);
    }
    return true;
}

// Шины акустики (M15d, пункт 0): флажки «Музыка», «Фон», «Звуки мира» в строку, подпись — справа, как у полей.
bool EditorApp::drawAcousticsBuses(data::AcousticsDef& acoustics) {
    struct Bus {
        bool* on;
        const char* term;
        const char* hint;
    };
    const Bus buses[] = {{&acoustics.music, "fx.busMusic", "fx.busesHint"},
                         {&acoustics.ambience, "fx.busAmbience", "fx.busesHint"},
                         {&acoustics.world, "fx.busWorld", "fx.busWorldHint"}};
    bool changed = false;
    ImGui::PushID("buses");
    // Подпись — в столбце подписей полей (как у «Доли»), даже если флажки короче поля.
    const float labelX = ImGui::GetCursorPosX() + ImGui::CalcItemWidth() + ImGui::GetStyle().ItemInnerSpacing.x;
    for (std::size_t i = 0; i < std::size(buses); ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        changed |= ImGui::Checkbox(tr(buses[i].term), buses[i].on);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr(buses[i].hint));
        }
    }
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), labelX));
    ImGui::TextUnformatted(tr("fx.buses"));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("fx.busesHint"));
    }
    if (!acoustics.music && !acoustics.ambience && !acoustics.world) {
        ImGui::TextDisabled("%s", tr("fx.busesNone"));
    }
    ImGui::PopID();
    return changed;
}

// Акустика проекта: пресет, доля и шины для карт без своей; «Без эффектов» — поля нет.
bool EditorApp::drawProjectAcoustics(const char* label, JsonDocument& audio, const std::string& key,
                                     std::span<const std::string_view> order) {
    const JsonDocument* object = fieldOf(audio, key);
    data::AcousticsDef acoustics;
    if (object != nullptr && object->is_object()) {
        acoustics = acousticsFromJson(*object);
    }
    const bool off = beginFeatureBlock("soundEffects");
    bool changed = false;
    ImGui::PushID(label);
    if (std::optional<std::string> preset = effectPresetCombo(label, acoustics.preset, "value.effectNone")) {
        acoustics.preset = *preset;
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("fx.defaultAcousticsHint"));
    }
    if (!acoustics.preset.empty()) {
        int share = acoustics.share;
        if (ImGui::SliderInt(tr("fx.share"), &share, 0, 100, "%d %%")) {
            acoustics.share = std::clamp(share, 0, 100);
            changed = true;
        }
        changed |= drawAcousticsBuses(acoustics);
    }
    ImGui::PopID();
    endFeatureBlock(off);
    if (!changed) {
        return false;
    }
    if (acoustics.preset.empty()) {
        audio.erase(key);
        return true;
    }
    setOrdered(audio, key, acousticsToJson(acoustics), order);
    return true;
}

} // namespace rccfrg::editor
