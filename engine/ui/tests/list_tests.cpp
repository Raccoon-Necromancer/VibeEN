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
    g.dragThreshold = 12.0f;
    return g;
}

SDL_Event finger(SDL_EventType type, float x, float y) {
    SDL_Event event{};
    event.type = type;
    event.tfinger.touchID = 7;
    event.tfinger.fingerID = 1;
    // Окно 1000×1000: нормированные координаты × 1000 = пиксели.
    event.tfinger.x = x / 1000.0f;
    event.tfinger.y = y / 1000.0f;
    return event;
}

ListResult press(Input& input, SelectableList& list, Action action) {
    input.injectPress(action);
    input.beginStep();
    const ListResult result = list.update(input, geometry());
    input.beginStep(); // отпустить
    list.update(input, geometry());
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
        list.update(input, geometry());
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

TEST_CASE("Список: тап выбирает и подтверждает, свайп прокручивает") {
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(12);

    // Тап по третьей видимой строке (y 130…170).
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    ListResult result = list.update(input, geometry());
    CHECK(result.event == ListEvent::Ok);
    CHECK(result.touch);
    CHECK(list.index() == 2);

    // Мимо пунктов — ничего.
    input.injectTap(50.0f, 145.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None);

    // Свайп вверх на 3 строки: список уезжает к концу, Ok нет.
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 200.0f, 230.0f));
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None);
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 200.0f, 110.0f));
    input.beginStep();
    result = list.update(input, geometry());
    CHECK(result.scrolled);
    CHECK(list.topRow() == 3);
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 200.0f, 110.0f));
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None);
    CHECK(list.topRow() == 3);

    // Дрожание пальца меньше порога — всё ещё тап.
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 200.0f, 60.0f));
    input.beginStep();
    list.update(input, geometry());
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 205.0f, 66.0f));
    input.beginStep();
    list.update(input, geometry());
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 205.0f, 66.0f));
    input.beginStep();
    result = list.update(input, geometry());
    CHECK(result.event == ListEvent::Ok);
    CHECK(list.index() == 3); // верхняя видимая строка
}

TEST_CASE("Список: колесо прокручивает, курсор остаётся среди видимых") {
    Input input;
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(12);
    input.injectWheel(200.0f, 100.0f, -3.0f); // к себе — вниз
    input.beginStep();
    ListResult result = list.update(input, geometry());
    CHECK(result.scrolled);
    CHECK(list.topRow() == 3);
    CHECK(list.index() >= 3); // курсор подтянулся в видимую часть
    input.injectWheel(200.0f, 100.0f, 10.0f);
    input.beginStep();
    list.update(input, geometry());
    CHECK(list.topRow() == 0);
    // Колесо мимо списка ничего не делает.
    input.injectWheel(20.0f, 20.0f, -3.0f);
    input.beginStep();
    list.update(input, geometry());
    CHECK(list.topRow() == 0);
}

TEST_CASE("Список: прямоугольник и пункт под точкой") {
    SelectableList list;
    list.setColumns(2);
    list.setVisibleRows(5);
    list.setCount(3);
    const ListGeometry g = geometry();
    CHECK(list.itemAt(g, 260.0f, 60.0f) == 1);
    CHECK(list.itemAt(g, 260.0f, 100.0f) == std::nullopt); // под пунктом 1 пусто (пункт 3 нет)
    CHECK(list.itemAt(g, 110.0f, 100.0f) == 2);
    const auto rect = list.itemRect(g, 1);
    REQUIRE(rect);
    CHECK(rect->x == doctest::Approx(250.0f));
    CHECK(rect->width == doctest::Approx(150.0f));
}

TEST_CASE("Список: наведение мышью — только когда мышь сдвинулась") {
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.which = 1;
    motion.motion.x = 200.0f;
    motion.motion.y = 145.0f; // третья строка
    input.handleEvent(motion);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(8);
    input.beginStep();
    list.update(input, geometry());
    CHECK(list.index() == 0); // мышь стояла там до открытия списка
    motion.motion.y = 185.0f; // четвёртая строка
    input.handleEvent(motion);
    input.beginStep();
    CHECK(list.update(input, geometry()).moved);
    CHECK(list.index() == 3);
}

