// Выбор файлов ресурсов (решение 6 плана M5c): из файлов папки проекта (assets/… по виду поля);
// картинки — с превью, звук и музыка — с кнопкой «▶» (модуль аудио движка; без устройства — тихо),
// «Добавить файл…» — системный диалог копирует выбранный файл в нужную папку проекта.

#include "editor_app.hpp"
#include "terms.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kImageExtensions[] = {".png"};
constexpr std::string_view kAudioExtensions[] = {".ogg", ".wav", ".mp3"};

bool hasExtension(const std::string& name, std::span<const std::string_view> extensions) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return std::any_of(extensions.begin(), extensions.end(),
                       [&](std::string_view extension) { return lower.ends_with(extension); });
}

// Превью картинки: вписать в квадрат side точек.
ImVec2 fitSize(const render::Texture& texture, float side) {
    const auto w = static_cast<float>(std::max(1, texture.width));
    const auto h = static_cast<float>(std::max(1, texture.height));
    const float scale = std::min(side / w, side / h);
    return {w * scale, h * scale};
}

} // namespace

std::vector<std::string> EditorApp::assetFiles(const std::string& folder, bool audio) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(m_project->paths().resolve(folder), ec)) {
        const std::string name = entry.path().filename().string();
        const std::span<const std::string_view> extensions = audio ? std::span<const std::string_view>(kAudioExtensions)
                                                                   : std::span<const std::string_view>(kImageExtensions);
        if (entry.is_regular_file() && hasExtension(name, extensions)) {
            files.push_back(folder + "/" + name);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

void EditorApp::requestAddAsset(unsigned int widget, const std::string& folder, bool audio) {
    m_assetRequest = {widget, folder};
    static const SDL_DialogFileFilter kImages[] = {{"PNG", "png"}};
    static const SDL_DialogFileFilter kAudio[] = {{"Ogg Vorbis, WAV, MP3", "ogg;wav;mp3"}};
    auto* context = new std::pair<EditorApp*, DialogKind>(this, DialogKind::AddAsset);
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* files, int) {
            auto* request = static_cast<std::pair<EditorApp*, DialogKind>*>(userdata);
            if (files != nullptr && files[0] != nullptr) {
                const std::lock_guard lock(request->first->m_dialogMutex);
                request->first->m_dialogResults.emplace_back(request->second, files[0]);
            } else if (files == nullptr) {
                RCCFRG_LOG_WARN("editor", "Диалог выбора файла: %s", SDL_GetError());
            }
            delete request;
        },
        context, m_window.handle(), audio ? kAudio : kImages, 1, nullptr, false);
}

void EditorApp::addAsset(const std::string& source) {
    if (!m_project || m_assetRequest.folder.empty()) {
        return;
    }
    const std::filesystem::path from(source);
    const std::filesystem::path dir = std::filesystem::path(m_project->paths().resolve(m_assetRequest.folder));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    // Такой же файл уже в проекте — берём его; другой с тем же именем — имя с номером.
    std::string stem = from.stem().string();
    const std::string extension = from.extension().string();
    std::filesystem::path target = dir / (stem + extension);
    for (int n = 2; std::filesystem::exists(target, ec); ++n) {
        if (std::filesystem::equivalent(from, target, ec) ||
            (std::filesystem::file_size(from, ec) == std::filesystem::file_size(target, ec) &&
             core::readFile(from.string()) == core::readFile(target.string()))) {
            break;
        }
        target = dir / (stem + "-" + std::to_string(n) + extension);
    }
    if (!std::filesystem::exists(target, ec)) {
        std::filesystem::copy_file(from, target, ec);
        if (ec) {
            showError(trf("error.addAsset", source, ec.message()));
            return;
        }
        RCCFRG_LOG_INFO("editor", "Файл добавлен в проект: %s", target.string().c_str());
    }
    m_assetResult = {m_assetRequest.widget, m_assetRequest.folder + "/" + target.filename().string()};
    m_assetRequest = {};
}

// Файл, добавленный диалогом для этого виджета (ID последнего элемента) — забрать.
bool EditorApp::takeAddedAsset(unsigned int widget, std::string& file) {
    if (m_assetResult.widget == 0 || m_assetResult.widget != widget) {
        return false;
    }
    file = m_assetResult.path;
    m_assetResult = {};
    return true;
}

