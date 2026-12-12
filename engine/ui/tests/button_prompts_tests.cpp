// Значки подсказок кнопок (M16e): вид по устройству и настройке, значок действия по раскладке, свой лист, рисование.

#include <rccfrg/test/fake_renderer.hpp>
#include <rccfrg/ui/button_prompts.hpp>

#include <doctest/doctest.h>

#include <cstddef>

using namespace rccfrg;
using data::ButtonHints;
using input::Action;
using input::actionId;
using input::Device;
using input::GamepadFamily;
using ui::PromptIcon;
using ui::PromptMark;
using ui::PromptShape;
using ui::PromptStyle;

TEST_CASE("подсказки кнопок: вид значков — по устройству, семейству геймпада и настройке игрока") {
    using ui::promptStyle;
    CHECK(promptStyle(ButtonHints::Auto, Device::Keyboard, GamepadFamily::Xbox) == PromptStyle::Keyboard);
    CHECK(promptStyle(ButtonHints::Auto, Device::Touch, GamepadFamily::Xbox) == PromptStyle::Touch);
    CHECK(promptStyle(ButtonHints::Auto, Device::Gamepad, GamepadFamily::Xbox) == PromptStyle::Xbox);
    CHECK(promptStyle(ButtonHints::Auto, Device::Gamepad, GamepadFamily::PlayStation) == PromptStyle::PlayStation);
    CHECK(promptStyle(ButtonHints::Auto, Device::Gamepad, GamepadFamily::Nintendo) == PromptStyle::Nintendo);
    CHECK(promptStyle(ButtonHints::Auto, Device::Gamepad, GamepadFamily::Generic) == PromptStyle::Generic);
    // «Скрыть» прячет строку подсказок, а значки в тексте — как «авто».
    CHECK(promptStyle(ButtonHints::Hidden, Device::Gamepad, GamepadFamily::PlayStation) == PromptStyle::PlayStation);
    // Выбранные игроком — всегда эти.
    CHECK(promptStyle(ButtonHints::Keyboard, Device::Gamepad, GamepadFamily::Xbox) == PromptStyle::Keyboard);
    CHECK(promptStyle(ButtonHints::PlayStation, Device::Keyboard, GamepadFamily::Xbox) == PromptStyle::PlayStation);
    CHECK(promptStyle(ButtonHints::Nintendo, Device::Touch, GamepadFamily::Xbox) == PromptStyle::Nintendo);
    CHECK(promptStyle(ButtonHints::Xbox, Device::Gamepad, GamepadFamily::Nintendo) == PromptStyle::Xbox);

    ui::ButtonPrompts prompts;
    CHECK(prompts.barVisible());
    prompts.setHints(ButtonHints::Hidden);
    CHECK_FALSE(prompts.barVisible());
    input::Input in;
    in.setLastGamepadType(SDL_GAMEPAD_TYPE_PS4);
    in.injectPress(Action::Ok, Device::Gamepad);
    in.beginStep();
    CHECK(prompts.style(in) == PromptStyle::PlayStation);
}

