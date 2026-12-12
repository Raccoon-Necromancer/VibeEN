#include <rccfrg/scene/scene_manager.hpp>
#include <rccfrg/test/fake_renderer.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using rccfrg::core::Promise;
using rccfrg::scene::Scene;
using rccfrg::scene::SceneManager;

namespace {

struct Journal {
    std::vector<std::string> events;
};

class TestScene final : public Scene {
public:
    TestScene(Journal& journal, std::string name) : m_journal(journal), m_name(std::move(name)) {}

    void start() override { m_journal.events.push_back(m_name + ".start"); }
    void stop() override { m_journal.events.push_back(m_name + ".stop"); }
    void update() override { ++updates; }
    void draw(rccfrg::render::Renderer&, double) override {}

    int updates = 0;

private:
    Journal& m_journal;
    std::string m_name;
};

} // namespace

TEST_CASE("первая сцена запускается сразу и проявляется из затемнения") {
    Journal journal;
    SceneManager scenes(4);
    scenes.goTo(std::make_unique<TestScene>(journal, "title"));
    CHECK(scenes.top() == nullptr); // переключение — только на границе шага

    scenes.update();
    REQUIRE(scenes.top() != nullptr);
    CHECK(journal.events == std::vector<std::string>{"title.start"});
    CHECK(scenes.isTransitioning());
    CHECK(scenes.fadeAmount() > 0.0f);

    for (int i = 0; i < 4; ++i) {
        scenes.update();
    }
    CHECK_FALSE(scenes.isTransitioning());
    CHECK(scenes.fadeAmount() == doctest::Approx(0.0f));
}

TEST_CASE("goTo с затемнением: старая сцена гаснет, потом заменяется") {
    Journal journal;
    SceneManager scenes(3);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();
    auto* first = static_cast<TestScene*>(scenes.top());
    REQUIRE(first != nullptr);
    CHECK(first->updates == 1);

    scenes.goTo(std::make_unique<TestScene>(journal, "b"));
    scenes.update(); // начало затемнения, сцены не обновляются
    CHECK(first->updates == 1);
    CHECK(scenes.top() == first);
    scenes.update();
    scenes.update();
    CHECK(scenes.fadeAmount() == doctest::Approx(1.0f).epsilon(0.34));
    scenes.update(); // конец затемнения — замена
    CHECK(scenes.top() != first);
    CHECK(journal.events == std::vector<std::string>{"a.start", "a.stop", "b.start"});
}

TEST_CASE("goTo с растворением: снимок мира, замена, снимок тает поверх новой сцены") {
    Journal journal;
    rccfrg::test::FakeRenderer renderer(1280, 720, true);
    SceneManager scenes(4);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();
    auto* first = static_cast<TestScene*>(scenes.top());

    scenes.goTo(std::make_unique<TestScene>(journal, "b"), rccfrg::scene::Transition::Dissolve);
    scenes.update(); // ждём снимка: сцены стоят, затемнения нет
    CHECK(scenes.top() == first);
    CHECK(first->updates == 1);
    CHECK(scenes.fadeAmount() == 0.0f);
    // Ждут кадра рендерера: на 30 и на 144 Гц — разное число шагов, они не шаги игры (M16c).
    CHECK(scenes.waiting());
    scenes.update();
    CHECK(scenes.waiting());
    CHECK(first->updates == 1);
    scenes.draw(renderer, 0.0);
    CHECK(renderer.snapshots == 1);
    scenes.update(); // снимок есть — замена
    CHECK_FALSE(scenes.waiting());
    REQUIRE(scenes.top() != first);
    CHECK(scenes.dissolveAmount() == doctest::Approx(1.0f));
    CHECK(scenes.fadeAmount() == 0.0f);
    renderer.sprites.clear();
    scenes.draw(renderer, 0.0);
    REQUIRE(renderer.sprites.size() == 1); // снимок поверх новой сцены
    CHECK(renderer.sprites[0].target.width == 1280.0f);
    CHECK(renderer.sprites[0].tint.a == doctest::Approx(1.0f));
    for (int i = 0; i < 6; ++i) {
        scenes.update();
    }
    CHECK_FALSE(scenes.isTransitioning());
    CHECK(scenes.dissolveAmount() == 0.0f);
    CHECK(journal.events == std::vector<std::string>{"a.start", "a.stop", "b.start"});
}

