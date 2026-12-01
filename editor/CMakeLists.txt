# Редактор rccfrg-editor (модуль 10, слой L4): только Windows и Linux.
#
# rccfrg_editor_core — часть без окна и GPU (проект, история правок, операции над картами):
# её проверяют модульные тесты. rccfrg-editor — программа: окно, Dear ImGui поверх рендера движка,
# панели редактора карт, плейтест.

rccfrg_add_module(editor_core
    LAYER 4
    DEPENDS core data ai gameplay script
    SOURCES
        src/core/assets.cpp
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
        src/core/profile_log.cpp
        src/core/project.cpp
        src/core/references.cpp
        src/core/tile_ops.cpp
        src/core/tileset_documents.cpp
    TESTS
        tests/assets_editor_tests.cpp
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
        RCCFRG_EDITOR_PLUGIN_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/editor-plugin-template"
        RCCFRG_API_DTS="${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts")
endif()

# Плагины редактора (план M6f, ADR-0005): среда WebAssembly (wasmtime), API плагинов, хост — отдельная
# библиотека, чтобы wasmtime не попадал в консольный сборщик rccfrg-build.
rccfrg_add_module(editor_plugins
    LAYER 4
    DEPENDS editor_core
    SOURCES
        src/plugins/editor_plugin_api.cpp
        src/plugins/editor_plugin_host.cpp
        src/plugins/plugin_build.cpp
        src/plugins/wasm_runtime.cpp
    PRIVATE_LIBS
        rccfrg::wasmtime
    TESTS
        tests/editor_plugin_host_tests.cpp
        tests/wasm_runtime_tests.cpp
    TESTS_NO_SIGNALS)

# wasmtime.dll (Windows) — рядом с программой и тестами.
function(rccfrg_copy_wasmtime target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:rccfrg_wasmtime> $<TARGET_FILE_DIR:${target}>
            COMMENT "wasmtime.dll рядом с ${target}")
    endif()
