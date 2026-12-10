#include <rccfrg/gameplay/plugin_shaders.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_lighting.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <utility>

namespace rccfrg::gameplay {

namespace {

constexpr double kTicksPerSecond = 60.0;
// Время в блоке кадра — по кругу раз в сутки игры по 60 шагов: float не теряет точность за долгую игру.
constexpr double kTimeWrap = 86400.0;

render::ShaderValue lerp(const render::ShaderValue& a, const render::ShaderValue& b, float t) noexcept {
    render::ShaderValue out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = a[i] + (b[i] - a[i]) * t;
    }
    return out;
}

std::optional<data::JsonDocument> parseParams(const std::string& json, std::string_view shader) {
    std::string error;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(json.data());
    std::optional<data::JsonDocument> document = data::parseJsonDocument({bytes, json.size()}, error);
    if (!document || !document->is_object()) {
        RCCFRG_LOG_WARN("shaders", "Шейдер «%.*s»: параметры — не объект JSON (%s)", static_cast<int>(shader.size()),
                        shader.data(), error.c_str());
        return std::nullopt;
    }
    return document;
}

} // namespace

render::ShaderFrame shaderFrame(double ticks, double hour, const LightingSetup* lighting) noexcept {
    render::ShaderFrame frame;
    frame.time = static_cast<float>(std::fmod(ticks / kTicksPerSecond, kTimeWrap));
    frame.hour = static_cast<float>(std::clamp(hour, 0.0, 24.0));
    if (lighting != nullptr && lighting->enabled()) {
        frame.ambient = lighting->ambient;
        frame.ambient.a = 1.0f;
        if (lighting->sun.none()) {
            frame.sunX = 0.0f;
            frame.sunY = 0.0f;
            frame.sunHeight = 0.0f;
        } else {
            // Тень ложится по (dirX, dirY) — солнце с обратной стороны; длина тени 1/tg(высоты).
            frame.sunX = -lighting->sun.dirX;
            frame.sunY = -lighting->sun.dirY;
            const double elevation = std::atan(1.0 / std::max(static_cast<double>(lighting->sun.length), 1e-3));
            frame.sunHeight = static_cast<float>(elevation / (std::numbers::pi / 2.0));
        }
    }
    return frame;
}

void PluginShaders::load(ResourceCache& resources, const GameData& game) {
    // Шейдеры плагинов (или сами плагины) выключены (M14b): библиотеки нет, файлы .spv не читаются.
    if (!data::featureEnabled(game.project.features, "pluginShaders")) {
        clear();
        return;
    }
    // Включённые фильтры — по ID: после перезагрузки номера в библиотеке другие.
    const Saved previous = saved();
    m_entries.clear();
    m_active.clear();
    for (const data::ProjectPlugin& item : game.project.plugins) {
        const data::PluginDef* plugin = item.enabled ? game.plugin(item.id) : nullptr;
        if (plugin == nullptr || plugin->tooNew() || plugin->shaders.empty()) {
            continue;
        }
        if (!plugin->allows("shaders")) {
            RCCFRG_LOG_WARN("shaders", "Плагин «%s»: шейдеры без разрешения \"shaders\" не загружаются",
                            plugin->id.c_str());
            continue;
        }
        const std::string folder = "plugins/" + plugin->id + "/";
        for (const data::PluginShaderDef& def : plugin->shaders) {
            Entry entry;
            entry.def = def;
            entry.path = folder + def.spvFile();
            entry.program = resources.registry().load<render::ShaderProgram>(resources.paths().resolve(entry.path), 0,
                                                                             core::ReadPriority::Prefetch);
            for (std::size_t i = 0; i < def.textures.size() && i < entry.textures.size(); ++i) {
                entry.textures[i] = resources.texture(folder + def.textures[i], core::ReadPriority::Prefetch);
            }
            m_entries.push_back(std::move(entry));
        }
    }
    if (!m_entries.empty()) {
        RCCFRG_LOG_INFO("shaders", "Шейдеров плагинов: %zu", m_entries.size());
    }
    restore(previous);
}

