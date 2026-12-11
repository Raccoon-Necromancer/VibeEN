// Сетка букв (M16b): страницы, курсор по краям, команды, прокрутка; способ ввода имени по устройству; раскладка экрана
// «Ввод имени» над экранной клавиатурой.

#include <rccfrg/data/controls.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/ui/letter_grid.hpp>
#include <rccfrg/ui/name_input.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::ui;
using input::Action;
using input::Device;
using input::Input;

namespace {

constexpr GridCommand kCommands[] = {GridCommand::Space, GridCommand::Erase, GridCommand::Page, GridCommand::Reset,
                                     GridCommand::Done};

GridStep press(Input& input, LetterGrid& grid, Action action) {
    input.injectPress(action);
    input.beginStep();
    const GridStep step = grid.update(input);
    input.beginStep(); // отпустить
    grid.update(input);
    return step;
}

// Клавиша держится steps шагов (автоповтор), затем отпускается.
void hold(Input& input, LetterGrid& grid, SDL_Scancode scancode, int steps) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.scancode = scancode;
    event.key.down = true;
    input.handleEvent(event);
    for (int i = 0; i < steps; ++i) {
        input.beginStep();
        grid.update(input);
    }
    event.type = SDL_EVENT_KEY_UP;
    event.key.down = false;
    input.handleEvent(event);
    input.beginStep();
    grid.update(input);
}

// Страница 5 колонок из 12 букв: строки по 5, 5 и 2.
data::LetterPage page(std::string label, std::string letters, int columns = 5) {
    return {.id = {}, .label = std::move(label), .columns = columns, .letters = std::move(letters)};
}

LetterGrid grid(std::vector<data::LetterPage> pages) {
    LetterGrid result;
    result.setPages(pages);
    result.setCommands(kCommands);
    result.setVisibleRows(6);
    return result;
}

} // namespace

TEST_CASE("Сетка букв: страницы делятся на графемы, пустые пропускаются, «Страница» — только у нескольких") {
    // «й» из «и» и знака краткой, флаг из двух региональных индикаторов — по одной клетке.
    LetterGrid one = grid({page("А", "аи\xCC\x86\xF0\x9F\x87\xB7\xF0\x9F\x87\xBAб"), page("пусто", "")});
    REQUIRE(one.pageCount() == 1);
    REQUIRE(one.pages()[0].letters.size() == 4);
    CHECK(one.pages()[0].letters[1] == "и\xCC\x86");
    CHECK(one.pages()[0].letters[2] == "\xF0\x9F\x87\xB7\xF0\x9F\x87\xBA");
    CHECK(one.commands().size() == 4); // без «Страницы»
    CHECK(one.letter() == "а");
    CHECK(one.rows() == 4); // строк — не меньше команд

    LetterGrid none = grid({});
    CHECK(none.pageCount() == 0);
    CHECK(none.onCommands());
    CHECK(none.command() == GridCommand::Space);
}

TEST_CASE("Сетка букв: курсор по краям — по кругу в строке через команды, по столбцу через край") {
    Input input;
    LetterGrid g = grid({page("A", "abcdefghijkl")}); // abcde / fghij / kl
    CHECK(press(input, g, Action::Up).moved); // с первой строки — на последнюю (неполную): под курсором «k»
    CHECK(g.letter() == "k");
    press(input, g, Action::Right);
    CHECK(g.letter() == "l");
    press(input, g, Action::Right); // правее строки — команды напротив неё (третья — «По умолчанию»)
    REQUIRE(g.onCommands());
    CHECK(g.command() == GridCommand::Reset);
    press(input, g, Action::Right); // с правого края — по кругу к началу строки
    CHECK(g.letter() == "k");
    press(input, g, Action::Left); // с левого края — по кругу на команды
    CHECK(g.command() == GridCommand::Reset);
    press(input, g, Action::Left); // от команд влево — последняя буква строки
    CHECK(g.letter() == "l");
    press(input, g, Action::Up);
    CHECK(g.letter() == "g");
    press(input, g, Action::Down);
    press(input, g, Action::Down); // с последней строки — на первую
    CHECK(g.letter() == "b");
    // Под курсором пусто в неполной строке — последняя буква строки.
    g.selectLetter(1, 4);
    press(input, g, Action::Down);
    CHECK(g.letter() == "l");

    // Команды: ↑/↓ — по кругу.
    g.selectCommand(GridCommand::Done);
    press(input, g, Action::Down);
    CHECK(g.command() == GridCommand::Space);
    press(input, g, Action::Up);
    CHECK(g.command() == GridCommand::Done);
    // «Меню» — курсор на «Готово».
    g.selectLetter(0, 0);
    CHECK(press(input, g, Action::Menu).moved);
    CHECK(g.command() == GridCommand::Done);
}

