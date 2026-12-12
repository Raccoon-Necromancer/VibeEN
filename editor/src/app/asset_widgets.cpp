// Выбор файлов ресурсов (решение 6 плана M5c): из файлов папки проекта (assets/… по виду поля);
// картинки — с превью, звук и музыка — с кнопкой «▶» (модуль аудио движка; без устройства — тихо),
// «Добавить файл…» — системный диалог копирует выбранный файл в нужную папку проекта.

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/game_audio.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kImageExtensions[] = {".png"};
constexpr std::string_view kAudioExtensions[] = {".ogg", ".wav", ".mp3", ".flac", ".mid", ".midi"};

// Превью картинки: вписать в квадрат side точек.
ImVec2 fitSize(const render::Texture& texture, float side) {
    const auto w = static_cast<float>(std::max(1, texture.width));
    const auto h = static_cast<float>(std::max(1, texture.height));
    const float scale = std::min(side / w, side / h);
    return {w * scale, h * scale};
}

} // namespace

std::vector<std::string> EditorApp::assetFiles(const std::string& folder, bool audio, bool recursive) {
    const std::span<const std::string_view> extensions = audio ? std::span<const std::string_view>(kAudioExtensions)
                                                               : std::span<const std::string_view>(kImageExtensions);
    return listFolderFiles(*m_project, folder, extensions, recursive);
}

void EditorApp::requestAddAsset(unsigned int widget, const std::string& folder, bool audio) {
    requestAddAsset(widget, folder, audio ? AssetFilter::Audio : AssetFilter::Image);
}

void EditorApp::requestAddAsset(unsigned int widget, const std::string& folder, AssetFilter filter) {
    m_assetRequest = {widget, folder};
    static const SDL_DialogFileFilter kImages[] = {{"PNG", "png"}};
    // AAC (.m4a, .aac; M15e) — при импорте переводится в Ogg Vorbis.
    static const SDL_DialogFileFilter kAudio[] = {
        {"Ogg Vorbis, WAV, MP3, FLAC, MIDI, AAC", "ogg;wav;mp3;flac;mid;midi;m4a;aac"}};
    static const SDL_DialogFileFilter kSoundFonts[] = {{"SoundFont 2", "sf2"}}; // M15d
    const SDL_DialogFileFilter* filters = filter == AssetFilter::Audio       ? kAudio
                                          : filter == AssetFilter::SoundFont ? kSoundFonts
                                                                             : kImages;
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
        context, m_window.handle(), filters, 1, nullptr, false);
}

void EditorApp::addAsset(const std::string& source) {
    if (!m_project || m_assetRequest.folder.empty()) {
        return;
    }
    // AAC (M15e): в поле попадёт его перевод в Ogg, когда фоновая задача закончит.
    if (isAacFile(source)) {
        startSoundImport(source, m_assetRequest.folder, m_assetRequest.widget);
        m_assetRequest = {};
        return;
    }
    // Имя — латиницей строчными (решение 2 плана M6e); такой же файл уже в проекте — берём его, другой с тем
    // же именем — имя с номером.
    std::string error;
    const std::string path = importAsset(*m_project, source, m_assetRequest.folder, error);
    if (path.empty()) {
        showError(trf("error.addAsset", source, error));
        return;
    }
    if (!importLoopTags(*m_project, path, error) && !error.empty()) {
        showError(error); // петля из тегов не записалась — сам звук в проекте
    }
    assetsChanged();
    m_assetResult = {m_assetRequest.widget, path};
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
    audio::AudioSystem& audio = editorAudio();
    const std::string path = m_project->paths().resolve(file);
    if (music) {
        if (audio.currentMusic() == path) {
            audio.stopMusic(0.3f);
        } else {
            audio.playMusic(path, 1.0f, 0.2f);
        }
    } else {
        // После прослушивания пресета (M15c) звуки снова слышны без эффекта.
        if (audio.effect(audio::EffectBus::World).share > 0.0f) {
            audio.setEffect(audio::EffectBus::World, audio.effect(audio::EffectBus::World).preset, 0.0f, 0.0f);
            m_effectListening = false;
        }
        audio.playSound(path, volume, pitch);
    }
}

audio::AudioSystem& EditorApp::editorAudio() {
    if (!m_audio) {
        m_audio = audio::AudioSystem::create({.device = true});
    }
    // SoundFont мелодий MIDI (M15d) — как у игры: тот же путь не перечитывается, другой — со следующей мелодии.
    if (m_project) {
        const gameplay::GameData& game = m_project->game();
        const std::string& soundFont = game.database.system.audio.soundFont;
        m_audio->setSoundFont(game.project.features.midi && !soundFont.empty() ? m_project->paths().resolve(soundFont)
                                                                               : std::string());
    }
    // Поставщик — заново перед каждым звуком: звук запоминает метаданные пути, а их могли только что поправить.
    m_audio->setTuningProvider([this](const std::string& path) {
        const std::string& root = m_project ? m_project->paths().root() : std::string();
        if (root.empty() || !path.starts_with(root)) {
            return audio::SoundTuning{};
        }
        return gameplay::soundTuning(soundMetaOf(path.substr(root.size())));
    });
    return *m_audio;
}

