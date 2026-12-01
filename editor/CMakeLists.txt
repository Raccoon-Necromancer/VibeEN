# Редактор rccfrg-editor (модуль 10, слой L4): только Windows и Linux.
#
# rccfrg_editor_core — часть без окна и GPU (проект, история правок, операции над картами):
# её проверяют модульные тесты. rccfrg-editor — программа: окно, Dear ImGui поверх рендера движка,
# панели редактора карт, плейтест.

rccfrg_add_module(editor_core
    LAYER 4
    DEPENDS core data ai gameplay script
    SOURCES
        src/core/command_list.cpp
        src/core/command_table.cpp
        src/core/battle_documents.cpp
        src/core/database_documents.cpp
        src/core/event_documents.cpp
        src/core/formula_check.cpp
        src/core/history.cpp
        src/core/json_utils.cpp
        src/core/map_documents.cpp
        src/core/migrations.cpp
        src/core/plugin_documents.cpp
        src/core/project.cpp
        src/core/references.cpp
        src/core/tile_ops.cpp
        src/core/tileset_documents.cpp
    TESTS
        tests/autotile_editor_tests.cpp
        tests/battle_editor_tests.cpp
        tests/database_editor_tests.cpp
        tests/editor_core_tests.cpp
        tests/event_editor_tests.cpp
        tests/formula_check_tests.cpp
        tests/plugin_editor_tests.cpp)

if(TARGET rccfrg_editor_core_tests)
    target_compile_definitions(rccfrg_editor_core_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_PLUGIN_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-template"
        RCCFRG_API_DTS="${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts")
endif()

add_executable(rccfrg_editor
    src/app/animation_panel.cpp
    src/app/asset_widgets.cpp
    src/app/autotile_panel.cpp
    src/app/battle_fields.cpp
    src/app/check_panel.cpp
    src/app/command_editor.cpp
    src/app/command_forms.cpp
    src/app/common_events.cpp
    src/app/console.cpp
    src/app/database_fields.cpp
    src/app/database_panel.cpp
    src/app/editor_app.cpp
    src/app/event_panel.cpp
    src/app/imgui_backend.cpp
    src/app/key_focus.cpp
    src/app/main.cpp
    src/app/map_events.cpp
    src/app/map_view.cpp
    src/app/message_preview.cpp
    src/app/migration.cpp
    src/app/panels.cpp
    src/app/playtest.cpp
    src/app/plugins_panel.cpp
    src/app/settings.cpp
    src/app/strings_panel.cpp
    src/app/terms.cpp
    src/app/test_battle.cpp
    src/app/tile_images.cpp
    src/app/tileset_panel.cpp
    src/app/troop_panel.cpp)
# Рядом с плеером: плейтест запускает rccfrg-player из той же папки.
set_target_properties(rccfrg_editor PROPERTIES
    OUTPUT_NAME rccfrg-editor
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/player)
# Значки (решение 2 плана M6): res/editor_icon.png.inc — значок окна (Linux), res/editor.rc — значок
# .exe и окна на Windows. Делает их tools/make_app_icons.py из appicons/.
target_include_directories(rccfrg_editor PRIVATE src/app res)
if(WIN32)
    set(RCCFRG_EDITOR_ICON "${PROJECT_SOURCE_DIR}/appicons/EditorIconWindows.ico")
    configure_file(res/editor.rc.in ${CMAKE_CURRENT_BINARY_DIR}/editor.rc @ONLY)
    target_sources(rccfrg_editor PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/editor.rc)
endif()
target_link_libraries(rccfrg_editor PRIVATE
    rccfrg::editor_core rccfrg::core rccfrg::render rccfrg::data rccfrg::anim rccfrg::physics rccfrg::gameplay
    rccfrg::input rccfrg::ui rccfrg::audio rccfrg::imgui)
target_compile_features(rccfrg_editor PRIVATE cxx_std_20)
rccfrg_set_warnings(rccfrg_editor)

# Ресурсы редактора — в папку editor/ рядом с программой: термины интерфейса (lang/), шрифт
# (Inter из демо-проекта), шаблон нового проекта (template/ и графика демо) и шаблон нового плагина
# (plugin-template/ и описание API engine/script/rccfrg.d.ts).
add_custom_command(TARGET rccfrg_editor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:rccfrg_editor>/editor
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lang $<TARGET_FILE_DIR:rccfrg_editor>/editor/lang
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/template $<TARGET_FILE_DIR:rccfrg_editor>/editor/template
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/plugin-template
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template/rccfrg.d.ts
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/fonts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/fonts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/tilesets
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/characters
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/fonts/Inter-Regular.ttf
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/fonts/Inter-Regular.ttf
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/fonts/Inter-Regular.ttf
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/fonts/OFL.txt
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/fonts/
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/tilesets/field.png
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/tilesets/field.png
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/characters/hero.png
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/characters/hero.meta.json
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/characters/
    COMMENT "Ресурсы редактора и шаблон проекта")
