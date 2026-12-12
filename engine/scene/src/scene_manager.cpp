#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <algorithm>

namespace rccfrg::scene {

SceneManager::SceneManager(int fadeSteps) : m_fadeSteps(std::max(1, fadeSteps)) {}

namespace {

// Растворение длиннее затемнения: снимок тает плавно.
int dissolveSteps(int fadeSteps) {
    return fadeSteps * 3 / 2;
}

} // namespace

SceneManager::~SceneManager() {
    while (!m_stack.empty()) {
        m_stack.back()->stop();
        m_stack.pop_back();
    }
    if (m_renderer != nullptr && m_snapshot.valid()) {
        m_renderer->destroyRenderTarget(m_snapshot);
    }
}

void SceneManager::goTo(std::unique_ptr<Scene> scene, bool fade) {
    goTo(std::move(scene), fade ? Transition::Fade : Transition::None);
}

void SceneManager::goTo(std::unique_ptr<Scene> scene, Transition transition) {
    m_pending = Operation::GoTo;
    m_pendingScene = std::move(scene);
    m_pendingFade = transition == Transition::Fade;
    m_pendingDissolve = transition == Transition::Dissolve;
    m_pendingFuture = {};
    m_pendingBuilder = {};
    m_onError = nullptr;
}

void SceneManager::goTo(core::Future<std::unique_ptr<Scene>> scene, bool fade, LoadError onError) {
    goTo(std::move(scene), fade ? Transition::Fade : Transition::None, std::move(onError));
}

void SceneManager::goTo(core::Future<std::unique_ptr<Scene>> scene, Transition transition, LoadError onError) {
    m_pending = Operation::GoTo;
    m_pendingScene.reset();
    m_pendingFade = transition == Transition::Fade;
    m_pendingDissolve = transition == Transition::Dissolve;
    m_pendingFuture = std::move(scene);
    m_pendingBuilder = {};
    m_onError = std::move(onError);
}

void SceneManager::goTo(core::Future<SceneBuilder> builder, bool fade, LoadError onError) {
    goTo(std::move(builder), fade ? Transition::Fade : Transition::None, std::move(onError));
}

void SceneManager::goTo(core::Future<SceneBuilder> builder, Transition transition, LoadError onError) {
    m_pending = Operation::GoTo;
    m_pendingScene.reset();
    m_pendingFade = transition == Transition::Fade;
    m_pendingDissolve = transition == Transition::Dissolve;
    m_pendingFuture = {};
    m_pendingBuilder = std::move(builder);
    m_onError = std::move(onError);
}

void SceneManager::push(std::unique_ptr<Scene> scene) {
    m_pending = Operation::Push;
    m_pendingScene = std::move(scene);
}

void SceneManager::pop() {
    m_pending = Operation::Pop;
    m_pendingScene.reset();
}

void SceneManager::replaceNow(std::unique_ptr<Scene> scene) {
    clearPending();
    m_phase = Phase::Idle;
    m_phaseStep = 0;
    replaceStack(std::move(scene));
}

void SceneManager::replaceStack(std::unique_ptr<Scene> scene) {
    while (!m_stack.empty()) {
        m_stack.back()->stop();
        m_stack.pop_back();
    }
    if (scene) {
        scene->m_manager = this;
        m_stack.push_back(std::move(scene));
        m_stack.back()->start();
    }
}

void SceneManager::clearPending() {
    m_pending = Operation::None;
    m_pendingScene.reset();
    m_pendingFuture = {}; // не готова — подготовка отменяется
    m_pendingBuilder = {};
    m_onError = nullptr;
}

void SceneManager::finishLoading() {
    if ((m_pendingFuture.valid() && !m_pendingFuture.ready()) ||
        (m_pendingBuilder.valid() && !m_pendingBuilder.ready())) {
        if (m_phase != Phase::Loading) {
            m_loadingFromIdle = m_phase == Phase::Idle;
            m_phase = Phase::Loading;
            m_phaseStep = 0;
        }
        return;
    }
    const bool fade = m_pendingFade;
    const bool dissolve = m_pendingDissolve && m_captured;
    m_captured = false;
    std::unique_ptr<Scene> scene;
    std::string error;
    if (m_pendingFuture.valid()) {
        if (m_pendingFuture.failed()) {
            error = m_pendingFuture.error();
        } else {
            scene = m_pendingFuture.take();
        }
    } else if (m_pendingBuilder.valid()) {
        if (m_pendingBuilder.failed()) {
            error = m_pendingBuilder.error();
        } else {
            const SceneBuilder build = m_pendingBuilder.take();
            scene = build ? build(error) : nullptr;
            if (!scene && error.empty()) {
                error = "сцена не собралась";
            }
        }
    } else {
        scene = std::move(m_pendingScene);
    }
    if (!scene && !error.empty()) {
        // Сцена не готовится: прежние сцены остаются, экран (если гас) проявляется снова.
        const LoadError onError = std::move(m_onError);
        clearPending();
        m_phase = fade && !m_stack.empty() ? Phase::FadeIn : Phase::Idle;
        m_phaseStep = 0;
        if (onError) {
            onError(error);
        }
        return;
    }
    clearPending();
    replaceStack(std::move(scene));
    m_phase = fade ? Phase::FadeIn : dissolve ? Phase::Dissolve : Phase::Idle;
    m_phaseStep = 0;
}

void SceneManager::applyPending() {
    const Operation operation = m_pending;
    m_pending = Operation::None;

    switch (operation) {
    case Operation::None:
        break;
    case Operation::GoTo:
        m_pending = Operation::GoTo;
        if (m_pendingFade && !m_stack.empty()) {
            // Сначала гасим текущую сцену; сама замена — в конце затемнения.
            m_phase = Phase::FadeOut;
            m_phaseStep = 0;
        } else if (m_pendingDissolve && !m_stack.empty()) {
            // Сначала снимок мира текущей сцены (в draw); замена — в следующем шаге после него.
            m_phase = Phase::Capture;
            m_phaseStep = 0;
            m_captured = false;
        } else {
            finishLoading();
        }
        break;
    case Operation::Push:
        if (m_pendingScene) {
            if (!m_stack.empty()) {
                m_stack.back()->stop();
            }
            m_pendingScene->m_manager = this;
            m_stack.push_back(std::move(m_pendingScene));
            m_stack.back()->start();
        }
        break;
    case Operation::Pop:
        if (!m_stack.empty()) {
            m_stack.back()->stop();
            m_stack.pop_back();
            if (!m_stack.empty()) {
                m_stack.back()->start();
            }
        }
        break;
    }
}

void SceneManager::update() {
    switch (m_phase) {
    case Phase::FadeOut:
        // Во время затемнения сцены не обновляются, а новые переключения ждут его конца.
        if (++m_phaseStep >= m_fadeSteps) {
            finishLoading();
        }
        return;
    case Phase::Loading:
        // Сцена из фона ещё готовится (её колбэки — в core::pumpCompletions в начале кадра): сцены стоят.
        ++m_phaseStep;
        finishLoading();
        if (m_phase == Phase::Loading || !m_loadingFromIdle) {
            return;
        }
        break;
    case Phase::FadeIn:
        if (++m_phaseStep >= m_fadeSteps) {
            m_phase = Phase::Idle;
            m_phaseStep = 0;
        }
        break;
    case Phase::Capture:
        // Снимка всё нет (рендерер не смог за несколько кадров) — переход без растворения.
        if (m_captured || ++m_phaseStep > 3) {
            finishLoading();
        }
        if (m_phase == Phase::Capture || m_phase == Phase::Loading) {
            return; // ждём снимка или сцену из фона: прежние сцены стоят
        }
        break;
    case Phase::Dissolve:
        if (++m_phaseStep >= dissolveSteps(m_fadeSteps)) {
            m_phase = Phase::Idle;
            m_phaseStep = 0;
        }
        break;
    case Phase::Idle:
        applyPending();
        if (m_phase == Phase::FadeOut || m_phase == Phase::Loading || m_phase == Phase::Capture) {
            return;
        }
        break;
    }

    if (Scene* scene = top()) {
        scene->update();
    }
}

float SceneManager::fadeAmount() const noexcept {
    const float progress = static_cast<float>(m_phaseStep) / static_cast<float>(m_fadeSteps);
    switch (m_phase) {
    case Phase::FadeOut:
        return std::clamp(progress, 0.0f, 1.0f);
    case Phase::Loading:
        return m_pendingFade ? 1.0f : 0.0f;
    case Phase::FadeIn:
        return std::clamp(1.0f - progress, 0.0f, 1.0f);
    case Phase::Idle:
    case Phase::Capture:
    case Phase::Dissolve:
        return 0.0f;
    }
    return 0.0f;
}

float SceneManager::dissolveAmount() const noexcept {
    if (m_phase != Phase::Dissolve) {
        return 0.0f;
    }
    const float progress = static_cast<float>(m_phaseStep) / static_cast<float>(dissolveSteps(m_fadeSteps));
    return std::clamp(1.0f - progress, 0.0f, 1.0f);
}

void SceneManager::draw(render::Renderer& renderer, double alpha) {
    const render::Viewport& viewport = renderer.viewport();
    if (m_phase == Phase::Capture && !m_captured) {
        // Снимок мира для растворения — до рисования сцен: он делается в beginUi.
        if (!m_snapshot.valid() || m_snapshot.width() != viewport.output.width ||
            m_snapshot.height() != viewport.output.height) {
            if (m_snapshot.valid()) {
                renderer.destroyRenderTarget(m_snapshot);
            }
            m_snapshot = renderer.createRenderTarget(viewport.output.width, viewport.output.height);
            m_renderer = &renderer;
        }
        m_captured = m_snapshot.valid() && renderer.snapshotWorld(m_snapshot);
    }
    // Рисуем от верхней непрозрачной сцены вверх по стеку.
    std::size_t first = 0;
    for (std::size_t i = m_stack.size(); i > 0; --i) {
        if (m_stack[i - 1]->isOpaque()) {
            first = i - 1;
            break;
        }
    }
    for (std::size_t i = first; i < m_stack.size(); ++i) {
        m_stack[i]->draw(renderer, alpha);
    }

    if (const float dissolve = dissolveAmount(); dissolve > 0.0f && m_snapshot.valid()) {
        // Снимок старой сцены поверх новой (проход интерфейса: физические пиксели области вывода).
        renderer.beginUi();
        const render::RectF output{0.0f, 0.0f, static_cast<float>(viewport.output.width),
                                   static_cast<float>(viewport.output.height)};
        renderer.setView(output);
        renderer.resetClip();
        renderer.drawSprite(
            m_snapshot.texture,
            {0.0f, 0.0f, static_cast<float>(m_snapshot.width()), static_cast<float>(m_snapshot.height())}, output,
            {1.0f, 1.0f, 1.0f, dissolve});
    }
    const float fade = fadeAmount();
    if (fade > 0.0f) {
        const render::Viewport& vp = renderer.viewport();
        renderer.setView({0.0f, 0.0f, static_cast<float>(vp.visibleWidth), static_cast<float>(vp.visibleHeight)});
        renderer.drawRect({0.0f, 0.0f, static_cast<float>(vp.visibleWidth), static_cast<float>(vp.visibleHeight)},
                          {0.0f, 0.0f, 0.0f, fade});
    }
}

} // namespace rccfrg::scene