void EditorApp::playAudio(const std::string& file, bool music, float volume, float pitch) {
    if (file.empty()) {
        return;
    }
    if (!m_audio) {
        m_audio = audio::AudioSystem::create({.device = true});
    }
    const std::string path = m_project->paths().resolve(file);
    if (music) {
        if (m_audio->currentMusic() == path) {
            m_audio->stopMusic(0.3f);
        } else {
            m_audio->playMusic(path, 1.0f, 0.2f);
        }
    } else {
        m_audio->playSound(path, volume, pitch);
    }
}

bool EditorApp::audioCombo(const char* label, const std::string& folder, std::string& file, bool allowNone) {
    const bool music = folder.find("music") != std::string::npos;
    bool changed = false;
    ImGui::PushID(label);
    ImGui::BeginGroup();
    const float buttons = ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.0f, ImGui::CalcItemWidth() - buttons));
    if (ImGui::BeginCombo("##file", file.empty() ? tr("form.noFile") : file.c_str())) {
        if (allowNone && ImGui::Selectable(tr("form.noFile"), file.empty()) && !file.empty()) {
            file.clear();
            changed = true;
        }
        for (const std::string& candidate : assetFiles(folder, true)) {
            if (ImGui::Selectable(candidate.c_str(), candidate == file) && candidate != file) {
                file = candidate;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.5f);
    const bool playing = music && m_audio && !file.empty() && m_audio->currentMusic() == m_project->paths().resolve(file);
    ImGui::BeginDisabled(file.empty());
    if (ImGui::Button(playing ? "■" : "▶", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
        playAudio(file, music);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr(playing ? "asset.stop" : "asset.play"));
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.5f);
    const bool add = ImGui::Button("+", ImVec2(ImGui::GetFrameHeight(), 0.0f));
    const ImGuiID addId = ImGui::GetItemID();
    if (add) {
        requestAddAsset(addId, folder, true);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("asset.add", folder).c_str());
    }
    if (takeAddedAsset(addId, file)) {
        changed = true;
    }
    if (label[0] != '#' || label[1] != '#') {
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

bool EditorApp::fileCombo(const char* label, const char* folder, std::string& file) {
    return audioCombo(label, folder, file, true);
}

bool EditorApp::imageCombo(const char* label, const std::string& folder, std::string& file, bool allowNone,
                           bool preview) {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::BeginGroup();
    const float button = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 0.5f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.0f, ImGui::CalcItemWidth() - button));
    const float thumb = ImGui::GetFontSize() * 2.0f;
    if (ImGui::BeginCombo("##file", file.empty() ? tr("form.noFile") : file.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (allowNone && ImGui::Selectable(tr("form.noFile"), file.empty()) && !file.empty()) {
            file.clear();
            changed = true;
        }
        for (const std::string& candidate : assetFiles(folder, false)) {
            ImGui::PushID(candidate.c_str());
            const ImVec2 start = ImGui::GetCursorPos();
            if (ImGui::Selectable("##pick", candidate == file, ImGuiSelectableFlags_None, ImVec2(0.0f, thumb)) &&
                candidate != file) {
                file = candidate;
                changed = true;
            }
            ImGui::SetCursorPos(start);
            if (const data::LoadResult<render::Texture> texture = m_resources->texture(candidate); texture) {
                ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                             fitSize(*texture.value, thumb));
            } else {
                ImGui::Dummy(ImVec2(thumb, thumb));
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(candidate.c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.5f);
    const bool add = ImGui::Button("+", ImVec2(ImGui::GetFrameHeight(), 0.0f));
    const ImGuiID addId = ImGui::GetItemID();
    if (add) {
        requestAddAsset(addId, folder, false);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("asset.add", folder).c_str());
    }
    if (takeAddedAsset(addId, file)) {
        changed = true;
    }
    if (label[0] != '#' || label[1] != '#') {
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
    }
    // Превью выбранной картинки.
    if (preview && !file.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(file); texture) {
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                         fitSize(*texture.value, ImGui::GetFontSize() * 6.0f));
            ImGui::SameLine();
            ImGui::TextDisabled("%d×%d", texture.value->width, texture.value->height);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", texture.error.c_str());
        }
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

const std::vector<std::string>& EditorApp::sheetNames() {
    if (!m_sheetsScanned) {
        m_sheetsScanned = true;
        m_sheetNames.clear();
        std::error_code ec;
        for (const auto& entry :
             std::filesystem::directory_iterator(m_project->paths().resolve("assets/characters"), ec)) {
            const std::string file = entry.path().filename().string();
            if (entry.is_regular_file() && file.ends_with(".meta.json")) {
                m_sheetNames.push_back(file.substr(0, file.size() - std::string_view(".meta.json").size()));
            }
        }
        std::sort(m_sheetNames.begin(), m_sheetNames.end());
    }
    return m_sheetNames;
}

void EditorApp::drawSheetFrame(const std::string& sheet, data::Direction direction, float side) {
    const data::LoadResult<const gameplay::CharacterSheet*> loaded = m_resources->characterSheet(sheet);
    if (!loaded) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", loaded.error.c_str());
        return;
    }
    const gameplay::CharacterSheet& character = **loaded.value;
    const anim::FrameRect frame = anim::characterFrame(character.def, direction, 0);
    const auto w = static_cast<float>(character.texture.width);
    const auto h = static_cast<float>(character.texture.height);
    const float scale = std::max(1.0f, std::floor(side / static_cast<float>(std::max(frame.width, frame.height)) + 0.5f));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(character.texture))),
                 ImVec2(static_cast<float>(frame.width) * scale, static_cast<float>(frame.height) * scale),
                 ImVec2(static_cast<float>(frame.x) / w, static_cast<float>(frame.y) / h),
                 ImVec2(static_cast<float>(frame.x + frame.width) / w, static_cast<float>(frame.y + frame.height) / h));
}

