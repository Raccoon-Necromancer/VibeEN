// Перевод звука в Ogg Vorbis в редакторе (шаг M15e, решения 12 и 13 плана M15): импорт AAC (.m4a, .aac) — файл
// декодирует система, в проект ложится .ogg с петлёй; «Перевести в Ogg» в «Ресурсах» — большой WAV или FLAC заменяется
// файлом .ogg одним шагом истории. Перевод идёт фоновой задачей (секунды на трек), окно «Перевод в Ogg» показывает ход;
// готовое забирается в начале кадра.

#include "editor_app.hpp"

#include <rccfrg/core/async.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>

namespace rccfrg::editor {

namespace {

std::string fileNameOf(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

void EditorApp::startSoundImport(const std::string& source, const std::string& folder, unsigned int widget) {
    if (!m_project) {
        return;
    }
    SoundConversion job;
    job.import = true;
    job.source = source;
    job.folder = folder;
    job.widget = widget;
    job.root = m_project->paths().root();
    job.progress = std::make_shared<std::atomic<float>>(0.0f);
    transcode::ConvertOptions options;
    options.quality = m_project->game().database.system.audio.oggQuality;
    options.progress = job.progress.get();
    // Прогресс живёт, пока жива задача: указатель на него держит и сама задача.
    job.result = core::runInBackground(
        [source, options, progress = job.progress] { return transcode::convertToOgg(source, options); },
        core::JobPriority::Background);
    RCCFRG_LOG_INFO("editor", "Перевод в Ogg Vorbis: %s (качество %d)", source.c_str(), options.quality);
    m_conversions.push_back(std::move(job));
}

void EditorApp::startSoundConversion(const std::string& path) {
    if (!m_project || soundConversion(path) != nullptr) {
        return;
    }
    SoundConversion job;
    job.import = false;
    job.source = path;
    job.root = m_project->paths().root();
    job.progress = std::make_shared<std::atomic<float>>(0.0f);
    transcode::ConvertOptions options;
    options.quality = m_project->game().database.system.audio.oggQuality;
    options.progress = job.progress.get();
    // Петля из метаданных проекта (с несохранёнными правками) — и в теги Ogg.
    if (const std::optional<data::SoundLoop> loop = soundMetaOf(path).loop;
        loop && loop->start >= 0 && loop->length > 0) {
        options.loop =
            audio::LoopPoints{static_cast<std::uint64_t>(loop->start), static_cast<std::uint64_t>(loop->length)};
    }
    const std::string full = m_project->paths().resolve(path);
    job.result = core::runInBackground(
        [full, options, progress = job.progress] { return transcode::convertToOgg(full, options); },
        core::JobPriority::Background);
    RCCFRG_LOG_INFO("editor", "Перевод в Ogg Vorbis: %s (качество %d)", path.c_str(), options.quality);
    m_conversions.push_back(std::move(job));
}

const EditorApp::SoundConversion* EditorApp::soundConversion(const std::string& path) const {
    const auto it = std::find_if(m_conversions.begin(), m_conversions.end(),
                                 [&](const SoundConversion& job) { return !job.import && job.source == path; });
    return it == m_conversions.end() ? nullptr : &*it;
}

void EditorApp::updateSoundConversions() {
    for (auto it = m_conversions.begin(); it != m_conversions.end();) {
        if (!it->result.ready()) {
            ++it;
            continue;
        }
        SoundConversion job = std::move(*it);
        it = m_conversions.erase(it);
        if (!m_project || m_project->paths().root() != job.root) {
            RCCFRG_LOG_INFO("editor", "Перевод в Ogg Vorbis закончен для другого проекта — не нужен: %s",
                            job.source.c_str());
            continue;
        }
        transcode::ConvertResult result;
        if (job.result.ok()) {
            result = job.result.take();
        } else {
            result.error = job.result.error();
        }
        const std::string name = fileNameOf(job.source);
        if (!result.error.empty() || result.ogg.empty()) {
            RCCFRG_LOG_WARN("editor", "Перевод в Ogg Vorbis не удался: %s — %s", job.source.c_str(),
                            result.error.c_str());
            showError(trf("error.convertSound", name, result.error));
            continue;
        }
        if (job.import) {
            std::string error;
            const std::string path = importConvertedSound(*m_project, name, result.ogg, job.folder, error);
            if (path.empty()) {
                showError(trf("error.addAsset", job.source, error));
                continue;
            }
            // Петля — в тегах Ogg: метаданные звука — как у любого импорта звука с тегами (M15b).
            if (!importLoopTags(*m_project, path, error) && !error.empty()) {
                showError(error);
            }
            assetsChanged();
            if (job.widget != 0) {
                m_assetResult = {job.widget, path};
            } else {
                m_assets.selected = path;
            }
            m_assets.message = trf("assets.convertedImport", name, path);
            continue;
        }
        const std::string target = oggPathFor(job.source);
        const RenameResult replaced = convertAssetToOgg(*m_project, m_history, job.source, result.ogg,
                                                        trf("history.convertSound", fileNameOf(target)));
        if (!replaced.ok) {
            showError(trf("error.convertSound", name, replaced.error));
            continue;
        }
        // Петля из тегов исходного файла (smpl, LOOPSTART) — теперь в тегах Ogg: без метаданных звука её не увидит
        // игра — метаданные, как при импорте.
        std::string error;
        if (!importLoopTags(*m_project, target, error) && !error.empty()) {
            showError(error);
        }
        assetsChanged();
        if (m_assets.selected == job.source) {
            m_assets.selected = target;
        }
        m_assets.message = trf("assets.converted", name, std::to_string(replaced.rewritten));
        if (!replaced.missed.empty()) {
            m_assets.message += " " + trf("assets.renameMissed", std::to_string(replaced.missed.size()));
        }
    }
}

void EditorApp::drawSoundConversions() {
    if (m_conversions.empty()) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 16.0f, viewport->WorkPos.y + viewport->WorkSize.y - 16.0f),
        ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.92f);
    if (ImGui::Begin(windowTitle("panel.convertSound", "convert-sound").c_str(), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing)) {
        for (const SoundConversion& job : m_conversions) {
            const float done = job.progress ? job.progress->load(std::memory_order_relaxed) : 0.0f;
            ImGui::TextUnformatted(fileNameOf(job.source).c_str());
            // До кодера — декодирование (у AAC — системным декодером): доля ещё 0.
            ImGui::ProgressBar(done, ImVec2(ImGui::GetFontSize() * 18.0f, 0.0f),
                               done > 0.0f ? nullptr : tr("convert.decoding"));
        }
        ImGui::TextDisabled("%s", tr("convert.hint"));
    }
    ImGui::End();
}

} // namespace rccfrg::editor
