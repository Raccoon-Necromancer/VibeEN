// Шейдеры плагинов в редакторе (шаг M13e, подсистема 3 плана M13): исходники GLSL компилируются в SPIR-V при открытии
// проекта и при сохранении исходника во внешнем редакторе кода (опрос раз в секунду, как у манифестов и ресурсов
// M12c). Файл .spv — рядом с исходником: его подхватывает плейтест (горячая перезагрузка ресурса «shader»). Ошибки —
// с номером строки в лог (окно «Консоль») и в «Проверку».

#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/editor/terms.hpp>

#include <SDL3/SDL_timer.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

const data::PluginShaderDef* EditorApp::projectShader(std::string_view shaderId) const {
    for (const auto& [plugin, def] : projectShaders(std::nullopt)) {
        if (def->id == shaderId) {
            return def;
        }
    }
    return nullptr;
}

bool EditorApp::shaderCombo(const char* label, data::PluginShaderKind kind, std::string& shaderId, bool allowNone) {
    const auto title = [this](const data::PluginShaderDef& def) {
        return def.label.empty() ? def.id : def.label + " (" + def.id + ")";
    };
    const data::PluginShaderDef* current = projectShader(shaderId);
    const std::string preview = shaderId.empty()     ? std::string(tr("db.none"))
                                : current != nullptr ? title(*current)
                                                     : shaderId + " — " + tr("form.shaderMissing");
    bool changed = false;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        if (allowNone && ImGui::Selectable(tr("db.none"), shaderId.empty()) && !shaderId.empty()) {
            shaderId.clear();
            changed = true;
        }
        const auto list = projectShaders(kind);
        for (const auto& [plugin, def] : list) {
            if (ImGui::Selectable(title(*def).c_str(), def->id == shaderId) && def->id != shaderId) {
                shaderId = def->id;
                changed = true;
            }
        }
        if (list.empty()) {
            ImGui::TextDisabled("%s", tr("form.noShaders"));
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered() && current != nullptr && !current->description.empty()) {
        ImGui::SetTooltip("%s", current->description.c_str());
    }
    return changed;
}

bool EditorApp::drawShaderParams(const data::PluginShaderDef& def, JsonDocument& params) {
    if (!params.is_object()) {
        params = JsonDocument::object();
    }
    bool changed = false;
    for (const data::PluginField& field : def.params) {
        ImGui::PushID(field.id.c_str());
        const std::string& label = field.title();
        const auto found = params.find(field.id);
        const JsonDocument& value = found != params.end() ? *found : field.defaultValue;
        if (field.type == data::PluginValueType::Color) {
            const std::optional<data::Rgba8> parsed =
                data::parseHexColor(value.is_string() ? value.get<std::string>() : std::string("#ffffff"));
            const data::Rgba8 rgba = parsed.value_or(data::Rgba8{255, 255, 255, 255});
            float color[4] = {static_cast<float>(rgba.r) / 255.0f, static_cast<float>(rgba.g) / 255.0f,
                              static_cast<float>(rgba.b) / 255.0f, static_cast<float>(rgba.a) / 255.0f};
            if (ImGui::ColorEdit4(label.c_str(), color, ImGuiColorEditFlags_AlphaBar)) {
                const auto byte = [](float channel) {
                    return static_cast<unsigned>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
                };
                char hex[10];
                if (byte(color[3]) == 255) {
                    std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", byte(color[0]), byte(color[1]), byte(color[2]));
                } else {
                    std::snprintf(hex, sizeof(hex), "#%02x%02x%02x%02x", byte(color[0]), byte(color[1]), byte(color[2]),
                                  byte(color[3]));
                }
                params[field.id] = std::string(hex);
                changed = true;
            }
        } else {
            float number = value.is_number() ? value.get<float>() : 0.0f;
            const bool ranged = field.min && field.max;
            const bool edited = ranged ? ImGui::SliderFloat(label.c_str(), &number, static_cast<float>(*field.min),
                                                            static_cast<float>(*field.max), "%.2f")
                                       : ImGui::DragFloat(label.c_str(), &number, 0.01f,
                                                          field.min ? static_cast<float>(*field.min) : 0.0f,
                                                          field.max ? static_cast<float>(*field.max) : 0.0f, "%.2f");
            if (edited) {
                if (field.min) {
                    number = std::max(number, static_cast<float>(*field.min));
                }
                if (field.max) {
                    number = std::min(number, static_cast<float>(*field.max));
                }
                // Без хвоста float: 0.6, а не 0.6000000238.
                params[field.id] = std::round(static_cast<double>(number) * 1000.0) / 1000.0;
                changed = true;
            }
        }
        if (ImGui::IsItemHovered() && !field.description.empty()) {
            ImGui::SetTooltip("%s", field.description.c_str());
        }
        ImGui::PopID();
    }
    if (def.params.empty()) {
        ImGui::TextDisabled("%s", tr("form.noShaderParams"));
    } else if (!params.empty() && ImGui::SmallButton(tr("form.shaderDefaults"))) {
        params = JsonDocument::object();
        changed = true;
    }
    return changed;
}

} // namespace rccfrg::editor