endfunction()
if(TARGET rccfrg_editor_plugins_tests)
    rccfrg_copy_wasmtime(rccfrg_editor_plugins_tests)
    target_compile_definitions(rccfrg_editor_plugins_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_PLUGIN_SDK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-sdk")
endif()

# Сборка игры (план M6d): конвейер — библиотека rccfrg_build (её проверяют тесты), консольный
# сборщик rccfrg-build — рядом с редактором (окно «Собрать игру…» запускает его отдельным процессом).
rccfrg_add_module(build
    LAYER 4
    DEPENDS core data render gameplay script
    SOURCES
        src/build/android_tools.cpp
        src/build/arsc.cpp
        src/build/axml.cpp
        src/build/icons.cpp
        src/build/licenses.cpp
        src/build/pe_resources.cpp
        src/build/pipeline.cpp
        src/build/string_pool.cpp
        src/build/zip.cpp
    PRIVATE_LIBS
        rccfrg::stb # распаковка deflate (манифест шаблона APK)
    TESTS
        tests/build_tests.cpp)

if(TARGET rccfrg_build_tests)
    target_compile_definitions(rccfrg_build_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_BUILD_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
endif()

add_executable(rccfrg_build_cli src/build_cli/main.cpp)
set_target_properties(rccfrg_build_cli PROPERTIES
    OUTPUT_NAME rccfrg-build
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/player)
target_link_libraries(rccfrg_build_cli PRIVATE rccfrg::build)
target_compile_features(rccfrg_build_cli PRIVATE cxx_std_20)
rccfrg_set_warnings(rccfrg_build_cli)

# Лицензии библиотек, которые входят в плеер: тексты — из исходников библиотек (FetchContent), рядом —
# packaging/licenses/README.md. Сборщик кладёт их в licenses/engine/ собранной игры (решение 3 плана M6d).
set(RCCFRG_ENGINE_LICENSES
    "SDL3-LICENSE.txt|${sdl3_SOURCE_DIR}/LICENSE.txt"
    "Vulkan-Headers-LICENSE.md|${vulkan_headers_SOURCE_DIR}/LICENSE.md"
    "volk-LICENSE.md|${volk_SOURCE_DIR}/LICENSE.md"
    "VulkanMemoryAllocator-LICENSE.txt|${vma_SOURCE_DIR}/LICENSE.txt"
    "stb-LICENSE.txt|${stb_SOURCE_DIR}/LICENSE"
    "FreeType-LICENSE.txt|${freetype_SOURCE_DIR}/LICENSE.TXT"
    "FreeType-FTL.txt|${freetype_SOURCE_DIR}/docs/FTL.TXT"
    "HarfBuzz-COPYING.txt|${harfbuzz_SOURCE_DIR}/COPYING"
    "miniaudio-LICENSE.txt|${miniaudio_SOURCE_DIR}/LICENSE"
    "QuickJS-ng-LICENSE.txt|${quickjs_SOURCE_DIR}/LICENSE"
    "zstd-LICENSE.txt|${zstd_SOURCE_DIR}/LICENSE"
    "nlohmann-json-LICENSE.txt|${nlohmann_json_SOURCE_DIR}/LICENSE.MIT"
    "EnTT-LICENSE.txt|${entt_SOURCE_DIR}/LICENSE")
set(RCCFRG_LICENSE_COMMANDS)
foreach(entry IN LISTS RCCFRG_ENGINE_LICENSES)
    string(REPLACE "|" ";" pair "${entry}")
    list(GET pair 0 license_name)
    list(GET pair 1 license_source)
    list(APPEND RCCFRG_LICENSE_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E copy ${license_source} $<TARGET_FILE_DIR:rccfrg_editor>/editor/licenses/${license_name})
endforeach()

add_executable(rccfrg_editor
    src/app/animation_panel.cpp
    src/app/asset_widgets.cpp
    src/app/assets_panel.cpp
    src/app/autotile_panel.cpp
    src/app/battle_fields.cpp
    src/app/build_runner.cpp
    src/app/build_window.cpp
    src/app/check_panel.cpp
    src/app/command_editor.cpp
    src/app/command_forms.cpp
    src/app/common_events.cpp
    src/app/console.cpp
    src/app/database_fields.cpp
    src/app/database_panel.cpp
    src/app/editor_app.cpp
    src/app/editor_plugins_ui.cpp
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
    src/app/profiler_panel.cpp
    src/app/settings.cpp
    src/app/sheet_form.cpp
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
    rccfrg::editor_core rccfrg::editor_plugins rccfrg::build rccfrg::core rccfrg::render rccfrg::data rccfrg::anim rccfrg::physics rccfrg::gameplay
    rccfrg::input rccfrg::ui rccfrg::audio rccfrg::imgui)
target_compile_features(rccfrg_editor PRIVATE cxx_std_20)
rccfrg_set_warnings(rccfrg_editor)

# Окно «Собрать игру…» запускает rccfrg-build из той же папки.
add_dependencies(rccfrg_editor rccfrg_build_cli)
rccfrg_copy_wasmtime(rccfrg_editor)

# Ресурсы редактора — в папку editor/ рядом с программой: термины интерфейса (lang/), шрифт
# (Inter из демо-проекта), шаблон нового проекта (template/ и графика демо), шаблон нового плагина
# (plugin-template/ и описание API engine/script/rccfrg.d.ts; плагина редактора — editor-plugin-template/),
# SDK плагинов редактора (plugin-sdk/ и nlohmann/json.hpp — план M6f), лицензии библиотек движка (licenses/) и
# значок плеера для Linux-игры без своего значка (players/player-icon.png). Плееры других ОС и шаблон
# APK (players/windows, players/linux, players/android) кладёт в пакет редактора CI.
add_custom_command(TARGET rccfrg_editor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:rccfrg_editor>/editor
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lang $<TARGET_FILE_DIR:rccfrg_editor>/editor/lang
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/template $<TARGET_FILE_DIR:rccfrg_editor>/editor/template
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/plugin-template
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template/rccfrg.d.ts
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/editor-plugin-template
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/editor-plugin-template
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/plugin-sdk
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-sdk
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-sdk/include/nlohmann
    COMMAND ${CMAKE_COMMAND} -E copy
        ${nlohmann_json_SOURCE_DIR}/single_include/nlohmann/json.hpp
        ${nlohmann_json_SOURCE_DIR}/LICENSE.MIT
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-sdk/include/nlohmann/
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
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/licenses
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/players
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/packaging/licenses/README.md
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/licenses/README.md
    ${RCCFRG_LICENSE_COMMANDS}
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/packaging/linux/icons/hicolor/512x512/apps/rccfrg-player.png
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/players/player-icon.png
    COMMENT "Ресурсы редактора и шаблон проекта")