data::SoundMeta EditorApp::soundMetaOf(const std::string& file, std::string* error) {
    const std::string metaPath = data::soundMetaPath(file);
    const JsonDocument* document = m_project ? m_project->document(metaPath) : nullptr;
    if (document == nullptr) {
        return {};
    }
    const std::string text = document->dump();
    const data::LoadResult<data::SoundMeta> meta =
        data::parseSoundMeta(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()), metaPath);
    if (!meta) {
        if (error != nullptr) {
            *error = meta.error;
        }
        return {};
    }
    return *meta.value;
}

void EditorApp::setSoundMeta(const std::string& file, const data::SoundMeta& meta, std::string series) {
    const std::string metaPath = data::soundMetaPath(file);
    Transaction edit(*m_project, trf("history.soundMeta", file), {metaPath});
    edit.setSeries(std::move(series));
    if (meta != data::SoundMeta{}) {
        m_project->setDocument(metaPath, data::soundMetaDocument(meta));
    } else if (m_project->document(metaPath) != nullptr) {
        // Всё по умолчанию — файла метаданных нет (при сохранении он удаляется).
        m_project->setDocument(metaPath, std::nullopt);
    }
    edit.commit(m_history);
}

bool EditorApp::audioCombo(const char* label, const std::string& folder, std::string& file, bool allowNone) {
    // Музыка и фон — по кругу, кнопка «■» их останавливает; звуки и джинглы — один раз.
    const bool music = folder.find("music") != std::string::npos || folder.find("ambience") != std::string::npos;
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
    const bool playing =
        music && m_audio && !file.empty() && m_audio->currentMusic() == m_project->paths().resolve(file);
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
                           bool preview, bool recursive) {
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
        for (const std::string& candidate : assetFiles(folder, false, recursive)) {
            ImGui::PushID(candidate.c_str());
            const ImVec2 start = ImGui::GetCursorPos();
            if (ImGui::Selectable("##pick", candidate == file, ImGuiSelectableFlags_None, ImVec2(0.0f, thumb)) &&
                candidate != file) {
                file = candidate;
                changed = true;
            }
            ImGui::SetCursorPos(start);
            bool loading = false;
            if (const data::LoadResult<render::Texture> texture = textureFor(candidate, &loading); texture) {
                ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                             fitSize(*texture.value, thumb));
            } else if (loading) {
                drawLoadingFrame(ImVec2(thumb, thumb));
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
        bool loading = false;
        if (const data::LoadResult<render::Texture> texture = textureFor(file, &loading); texture) {
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                         fitSize(*texture.value, ImGui::GetFontSize() * 6.0f));
            ImGui::SameLine();
            ImGui::TextDisabled("%d×%d", texture.value->width, texture.value->height);
        } else if (loading) {
            drawLoadingFrame(ImVec2(ImGui::GetFontSize() * 6.0f, ImGui::GetFontSize() * 6.0f), tr("image.loading"));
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
             std::filesystem::directory_iterator(core::fsPath(m_project->paths().resolve("assets/characters")), ec)) {
            const std::string file = core::utf8Path(entry.path().filename());
            if (entry.is_regular_file() && file.ends_with(".meta.json")) {
                m_sheetNames.push_back(file.substr(0, file.size() - std::string_view(".meta.json").size()));
            }
        }
        std::sort(m_sheetNames.begin(), m_sheetNames.end());
    }
    return m_sheetNames;
}

void EditorApp::drawSheetFrame(const std::string& sheet, data::Direction direction, float side) {
    bool loading = false;
    const data::LoadResult<const gameplay::CharacterSheet*> loaded = sheetFor(sheet, &loading);
    if (loading) {
        drawLoadingFrame(ImVec2(side, side));
        return;
    }
    if (!loaded) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", loaded.error.c_str());
        return;
    }
    const gameplay::CharacterSheet& character = **loaded.value;
    const anim::FrameRect frame = anim::characterFrame(character.def, direction, 0);
    const auto w = static_cast<float>(character.texture().width);
    const auto h = static_cast<float>(character.texture().height);
    const float scale =
        std::max(1.0f, std::floor(side / static_cast<float>(std::max(frame.width, frame.height)) + 0.5f));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(character.texture()))),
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
    bool iconsLoading = false; // лист читается в фоне: пока кнопки с номерами
    data::LoadResult<render::Texture> texture =
        image.empty() ? data::LoadResult<render::Texture>::failure(tr("asset.noIconSheet"))
                      : textureFor(image, &iconsLoading);
    bool changed = false;
    ImGui::PushID(label);
    const float side = ImGui::GetFontSize() * 2.0f;
    const auto drawIcon = [&](int index, const char* id, float extent) {
        if (!texture || index < 0 || size <= 0) {
            return ImGui::Button(index < 0 ? tr("asset.noIcon") : std::to_string(index).c_str(),
                                 ImVec2(extent, extent));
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
    if (!texture && !iconsLoading) {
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
            // Крупный лист (2048×2048 — до 65536 иконок) — в области с прокруткой, рисуются только видимые.
            const int columns = std::max(1, texture.value->width / size);
            const int rows = std::max(1, texture.value->height / size);
            const int picked = pickImageCell(
                "grid", *texture.value, columns, rows, std::max(24.0f, ImGui::GetFontSize() * 2.2f), icon,
                [&](int index) {
                    return anim::FrameRect{(index % columns) * size, (index / columns) * size, size, size};
                },
                [](int index) { return std::to_string(index); });
            if (picked >= 0) {
                changed = icon != picked;
                icon = picked;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

} // namespace rccfrg::editor