void PluginShaders::clear() {
    m_active.clear();
    m_entries.clear();
}

std::optional<std::size_t> PluginShaders::find(std::string_view id) const {
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].def.id == id) {
            return i;
        }
    }
    return std::nullopt;
}

const data::PluginShaderDef* PluginShaders::def(std::string_view id) const {
    const std::optional<std::size_t> index = find(id);
    return index ? &m_entries[*index].def : nullptr;
}

bool PluginShaders::loading() const {
    return std::any_of(m_entries.begin(), m_entries.end(), [](const Entry& entry) {
        return entry.program.loading() ||
               std::any_of(entry.textures.begin(), entry.textures.end(),
                           [](const core::Handle<render::Texture>& texture) { return texture.loading(); });
    });
}

PluginShaders::Active* PluginShaders::active(std::size_t entry) {
    const auto it =
        std::find_if(m_active.begin(), m_active.end(), [entry](const Active& item) { return item.entry == entry; });
    return it == m_active.end() ? nullptr : &*it;
}

PluginShaders::Values PluginShaders::defaults(const Entry& entry) const {
    Values values{};
    for (std::size_t i = 0; i < entry.def.params.size() && i < values.size(); ++i) {
        const data::PluginField& field = entry.def.params[i];
        values[i] = data::shaderParamValue(field, field.defaultValue);
    }
    return values;
}

PluginShaders::Values PluginShaders::readValues(const Entry& entry, const data::JsonDocument& params,
                                                const Values& base) const {
    Values values = base;
    if (!params.is_object()) {
        return values;
    }
    for (const auto& [key, value] : params.items()) {
        const std::optional<std::size_t> index = entry.def.paramIndex(key);
        if (!index || *index >= values.size()) {
            RCCFRG_LOG_WARN("shaders", "Шейдер «%s»: параметра «%s» нет в манифесте", entry.def.id.c_str(),
                            key.c_str());
            continue;
        }
        const data::PluginField& field = entry.def.params[*index];
        if (const std::string problem = data::checkPluginValue(field, value); !problem.empty()) {
            RCCFRG_LOG_WARN("shaders", "Шейдер «%s», параметр «%s»: %s", entry.def.id.c_str(), key.c_str(),
                            problem.c_str());
            continue;
        }
        values[*index] = data::shaderParamValue(field, value);
    }
    return values;
}

bool PluginShaders::command(const data::ScreenFilterCommand& command) {
    if (command.mode == data::ScreenFilterMode::Off) {
        return disable(command.shader, command.frames);
    }
    const std::optional<data::JsonDocument> params = parseParams(command.paramsJson, command.shader);
    const data::JsonDocument empty = data::JsonDocument::object();
    if (command.mode == data::ScreenFilterMode::Set) {
        return set(command.shader, params ? *params : empty, command.frames);
    }
    return enable(command.shader, params ? *params : empty, command.frames);
}

bool PluginShaders::enable(std::string_view id, const data::JsonDocument& params, int frames) {
    const std::optional<std::size_t> index = find(id);
    if (!index || m_entries[*index].def.kind != data::PluginShaderKind::Filter) {
        RCCFRG_LOG_WARN("shaders", "Фильтра «%.*s» нет среди шейдеров включённых плагинов", static_cast<int>(id.size()),
                        id.data());
        return false;
    }
    const Entry& entry = m_entries[*index];
    frames = std::max(0, frames);
    if (Active* current = active(*index)) {
        // Уже включён (или гаснет): параметры — плавно, доля эффекта — снова к 1.
        current->from = current->values;
        current->target = readValues(entry, params, defaults(entry));
        current->frames = frames;
        current->step = 0;
        current->fadeFrom = current->fade;
        current->fadeTarget = 1.0f;
        current->fadeFrames = frames;
        current->fadeStep = 0;
        if (frames == 0) {
            current->values = current->target;
            current->fade = 1.0f;
        }
        return true;
    }
    Active item;
    item.entry = *index;
    item.values = item.from = item.target = readValues(entry, params, defaults(entry));
    item.fade = frames == 0 ? 1.0f : 0.0f;
    item.fadeFrom = item.fade;
    item.fadeTarget = 1.0f;
    item.fadeFrames = frames;
    const auto at =
        std::find_if(m_active.begin(), m_active.end(), [index](const Active& other) { return other.entry > *index; });
    m_active.insert(at, item);
    RCCFRG_LOG_INFO("shaders", "Фильтр «%s» включён", entry.def.id.c_str());
    return true;
}

