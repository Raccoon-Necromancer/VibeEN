// «Вид → Фильтры плагинов» (шаг M13e): фильтры шейдеров включённых плагинов на карте без плейтеста. Библиотека шейдеров
// — та же, что у плеера (gameplay::PluginShaders): .spv из папок плагинов через реестр ресурсов редактора, — и
// сохранённый в редакторе кода исходник, который редактор перекомпилировал, подхватывается горячей перезагрузкой.
// Параметры — по умолчанию манифеста; час суток — ползунка «Вид → Освещение и тени» (окружение и солнце — его же,
// когда освещение показано). Пока выбран хотя бы один фильтр, мир окна карты рисуется в цель до прохода интерфейса
// (renderFilterPreview), фильтры — по порядку плагинов через две цели по очереди; колбэк окна карты показывает
// последнюю картинкой. «Вид → Тон экрана», если открыт, важнее.

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/day_time.hpp>
#include <rccfrg/gameplay/plugin_shaders.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

void destroyTarget(render::Renderer& renderer, render::RenderTarget& target) {
    if (target.valid()) {
        renderer.destroyRenderTarget(target);
        target = {};
    }
}

} // namespace

bool EditorApp::filterPreviewShown() const noexcept {
    return m_filterPreview.ready && m_filterPreview.result != nullptr && m_filterPreview.result->valid() &&
           m_map.def.has_value();
}

void EditorApp::destroyFilterPreview() {
    for (render::RenderTarget* target : {&m_filterPreview.world, &m_filterPreview.ping, &m_filterPreview.pong}) {
        destroyTarget(m_renderer, *target);
    }
    m_filterPreview.result = nullptr;
    m_filterPreview.ready = false;
}

void EditorApp::resetFilterPreview() {
    destroyFilterPreview();
    m_filterPreview.shaders.reset(); // хэндлы ресурсов — до кэша ресурсов проекта
    m_filterPreview.signature.clear();
}

void EditorApp::drawFilterMenu() {
    FilterPreview& p = m_filterPreview;
    if (!ImGui::BeginMenu(tr("menu.view.filters"), m_project != nullptr && featureOn("pluginShaders"))) {
        return;
    }
    const auto list = projectShaders(data::PluginShaderKind::Filter);
    for (const auto& [plugin, def] : list) {
        bool on = p.enabled.contains(def->id);
        const std::string kind =
            tr(def->target == data::PluginShaderTarget::Screen ? "plugins.shaderScreen" : "plugins.shaderWorld");
        if (ImGui::MenuItem(def->title().c_str(), kind.c_str(), &on)) {
            if (on) {
                p.enabled.insert(def->id);
            } else {
                p.enabled.erase(def->id);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s · %s", def->id.c_str(), plugin->name.c_str());
        }
    }
    if (list.empty()) {
        ImGui::TextDisabled("%s", tr("menu.view.filtersNone"));
    } else {
        ImGui::TextDisabled("%s", tr("menu.view.filtersHint"));
    }
    ImGui::EndMenu();
}

void EditorApp::renderFilterPreview() {
    FilterPreview& p = m_filterPreview;
    p.ready = false;
    // Шейдеры плагинов выключены (M14b) — фильтров нет и в окне карты.
    if (p.enabled.empty() || !m_project || !featureOn("pluginShaders") || !m_resources || !m_map.def ||
        m_map.tiles.empty() || m_canvasSize.x < 8.0f || m_canvasSize.y < 8.0f) {
        if (p.enabled.empty() && p.world.valid()) {
            destroyFilterPreview(); // ни одного фильтра — цели не нужны
        }
        return;
    }
    // Библиотека — заново, когда сменились фильтры проекта (плагин включили, манифест изменили).
    std::string signature;
    for (const auto& [plugin, def] : projectShaders(std::nullopt)) {
        signature += def->id + "|" + def->spvFile() + ";";
    }
    if (!p.shaders || signature != p.signature) {
        if (!p.shaders) {
            p.shaders = std::make_unique<gameplay::PluginShaders>();
        }
        p.shaders->load(*m_resources, m_project->game());
        p.signature = std::move(signature);
    }
    gameplay::PluginShaders& shaders = *p.shaders;
    // Включённые в меню — в предпросмотре сразу, без появления.
    for (const auto& [plugin, def] : projectShaders(data::PluginShaderKind::Filter)) {
        const bool wanted = p.enabled.contains(def->id);
        if (wanted && !shaders.enabled(def->id)) {
            (void)shaders.enable(def->id, data::JsonDocument::object(), 0);
        } else if (!wanted && shaders.enabled(def->id)) {
            (void)shaders.disable(def->id, 0);
        }
    }
    p.filters.clear();
    shaders.appendFilters(data::PluginShaderTarget::World, p.filters);
    shaders.appendFilters(data::PluginShaderTarget::Screen, p.filters);
    if (p.filters.empty()) {
        return; // шейдеры ещё грузятся или с ошибкой (она — в «Консоли»)
    }
    // Окно карты в физических пикселях: цели — того же размера, картинка ляжет пиксель в пиксель.
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const int width = std::max(1, static_cast<int>(std::lround(m_canvasSize.x * scale.x)));
    const int height = std::max(1, static_cast<int>(std::lround(m_canvasSize.y * scale.y)));
    if (p.world.valid() && (p.world.width() != width || p.world.height() != height)) {
        destroyFilterPreview();
    }
    if (!p.world.valid()) {
        p.world = m_renderer.createRenderTarget(width, height);
        p.ping = m_renderer.createRenderTarget(width, height);
        p.pong = m_renderer.createRenderTarget(width, height);
        if (!p.world.valid() || !p.ping.valid() || !p.pong.valid()) {
            destroyFilterPreview();
            return;
        }
    }
    // Блок кадра: час — ползунка освещения, окружение и солнце — освещения карты, если оно показано.
    const double hour = static_cast<double>(m_lightingPreview.minute) / 60.0;
    m_renderer.setShaderFrame(gameplay::shaderFrame(
        static_cast<double>(m_time), hour, lightingPreviewShown() ? &m_lightingPreview.lighting.setup() : nullptr));
    const render::RectF visible{m_scroll.x, m_scroll.y, m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom};
    if (!m_renderer.beginPass(p.world, render::Color::rgba8(36, 37, 42))) {
        return;
    }
    m_renderer.setView(visible);
    drawMapWorld(m_renderer, visible);
    m_renderer.endPass();
    const render::RectF whole{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    const render::RenderTarget* source = &p.world;
    for (std::size_t i = 0; i < p.filters.size(); ++i) {
        render::RenderTarget& target = i % 2 == 0 ? p.ping : p.pong;
        if (!m_renderer.beginPass(target, std::nullopt)) {
            return;
        }
        m_renderer.drawFilter(source->texture, whole, p.filters[i]);
        m_renderer.endPass();
        source = &target;
    }
    p.result = source;
    p.ready = true;
}

} // namespace rccfrg::editor
