// Шейдеры плагинов в редакторе (шаг M13e, подсистема 3 плана M13): исходники GLSL компилируются в SPIR-V при открытии
// проекта и при сохранении исходника во внешнем редакторе кода (опрос раз в секунду, как у манифестов и ресурсов
// M12c). Файл .spv — рядом с исходником: его подхватывает плейтест (горячая перезагрузка ресурса «shader»). Ошибки —
// с номером строки в лог (окно «Консоль») и в «Проверку».

#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace rccfrg::editor {

namespace {

long long fileStamp(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    return ec ? -1 : static_cast<long long>(time.time_since_epoch().count());
}

void logStatus(const shaders::PluginShaderStatus& status) {
    if (!status.fileError.empty()) {
        RCCFRG_LOG_ERROR("shaders", "%s", status.fileError.c_str());
    }
    for (const shaders::ShaderError& error : status.errors) {
        RCCFRG_LOG_ERROR("shaders", "%s", shaders::formatShaderError(status.source, error).c_str());
    }
    if (status.compiled && status.ok()) {
        RCCFRG_LOG_INFO("shaders", "Шейдер «%s» скомпилирован: %s", status.shader.c_str(), status.spv.c_str());
    }
}

} // namespace

void EditorApp::pollPluginShaders(bool force) {
    if (!m_project) {
        return;
    }
    const double now = static_cast<double>(SDL_GetTicks()) / 1000.0;
    if (!force && m_shaderWatch.lastPoll >= 0.0 && now - m_shaderWatch.lastPoll < 1.0) {
        return;
    }
    m_shaderWatch.lastPoll = now;
    const std::string root = m_project->paths().root();
    const std::filesystem::path rootPath = root.empty() ? std::filesystem::path(".") : core::fsPath(root);
    std::set<std::string, std::less<>> seen;
    for (const std::string& id : pluginFolders(rootPath)) {
        const data::PluginDef* plugin = pluginManifest(id);
        if (plugin == nullptr || plugin->shaders.empty()) {
            continue;
        }
        // Изменился исходник, его вид или путь (манифест) — компиляция плагина (у неизменных — по хэшу, без неё).
        bool changed = force;
        for (const data::PluginShaderDef& def : plugin->shaders) {
            seen.insert(def.id);
            const long long stamp = fileStamp(rootPath / "plugins" / id / core::fsPath(def.file));
            const auto it = m_shaderWatch.sources.find(def.id);
            if (it == m_shaderWatch.sources.end() || it->second.stamp != stamp || it->second.kind != def.kind ||
                it->second.file != def.file) {
                changed = true;
                m_shaderWatch.sources[def.id] = {stamp, def.kind, def.file};
            }
        }
        if (!changed) {
            continue;
        }
        for (shaders::PluginShaderStatus& status :
             shaders::compilePluginShaders(root, *plugin, shaders::CompileMode::IfChanged)) {
            // При открытии проекта — и ошибки из готовых .spv; потом — только то, что компилировалось заново.
            if (force || status.compiled || !status.fileError.empty()) {
                logStatus(status);
            }
            const auto existing =
                std::find_if(m_shaderWatch.statuses.begin(), m_shaderWatch.statuses.end(),
                             [&](const shaders::PluginShaderStatus& other) { return other.shader == status.shader; });
            if (existing != m_shaderWatch.statuses.end()) {
                *existing = std::move(status);
            } else {
                m_shaderWatch.statuses.push_back(std::move(status));
            }
        }
    }
    // Шейдеры, которых больше нет в манифестах (плагин удалён, шейдер убран из манифеста), — забыть.
    std::erase_if(m_shaderWatch.statuses,
                  [&](const shaders::PluginShaderStatus& status) { return !seen.contains(status.shader); });
    std::erase_if(m_shaderWatch.sources, [&](const auto& entry) { return !seen.contains(entry.first); });
}

std::vector<gameplay::ProjectIssue> EditorApp::shaderIssues() const {
    std::vector<gameplay::ProjectIssue> issues;
    for (const shaders::PluginShaderStatus& status : m_shaderWatch.statuses) {
        if (!status.fileError.empty()) {
            issues.push_back({status.source, {}, status.fileError});
        }
        for (const shaders::ShaderError& error : status.errors) {
            issues.push_back({status.source,
                              error.line > 0 ? core::msg("shader.line", "строка {0}", error.line) : std::string(),
                              shaders::formatShaderError(status.source, error)});
        }
    }
    return issues;
}

const shaders::PluginShaderStatus* EditorApp::shaderStatus(std::string_view shaderId) const {
    for (const shaders::PluginShaderStatus& status : m_shaderWatch.statuses) {
        if (status.shader == shaderId) {
            return &status;
        }
    }
    return nullptr;
}

std::vector<std::pair<const data::PluginDef*, const data::PluginShaderDef*>>
EditorApp::projectShaders(std::optional<data::PluginShaderKind> kind) const {
    std::vector<std::pair<const data::PluginDef*, const data::PluginShaderDef*>> list;
    if (!m_project) {
        return list;
    }
    const gameplay::GameData& game = m_project->game();
    for (const data::ProjectPlugin& entry : game.project.plugins) {
        const data::PluginDef* plugin = game.plugin(entry.id);
        if (!entry.enabled || plugin == nullptr) {
            continue;
        }
        for (const data::PluginShaderDef& def : plugin->shaders) {
            if (!kind || def.kind == *kind) {
                list.emplace_back(plugin, &def);
            }
        }
    }
    return list;
}

} // namespace rccfrg::editor
