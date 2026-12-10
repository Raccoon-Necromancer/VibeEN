// «Вид → Погода» (шаг M13b): погода движка (gameplay::Weather) поверх карты в окне карты, без плейтеста, и поля
// погоды (вид, сила, эффект) — для погоды карты по умолчанию в окне «Свойства карты».
//
// Предпросмотр идёт своими шагами по времени (60 в секунду), частицы рисуются в конце drawMapWorld — в окне карты и
// в цели «Вида → Тон экрана». Затемнение грозы и вспышка молнии — полупрозрачные прямоугольники поверх карты: в
// игре это матрица цвета мира, для предпросмотра хватает похожего.

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>

namespace rccfrg::editor {

namespace {

// Вид погоды по номеру режима предпросмотра (WeatherPreview::mode).
constexpr std::array<data::WeatherKind, 3> kPreviewKinds{data::WeatherKind::Rain, data::WeatherKind::Storm,
                                                         data::WeatherKind::Snow};

} // namespace

void EditorApp::setWeatherPreview(std::string_view option) {
    // "map", "rain", "storm", "snow" или "none"; через ":" — сила 1–9.
    WeatherPreview& p = m_weatherPreview;
    const std::size_t colon = option.find(':');
    const std::string_view kind = option.substr(0, colon);
    if (colon != std::string_view::npos) {
        int power = data::kDefaultWeatherPower;
        std::sscanf(std::string(option.substr(colon + 1)).c_str(), "%d", &power);
        p.power = data::clampWeatherPower(power);
    }
    p.mode = kind == "map"     ? WeatherPreview::kMap
             : kind == "rain"  ? WeatherPreview::kRain
             : kind == "storm" ? WeatherPreview::kStorm
             : kind == "snow"  ? WeatherPreview::kSnow
                               : WeatherPreview::kOff;
}

data::WeatherSetting EditorApp::wantedPreviewWeather() const {
    const WeatherPreview& p = m_weatherPreview;
    if (p.mode == WeatherPreview::kMap) {
        return m_map.def ? m_map.def->weather : data::WeatherSetting{};
    }
    if (p.mode >= WeatherPreview::kRain && p.mode <= WeatherPreview::kSnow) {
        return {kPreviewKinds[static_cast<std::size_t>(p.mode - WeatherPreview::kRain)], p.power, 0};
    }
    return {};
}

void EditorApp::updateWeatherPreview() {
    WeatherPreview& p = m_weatherPreview;
    // Погода выключена (M14b) — её нет и в окне карты.
    const data::WeatherSetting wanted =
        m_project && m_map.def && featureOn("weather") ? wantedPreviewWeather() : data::WeatherSetting{};
    if (wanted.none() && (!p.weather || p.weather->particleCount() == 0)) {
        p.weather.reset(); // погоды нет и частицы долетели — система частиц не нужна
        p.map.clear();
        return;
    }
    if (!p.weather) {
        p.weather = std::make_unique<gameplay::Weather>();
        p.weather->setSeed(gameplay::weatherSeed(0)); // молнии снимков проверок повторяются
        p.lastTime = m_time;
    }
    gameplay::Weather& weather = *p.weather;
    weather.bind({[this](int id) -> const data::ParticleEmitter* {
                      const data::ParticleEffectDef* effect =
                          m_project ? m_project->game().database.particleEffect(id) : nullptr;
                      return effect != nullptr ? &effect->emitter : nullptr;
                  },
                  [this](const data::ParticleEmitter& emitter) {
                      return m_resources ? m_resources->particleTexture(emitter) : render::Texture{};
                  }});
    // Другая карта — погода сразу, как при входе в игре; смена в меню или в свойствах — плавно, за секунду.
    if (p.map != m_map.id) {
        p.map = m_map.id;
        if (m_canvasSize.x > 0.0f && m_canvasSize.y > 0.0f) {
            weather.setViewSize(m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom); // частицы — сразу на всё окно
        }
        weather.reset(wanted);
    } else if (!(weather.current() == wanted)) {
        weather.set(wanted, 60);
    }
    // Шаги логики по времени кадра; после паузы (окно свёрнуто) — не больше 10 за кадр.
    const long steps = std::clamp<long>(static_cast<long>(m_time) - static_cast<long>(p.lastTime), 0L, 10L);
    p.lastTime = m_time;
    for (long i = 0; i < steps; ++i) {
        weather.update();
        static_cast<void>(weather.takeThunder()); // грома в редакторе нет
    }
}

void EditorApp::drawWeatherPreview(render::Renderer& renderer, const render::RectF& visible) {
    if (!m_weatherPreview.weather) {
        return;
    }
    gameplay::Weather& weather = *m_weatherPreview.weather;
    weather.draw(renderer, visible);
    // Гроза: темнее, с синевой; вспышка молнии — голубовато-белая.
    const float darkness = weather.darkness();
    if (darkness > 0.0f) {
        renderer.drawRect(visible, render::Color{0.0f, 0.02f, 0.08f, darkness});
    }
    const float flash = weather.lightning();
    if (flash > 0.0f) {
        renderer.drawRect(visible, render::Color{0.9f, 0.93f, 1.0f, flash * 0.6f});
    }
}

void EditorApp::drawWeatherMenu() {
    WeatherPreview& p = m_weatherPreview;
    if (!ImGui::BeginMenu(tr("menu.view.weather"), m_project != nullptr && featureOn("weather"))) {
        return;
    }
    const auto item = [&](const char* term, int mode) {
        if (ImGui::MenuItem(tr(term), nullptr, p.mode == mode)) {
            p.mode = mode;
        }
    };
    item("menu.view.weatherOff", WeatherPreview::kOff);
    item("menu.view.weatherMap", WeatherPreview::kMap);
    item("value.weatherKind.rain", WeatherPreview::kRain);
    item("value.weatherKind.storm", WeatherPreview::kStorm);
    item("value.weatherKind.snow", WeatherPreview::kSnow);
    ImGui::Separator();
    ImGui::BeginDisabled(p.mode < WeatherPreview::kRain);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    ImGui::SliderInt(tr("field.weatherPower"), &p.power, data::kMinWeatherPower, data::kMaxWeatherPower);
    p.power = data::clampWeatherPower(p.power);
    ImGui::EndDisabled();
    ImGui::EndMenu();
}

bool EditorApp::weatherEffectCombo(const char* label, int& id) {
    // Погодой идут только эффекты «на весь экран».
    bool changed = false;
    const std::string current = id == 0 ? std::string(tr("value.weatherNoEffect")) : recordName(Record::Particle, id);
    if (ImGui::BeginCombo(label, current.c_str())) {
        bool any = false;
        for (const data::ParticleEffectDef& effect : m_project->game().database.particles) {
            if (!effect.emitter.fullScreen) {
                continue;
            }
            any = true;
            ImGui::PushID(effect.id);
            if (ImGui::Selectable(recordName(Record::Particle, effect.id).c_str(), effect.id == id) &&
                effect.id != id) {
                id = effect.id;
                changed = true;
            }
            ImGui::PopID();
        }
        if (!any) {
            ImGui::TextDisabled("%s", tr("value.weatherNoEffects"));
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool EditorApp::weatherFields(data::WeatherSetting& weather) {
    bool changed = false;
    const auto kindName = [&](data::WeatherKind kind) {
        return std::string(tr(("value.weatherKind." + std::string(core::enumName(kind))).c_str()));
    };
    if (ImGui::BeginCombo(tr("props.weather"), kindName(weather.kind).c_str())) {
        for (const data::WeatherKind kind : {data::WeatherKind::None, data::WeatherKind::Rain, data::WeatherKind::Storm,
                                             data::WeatherKind::Snow, data::WeatherKind::Effect}) {
            if (ImGui::Selectable(kindName(kind).c_str(), kind == weather.kind) && kind != weather.kind) {
                weather.kind = kind;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("props.weatherHint"));
    }
    if (!weather.none()) {
        int value = 0;
        if (intField(tr("field.weatherPower"), weather.power, value)) {
            weather.power = data::clampWeatherPower(value);
            changed = true;
        }
        if (weather.kind == data::WeatherKind::Effect) {
            changed = weatherEffectCombo(tr("field.weatherEffect"), weather.effect) || changed;
        }
    }
    return changed;
}

} // namespace rccfrg::editor