TEST_CASE("Список: двойной тап — первый выделяет, второй выбирает") {
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(8);
    list.setTapToConfirm(true);

    // Курсор на первом пункте, но тап по нему без выделения — только выделение.
    input.injectTap(200.0f, 60.0f);
    input.beginStep();
    ListResult result = list.update(input, geometry());
    CHECK(result.tapped);
    CHECK(result.event == ListEvent::None);
    input.injectTap(200.0f, 60.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);

    // Тап по другому пункту — выделение, повторный — выбор.
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    result = list.update(input, geometry());
    CHECK(result.moved);
    CHECK(result.event == ListEvent::None);
    CHECK(list.index() == 2);
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    result = list.update(input, geometry());
    CHECK(result.event == ListEvent::Ok);
    CHECK(result.touch);
    // Выделенный остаётся выделенным: ещё тап — снова Ok (вторая морковка тому же персонажу).
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);

    // Список терял фокус — выделять заново.
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    list.update(input, geometry());
    input.beginStep();
    list.update(input, geometry(), false);
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None);
}

TEST_CASE("Список: скрытый курсор показывают клавиша или тап") {
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(3);
    list.hideCursor();
    CHECK(press(input, list, Action::Ok).event == ListEvent::None); // только показал курсор
    CHECK_FALSE(list.cursorHidden());
    CHECK(press(input, list, Action::Ok).event == ListEvent::Ok);

    list.hideCursor();
    input.injectTap(200.0f, 100.0f); // второй пункт
    input.beginStep();
    const ListResult result = list.update(input, geometry());
    CHECK(result.event == ListEvent::Ok);
    CHECK_FALSE(list.cursorHidden());
    CHECK(list.index() == 1);
}

TEST_CASE("Список: прокрутку свайпом не отменяет повторная раскладка") {
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(12);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 200.0f, 230.0f));
    input.beginStep();
    list.update(input, geometry());
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 200.0f, 110.0f));
    input.beginStep();
    list.update(input, geometry());
    // Экран раскладывает окно каждый кадр — и возвращает курсор через restoreIndex (M7a: setIndex
    // прокручивал к курсору, и свайп отменялся каждый кадр).
    list.setVisibleRows(5);
    list.setCount(12);
    list.restoreIndex(list.index());
    CHECK(list.topRow() == 3);
    CHECK(list.index() == 0); // курсор остался на месте, он просто не виден

    CHECK(list.scrollBy(5));
    CHECK(list.topRow() == 7);
    CHECK(list.index() == 7); // курсор подтянулся в видимую часть
    CHECK_FALSE(list.scrollBy(1));
    CHECK(list.scrollBy(-10));
    CHECK(list.topRow() == 0);
    CHECK(list.index() == 4);
}

TEST_CASE("Список: новый список (setIndex экрана) начинает двойной тап заново") {
    // M7a: выделение первым тапом пережило смену списка — в бою навык №2, выбранный одним
    // персонажем, у следующего применялся с первого тапа, без описания.
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(8);
    list.setTapToConfirm(true);
    input.injectTap(200.0f, 145.0f); // пункт 2 — выделить
    input.beginStep();
    list.update(input, geometry());
    input.injectTap(200.0f, 145.0f); // и подтвердить
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);

    list.setIndex(0); // ход другого персонажа: список навыков открыт заново
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None); // только выделение
    CHECK(list.index() == 2);
    // Раскладка экрана (restoreIndex) выделение не сбрасывает: второй тап — Ok.
    list.restoreIndex(list.index());
    input.injectTap(200.0f, 145.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);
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

TEST_CASE("Список: пунктов стало больше или меньше — двойной тап начинается заново") {
    // M7a: последняя штука вещи кончилась, следующие сдвинулись вверх, а выделение первым тапом
    // осталось на номере строки — и один тап по ней сразу применял вещь, которую не выбирали.
    Input input;
    input.setWindowMetrics(1000, 1000, 1.0f);
    SelectableList list;
    list.setVisibleRows(5);
    list.setCount(3);
    list.setTapToConfirm(true);
    input.injectTap(200.0f, 60.0f); // пункт 0 — выделить
    input.beginStep();
    list.update(input, geometry());
    input.injectTap(200.0f, 60.0f); // и подтвердить
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);

    list.setCount(2); // пункт 0 кончился: на его месте следующий
    input.injectTap(200.0f, 60.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None); // только выделение
    // Раскладка с тем же числом пунктов выделение не трогает: второй тап — Ok.
    list.setCount(2);
    input.injectTap(200.0f, 60.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::Ok);

    list.setCount(4); // пункты добавились — тоже заново
    input.injectTap(200.0f, 60.0f);
    input.beginStep();
    CHECK(list.update(input, geometry()).event == ListEvent::None);
}