TEST_CASE("подсказки кнопок: клавиатура — первая клавиша раскладки с подписью по раскладке, стрелки — знаком") {
    const input::Bindings bindings;
    const auto key = [&](Action action) { return ui::actionIcon(PromptStyle::Keyboard, actionId(action), bindings); };
    CHECK(key(Action::Ok).shape == PromptShape::Keycap);
    CHECK(key(Action::Ok).label == "Space");
    CHECK(key(Action::Cancel).label == "X");
    CHECK(key(Action::Menu).label == "Tab");
    CHECK(key(Action::Dash).label == "Shift"); // «Left Shift» — короче
    CHECK(key(Action::PageUp).label == "Q");
    CHECK(key(Action::Up).label == "W");
    CHECK(ui::promptKeyLabel(SDL_SCANCODE_PAGEDOWN) == "PgDn");
    CHECK(ui::promptKeyLabel(SDL_SCANCODE_RCTRL) == "Ctrl");

    // Переназначенная клавиша — на значке.
    input::Bindings custom;
    REQUIRE(custom.setKey(actionId(Action::Ok), 0, SDL_SCANCODE_F));
    CHECK(ui::actionIcon(PromptStyle::Keyboard, actionId(Action::Ok), custom).label == "F");
    // Одна клавиша — она.
    input::Bindings second;
    const SDL_Scancode onlyZ[] = {SDL_SCANCODE_Z};
    REQUIRE(second.assignKeys(actionId(Action::Ok), onlyZ));
    CHECK(ui::actionIcon(PromptStyle::Keyboard, actionId(Action::Ok), second).label == "Z");
    // Ни одной — системная: Enter.
    REQUIRE(second.assignKeys(actionId(Action::Ok), {}));
    CHECK(ui::actionIcon(PromptStyle::Keyboard, actionId(Action::Ok), second).label == "Enter");

    // Стрелка — знаком на клавише, без подписи.
    const PromptIcon arrow = ui::keyIcon(SDL_SCANCODE_LEFT);
    CHECK(arrow.shape == PromptShape::Keycap);
    CHECK(arrow.mark == PromptMark::ArrowLeft);
    CHECK(arrow.label.empty());
    CHECK(arrow.sheetRow == ui::kPromptRowKeyboard);
    CHECK(arrow.sheetColumn == 4);

    // Действие плагина без клавиш — значка нет.
    const input::Bindings withPlugin(input::kActionCount + 1);
    CHECK(ui::actionIcon(PromptStyle::Keyboard, static_cast<input::ActionId>(input::kActionCount), withPlugin).empty());
    CHECK(ui::actionIcon(PromptStyle::Keyboard, 63, withPlugin).empty()); // нет такого действия
}

TEST_CASE("подсказки кнопок: геймпады — буквы и знаки по семейству и положению кнопки") {
    const input::Bindings bindings;
    const auto icon = [&](PromptStyle style, Action action) {
        return ui::actionIcon(style, actionId(action), bindings);
    };
    // «Действие» — нижняя кнопка: Xbox A, PlayStation ✕, Nintendo B, общий — точка снизу.
    CHECK(icon(PromptStyle::Xbox, Action::Ok).mark == PromptMark::A);
    CHECK(icon(PromptStyle::PlayStation, Action::Ok).mark == PromptMark::PsCross);
    CHECK(icon(PromptStyle::Nintendo, Action::Ok).mark == PromptMark::B);
    CHECK(icon(PromptStyle::Generic, Action::Ok).mark == PromptMark::DotSouth);
    // «Отмена» — правая: B, ○, A.
    CHECK(icon(PromptStyle::Xbox, Action::Cancel).mark == PromptMark::B);
    CHECK(icon(PromptStyle::PlayStation, Action::Cancel).mark == PromptMark::PsCircle);
    CHECK(icon(PromptStyle::Nintendo, Action::Cancel).mark == PromptMark::A);
    // «Меню» — верхняя (Y, △, X), «бег» — левая (X, □, Y).
    CHECK(icon(PromptStyle::Xbox, Action::Menu).mark == PromptMark::Y);
    CHECK(icon(PromptStyle::PlayStation, Action::Menu).mark == PromptMark::PsTriangle);
    CHECK(icon(PromptStyle::Nintendo, Action::Menu).mark == PromptMark::X);
    CHECK(icon(PromptStyle::Nintendo, Action::Dash).mark == PromptMark::Y);
    CHECK(icon(PromptStyle::PlayStation, Action::Dash).mark == PromptMark::PsSquare);
    // Плечевые — «таблетки» с подписью семейства.
    CHECK(icon(PromptStyle::Xbox, Action::PageUp).shape == PromptShape::Pill);
    CHECK(icon(PromptStyle::Xbox, Action::PageUp).label == "LB");
    CHECK(icon(PromptStyle::PlayStation, Action::PageDown).label == "R1");
    CHECK(icon(PromptStyle::Nintendo, Action::PageUp).label == "L");
    CHECK(icon(PromptStyle::Generic, Action::PageDown).label == "R1");
    // Направления — системная крестовина.
    CHECK(icon(PromptStyle::Xbox, Action::Up).shape == PromptShape::Dpad);
    CHECK(icon(PromptStyle::Xbox, Action::Up).mark == PromptMark::ArrowUp);
    CHECK(icon(PromptStyle::Nintendo, Action::Left).mark == PromptMark::ArrowLeft);
    // Start и Back: Xbox — знаки ≡ и View, Nintendo — + и −, PlayStation — подписи.
    CHECK(ui::buttonIcon(PromptStyle::Xbox, SDL_GAMEPAD_BUTTON_START).mark == PromptMark::Lines);
    CHECK(ui::buttonIcon(PromptStyle::Xbox, SDL_GAMEPAD_BUTTON_BACK).mark == PromptMark::View);
    CHECK(ui::buttonIcon(PromptStyle::Nintendo, SDL_GAMEPAD_BUTTON_START).mark == PromptMark::Plus);
    CHECK(ui::buttonIcon(PromptStyle::Nintendo, SDL_GAMEPAD_BUTTON_BACK).mark == PromptMark::Minus);
    CHECK(ui::buttonIcon(PromptStyle::PlayStation, SDL_GAMEPAD_BUTTON_START).label == "Options");
    CHECK(ui::buttonIcon(PromptStyle::Nintendo, input::kRightTrigger).label == "ZR");
    // Переназначенная кнопка — на значке.
    input::Bindings custom;
    REQUIRE(custom.setButton(actionId(Action::Ok), SDL_GAMEPAD_BUTTON_NORTH));
    CHECK(ui::actionIcon(PromptStyle::Xbox, actionId(Action::Ok), custom).mark == PromptMark::Y);
    CHECK(ui::actionIcon(PromptStyle::Xbox, actionId(Action::Menu), custom).mark == PromptMark::A); // обмен
    // Клетка листа — строка семейства, столбец кнопки.
    const PromptIcon south = icon(PromptStyle::PlayStation, Action::Ok);
    CHECK(south.sheetRow == ui::kPromptRowPlayStation);
    CHECK(south.sheetColumn == 0);
    CHECK(ui::buttonIcon(PromptStyle::Generic, SDL_GAMEPAD_BUTTON_DPAD_LEFT).sheetColumn ==
          ui::promptSheetColumns() - 1);
}