TEST_CASE("Сетка букв: автоповтор ведёт курсор, но не через край по кругу") {
    Input input;
    input::applyDefaultKeyBindings(input);
    LetterGrid g = grid({page("A", "abcdefghijkl")});
    // Держим → дольше задержки автоповтора: курсор доходит до конца строки и до команд, но с них не уходит.
    hold(input, g, SDL_SCANCODE_RIGHT, 24 + 6 * 8);
    REQUIRE(g.onCommands());
    CHECK(g.command() == GridCommand::Space);
    // Держим ↓ в командах: до «Готово», без перехода на первую.
    hold(input, g, SDL_SCANCODE_DOWN, 24 + 6 * 8);
    CHECK(g.command() == GridCommand::Done);
}

TEST_CASE("Сетка букв: страницы — PageUp/PageDown и «Страница» по кругу, курсор остаётся в пределах страницы") {
    Input input;
    LetterGrid g = grid({page("ABC", "abcdefghijkl"), page("123", "123", 3)});
    g.selectLetter(2, 1); // «l»
    CHECK(press(input, g, Action::PageDown).moved);
    CHECK(g.page() == 1);
    CHECK(g.letter() == "2"); // строка и колонка — в пределах новой страницы
    press(input, g, Action::PageDown);
    CHECK(g.page() == 0);
    press(input, g, Action::PageUp);
    CHECK(g.page() == 1);
    g.selectCommand(GridCommand::Page);
    const GridStep step = press(input, g, Action::Ok);
    CHECK(step.event == GridEvent::None);
    CHECK(step.moved);
    CHECK(g.page() == 0);
    CHECK(g.onCommands()); // курсор остался на «Странице»
}

TEST_CASE("Сетка букв: «действие» — буква или команда, «отмена» — стереть") {
    Input input;
    LetterGrid g = grid({page("A", "abcdefghijkl")});
    press(input, g, Action::Right);
    GridStep step = press(input, g, Action::Ok);
    CHECK(step.event == GridEvent::Letter);
    CHECK(step.letter == "b");
    CHECK(press(input, g, Action::Cancel).event == GridEvent::Erase);
    const std::pair<GridCommand, GridEvent> commands[] = {{GridCommand::Space, GridEvent::Space},
                                                          {GridCommand::Erase, GridEvent::Erase},
                                                          {GridCommand::Reset, GridEvent::Reset},
                                                          {GridCommand::Done, GridEvent::Done}};
    for (const auto& [command, event] : commands) {
        g.selectCommand(command);
        CHECK(press(input, g, Action::Ok).event == event);
    }
    LetterGrid phone;
    const data::LetterPage pages[] = {page("A", "ab")};
    phone.setPages(pages);
    const GridCommand withKeyboard[] = {GridCommand::Keyboard, GridCommand::Done};
    phone.setCommands(withKeyboard);
    phone.selectCommand(GridCommand::Keyboard);
    CHECK(press(input, phone, Action::Ok).event == GridEvent::Keyboard);
}

TEST_CASE("Сетка букв: длинная страница прокручивается за курсором, команды остаются") {
    Input input;
    LetterGrid g = grid({page("A", std::string(100, 'x'), 10)}); // 10 строк
    g.setVisibleRows(6);
    CHECK(g.rows() == 10);
    press(input, g, Action::Up); // на последнюю строку
    CHECK(g.row() == 9);
    CHECK(g.topRow() == 4);
    press(input, g, Action::Right);
    g.selectLetter(9, 9);
    press(input, g, Action::Right); // команда напротив видимой строки: шестой команды нет — последняя
    CHECK(g.command() == GridCommand::Done);
    press(input, g, Action::Left);
    CHECK(g.row() == 7); // «Готово» — четвёртая видимая строка: 4 + 3
    // Видимых строк не меньше команд (у одной страницы их четыре: без «Страницы»).
    g.setVisibleRows(2);
    CHECK(g.visibleRows() == 4);
}

