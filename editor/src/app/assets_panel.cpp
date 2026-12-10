// Панель «Ресурсы» (решение 2 плана M6e): дерево assets/ с поиском и фильтрами «неиспользуемые» и
// «сторонние»; превью картинки (для листа персонажа — сетка кадров), звука, шрифта, текста; где файл
// используется — с переходом к месту; лицензия — строка assets/LICENSES.md формой; импорт (имя —
// латиницей), переименование со ссылками одним шагом истории, удаление неиспользуемого в .trash/.
// Форма метаданных листа персонажа — sheet_form.cpp.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/build/pipeline.hpp>
#include <rccfrg/core/async.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace rccfrg::editor {

namespace {

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kWarningColor(1.0f, 0.82f, 0.4f, 1.0f);

std::string lowerText(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

const char* typeIcon(AssetType type) {
    switch (type) {
    case AssetType::Image:
        return "■";
    case AssetType::Audio:
        return "▶";
    case AssetType::Font:
        return "A";
    case AssetType::Json:
        return "{}";
    case AssetType::Text:
        return "¶";
    case AssetType::Other:
        return "·";
    }
    return "·";
}

std::string sizeText(std::uint64_t bytes) {
    char text[32];
    if (bytes >= std::uint64_t{1024} * 1024) {
        std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return trf("assets.sizeMb", text);
    }
    if (bytes >= 1024u) {
        std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / 1024.0);
        return trf("assets.sizeKb", text);
    }
    return trf("assets.sizeB", bytes);
}

std::string parentFolder(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string fileNameOf(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Узел дерева папок.
struct FolderNode {
    std::map<std::string, FolderNode> folders;
    std::vector<std::string> files; // пути от корня
};

} // namespace

void EditorApp::openAsset(const std::string& path) {
    m_showAssets = true;
    m_focusAssets = 3;
    m_assets.selected = path;
    m_assets.folder = parentFolder(path);
    // Метаданные листа — картинка листа и вкладка формы.
    if (const std::string sheet = sheetNameOf(path); !sheet.empty() && path.ends_with(".meta.json")) {
        m_assets.selected = std::string(kCharactersDir) + sheet + ".png";
        m_assets.sheetTab = 3;
    }
}

void EditorApp::assetsChanged() {
    m_assets.scanned = false;
    m_assets.licensesLoaded = false;
    m_assets.refreshResources = true;
    m_assets.textFor.clear();
    m_assets.durations.clear();
    m_assets.durationReads.clear();
    m_sheetsScanned = false;
}

void EditorApp::updateAssetRefs() {
    if (!m_assets.scanned) {
        m_assets.scanned = true;
        m_assets.files = listAssets(*m_project);
        m_assets.refsCheck = ~std::uint64_t{0};
    }
    if (m_assets.refsCheck == m_project->checkCount()) {
        return;
    }
    m_assets.refsCheck = m_project->checkCount();
    m_assets.refs = projectAssetRefs(*m_project);
    // Неиспользуемые — как у сборщика («только нужные файлы»): файлы assets/ без ссылок, кроме лицензий.
    const build::GameFiles files =
        build::selectGameFiles(m_project->game(), m_assets.refs, m_project->projectFileName(), false, {});
    m_assets.unused = {files.unused.begin(), files.unused.end()};
}

void EditorApp::requestImportAssets() {
    auto* context = new std::pair<EditorApp*, DialogKind>(this, DialogKind::ImportAssets);
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* files, int) {
            auto* request = static_cast<std::pair<EditorApp*, DialogKind>*>(userdata);
            if (files != nullptr) {
                const std::lock_guard lock(request->first->m_dialogMutex);
                for (const char* const* file = files; *file != nullptr; ++file) {
                    request->first->m_dialogResults.emplace_back(request->second, *file);
                }
            } else {
                RCCFRG_LOG_WARN("editor", "Диалог выбора файла: %s", SDL_GetError());
            }
            delete request;
        },
        context, m_window.handle(), nullptr, 0, nullptr, true);
}

