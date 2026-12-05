#pragma once

#include <rccfrg/core/async.hpp>

#include <functional>
#include <memory>
#include <string>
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
// Сцена, которая готовится в фоне (переход на карту, загрузка сохранения — шаг M12b), приходит обещанием:
// экран гаснет сразу, а если она не готова к концу затемнения, остаётся тёмным, пока она не придёт.
class SceneManager {
public:
    // Ошибка сцены, которая готовилась в фоне (текст ошибки).
    using LoadError = std::function<void(const std::string&)>;

    explicit SceneManager(int fadeSteps = 20);
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;

    // Заменить весь стек новой сценой.
    void goTo(std::unique_ptr<Scene> scene, bool fade = true);
    // Заменить весь стек сценой, которая готовится в фоне. С затемнением экран гаснет сразу, не дожидаясь её;
    // без затемнения прежние сцены остаются на экране и не обновляются. Пока сцены нет, растёт loadingSteps().
    // Ошибка — onError(текст), прежние сцены снова на экране (с затемнением — проявляются). Брошенное обещание
    // (новое переключение, replaceNow) отменяет подготовку, onError не вызывается.
    void goTo(core::Future<std::unique_ptr<Scene>> scene, bool fade, LoadError onError);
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
    // Шагов, которые экран ждёт сцену из фона после затемнения (без затемнения — с запроса); 0 — не ждёт.
    // Плеер через полсекунды ожидания показывает «Загрузка…».
    [[nodiscard]] int loadingSteps() const noexcept { return m_phase == Phase::Loading ? m_phaseStep : 0; }
    // Экран ждёт сцену из фона: шаг ушёл на ожидание, сцены не обновлялись. Плеер не считает такие шаги для --press
    // и --steps — сценарии идут одинаково, как бы долго ни читался диск.
    [[nodiscard]] bool loading() const noexcept { return m_phase == Phase::Loading; }

private:
    // Loading — сцена из фона ещё не готова: экран тёмный (или прежняя сцена без затемнения), сцены стоят.
    enum class Phase { Idle, FadeOut, Loading, FadeIn };
    enum class Operation { None, GoTo, Push, Pop };

    void applyPending();
    void replaceStack(std::unique_ptr<Scene> scene);
    // Затемнение кончилось (или его нет): сцена из фона готова — замена, нет — ожидание.
    void finishLoading();
    void clearPending();

    std::vector<std::unique_ptr<Scene>> m_stack;
    int m_fadeSteps;
    Phase m_phase = Phase::Idle;
    int m_phaseStep = 0;

    Operation m_pending = Operation::None;
    std::unique_ptr<Scene> m_pendingScene;
    bool m_pendingFade = false;
    // Ожидание началось без затемнения (goTo из Idle): готовая сцена обновляется в том же шаге, как у goTo без
    // обещания; после затемнения — со следующего, как в конце затемнения.
    bool m_loadingFromIdle = false;
    // Сцена из фона (goTo с обещанием) и что делать, если она не готовится.
    core::Future<std::unique_ptr<Scene>> m_pendingFuture;
    LoadError m_onError;
};

} // namespace rccfrg::scene