TEST_CASE("подсказки кнопок: экранный геймпад — его кнопки, у листания значка нет") {
    const input::Bindings bindings;
    const auto icon = [&](Action action) { return ui::actionIcon(PromptStyle::Touch, actionId(action), bindings); };
    CHECK(icon(Action::Ok).shape == PromptShape::TouchDisc);
    CHECK(icon(Action::Ok).mark == PromptMark::Check);
    CHECK(icon(Action::Cancel).mark == PromptMark::Cross);
    CHECK(icon(Action::Dash).mark == PromptMark::Dash);
    CHECK(icon(Action::Menu).mark == PromptMark::Lines);
    CHECK(icon(Action::Down).shape == PromptShape::TouchDpad);
    CHECK(icon(Action::Down).mark == PromptMark::ArrowDown);
    CHECK(icon(Action::PageUp).empty());
    CHECK(icon(Action::Debug).empty());
}

TEST_CASE("подсказки кнопок: свой лист — занятые клетки заменяют значки движка") {
    const int cell = 4;
    render::Image sheet;
    sheet.width = ui::promptSheetColumns() * cell;
    sheet.height = ui::kPromptSheetRows * cell;
    sheet.pixels.assign(static_cast<std::size_t>(sheet.width * sheet.height) * 4u, 0);
    // Один непрозрачный пиксель — в клетке «✕» PlayStation (строка 1, столбец 0).
    const int x = 2;
    const int y = ui::kPromptRowPlayStation * cell + 1;
    sheet.pixels[(static_cast<std::size_t>(y * sheet.width + x)) * 4u + 3u] = 255;
    const std::vector<std::uint8_t> filled = ui::promptSheetFilled(sheet, cell);
    REQUIRE(filled.size() == static_cast<std::size_t>(ui::promptSheetColumns() * ui::kPromptSheetRows));
    CHECK(filled[static_cast<std::size_t>(ui::kPromptRowPlayStation * ui::promptSheetColumns())] == 1);
    CHECK(std::count(filled.begin(), filled.end(), 1) == 1);
    // Картинка меньше листа — клетки за краем пустые.
    render::Image small = sheet;
    small.width = cell;
    small.height = cell;
    small.pixels.assign(static_cast<std::size_t>(cell * cell) * 4u, 255);
    const std::vector<std::uint8_t> partial = ui::promptSheetFilled(small, cell);
    CHECK(partial[0] == 1);
    CHECK(std::count(partial.begin(), partial.end(), 1) == 1);

    test::FakeRenderer renderer(640, 360, true); // живёт дольше значков: они удаляют свою текстуру
    ui::ButtonPrompts prompts;
    const input::Bindings bindings;
    // Без листа клетки у значка нет.
    CHECK(prompts.icon(PromptStyle::PlayStation, actionId(Action::Ok), bindings).sheetRow == -1);
    prompts.setSheet(render::Texture{7, sheet.width, sheet.height}, cell, filled);
    CHECK(prompts.hasSheet());
    const PromptIcon fromSheet = prompts.icon(PromptStyle::PlayStation, actionId(Action::Ok), bindings);
    CHECK(fromSheet.sheetRow == ui::kPromptRowPlayStation);
    CHECK(fromSheet.sheetColumn == 0);
    // Пустая клетка — значок движка.
    CHECK(prompts.icon(PromptStyle::Xbox, actionId(Action::Ok), bindings).sheetRow == -1);

    // Значок из листа — спрайтом его клетки.
    REQUIRE(renderer.beginFrame({}));
    renderer.beginUi();
    renderer.sprites.clear();
    prompts.draw(renderer, nullptr, fromSheet, {10.0f, 10.0f, 32.0f, 32.0f});
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].texture == 7u);
    CHECK(renderer.sprites[0].source.y == doctest::Approx(static_cast<float>(ui::kPromptRowPlayStation * cell)));
}

