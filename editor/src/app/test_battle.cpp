// Тестовый бой (решение 8 плана M5c): группа врагов, партия (персонажи и уровни; по умолчанию —
// начальная партия из system.json), фон — группы, карты или свой. Редактор сохраняет проект и
// запускает плеер с --test-battle и --test-party: сразу экран боя, после боя плеер закрывается и пишет
// исход в лог — он виден в консоли редактора.

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>

namespace rccfrg::editor {

void EditorApp::openTestBattle(int troop) {
    const data::Database& db = m_project->game().database;
    m_testBattle = {};
    m_testBattle.open = true;
    m_testBattle.troop = troop > 0 ? troop : (db.troops.empty() ? 0 : db.troops.front().id);
    for (const int id : db.system.party) {
        const data::ActorDef* actor = db.actor(id);
        m_testBattle.party.emplace_back(id, actor != nullptr ? actor->initialLevel : 1);
    }
    if (m_testBattle.party.empty() && !db.actors.empty()) {
        m_testBattle.party.emplace_back(db.actors.front().id, db.actors.front().initialLevel);
    }
}

void EditorApp::drawTestBattle() {
    if (!m_testBattle.open) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(windowTitle("panel.testBattle", "testBattle").c_str(), &m_testBattle.open)) {
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("%s", tr("testBattle.hint"));
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14.0f);
    dbRecordCombo(tr("testBattle.troop"), DbSection::Troops, m_testBattle.troop, false);

    ImGui::SeparatorText(tr("testBattle.party"));
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < m_testBattle.party.size(); ++i) {
        auto& [actor, level] = m_testBattle.party[i];
        ImGui::PushID(static_cast<int>(i));
        dbRecordCombo("##actor", DbSection::Actors, actor, false);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::InputInt(tr("testBattle.level"), &level)) {
            level = std::clamp(level, 1, data::kMaxLevel);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        m_testBattle.party.erase(m_testBattle.party.begin() + static_cast<std::ptrdiff_t>(*remove));
    }
    ImGui::BeginDisabled(m_testBattle.party.size() >= 4);
    if (ImGui::SmallButton(tr("testBattle.addActor"))) {
        for (const auto& [id, label] : dbRecords(DbSection::Actors)) {
            if (std::none_of(m_testBattle.party.begin(), m_testBattle.party.end(),
                             [&](const auto& m) { return m.first == id; })) {
                m_testBattle.party.emplace_back(id, 1);
                break;
            }
        }
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText(tr("testBattle.background"));
    const std::string mapBackground = m_map.def ? m_map.def->battleBackground : std::string();
    ImGui::RadioButton(tr("testBattle.bgTroop"), &m_testBattle.background, 0);
    ImGui::BeginDisabled(mapBackground.empty());
    ImGui::RadioButton(trf("testBattle.bgMap", mapBackground.empty() ? std::string("—") : mapBackground).c_str(),
                       &m_testBattle.background, 1);
    ImGui::EndDisabled();
    ImGui::RadioButton(tr("testBattle.bgFile"), &m_testBattle.background, 2);
    if (m_testBattle.background == 2) {
        imageCombo("##file", "assets/battlebacks", m_testBattle.file, true);
    }
    ImGui::PopItemWidth();
    ImGui::Separator();

    const bool ready = m_testBattle.troop > 0 && !m_testBattle.party.empty();
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button(tr("testBattle.start"))) {
        std::string party;
        for (const auto& [actor, level] : m_testBattle.party) {
            party += (party.empty() ? "" : ",") + std::to_string(actor) + ":" + std::to_string(level);
        }
        PlaytestStart start{m_project->projectFile(),
                            {},
                            std::nullopt,
                            {"--test-battle", std::to_string(m_testBattle.troop), "--test-party", party}};
        const std::string background = m_testBattle.background == 1   ? mapBackground
                                       : m_testBattle.background == 2 ? m_testBattle.file
                                                                      : std::string();
        if (!background.empty()) {
            start.extraArgs.insert(start.extraArgs.end(), {"--test-background", background});
        }
        requestPlaytest(std::move(start));
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("testBattle.result"));
    ImGui::End();
}

} // namespace rccfrg::editor
