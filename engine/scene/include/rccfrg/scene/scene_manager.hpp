#pragma once

#include <rccfrg/core/async.hpp>
#include <rccfrg/render/renderer.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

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

// Вид перехода goTo (M13a): затемнение, растворение (снимок мира старой сцены тает над новой) или без перехода.
enum class Transition : std::uint8_t { Fade, Dissolve, None };

// Стек сцен. Переключения выполняются на границе логического шага, а не посреди него.
// goTo() по умолчанию идёт через затемнение: старая сцена гаснет, новая проявляется.
// Сцена, которая готовится в фоне (переход на карту, загрузка сохранения — шаг M12b), приходит обещанием:
// экран гаснет сразу, а если она не готова к концу затемнения, остаётся тёмным, пока она не придёт.
// Растворение: в кадре запроса мир снимается в текстуру (Renderer::snapshotWorld; если мир шёл сразу на экран —
// в следующем кадре), прежние сцены стоят, пока новая не готова, затем снимок тает поверх новой за 1,5 затемнения.
class SceneManager {
public:
    // Ошибка сцены, которая готовилась в фоне (текст ошибки).
    using LoadError = std::function<void(const std::string&)>;
    // Сборка сцены из того, что приготовил фон (M16c): главный поток зовёт её в момент замены — в конце затемнения
    // или ожидания, — а не когда пришёл результат фона. Состояние игры, которое она меняет (новая игра, загрузка, вход
    // на карту), меняется на одном и том же шаге игры на любой машине. nullptr — ошибка (текст — в error). Сборка
    // сцены не переключает.
    using SceneBuilder = std::function<std::unique_ptr<Scene>(std::string& error)>;

    explicit SceneManager(int fadeSteps = 20);
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;

    // Заменить весь стек новой сценой.
    void goTo(std::unique_ptr<Scene> scene, bool fade = true);
    void goTo(std::unique_ptr<Scene> scene, Transition transition);
    // Заменить весь стек сценой, которая готовится в фоне. С затемнением экран гаснет сразу, не дожидаясь её;
    // без затемнения прежние сцены остаются на экране и не обновляются. Пока сцены нет, растёт loadingSteps().
    // Ошибка — onError(текст), прежние сцены снова на экране (с затемнением — проявляются). Брошенное обещание
    // (новое переключение, replaceNow) отменяет подготовку, onError не вызывается.
    void goTo(core::Future<std::unique_ptr<Scene>> scene, bool fade, LoadError onError);
    void goTo(core::Future<std::unique_ptr<Scene>> scene, Transition transition, LoadError onError);
    // То же со сборкой сцены в момент замены (SceneBuilder).
    void goTo(core::Future<SceneBuilder> builder, bool fade, LoadError onError);
    void goTo(core::Future<SceneBuilder> builder, Transition transition, LoadError onError);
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
    // Экран ждёт сцену из фона: шаг ушёл на ожидание, сцены не обновлялись.
    [[nodiscard]] bool loading() const noexcept { return m_phase == Phase::Loading; }
    // Шаг ушёл на ожидание того, что от машины зависит, — сцены из фона (loading) или снимка мира для растворения (его
    // делает кадр рендерера: на 30 и на 144 Гц до него разное число шагов, M16c): сцены не обновлялись. Плеер не
    // считает такие шаги шагами игры — ни для --press и --steps, ни для записи ввода, часов плагинов и звука.
    [[nodiscard]] bool waiting() const noexcept { return m_phase == Phase::Loading || m_phase == Phase::Capture; }
    // Непрозрачность снимка старой сцены при растворении (0 — нет).
    [[nodiscard]] float dissolveAmount() const noexcept;

private:
    // Loading — сцена из фона ещё не готова: экран тёмный (или прежняя сцена без затемнения), сцены стоят.
    // Capture — растворение ждёт снимка мира старой сцены; Dissolve — снимок тает над новой сценой.
    enum class Phase { Idle, FadeOut, Loading, FadeIn, Capture, Dissolve };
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
    bool m_pendingDissolve = false;
    bool m_captured = false; // снимок для растворения сделан
    // Ожидание началось без затемнения (goTo из Idle): готовая сцена обновляется в том же шаге, как у goTo без
    // обещания; после затемнения — со следующего, как в конце затемнения.
    bool m_loadingFromIdle = false;
    // Сцена из фона (goTo с обещанием) и что делать, если она не готовится.
    core::Future<std::unique_ptr<Scene>> m_pendingFuture;
    core::Future<SceneBuilder> m_pendingBuilder; // или сборка сцены (M16c)
    LoadError m_onError;
    // Снимок для растворения: цель размером с область вывода, живёт до конца менеджера (рендерер — дольше).
    render::Renderer* m_renderer = nullptr;
    render::RenderTarget m_snapshot;
};

} // namespace rccfrg::scene
