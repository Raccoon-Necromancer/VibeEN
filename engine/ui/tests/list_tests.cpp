#include <rccfrg/input/input.hpp>
#include <rccfrg/ui/selectable_list.hpp>

#include <doctest/doctest.h>

using namespace rccfrg;
using namespace rccfrg::ui;
using input::Action;
using input::Input;

namespace {

// Пункты 300×40 пикселей, начиная с (100, 50); видно 5 строк.
ListGeometry geometry() {
    ListGeometry g;
    g.content = {100.0f, 50.0f, 300.0f, 200.0f};
    g.rowHeight = 40.0f;
    return g;
}

ListResult press(Input& input, SelectableList& list, Action action) {
    input.injectPress(action);
    input.beginStep();
    const ListResult result = list.update(input);
    input.beginStep(); // отпустить
    list.update(input);
    return result;
}

} // namespace

TEST_CASE("Список: курсор клавишами, переход через край, прокрутка за курсором") {
    Input input;
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(8);
    CHECK(list.index() == 0);

    CHECK(press(input, list, Action::Up).moved); // с первой — на последнюю
    CHECK(list.index() == 7);
    CHECK(list.topRow() == 3);
    CHECK(press(input, list, Action::Down).moved); // с последней — на первую
    CHECK(list.index() == 0);
    CHECK(list.topRow() == 0);
    for (int i = 0; i < 5; ++i) {
        press(input, list, Action::Down);
    }
    CHECK(list.index() == 5);
    CHECK(list.topRow() == 1);
    CHECK(list.canScrollUp());
    CHECK(list.canScrollDown());

    CHECK(press(input, list, Action::Ok).event == ListEvent::Ok);
    CHECK(press(input, list, Action::Cancel).event == ListEvent::Cancel);
    CHECK(press(input, list, Action::PageDown).event == ListEvent::PageDown);

    // Пустой список: Ok не приходит, отмена — да.
    list.setCount(0);
    CHECK(list.index() == -1);
    CHECK(press(input, list, Action::Ok).event == ListEvent::None);
    CHECK(press(input, list, Action::Cancel).event == ListEvent::Cancel);
}

TEST_CASE("Список: удержание — автоповтор без перехода через край") {
    Input input;
    input::applyDefaultKeyBindings(input);
    input.setRepeatSettings({2, 1});
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(3);
    SDL_Event down{};
    down.type = SDL_EVENT_KEY_DOWN;
    down.key.scancode = SDL_SCANCODE_DOWN;
    down.key.down = true;
    input.handleEvent(down);
    for (int i = 0; i < 10; ++i) {
        input.beginStep();
        list.update(input);
    }
    CHECK(list.index() == 2); // упёрся в конец, не вернулся к началу
}

TEST_CASE("Сетка: колонки и неполная последняя строка") {
    Input input;
    SelectableList list;
    list.setColumns(2);
    list.setVisibleRows(2);
    list.setCount(5); // 3 строки: [0 1] [2 3] [4]
    CHECK(list.rows() == 3);
    press(input, list, Action::Right);
    CHECK(list.index() == 1);
    press(input, list, Action::Right); // дальше некуда
    CHECK(list.index() == 1);
    press(input, list, Action::Down);
    CHECK(list.index() == 3);
    press(input, list, Action::Down); // под 3 пусто — на последний пункт
    CHECK(list.index() == 4);
    CHECK(list.topRow() == 1);
    press(input, list, Action::Left); // в колонке 0 — некуда
    CHECK(list.index() == 4);
    press(input, list, Action::Up);
    CHECK(list.index() == 2);
}

TEST_CASE("Список: прямоугольник пункта") {
    SelectableList list;
    list.setColumns(2);
    list.setVisibleRows(5);
    list.setCount(3);
    const ListGeometry g = geometry();
    const auto rect = list.itemRect(g, 1);
    REQUIRE(rect);
    CHECK(rect->x == doctest::Approx(250.0f));
    CHECK(rect->width == doctest::Approx(150.0f));
}

TEST_CASE("Список: не в фокусе — клавиши его не трогают") {
    Input input;
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(8);
    input.injectPress(Action::Down);
    input.beginStep();
    CHECK(list.update(input, false).event == ListEvent::None);
    CHECK(list.index() == 0);
    input.injectPress(Action::Ok);
    input.beginStep();
    CHECK(list.update(input, false).event == ListEvent::None);
}

TEST_CASE("Список: прокрутку экрана не отменяет повторная раскладка") {
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(12);
    list.setTopRow(3);
    // Экран раскладывает окно каждый кадр — и возвращает курсор через restoreIndex (M7a: setIndex
    // прокручивал к курсору и отменял прокрутку, которую экран задал раньше).
    list.setVisibleRows(5);
    list.setCount(12);
    list.restoreIndex(list.index());
    CHECK(list.topRow() == 3);
    CHECK(list.index() == 0); // курсор остался на месте, он просто не виден
}

TEST_CASE("Список: меньше видимых строк (окно уменьшили) — курсор остаётся на виду") {
    SelectableList list;
    list.setVisibleRows(8);
    list.setCount(12);
    list.setIndex(7);
    CHECK(list.topRow() == 0);
    list.setVisibleRows(4);
    CHECK(list.topRow() == 4);
    CHECK(list.index() == 7);
}