bool PluginShaders::disable(std::string_view id, int frames) {
    const std::optional<std::size_t> index = find(id);
    Active* current = index ? active(*index) : nullptr;
    if (current == nullptr) {
        return false;
    }
    frames = std::max(0, frames);
    if (frames == 0) {
        m_active.erase(m_active.begin() + (current - m_active.data()));
    } else {
        current->fadeFrom = current->fade;
        current->fadeTarget = 0.0f;
        current->fadeFrames = frames;
        current->fadeStep = 0;
    }
    RCCFRG_LOG_INFO("shaders", "Фильтр «%.*s» выключен", static_cast<int>(id.size()), id.data());
    return true;
}

bool PluginShaders::set(std::string_view id, const data::JsonDocument& params, int frames) {
    const std::optional<std::size_t> index = find(id);
    Active* current = index ? active(*index) : nullptr;
    if (current == nullptr) {
        RCCFRG_LOG_WARN("shaders", "Фильтр «%.*s» не включён: параметры не меняются", static_cast<int>(id.size()),
                        id.data());
        return false;
    }
    current->from = current->values;
    current->target = readValues(m_entries[*index], params, current->target);
    current->frames = std::max(0, frames);
    current->step = 0;
    if (current->frames == 0) {
        current->values = current->target;
    }
    return true;
}

bool PluginShaders::enabled(std::string_view id) const {
    const std::optional<std::size_t> index = find(id);
    return index && std::any_of(m_active.begin(), m_active.end(),
                                [&](const Active& item) { return item.entry == *index && item.fadeTarget > 0.0f; });
}

void PluginShaders::update() noexcept {
    for (Active& item : m_active) {
        if (item.step < item.frames) {
            ++item.step;
            const float t = static_cast<float>(item.step) / static_cast<float>(item.frames);
            for (std::size_t i = 0; i < item.values.size(); ++i) {
                item.values[i] = lerp(item.from[i], item.target[i], t);
            }
        }
        if (item.fadeStep < item.fadeFrames) {
            ++item.fadeStep;
            const float t = static_cast<float>(item.fadeStep) / static_cast<float>(item.fadeFrames);
            item.fade = item.fadeFrom + (item.fadeTarget - item.fadeFrom) * t;
        } else {
            item.fade = item.fadeTarget;
        }
    }
    // Погасшие — сняты.
    std::erase_if(m_active, [](const Active& item) { return item.fadeTarget <= 0.0f && item.fade <= 0.0f; });
}

void PluginShaders::reset() noexcept {
    m_active.clear();
}

const render::ShaderProgram* PluginShaders::ready(Entry& entry) {
    if (entry.program.failed()) {
        if (!entry.reportedFailure) {
            entry.reportedFailure = true;
            RCCFRG_LOG_ERROR("shaders", "Шейдер «%s» отключён: %s", entry.def.id.c_str(),
                             entry.program.error().c_str());
        }
        return nullptr;
    }
    entry.reportedFailure = false;
    if (!entry.program.ready()) {
        return nullptr;
    }
    const render::ShaderProgram& program = *entry.program;
    const bool material = entry.def.kind == data::PluginShaderKind::Material;
    const render::ShaderKind kind = material ? render::ShaderKind::Material : render::ShaderKind::Filter;
    const bool fits = program.shader.valid() && program.kind == kind;
    if (!fits && entry.reportedVersion != program.version + 1) {
        entry.reportedVersion = program.version + 1;
        RCCFRG_LOG_ERROR("shaders", "Шейдер «%s» отключён: %s", entry.def.id.c_str(),
                         !program.error.empty()   ? program.error.c_str()
                         : program.shader.valid() ? "вид шейдера в .spv не как в манифесте"
                                                  : "шейдер не создан");
    } else if (fits && entry.reportedVersion != 0 && entry.reportedVersion != program.version + 1) {
        // Был с ошибкой, файл исправлен (горячая перезагрузка).
        entry.reportedVersion = 0;
        RCCFRG_LOG_INFO("shaders", "Шейдер «%s» снова работает", entry.def.id.c_str());
    }
    return fits ? &program : nullptr;
}

