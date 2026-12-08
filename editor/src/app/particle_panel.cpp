// Раздел «Частицы» базы данных (шаг M13a): эмиттер правится инспектором по описанию data::ParticleEmitter, рядом —
// живой предпросмотр. Частицы считает scene::ParticleSystem движка (60 шагов в секунду, как в игре), рисует рендер
// в цель 480 × 270 с увеличением ×2 (renderParticlePreview — до прохода интерфейса, со своими режимами смешивания),
// окно показывает цель картинкой. Правка эмиттера перезапускает эффект; «Повторить» — заново с той же записью.

#include "editor_app.hpp"

#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>

#include <imgui.h>

#include <algorithm>

namespace rccfrg::editor {

namespace {

constexpr int kPreviewWidth = 480;
constexpr int kPreviewHeight = 270;
constexpr double kStepSeconds = 1.0 / 60.0;
constexpr float kZoom = 2.0f; // пикселей цели на пиксель карты
const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);

} // namespace

bool EditorApp::drawParticleEmitter(JsonDocument& record, std::span<const std::string_view> order) {
    ParticlePreview& p = m_particlePreview;
    const int id = intOr(record, "id", 0);
    static const data::ParticleEmitter kDefaults;
    const core::TypeInfo& type = core::typeInfo<data::ParticleEmitter>();
    JsonDocument emitter = record.value("emitter", JsonDocument::object());
    if (!emitter.is_object()) {
        emitter = JsonDocument::object();
    }

    // Рабочая копия — движком: по ней играет предпросмотр (перезапуск, когда запись меняется).
    const std::string json = data::writeJson(emitter, data::JsonStyle::Compact);
    if (p.effect != id || json != p.json) {
        p.effect = id;
        p.json = json;
        const auto parsed =
            data::fromJson<data::ParticleEmitter>(nlohmann::json::parse(json, nullptr, false), "emitter");
        p.error = parsed.ok() ? std::string() : parsed.error;
        if (parsed.ok()) {
            p.emitter = *parsed.value;
            p.restart = true;
        }
    }

    // Предпросмотр: цель рисуется до прохода интерфейса (renderParticlePreview), здесь — её картинка.
    p.shownFrame = m_frameCount;
    const float width = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 24.0f);
    const float height = width * static_cast<float>(kPreviewHeight) / static_cast<float>(kPreviewWidth);
    if (p.target.valid()) {
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(p.target.texture))),
                     ImVec2(width, height));
    } else {
        ImGui::Dummy(ImVec2(width, height));
    }
    if (ImGui::Button(tr("particles.replay"))) {
        p.restart = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("particles.alive", std::to_string(p.system ? p.system->alive() : 0)).c_str());
    if (!p.error.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kErrorColor, "%s", p.error.c_str());
        ImGui::PopTextWrapPos();
    }

    // Поля эмиттера — инспектор; правка — одна за кадр, ключи — в порядке описания.
    bool changed = false;
    if (const std::optional<InspectorEdit> edit = drawInspector(type, emitter, &kDefaults)) {
        if (setDocumentValue(emitter, edit->path, *edit->field, edit->value)) {
            orderLike(emitter, type);
            setOrdered(record, "emitter", std::move(emitter), order);
            changed = true;
        }
    }
    return changed;
}

void EditorApp::renderParticlePreview() {
    ParticlePreview& p = m_particlePreview;
    // Раздел не на экране — цель и частицы освобождаются (цель — в начале кадра, до рисования).
    if (p.shownFrame + 1 < m_frameCount) {
        if (p.target.valid()) {
            m_renderer.destroyRenderTarget(p.target);
            p.target = {};
        }
        p.system.reset();
        p.effect = 0;
        p.json.clear();
        return;
    }
    if (!p.target.valid()) {
        p.target = m_renderer.createRenderTarget(kPreviewWidth, kPreviewHeight);
        if (!p.target.valid()) {
            return;
        }
    }
    if (!p.system) {
        p.system = std::make_unique<scene::ParticleSystem>();
    }
    if (p.restart && p.error.empty()) {
        p.restart = false;
        p.system->clear();
        const render::Texture texture = m_resources ? m_resources->particleTexture(p.emitter) : render::Texture{};
        const float x = static_cast<float>(kPreviewWidth) / (2.0f * kZoom);
        const float y = static_cast<float>(kPreviewHeight) * 0.6f / kZoom;
        p.handle = p.system->play(p.emitter, x, y, texture);
        p.clock = 0.0;
    }
    // Шаги по времени, 60 в секунду; эффект «на время» после конца — заново (предпросмотр не пустеет).
    p.clock += std::min(static_cast<double>(ImGui::GetIO().DeltaTime), 0.25);
    while (p.clock >= kStepSeconds) {
        p.clock -= kStepSeconds;
        p.system->update(kStepSeconds);
    }
    if (!p.system->active(p.handle) && p.error.empty()) {
        p.restart = true;
    }
    if (!m_renderer.beginPass(p.target, render::Color{0.06f, 0.07f, 0.1f, 1.0f})) {
        return;
    }
    // Пиксели карты — крупнее, как в игре на экране компьютера.
    m_renderer.setView(
        {0.0f, 0.0f, static_cast<float>(kPreviewWidth) / kZoom, static_cast<float>(kPreviewHeight) / kZoom});
    p.system->draw(m_renderer, data::ParticleSpace::World);
    p.system->draw(m_renderer, data::ParticleSpace::Screen);
    m_renderer.endPass();
}

} // namespace rccfrg::editor
