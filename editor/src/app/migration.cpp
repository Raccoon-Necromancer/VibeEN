// Перевод проекта в новый формат (editor_core: migrations.hpp). Тайлсеты до M11 — окно с объяснением,
// «Перевести» — тайлмапы и карты (решение 10 плана M11). Снаряжение одним файлом (до M5d): окно со слотами и
// видом каждого (догадка по ID и имени, можно поменять). Каждый перевод — все файлы одним шагом истории;
// сохраняет автор (Ctrl+S), до сохранения перевод отменяется Ctrl+Z. Тайлсеты — первыми: проект с ними не
// разбирается.

#include "editor_app.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

namespace rccfrg::editor {

void EditorApp::openMigration() {
    if (!m_project) {
        return;
    }
    m_migration = {};
    if (hasLegacyTilesets(*m_project)) {
        m_migration.tilesets = true;
        return;
    }
    if (!hasLegacyEquipment(*m_project)) {
        return;
    }
    m_migration.open = true;
    m_migration.slots = legacySlots(*m_project);
}

void EditorApp::drawTilesetMigrationModal() {
    if (m_migration.tilesets) {
        ImGui::OpenPopup(tr("modal.migrateTilesets.title"));
        m_migration.tilesets = false;
    }
    if (!ImGui::BeginPopupModal(tr("modal.migrateTilesets.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
    ImGui::TextUnformatted(tr("modal.migrateTilesets.text"));
    ImGui::Spacing();
    ImGui::TextDisabled("%s", tr("modal.migrateTilesets.hint"));
    ImGui::PopTextWrapPos();
    if (ImGui::Button(tr("modal.migrate.apply"))) {
        Transaction edit(*m_project, tr("history.migrateTilesets"), {});
        const TilesetMigration migration = migrateLegacyTilesets(*m_project, edit);
        ImGui::CloseCurrentPopup();
        if (!migration.error.empty()) {
            edit.cancel();
            showError(migration.error);
        } else {
            edit.commit(m_history);
            RCCFRG_LOG_INFO("editor", "Тайлсеты переведены в тайлмапы: тайлмапов %d, карт %d, анитайлов %d; файлов %zu",
                            migration.tilemaps, migration.maps, migration.anitiles, migration.files.size());
            m_project->refresh();
            m_map.stale = true;
            openMigration(); // снаряжение старого формата — следующим окном
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.migrate.later")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::drawMigrationModal() {
    drawTilesetMigrationModal();
    if (m_migration.open) {
        ImGui::OpenPopup(tr("modal.migrate.title"));
        m_migration.open = false;
    }
    if (!ImGui::BeginPopupModal(tr("modal.migrate.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
    ImGui::TextUnformatted(tr("modal.migrate.text"));
    ImGui::Spacing();
    ImGui::TextUnformatted(tr("modal.migrate.slots"));
    ImGui::PopTextWrapPos();
    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("slots", 3, kFlags)) {
        ImGui::TableSetupColumn(tr("modal.migrate.slot"), ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFontSize() * 14.0f);
        ImGui::TableSetupColumn(tr("modal.migrate.items"), ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFontSize() * 4.0f);
        ImGui::TableSetupColumn(tr("modal.migrate.kind"), ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFontSize() * 9.0f);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < m_migration.slots.size(); ++i) {
            LegacySlot& slot = m_migration.slots[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%s (%s)", m_project->text(slot.name).c_str(), slot.id.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%d", slot.items);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const std::string current = "db.slotKind." + std::string(data::itemKindKey(slot.kind));
            if (ImGui::BeginCombo("##kind", tr(current.c_str()))) {
                for (const data::ItemKind kind : data::kEquipmentKinds) {
                    const std::string term = "db.slotKind." + std::string(data::itemKindKey(kind));
                    if (ImGui::Selectable(tr(term.c_str()), kind == slot.kind)) {
                        slot.kind = kind;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (m_migration.slots.empty()) {
        ImGui::TextDisabled("%s", tr("db.noSlots"));
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
    ImGui::TextDisabled("%s", tr("modal.migrate.hint"));
    ImGui::PopTextWrapPos();
    if (ImGui::Button(tr("modal.migrate.apply"))) {
        Transaction edit(*m_project, tr("history.migrateEquipment"), {});
        const EquipmentSplit split = splitLegacyEquipment(*m_project, edit, m_migration.slots);
        if (!split.error.empty()) {
            edit.cancel();
            showError(split.error);
            m_migration = {};
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        edit.commit(m_history);
        RCCFRG_LOG_INFO("editor",
                        "Снаряжение переведено по видам: оружие %d, экипировка %d, аксессуары %d; ссылок %d, "
                        "вставок {equip:N} %d; файлов изменено %zu",
                        split.weapons, split.armors, split.accessories, split.references, split.markup,
                        split.files.size());
        for (const std::string& plugin : split.plugins) {
            RCCFRG_LOG_WARN("editor", "%s: плагин вызывает equipment() — теперь weapons(), armors(), accessories()",
                            plugin.c_str());
        }
        m_project->refresh();
        m_migration = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.migrate.later")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_migration = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace rccfrg::editor