void EditorApp::importAssets(const std::vector<std::string>& sources) {
    if (!m_project) {
        return;
    }
    std::string last;
    int imported = 0;
    for (const std::string& source : sources) {
        std::string error;
        const std::string path = importAsset(*m_project, source, m_assets.folder, error);
        if (path.empty()) {
            showError(trf("error.addAsset", source, error));
            continue;
        }
        if (!importLoopTags(*m_project, path, error) && !error.empty()) {
            showError(error); // петля из тегов (M15b) не записалась — сам звук в проекте
        }
        last = path;
        ++imported;
    }
    if (imported > 0) {
        assetsChanged();
        m_assets.selected = last;
        m_assets.message = trf("assets.imported", std::to_string(imported), m_assets.folder);
    }
}

void EditorApp::drawAssetsPanel() {
    focusWindowFrames(m_focusAssets, "###assets");
    defaultWindowRect(0.12f, 0.05f, 0.76f, 0.86f);
    if (!ImGui::Begin(windowTitle("panel.assets", "assets").c_str(), &m_showAssets)) {
        ImGui::End();
        return;
    }
    updateAssetRefs();
    if (!m_assets.licensesLoaded) {
        m_assets.licensesLoaded = true;
        m_assets.licenses = readLicenses(*m_project);
    }

    // Панель инструментов: поиск, фильтры, импорт.
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    ImGui::InputTextWithHint("##search", tr("assets.search"), &m_assets.search);
    ImGui::SameLine();
    ImGui::Checkbox(tr("assets.unused"), &m_assets.unusedOnly);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("assets.unusedHint"));
    }
    ImGui::SameLine();
    ImGui::Checkbox(tr("assets.thirdParty"), &m_assets.thirdPartyOnly);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("assets.thirdPartyHint"));
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("assets.import"))) {
        requestImportAssets();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("assets.importHint", m_assets.folder).c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("assets.openFolder"))) {
        core::openInSystem(m_project->paths().resolve(m_assets.folder));
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("assets.rescan"))) {
        assetsChanged();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("assets.rescanHint"));
    }
    if (!m_assets.message.empty()) {
        ImGui::TextDisabled("%s", m_assets.message.c_str());
    }

    const float treeWidth = std::max(ImGui::GetFontSize() * 12.0f, ImGui::GetContentRegionAvail().x * 0.3f);
    if (ImGui::BeginChild("tree", ImVec2(treeWidth, 0.0f), ImGuiChildFlags_Borders)) {
        drawAssetTree();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (beginScrollArea("details", ImVec2(0.0f, 0.0f))) {
        if (m_assets.selected.empty()) {
            ImGui::TextDisabled("%s", tr("assets.pick"));
        } else {
            drawAssetDetails(m_assets.selected);
        }
    }
    endScrollArea();
    drawRenameAssetModal();
    ImGui::End();
}

