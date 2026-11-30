rccfrg_add_module(ui
    LAYER 3
    DEPENDS core render input audio data scene anim gameplay
    SOURCES
        src/battle_scene.cpp
        src/markup.cpp
        src/menu_scene.cpp
        src/message_window.cpp
        src/save_screens.cpp
        src/screen_base.cpp
        src/selectable_list.cpp
        src/shop_scene.cpp
        src/typewriter.cpp
        src/ui_kit.cpp
        src/window_skin.cpp
    TESTS
        tests/battle_layout_tests.cpp
        tests/list_tests.cpp
        tests/markup_tests.cpp
        tests/typewriter_tests.cpp)