TEST_CASE("push и pop: нижняя сцена останавливается и снова запускается") {
    Journal journal;
    SceneManager scenes;
    scenes.goTo(std::make_unique<TestScene>(journal, "map"), /*fade=*/false);
    scenes.update();

    scenes.push(std::make_unique<TestScene>(journal, "menu"));
    scenes.update();
    CHECK(scenes.depth() == 2);

    scenes.pop();
    scenes.update();
    CHECK(scenes.depth() == 1);
    CHECK(journal.events == std::vector<std::string>{"map.start", "map.stop", "menu.start", "menu.stop", "map.start"});
}

TEST_CASE("обновляется только верхняя сцена") {
    Journal journal;
    SceneManager scenes;
    scenes.goTo(std::make_unique<TestScene>(journal, "map"), /*fade=*/false);
    scenes.update();
    auto* map = static_cast<TestScene*>(scenes.top());

    scenes.push(std::make_unique<TestScene>(journal, "menu"));
    scenes.update();
    auto* menu = static_cast<TestScene*>(scenes.top());
    scenes.update();

    CHECK(map->updates == 1);
    CHECK(menu->updates == 2);
}

TEST_CASE("goTo с обещанием: экран тёмный, пока сцена готовится, потом замена и проявление") {
    Journal journal;
    SceneManager scenes(2);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();
    auto* first = static_cast<TestScene*>(scenes.top());
    REQUIRE(first != nullptr);

    Promise<std::unique_ptr<Scene>> promise;
    scenes.goTo(promise.future(), /*fade=*/true, [](const std::string&) { FAIL("ошибки нет"); });
    scenes.update(); // начало затемнения
    scenes.update();
    scenes.update(); // конец затемнения — сцены ещё нет
    CHECK(scenes.top() == first);
    CHECK(scenes.isTransitioning());
    CHECK(scenes.fadeAmount() == doctest::Approx(1.0f));
    for (int i = 0; i < 5; ++i) {
        scenes.update();
        CHECK(scenes.waiting()); // ожидание диска — не шаг игры (M16c)
    }
    CHECK(scenes.loadingSteps() == 5);
    CHECK(first->updates == 1); // пока ждём — сцены стоят

    promise.resolve(std::make_unique<TestScene>(journal, "b"));
    scenes.update();
    CHECK(scenes.top() != first);
    CHECK(scenes.loadingSteps() == 0);
    CHECK(scenes.fadeAmount() > 0.0f); // проявляется
    CHECK(journal.events == std::vector<std::string>{"a.start", "a.stop", "b.start"});
}

TEST_CASE("goTo с обещанием: готова раньше конца затемнения — без ожидания; без затемнения — прежняя сцена на экране") {
    Journal journal;
    SceneManager scenes(3);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();

    Promise<std::unique_ptr<Scene>> ready;
    ready.resolve(std::make_unique<TestScene>(journal, "b"));
    scenes.goTo(ready.future(), /*fade=*/true, {});
    for (int i = 0; i < 4; ++i) {
        scenes.update();
        CHECK(scenes.loadingSteps() == 0);
    }
    CHECK(journal.events.back() == "b.start");
    while (scenes.isTransitioning()) {
        scenes.update(); // проявление
    }

    auto* second = static_cast<TestScene*>(scenes.top());
    Promise<std::unique_ptr<Scene>> later;
    scenes.goTo(later.future(), /*fade=*/false, {});
    scenes.update();
    scenes.update();
    CHECK(scenes.top() == second);
    CHECK(scenes.fadeAmount() == doctest::Approx(0.0f));
    CHECK(scenes.loadingSteps() == 1);
    later.resolve(std::make_unique<TestScene>(journal, "c"));
    scenes.update();
    CHECK(journal.events.back() == "c.start");
    CHECK_FALSE(scenes.isTransitioning());
}

