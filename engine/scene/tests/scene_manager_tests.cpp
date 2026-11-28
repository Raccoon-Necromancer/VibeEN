#include <rccfrg/scene/scene_manager.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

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
    CHECK(journal.events ==
          std::vector<std::string>{"map.start", "map.stop", "menu.start", "menu.stop", "map.start"});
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
