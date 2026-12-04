#pragma once

#include <memory>
#include <vector>

namespace rccfrg::render {
class Renderer;
}

namespace rccfrg::scene {

class SceneManager;

// Экран игры: титул, карта, меню, бой… (см. docs/architecture/05-scene-entities.md).
class Scene {
public:
    virtual ~Scene() = default;

    // Сцена стала верхней в стеке (после goTo/push или после pop сцены над ней).
    virtual void start() {}
    // Сцена перестала быть верхней или удаляется.
    virtual void stop() {}
    // Логический шаг. Вызывается только для верхней сцены.
    virtual void update() = 0;
    // Отрисовка. alpha — доля следующего логического шага для интерполяции, [0, 1).
    virtual void draw(render::Renderer& renderer, double alpha) = 0;
    // Непрозрачная сцена закрывает собой всё, что ниже в стеке, и нижние сцены не рисуются.
    [[nodiscard]] virtual bool isOpaque() const { return true; }
    // Действие «меню» сейчас что-то делает (открывает меню на карте, закрывает его): тогда видна кнопка «≡»
    // экранного геймпада.
    [[nodiscard]] virtual bool acceptsMenu() const { return false; }

protected:
    [[nodiscard]] SceneManager& scenes() const { return *m_manager; }

private:
    friend class SceneManager;
    SceneManager* m_manager = nullptr;
};

// Стек сцен. Переключения выполняются на границе логического шага, а не посреди него.
// goTo() по умолчанию идёт через затемнение: старая сцена гаснет, новая проявляется.
class SceneManager {
public:
    explicit SceneManager(int fadeSteps = 20);
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;

    // Заменить весь стек новой сценой.
    void goTo(std::unique_ptr<Scene> scene, bool fade = true);
    // Положить сцену поверх текущей (например, меню поверх карты).
    void push(std::unique_ptr<Scene> scene);
    // Убрать верхнюю сцену.
    void pop();
    // Заменить весь стек сразу, без затемнения и не дожидаясь границы шага (горячая перезагрузка
    // плейтеста: данные игры меняются, старые сцены удаляются до этого). nullptr — убрать все сцены.
    // Отложенные переключения отменяются.
    void replaceNow(std::unique_ptr<Scene> scene);

    void update();
    void draw(render::Renderer& renderer, double alpha);

    [[nodiscard]] Scene* top() const noexcept { return m_stack.empty() ? nullptr : m_stack.back().get(); }
    // Нижняя сцена стека (например, карта под меню).
    [[nodiscard]] Scene* bottom() const noexcept { return m_stack.empty() ? nullptr : m_stack.front().get(); }
    [[nodiscard]] std::size_t depth() const noexcept { return m_stack.size(); }
    [[nodiscard]] bool isTransitioning() const noexcept { return m_phase != Phase::Idle; }
    // Запрошена смена сцен (goTo, push, pop), которая применится в update.
    [[nodiscard]] bool hasPending() const noexcept { return m_pending != Operation::None; }
    // Непрозрачность затемнения, 0 — нет, 1 — полностью чёрный экран.
    [[nodiscard]] float fadeAmount() const noexcept;

private:
    enum class Phase { Idle, FadeOut, FadeIn };
    enum class Operation { None, GoTo, Push, Pop };

    void applyPending();
    void replaceStack(std::unique_ptr<Scene> scene);

    std::vector<std::unique_ptr<Scene>> m_stack;
    int m_fadeSteps;
    Phase m_phase = Phase::Idle;
    int m_phaseStep = 0;

    Operation m_pending = Operation::None;
    std::unique_ptr<Scene> m_pendingScene;
    bool m_pendingFade = false;
};

} // namespace rccfrg::scene