TEST_CASE("goTo с обещанием: ошибка — прежняя сцена проявляется и снова обновляется") {
    Journal journal;
    SceneManager scenes(2);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();
    auto* first = static_cast<TestScene*>(scenes.top());

    Promise<std::unique_ptr<Scene>> promise;
    std::string error;
    scenes.goTo(promise.future(), /*fade=*/true, [&error](const std::string& text) { error = text; });
    for (int i = 0; i < 4; ++i) {
        scenes.update();
    }
    promise.reject("карты нет");
    scenes.update();
    CHECK(error == "карты нет");
    CHECK(scenes.top() == first);
    CHECK(scenes.fadeAmount() > 0.0f);
    scenes.update();
    scenes.update();
    CHECK_FALSE(scenes.isTransitioning());
    CHECK(first->updates > 1);
    CHECK(journal.events == std::vector<std::string>{"a.start"});
}

TEST_CASE("goTo с обещанием: replaceNow и новое переключение отменяют подготовку") {
    Journal journal;
    SceneManager scenes(2);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();

    Promise<std::unique_ptr<Scene>> dropped;
    bool called = false;
    scenes.goTo(dropped.future(), /*fade=*/true, [&called](const std::string&) { called = true; });
    for (int i = 0; i < 3; ++i) {
        scenes.update();
    }
    scenes.goTo(std::make_unique<TestScene>(journal, "b"), /*fade=*/true);
    CHECK(dropped.cancelled());
    scenes.update(); // ждали сцену из фона — замена на новую сразу
    CHECK(journal.events.back() == "b.start");

    Promise<std::unique_ptr<Scene>> replaced;
    scenes.goTo(replaced.future(), /*fade=*/true, [&called](const std::string&) { called = true; });
    scenes.update();
    scenes.replaceNow(std::make_unique<TestScene>(journal, "c"));
    CHECK(replaced.cancelled());
    CHECK_FALSE(scenes.isTransitioning());
    CHECK_FALSE(called);
}

TEST_CASE("goTo со сборкой сцены (M16c): сборка — в конце затемнения, на одном шаге при любой скорости фона") {
    // Результат фона пришёл на первом шаге затемнения или на десятом шаге ожидания — сборка (а с ней новая игра,
    // загрузка, вход на карту) идёт на шаге, который считается шагом игры, и номер этого шага игры один и тот же.
    for (const int readyAfter : {0, 2, 6}) {
        CAPTURE(readyAfter);
        Journal journal;
        SceneManager scenes(3);
        scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
        scenes.update();

        Promise<SceneManager::SceneBuilder> promise;
        int builtAtGameStep = -1;
        int gameSteps = 0; // шаги, которые не ушли на ожидание
        scenes.goTo(promise.future(), /*fade=*/true, {});
        for (int i = 0; i < 12; ++i) {
            if (i == readyAfter) {
                promise.resolve([&](std::string& /*error*/) -> std::unique_ptr<Scene> {
                    builtAtGameStep = gameSteps;
                    return std::make_unique<TestScene>(journal, "b");
                });
            }
            scenes.update();
            if (!scenes.waiting()) {
                ++gameSteps;
            }
        }
        CHECK(builtAtGameStep == 3); // до сборки — шаг применения и два шага затемнения; сборка — в конце затемнения
        CHECK(journal.events.back() == "b.start");
        CHECK(gameSteps == (readyAfter == 6 ? 12 - 3 : 12)); // шаги ожидания не считаются
    }
}

TEST_CASE("goTo со сборкой сцены: сборка вернула ошибку — прежняя сцена остаётся") {
    Journal journal;
    SceneManager scenes(2);
    scenes.goTo(std::make_unique<TestScene>(journal, "a"), /*fade=*/false);
    scenes.update();
    auto* first = static_cast<TestScene*>(scenes.top());

    Promise<SceneManager::SceneBuilder> promise;
    promise.resolve([](std::string& error) -> std::unique_ptr<Scene> {
        error = "карта не собралась";
        return nullptr;
    });
    std::string error;
    scenes.goTo(promise.future(), /*fade=*/false, [&error](const std::string& text) { error = text; });
    scenes.update();
    CHECK(error == "карта не собралась");
    CHECK(scenes.top() == first);
    CHECK_FALSE(scenes.isTransitioning());
}