TEST_CASE("Ввод имени: способ ввода по устройству") {
    // Клавиатура — набор; геймпад — сетка; экранный геймпад — сетка, на телефоне — экранная клавиатура.
    CHECK(nameInputModeFor(Device::Keyboard, false, true) == NameInputMode::Typing);
    CHECK(nameInputModeFor(Device::Keyboard, true, true) == NameInputMode::Typing);
    CHECK(nameInputModeFor(Device::Gamepad, false, true) == NameInputMode::Grid);
    CHECK(nameInputModeFor(Device::Gamepad, true, true) == NameInputMode::Grid);
    CHECK(nameInputModeFor(Device::Touch, false, true) == NameInputMode::Grid);
    CHECK(nameInputModeFor(Device::Touch, true, true) == NameInputMode::Typing);
    // Сетки нет (китайский, корейский, пустой список проекта) — всегда набор.
    CHECK(nameInputModeFor(Device::Gamepad, false, false) == NameInputMode::Typing);
}

TEST_CASE("Ввод имени: раскладка над экранной клавиатурой и сетка между кнопками экранного геймпада") {
    test::FakeRenderer renderer;
    Input input;
    const UiContext context{.input = input,
                            .text = nullptr,
                            .skin = nullptr,
                            .audio = nullptr,
                            .metrics = nullptr,
                            .icons = nullptr,
                            .sounds = {}};
    render::UiArea area;
    area.width = 1280.0f;
    area.height = 720.0f;
    const UiPainter painter(renderer, context, area);
    TextField field(8);
    NameInputView view;
    view.field = &field;

    // Без клавиатуры: окно команд под окном имени.
    NameInputLayout layout = layoutNameInput(painter, view);
    CHECK(layout.window.y == doctest::Approx(72.0f));
    CHECK(layout.commands.y > layout.window.y + layout.window.height);
    CHECK(layout.grid.width == 0.0f);

    // Клавиатура закрывает низ: окна поднимаются над ней.
    view.keyboardTop = 300.0f;
    layout = layoutNameInput(painter, view);
    CHECK(layout.commands.y + layout.commands.height <= 300.0f);
    CHECK(layout.window.y < 72.0f);
    // Высокая клавиатура: окно команд — справа от окна имени.
    view.keyboardTop = 250.0f;
    layout = layoutNameInput(painter, view);
    CHECK(layout.window.y + layout.window.height <= 250.0f);
    CHECK(layout.commands.width > 0.0f);
    CHECK(layout.commands.y == layout.window.y);
    CHECK(layout.commands.x > layout.window.x + layout.window.width);

    // Сетка — под окном имени, строки помещаются в экран.
    view.keyboardTop.reset();
    LetterGrid g = grid({*data::findBuiltinLetterPage("cyrillic"), *data::findBuiltinLetterPage("latin")});
    view.grid = &g;
    layout = layoutNameInput(painter, view);
    CHECK(layout.grid.y > layout.window.y + layout.window.height);
    CHECK(layout.grid.y + layout.grid.height <= 720.0f);
    CHECK(layout.gridRows == 6);
    CHECK(layout.grid.width == layout.window.width);
    // Экранный геймпад у низа: сетка — между крестовиной и кнопками.
    view.padGap = std::make_pair(400.0f, 1000.0f);
    layout = layoutNameInput(painter, view);
    CHECK(layout.grid.x >= 410.0f);
    CHECK(layout.grid.x + layout.grid.width <= 990.0f);
    // Полоса уже окна сетки — окно не сужается (геймпад рисуется поверх).
    view.padGap = std::make_pair(500.0f, 800.0f);
    CHECK(layoutNameInput(painter, view).grid.width == layout.window.width);
}
