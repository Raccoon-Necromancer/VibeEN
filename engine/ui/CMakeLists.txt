rccfrg_add_module(ui
    LAYER 3
    DEPENDS core render input audio data scene anim gameplay
    SOURCES
        src/battle_scene.cpp
        src/button_prompts.cpp
        src/controls_page.cpp
        src/letter_grid.cpp
        src/markup.cpp
        src/menu_scene.cpp
        src/message_window.cpp
        src/name_input_scene.cpp
        src/save_screens.cpp
        src/screen_base.cpp
        src/selectable_list.cpp
        src/shop_scene.cpp
        src/snapshots.cpp
        src/text_field.cpp
        src/typewriter.cpp
        src/ui_kit.cpp
        src/virtual_gamepad.cpp
        src/window_skin.cpp
    PCH ${RCCFRG_PCH_ENTT}
    TESTS
        tests/battle_layout_tests.cpp
        tests/button_prompts_tests.cpp
        tests/letter_grid_tests.cpp
        tests/list_tests.cpp
        tests/markup_tests.cpp
        tests/screen_tests.cpp
        tests/snapshot_tests.cpp
        tests/text_field_tests.cpp
        tests/typewriter_tests.cpp
        tests/virtual_gamepad_tests.cpp)

# Экраны меню и магазина на данных демо-проекта (только чтение).
if(TARGET rccfrg_ui_tests)
    target_compile_definitions(rccfrg_ui_tests PRIVATE RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo")
endif()