render::ShaderParams PluginShaders::params(const Entry& entry, const Values& values, float fade) const {
    render::ShaderParams out;
    out.values = values;
    out.fade = fade;
    for (std::size_t i = 0; i < entry.textures.size(); ++i) {
        if (entry.textures[i].ready()) {
            out.textures[i] = *entry.textures[i];
        }
    }
    return out;
}

void PluginShaders::appendFilters(data::PluginShaderTarget target, std::vector<render::ScreenFilter>& out) {
    for (const Active& item : m_active) {
        Entry& entry = m_entries[item.entry];
        if (entry.def.target != target || item.fade <= 0.0f) {
            continue;
        }
        if (const render::ShaderProgram* program = ready(entry)) {
            out.push_back(render::ScreenFilter::custom(program->shader, params(entry, item.values, item.fade)));
        }
    }
}

std::optional<PluginShaders::MaterialRef> PluginShaders::material(const data::MaterialSetting& setting) {
    const std::optional<std::size_t> index = find(setting.shader);
    if (!index || m_entries[*index].def.kind != data::PluginShaderKind::Material) {
        RCCFRG_LOG_WARN("shaders", "Материала «%s» нет среди шейдеров включённых плагинов", setting.shader.c_str());
        return std::nullopt;
    }
    const Entry& entry = m_entries[*index];
    MaterialRef ref;
    ref.entry = *index;
    ref.values = defaults(entry);
    if (const std::optional<data::JsonDocument> params = parseParams(setting.paramsJson, setting.shader)) {
        ref.values = readValues(entry, *params, ref.values);
    }
    return ref;
}

bool PluginShaders::materialParams(const MaterialRef& material, render::Shader& shader, render::ShaderParams& params) {
    if (material.entry >= m_entries.size()) {
        return false;
    }
    Entry& entry = m_entries[material.entry];
    const render::ShaderProgram* program = ready(entry);
    if (program == nullptr) {
        return false;
    }
    shader = program->shader;
    params = this->params(entry, material.values, 1.0f);
    return true;
}

PluginShaders::Saved PluginShaders::saved() const {
    Saved out;
    for (const Active& item : m_active) {
        if (item.fadeTarget <= 0.0f) {
            continue; // гаснет — в снимке уже выключен
        }
        const Entry& entry = m_entries[item.entry];
        data::JsonDocument params = data::JsonDocument::object();
        for (std::size_t i = 0; i < entry.def.params.size() && i < item.target.size(); ++i) {
            const data::PluginField& field = entry.def.params[i];
            const render::ShaderValue& value = item.target[i];
            if (field.type == data::PluginValueType::Color) {
                const auto byte = [](float channel) {
                    return static_cast<int>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
                };
                char text[10];
                std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", byte(value[0]), byte(value[1]), byte(value[2]),
                              byte(value[3]));
                params[field.id] = text;
            } else {
                // float → double без хвоста: 0.6, а не 0.6000000238.
                params[field.id] = std::round(static_cast<double>(value[0]) * 1e6) / 1e6;
            }
        }
        out.push_back({entry.def.id, params.dump()});
    }
    return out;
}

void PluginShaders::restore(const Saved& saved) {
    m_active.clear();
    for (const SavedFilter& filter : saved) {
        const std::optional<data::JsonDocument> params = parseParams(filter.paramsJson, filter.shader);
        (void)enable(filter.shader, params ? *params : data::JsonDocument::object(), 0);
    }
}

} // namespace rccfrg::gameplay
