#include <rccfrg/core/platform.hpp>

#include <doctest/doctest.h>
#include <SDL3/SDL.h>

#include <optional>
#include <string>

using rccfrg::core::fatalErrorDialogs;
using rccfrg::core::setFatalErrorDialogs;

TEST_CASE("Окно фатальной ошибки: выключается в автоматических запусках и переменной RCCFRG_NO_DIALOGS") {
    // SDL_getenv читает копию окружения SDL — её и меняет тест; прежнее значение возвращается в конце.
    SDL_Environment* env = SDL_GetEnvironment();
    REQUIRE(env != nullptr);
    std::optional<std::string> saved;
    if (const char* value = SDL_GetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS")) {
        saved = value;
    }
    SDL_UnsetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS");

    CHECK(fatalErrorDialogs()); // по умолчанию окно есть: игру запустили двойным щелчком
    setFatalErrorDialogs(false); // --steps, --frames, --screenshot…
    CHECK_FALSE(fatalErrorDialogs());
    setFatalErrorDialogs(true);
    CHECK(fatalErrorDialogs());

    // Переменная выключает окно и в обычном запуске; пустая и "0" — не выключают.
    for (const char* value : {"1", "yes"}) {
        CAPTURE(value);
        SDL_SetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS", value, true);
        CHECK_FALSE(fatalErrorDialogs());
    }
    for (const char* value : {"0", ""}) {
        CAPTURE(value);
        SDL_SetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS", value, true);
        CHECK(fatalErrorDialogs());
    }

    if (saved) {
        SDL_SetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS", saved->c_str(), true);
    } else {
        SDL_UnsetEnvironmentVariable(env, "RCCFRG_NO_DIALOGS");
    }
}
