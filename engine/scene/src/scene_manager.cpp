#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <algorithm>

namespace rccfrg::scene {

SceneManager::SceneManager(int fadeSteps) : m_fadeSteps(std::max(1, fadeSteps)) {}

SceneManager::~SceneManager() {
    while (!m_stack.empty()) {
        m_stack.back()->stop();
        m_stack.pop_back();
    }
}

void SceneManager::goTo(std::unique_ptr<Scene> scene, bool fade) {
    m_pending = Operation::GoTo;
    m_pendingScene = std::move(scene);
    m_pendingFade = fade;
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
    m_pending = Operation::None;
    m_pendingScene.reset();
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

void SceneManager::applyPending() {
    const Operation operation = m_pending;
    m_pending = Operation::None;

    switch (operation) {
    case Operation::None:
        break;
    case Operation::GoTo:
        if (m_pendingFade && !m_stack.empty()) {
            // Сначала гасим текущую сцену; сама замена — в конце затемнения.
            m_pending = Operation::GoTo;
            m_phase = Phase::FadeOut;
            m_phaseStep = 0;
        } else {
            replaceStack(std::move(m_pendingScene));
            m_phase = m_pendingFade ? Phase::FadeIn : Phase::Idle;
            m_phaseStep = 0;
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
            replaceStack(std::move(m_pendingScene));
            m_pending = Operation::None;
            m_phase = Phase::FadeIn;
            m_phaseStep = 0;
        }
        return;
    case Phase::FadeIn:
        if (++m_phaseStep >= m_fadeSteps) {
            m_phase = Phase::Idle;
            m_phaseStep = 0;
        }
        break;
    case Phase::Idle:
        applyPending();
        if (m_phase == Phase::FadeOut) {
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
    case Phase::FadeIn:
        return std::clamp(1.0f - progress, 0.0f, 1.0f);
    case Phase::Idle:
        return 0.0f;
    }
    return 0.0f;
}

void SceneManager::draw(render::Renderer& renderer, double alpha) {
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

    const float fade = fadeAmount();
    if (fade > 0.0f) {
        const render::Viewport& vp = renderer.viewport();
        renderer.setView({0.0f, 0.0f, static_cast<float>(vp.visibleWidth), static_cast<float>(vp.visibleHeight)});
        renderer.drawRect({0.0f, 0.0f, static_cast<float>(vp.visibleWidth), static_cast<float>(vp.visibleHeight)},
                          {0.0f, 0.0f, 0.0f, fade});
    }
}

} // namespace rccfrg::scene
