rccfrg_add_module(ui
    LAYER 3
    DEPENDS core render input audio data gameplay
    SOURCES
        src/markup.cpp
        src/message_window.cpp
        src/typewriter.cpp
        src/window_skin.cpp
    TESTS
        tests/markup_tests.cpp
        tests/typewriter_tests.cpp)