void EditorApp::drawAssetTree() {
    const std::string search = lowerText(m_assets.search);
    FolderNode root;
    int shown = 0;
    for (const std::string& path : m_assets.files) {
        if (!search.empty() && lowerText(path).find(search) == std::string::npos) {
            continue;
        }
        if (m_assets.unusedOnly && !m_assets.unused.contains(path)) {
            continue;
        }
        if (m_assets.thirdPartyOnly && !findLicense(m_assets.licenses, path)) {
            continue;
        }
        FolderNode* node = &root;
        std::size_t start = kAssetsDir.size();
        for (std::size_t slash = path.find('/', start); slash != std::string::npos; slash = path.find('/', start)) {
            node = &node->folders[path.substr(start, slash - start)];
            start = slash + 1;
        }
        node->files.push_back(path);
        ++shown;
    }
    const bool filtered = !search.empty() || m_assets.unusedOnly || m_assets.thirdPartyOnly;
    if (shown == 0) {
        ImGui::TextDisabled("%s", tr(filtered ? "assets.nothingFound" : "assets.empty"));
        return;
    }
    const auto drawNode = [&](const auto& self, const FolderNode& node, const std::string& folder) -> void {
        for (const auto& [name, child] : node.folders) {
            const std::string path = folder + "/" + name;
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (filtered || m_assets.selected.starts_with(path + "/")) {
                flags |= ImGuiTreeNodeFlags_DefaultOpen;
                ImGui::SetNextItemOpen(true, filtered ? ImGuiCond_Always : ImGuiCond_Once);
            }
            if (m_assets.folder == path && m_assets.selected.empty()) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            const bool open = ImGui::TreeNodeEx(path.c_str(), flags, "%s/", name.c_str());
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                m_assets.folder = path;
                m_assets.selected.clear();
            }
            if (open) {
                self(self, child, path);
                ImGui::TreePop();
            }
        }
        for (const std::string& file : node.files) {
            const bool unused = m_assets.unused.contains(file);
            const std::string label = std::string(typeIcon(assetTypeOf(file))) + "  " + fileNameOf(file);
            if (unused) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }
            ImGui::PushID(file.c_str());
            ImGui::TreeNodeEx("##file",
                              ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                  ImGuiTreeNodeFlags_SpanAvailWidth |
                                  (m_assets.selected == file ? ImGuiTreeNodeFlags_Selected : 0),
                              "%s", label.c_str());
            if (ImGui::IsItemClicked()) {
                m_assets.selected = file;
                m_assets.folder = parentFolder(file);
            }
            if (m_assets.selected == file && m_focusAssets > 0) {
                ImGui::SetScrollHereY();
            }
            ImGui::PopID();
            if (unused) {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", tr("assets.unusedFile"));
                }
            }
        }
    };
    drawNode(drawNode, root, std::string(kAssetsDir.substr(0, kAssetsDir.size() - 1)));
}