bool EditorApp::sheetCombo(const char* label, std::string& sheet, bool allowNone) {
    bool changed = false;
    if (ImGui::BeginCombo(label, sheet.empty() ? tr("form.noFile") : sheet.c_str())) {
        if (allowNone && ImGui::Selectable(tr("form.noFile"), sheet.empty()) && !sheet.empty()) {
            sheet.clear();
            changed = true;
        }
        for (const std::string& name : sheetNames()) {
            if (ImGui::Selectable(name.c_str(), name == sheet) && name != sheet) {
                sheet = name;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (!sheet.empty()) {
        drawSheetFrame(sheet, data::Direction::Down, ImGui::GetFontSize() * 3.0f);
    }
    return changed;
}

bool EditorApp::iconPicker(const char* label, int& icon) {
    // Лист иконок — из system.json, каким он сейчас в редакторе.
    std::string image;
    int size = 64;
    if (const JsonDocument* system = m_project->document(sectionPath(DbSection::System))) {
        if (const JsonDocument* icons = fieldOf(*system, "icons")) {
            image = stringOr(*icons, "image");
            size = intOr(*icons, "size", 64);
        }
    }
    data::LoadResult<render::Texture> texture = image.empty() ? data::LoadResult<render::Texture>::failure(tr("asset.noIconSheet"))
                                                               : m_resources->texture(image);
    bool changed = false;
    ImGui::PushID(label);
    const float side = ImGui::GetFontSize() * 2.0f;
    const auto drawIcon = [&](int index, const char* id, float extent) {
        if (!texture || index < 0 || size <= 0) {
            return ImGui::Button(index < 0 ? tr("asset.noIcon") : std::to_string(index).c_str(), ImVec2(extent, extent));
        }
        const int columns = std::max(1, texture.value->width / size);
        const auto w = static_cast<float>(texture.value->width);
        const auto h = static_cast<float>(texture.value->height);
        const auto x = static_cast<float>((index % columns) * size);
        const auto y = static_cast<float>((index / columns) * size);
        return ImGui::ImageButton(id, ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                                  ImVec2(extent, extent), ImVec2(x / w, y / h),
                                  ImVec2((x + static_cast<float>(size)) / w, (y + static_cast<float>(size)) / h));
    };
    if (drawIcon(icon, "current", side)) {
        ImGui::OpenPopup("icons");
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", icon < 0 ? tr("asset.noIcon") : std::to_string(icon).c_str());
    if (!texture) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", texture.error.c_str());
    }
    if (ImGui::BeginPopup("icons")) {
        if (ImGui::Button(tr("asset.noIcon"))) {
            changed = icon != -1;
            icon = -1;
            ImGui::CloseCurrentPopup();
        }
        if (texture && size > 0) {
            const int columns = std::max(1, texture.value->width / size);
            const int count = columns * std::max(1, texture.value->height / size);
            for (int index = 0; index < count; ++index) {
                if (index % columns != 0) {
                    ImGui::SameLine(0.0f, 2.0f);
                }
                ImGui::PushID(index);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.0f, 1.0f));
                if (drawIcon(index, "i", ImGui::GetFontSize() * 2.2f)) {
                    changed = icon != index;
                    icon = index;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleVar();
                if (index == icon) {
                    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                        IM_COL32(255, 220, 80, 255), 0.0f, 2.0f);
                }
                ImGui::PopID();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

} // namespace rccfrg::editor