TEST_CASE("подсказки кнопок: поле расстояний, ширина и рисование значка движка") {
    const ui::PromptArt art = ui::makePromptArt();
    REQUIRE(art.width > 0);
    REQUIRE(art.field.size() == static_cast<std::size_t>(art.width * art.height));
    // Клетка 0 — круг: в середине — внутри (поле больше контура), в углу — снаружи.
    const auto at = [&](int x, int y) {
        return art
            .field[static_cast<std::size_t>(y) * static_cast<std::size_t>(art.width) + static_cast<std::size_t>(x)];
    };
    CHECK(at(art.cell / 2, art.cell / 2) > 200);
    CHECK(at(0, 0) < 40);

    test::FakeRenderer renderer(640, 360, true);
    ui::ButtonPrompts prompts;
    const PromptIcon disc = ui::buttonIcon(PromptStyle::Xbox, SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(prompts.width(disc, 30.0f, nullptr) == doctest::Approx(30.0f));
    CHECK(prompts.width({}, 30.0f, nullptr) == doctest::Approx(0.0f));
    // Клавиша без шрифта — квадратная.
    CHECK(prompts.width(ui::keyIcon(SDL_SCANCODE_SPACE), 30.0f, nullptr) == doctest::Approx(30.0f));

    REQUIRE(renderer.beginFrame({}));
    renderer.beginUi();
    renderer.sprites.clear();
    prompts.draw(renderer, nullptr, disc, {10.0f, 10.0f, 30.0f, 30.0f});
    // Ободок, круг и буква — три спрайта поля расстояний.
    REQUIRE(renderer.sprites.size() == 3);
    for (const auto& sprite : renderer.sprites) {
        CHECK(sprite.sdfEdge > 0.0f);
    }
    // Растянутая клавиша — по три части на слой.
    renderer.sprites.clear();
    prompts.draw(renderer, nullptr, ui::keyIcon(SDL_SCANCODE_SPACE), {10.0f, 10.0f, 80.0f, 30.0f});
    CHECK(renderer.sprites.size() == 6);
}