void EditorApp::drawAssetDetails(const std::string& path) {
    const std::string full = m_project->paths().resolve(path);
    if (!core::fileExists(full)) {
        ImGui::TextColored(kWarningColor, "%s", trf("assets.missing", path).c_str());
        if (ImGui::Button(tr("assets.rescan"))) {
            assetsChanged();
            m_assets.selected.clear();
        }
        return;
    }
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(core::fsPath(full), ec);
    ImGui::TextUnformatted(path.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("· %s", ec ? "?" : sizeText(bytes).c_str());
    drawAssetActions(path);
    ImGui::Separator();
    if (ImGui::BeginTabBar("assetTabs")) {
        if (ImGui::BeginTabItem(tr("assets.tabPreview"))) {
            drawAssetPreview(path);
            ImGui::EndTabItem();
        }
        const std::vector<gameplay::AssetRef> uses = assetUses(m_assets.refs, path);
        const std::string usesTitle = trf("assets.tabUses", std::to_string(uses.size())) + "###uses";
        if (ImGui::BeginTabItem(usesTitle.c_str())) {
            drawAssetUses(path);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("assets.tabLicense"))) {
            drawAssetLicense(path);
            ImGui::EndTabItem();
        }
        if (const std::string sheet = sheetNameOf(path); !sheet.empty()) {
            ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
            if (m_assets.sheetTab > 0) {
                --m_assets.sheetTab;
                flags |= ImGuiTabItemFlags_SetSelected;
            }
            if (ImGui::BeginTabItem(tr("assets.tabSheet"), nullptr, flags)) {
                drawSheetMetaForm(sheet);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
}

void EditorApp::drawAssetActions(const std::string& path) {
    if (ImGui::Button(tr("assets.rename"))) {
        m_assets.renameOpen = true;
        m_assets.renameFocus = true;
        m_assets.renameFrom = path;
        m_assets.renameText = path;
        m_assets.renameError.clear();
    }
    ImGui::SameLine();
    const std::vector<gameplay::AssetRef> uses = assetUses(m_assets.refs, path);
    ImGui::BeginDisabled(!uses.empty());
    if (ImGui::Button(tr("assets.delete"))) {
        std::string error;
        if (trashAsset(*m_project, m_history, path, uses, trf("history.trashAsset", fileNameOf(path)), error)) {
            m_assets.message = trf("assets.trashed", path);
            m_assets.selected.clear();
            assetsChanged();
        } else {
            showError(error);
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (uses.empty()) {
            ImGui::SetTooltip("%s", tr("assets.deleteHint"));
        } else {
            std::string places;
            for (std::size_t i = 0; i < uses.size() && i < 8; ++i) {
                const std::optional<JsonPointer> pointer = pointerFromEnginePath(uses[i].field);
                places += "\n• " + siteLabel(uses[i].file, pointer.value_or(JsonPointer()));
            }
            if (uses.size() > 8) {
                places += "\n…";
            }
            ImGui::SetTooltip("%s%s", tr("assets.deleteUsed"), places.c_str());
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("assets.showInFolder"))) {
        core::openInSystem(m_project->paths().resolve(parentFolder(path)));
    }
    // Регистр букв: данные ссылаются на этот файл в другом регистре (на Windows игра найдёт, на Linux и
    // Android — нет). Переименовать файл так, как он записан в данных.
    for (const gameplay::AssetRef& ref : m_assets.refs) {
        if (ref.path != path && ref.path.size() == path.size() && SDL_strcasecmp(ref.path.c_str(), path.c_str()) == 0) {
            ImGui::TextColored(kWarningColor, "%s", trf("assets.caseMismatch", ref.path).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("assets.caseFix"))) {
                const RenameResult result = renameAsset(*m_project, m_history, path, ref.path,
                                                        trf("history.renameAsset", fileNameOf(ref.path)));
                if (result.ok) {
                    m_assets.selected = ref.path;
                    assetsChanged();
                } else {
                    showError(result.error);
                }
            }
            break;
        }
    }
}

void EditorApp::drawRenameAssetModal() {
    if (m_assets.renameOpen) {
        ImGui::OpenPopup("###renameAsset");
        m_assets.renameOpen = false;
    }
    const std::string title = std::string(tr("assets.renameTitle")) + "###renameAsset";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::TextUnformatted(m_assets.renameFrom.c_str());
    ImGui::TextDisabled("%s", tr("assets.renameHint"));
    if (m_assets.renameFocus) {
        ImGui::SetKeyboardFocusHere();
        m_assets.renameFocus = false;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 30.0f);
    const bool enter = ImGui::InputText("##path", &m_assets.renameText, ImGuiInputTextFlags_EnterReturnsTrue);
    const std::vector<gameplay::AssetRef> uses = assetUses(m_assets.refs, m_assets.renameFrom);
    ImGui::TextDisabled("%s", trf("assets.renameUses", std::to_string(uses.size())).c_str());
    if (!m_assets.renameError.empty()) {
        ImGui::TextColored(kErrorColor, "%s", m_assets.renameError.c_str());
    }
    if (ImGui::Button(tr("modal.ok")) || enter) {
        const RenameResult result = renameAsset(*m_project, m_history, m_assets.renameFrom, m_assets.renameText,
                                                trf("history.renameAsset", fileNameOf(m_assets.renameText)));
        if (result.ok) {
            m_assets.selected = m_assets.renameText;
            m_assets.folder = parentFolder(m_assets.renameText);
            m_assets.message = trf("assets.renamed", std::to_string(result.rewritten));
            if (!result.missed.empty()) {
                m_assets.message += " " + trf("assets.renameMissed", std::to_string(result.missed.size()));
            }
            assetsChanged();
            ImGui::CloseCurrentPopup();
        } else {
            m_assets.renameError = result.error;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::drawAssetPreview(const std::string& path) {
    const std::string full = m_project->paths().resolve(path);
    switch (assetTypeOf(path)) {
    case AssetType::Image: {
        bool loading = false;
        const data::LoadResult<render::Texture> texture = textureFor(path, &loading);
        if (loading) {
            drawLoadingFrame(
                ImVec2(std::max(32.0f, ImGui::GetContentRegionAvail().x - 8.0f), ImGui::GetFontSize() * 8.0f),
                tr("image.loading"));
            return;
        }
        if (!texture) {
            ImGui::TextColored(kErrorColor, "%s", texture.error.c_str());
            return;
        }
        const auto w = static_cast<float>(texture.value->width);
        const auto h = static_cast<float>(texture.value->height);
        ImGui::TextDisabled("%d×%d", texture.value->width, texture.value->height);
        ImGui::SameLine();
        const float avail = std::max(32.0f, ImGui::GetContentRegionAvail().x - 8.0f);
        const float fit = std::min(4.0f, std::max(0.1f, avail / std::max(1.0f, w)));
        const char* zooms[] = {tr("assets.zoomFit"), "×1", "×2", "×4"};
        const float values[] = {0.0f, 1.0f, 2.0f, 4.0f};
        int current = 0;
        for (int i = 0; i < 4; ++i) {
            current = values[i] == m_assets.zoom ? i : current;
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::Combo("##zoom", &current, zooms, 4)) {
            m_assets.zoom = values[current];
        }
        const float scale = m_assets.zoom > 0.0f ? m_assets.zoom : fit;
        if (ImGui::BeginChild("image", ImVec2(0.0f, std::min(h * scale + 16.0f, ImGui::GetFontSize() * 28.0f)),
                              ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImDrawList& draw = *ImGui::GetWindowDrawList();
            // Шахматка под прозрачным — только в видимой части (у картинки 2048×2048 при ×4 — миллион клеток).
            const float cell = 8.0f;
            const int rows = static_cast<int>(std::ceil(h * scale / cell));
            const int columns = static_cast<int>(std::ceil(w * scale / cell));
            const GridSpan span = visibleCells(draw, origin, ImVec2(cell, cell), columns, rows);
            for (int row = span.firstRow; row < span.lastRow; ++row) {
                for (int column = span.firstColumn; column < span.lastColumn; ++column) {
                    const float x = static_cast<float>(column) * cell;
                    const float y = static_cast<float>(row) * cell;
                    const bool dark = (row + column) % 2 == 0;
                    draw.AddRectFilled(
                        ImVec2(origin.x + x, origin.y + y),
                        ImVec2(origin.x + std::min(x + cell, w * scale), origin.y + std::min(y + cell, h * scale)),
                        dark ? IM_COL32(60, 60, 66, 255) : IM_COL32(80, 80, 88, 255));
                }
            }
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                         ImVec2(w * scale, h * scale));
            // Лист персонажа — сетка кадров по метаданным (как сейчас в редакторе).
            if (const std::string sheet = sheetNameOf(path); !sheet.empty()) {
                if (const JsonDocument* meta = m_project->document(sheetMetaPath(sheet))) {
                    if (const auto def = parseCharacterMeta(*meta, sheetMetaPath(sheet)); def) {
                        const float fw = static_cast<float>(def.value->frameWidth) * scale;
                        const float fh = static_cast<float>(def.value->frameHeight) * scale;
                        for (float x = fw; fw > 1.0f && x < w * scale; x += fw) {
                            draw.AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, origin.y + h * scale),
                                         IM_COL32(255, 220, 80, 140));
                        }
                        for (float y = fh; fh > 1.0f && y < h * scale; y += fh) {
                            draw.AddLine(ImVec2(origin.x, origin.y + y), ImVec2(origin.x + w * scale, origin.y + y),
                                         IM_COL32(255, 220, 80, 140));
                        }
                    }
                }
            }
        }
        ImGui::EndChild();
        break;
    }
    case AssetType::Audio: {
        if (!m_assets.durations.contains(path)) {
            auto read = m_assets.durationReads.find(path);
            if (read == m_assets.durationReads.end()) {
                read = m_assets.durationReads
                           .emplace(path, core::readFileAsync(full, core::ReadPriority::Prefetch)
                                              .then([](core::Future<core::Bytes>& done) {
                                                  if (done.failed()) {
                                                      return core::Future<double>::resolved(-1.0);
                                                  }
                                                  return core::runInBackground([bytes = done.take()] {
                                                      const std::optional<audio::SoundInfo> info =
                                                          audio::probeSound(bytes);
                                                      return info ? info->seconds() : -1.0;
                                                  });
                                              }))
                           .first;
            }
            if (read->second.ready()) {
                m_assets.durations[path] = read->second.ok() ? read->second.get() : -1.0;
                m_assets.durationReads.erase(read);
            }
        }
        const bool music = path.find("/music/") != std::string::npos;
        const bool playing = m_audio && m_audio->currentMusic() == full;
        if (ImGui::Button(playing ? "■" : "▶", ImVec2(ImGui::GetFrameHeight() * 1.5f, 0.0f))) {
            if (playing) {
                m_audio->stopMusic(0.2f);
            } else if (music) {
                playAudio(path, true);
            } else {
                playAudio(path, false);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr(playing ? "asset.stop" : "asset.play"));
        }
        ImGui::SameLine();
        if (ImGui::Button("■##stop") && m_audio) {
            m_audio->stopMusic(0.2f);
        }
        ImGui::SameLine();
        const auto duration = m_assets.durations.find(path);
        const double seconds = duration != m_assets.durations.end() ? duration->second : -1.0;
        if (duration == m_assets.durations.end()) {
            ImGui::TextDisabled("%s", tr("assets.reading"));
        } else if (seconds >= 0.0) {
            ImGui::Text("%s", trf("assets.duration", std::to_string(static_cast<int>(seconds) / 60) + ":" +
                                                         (static_cast<int>(seconds) % 60 < 10 ? "0" : "") +
                                                         std::to_string(static_cast<int>(seconds) % 60) + "." +
                                                         std::to_string(static_cast<int>(seconds * 10.0) % 10))
                                  .c_str());
        } else {
            ImGui::TextColored(kWarningColor, "%s", tr("assets.audioUnknown"));
        }
        break;
    }
    case AssetType::Font: {
        const auto it = m_assets.fonts.find(path);
        if (it == m_assets.fonts.end()) {
            if (m_assets.fontRead != path) {
                // Шрифт читается в фоне, в атлас — до кадра после чтения (prepareFrame).
                m_assets.fontRead = path;
                m_assets.fontBytes = core::readFileAsync(full, core::ReadPriority::Prefetch);
            }
            ImGui::TextDisabled("%s", tr("assets.fontLoading"));
            break;
        }
        if (it->second == nullptr) {
            ImGui::TextColored(kErrorColor, "%s", tr("assets.fontError"));
            break;
        }
        const char* samples[] = {"Съешь же ещё этих мягких французских булок, да выпей чаю.",
                                 "The quick brown fox jumps over the lazy dog.", "0123456789 «Ёжик» — №7!"};
        for (const float size : {16.0f, 24.0f, 36.0f}) {
            ImGui::PushFont(it->second, size);
            for (const char* sample : samples) {
                ImGui::TextWrapped("%s", sample);
            }
            ImGui::PopFont();
            ImGui::Spacing();
        }
        break;
    }
    case AssetType::Json:
    case AssetType::Text: {
        if (m_assets.textFor != path) {
            m_assets.textFor = path;
            m_assets.text.clear();
            m_assets.textBytes = core::readFileAsync(full, core::ReadPriority::Prefetch);
        }
        if (m_assets.textBytes.valid()) {
            if (!m_assets.textBytes.ready()) {
                ImGui::TextDisabled("%s", tr("assets.reading"));
                break;
            }
            if (m_assets.textBytes.ok()) {
                const core::Bytes& bytes = m_assets.textBytes.get();
                const std::size_t limit = std::min<std::size_t>(bytes.size(), std::size_t{64} * 1024);
                m_assets.text.assign(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(limit));
                if (limit < bytes.size()) {
                    m_assets.text += "\n…";
                }
            }
            m_assets.textBytes = {};
        }
        ImGui::InputTextMultiline("##text", &m_assets.text, ImVec2(-1.0f, -1.0f), ImGuiInputTextFlags_ReadOnly);
        break;
    }
    case AssetType::Other:
        ImGui::TextDisabled("%s", tr("assets.noPreview"));
        break;
    }
}

void EditorApp::drawAssetUses(const std::string& path) {
    const std::vector<gameplay::AssetRef> uses = assetUses(m_assets.refs, path);
    if (uses.empty()) {
        ImGui::TextDisabled("%s", tr(m_assets.unused.contains(path) ? "assets.notUsed" : "assets.notUsedData"));
        return;
    }
    for (std::size_t i = 0; i < uses.size(); ++i) {
        const gameplay::AssetRef& ref = uses[i];
        const std::optional<JsonPointer> pointer = pointerFromEnginePath(ref.field);
        const std::string label = siteLabel(ref.file, pointer.value_or(JsonPointer()));
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(label.c_str())) {
            if (m_project->document(ref.file) != nullptr) {
                openSite(ref.file, pointer.value_or(JsonPointer()));
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s · %s", ref.file.c_str(), ref.field.c_str());
        }
        ImGui::PopID();
    }
}

void EditorApp::drawAssetLicense(const std::string& path) {
    const std::optional<LicenseEntry> current = findLicense(m_assets.licenses, path);
    if (m_assets.licenseFor != path) {
        m_assets.licenseFor = path;
        m_assets.licenseEdit = current;
    }
    if (!m_assets.licenseEdit) {
        ImGui::TextWrapped("%s", tr("assets.ownWork"));
        if (ImGui::Button(tr("assets.thirdPartyAdd"))) {
            m_assets.licenseEdit = LicenseEntry{};
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("assets.thirdPartyAddHint"));
        }
        return;
    }
    LicenseEntry& entry = *m_assets.licenseEdit;
    ImGui::TextWrapped("%s", tr(current ? "assets.thirdPartyRow" : "assets.thirdPartyNew"));
    ImGui::InputText(tr("assets.licTitle"), &entry.title);
    ImGui::InputText(tr("assets.licAuthor"), &entry.author);
    ImGui::InputText(tr("assets.licSource"), &entry.source);
    ImGui::InputText(tr("assets.licLicense"), &entry.license);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("assets.licLicenseHint"));
    }
    ImGui::InputText(tr("assets.licChanges"), &entry.changes);
    const bool changed = !current || current->title != entry.title || current->author != entry.author ||
                         current->source != entry.source || current->license != entry.license ||
                         current->changes != entry.changes;
    ImGui::BeginDisabled(!changed || entry.license.empty());
    if (ImGui::Button(tr(current ? "assets.licSave" : "assets.licAdd"))) {
        std::string error;
        const std::string text = setLicense(m_assets.licenses, path, entry);
        if (writeLicenses(*m_project, text, error)) {
            m_assets.licenses = text;
            m_assets.licenseEdit = findLicense(text, path);
            m_assets.message = tr("assets.licWritten");
        } else {
            showError(error);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (current) {
        if (ImGui::Button(tr("assets.licRemove"))) {
            std::string error;
            const std::string text = removeLicense(m_assets.licenses, path);
            if (writeLicenses(*m_project, text, error)) {
                m_assets.licenses = text;
                m_assets.licenseEdit.reset();
                m_assets.message = tr("assets.licWritten");
            } else {
                showError(error);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("assets.licRemoveHint"));
        }
    } else if (ImGui::Button(tr("modal.cancel"))) {
        m_assets.licenseEdit.reset();
    }
    ImGui::TextDisabled("%s", tr("assets.licFile"));
}

} // namespace rccfrg::editor
