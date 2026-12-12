# Редактор rccfrg-editor (модуль 10, слой L4): только Windows и Linux.
#
# rccfrg_editor_core — часть без окна и GPU (проект, история правок, операции над картами):
# её проверяют модульные тесты. rccfrg-editor — программа: окно, Dear ImGui поверх рендера движка,
# панели редактора карт, плейтест.

rccfrg_add_module(editor_core
    LAYER 4
    DEPENDS core data audio ai gameplay script
    SOURCES
        src/core/assets.cpp
        src/core/command_list.cpp
        src/core/command_table.cpp
        src/core/battle_documents.cpp
        src/core/database_documents.cpp
        src/core/event_documents.cpp
        src/core/formula_check.cpp
        src/core/history.cpp
        src/core/inspector.cpp
        src/core/json_utils.cpp
        src/core/map_documents.cpp
        src/core/migrations.cpp
        src/core/plugin_documents.cpp
        src/core/profile_log.cpp
        src/core/project.cpp
        src/core/references.cpp
        src/core/section_windows.cpp
        src/core/tile_ops.cpp
        src/core/terms.cpp
        src/core/tilemap_documents.cpp
        src/core/tilemap_migration.cpp
    PCH ${RCCFRG_PCH_ENTT}
    TESTS
        tests/assets_editor_tests.cpp
        tests/battle_editor_tests.cpp
        tests/database_editor_tests.cpp
        tests/editor_core_tests.cpp
        tests/event_editor_tests.cpp
        tests/formula_check_tests.cpp
        tests/measure_tests.cpp
        tests/plugin_editor_tests.cpp
        tests/section_windows_tests.cpp
        tests/terms_tests.cpp
        tests/tilemap_editor_tests.cpp)

if(TARGET rccfrg_editor_core_tests)
    target_compile_definitions(rccfrg_editor_core_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_PLUGIN_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-template"
        RCCFRG_PLUGIN_TEMPLATE_EN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-template-en"
        RCCFRG_API_DTS="${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts"
        RCCFRG_API_DTS_EN="${PROJECT_SOURCE_DIR}/engine/script/rccfrg.en.d.ts"
        RCCFRG_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/lang"
        RCCFRG_EDITOR_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
        RCCFRG_TEST_AUDIO_DATA_DIR="${PROJECT_SOURCE_DIR}/engine/audio/tests/data")
endif()

# Компиляция шейдеров плагинов (M13e): glslang — только у редактора и сборщика, плеер получает SPIR-V.
rccfrg_add_module(shaders
    LAYER 4
    DEPENDS core data render
    SOURCES
        src/shaders/compiler.cpp
    PRIVATE_LIBS
        glslang::glslang
        glslang::glslang-default-resource-limits
    TESTS
        tests/shader_compiler_tests.cpp)

if(TARGET rccfrg_shaders_tests)
    target_compile_definitions(rccfrg_shaders_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_PLUGIN_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-template"
        RCCFRG_PLUGIN_TEMPLATE_EN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugin-template-en")
endif()

# Перевод звука в Ogg Vorbis (M15e): кодер libvorbis — только у редактора, игра Ogg только декодирует. AAC декодирует
# система: Media Foundation (Windows; библиотеки грузятся во время работы — ole32 и GUID из mfuuid линкуются) или ffmpeg.
rccfrg_add_module(transcode
    LAYER 4
    DEPENDS core audio
    SOURCES
        src/transcode/mp4_info.cpp
        src/transcode/ogg_encoder.cpp
        src/transcode/system_decoder.cpp
        src/transcode/transcode.cpp
    PRIVATE_LIBS
        rccfrg::vorbisenc
    TESTS
        tests/transcode_tests.cpp)
if(WIN32)
    target_link_libraries(rccfrg_transcode PRIVATE ole32 mfuuid)
endif()

if(TARGET rccfrg_transcode_tests)
    target_compile_definitions(rccfrg_transcode_tests PRIVATE
        RCCFRG_TEST_AUDIO_DATA_DIR="${PROJECT_SOURCE_DIR}/engine/audio/tests/data")
endif()

# Сборка игры (план M6d): конвейер — библиотека rccfrg_build (её проверяют тесты), консольный
# сборщик rccfrg-build — рядом с редактором (окно «Собрать игру…» запускает его отдельным процессом).
rccfrg_add_module(build
    LAYER 4
    DEPENDS core data render gameplay script shaders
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
    PCH ${RCCFRG_PCH_JSON}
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
target_link_libraries(rccfrg_build_cli PRIVATE rccfrg::build rccfrg::editor_core)
# Значок сборщика: res/build.rc — значок rccfrg-build.exe на Windows (appicons/BuilderIconWindows.ico); его PNG
# (res/build_icon.png.inc) показывает окно «Собрать игру…» редактора. Делает их tools/make_app_icons.py.
if(WIN32)
    set(RCCFRG_BUILD_ICON "${PROJECT_SOURCE_DIR}/appicons/BuilderIconWindows.ico")
    configure_file(res/build.rc.in ${CMAKE_CURRENT_BINARY_DIR}/build.rc @ONLY)
    target_sources(rccfrg_build_cli PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/build.rc)
endif()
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
    "EnTT-LICENSE.txt|${entt_SOURCE_DIR}/LICENSE"
    "TinySoundFont-LICENSE.txt|${tinysoundfont_SOURCE_DIR}/LICENSE")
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
    src/app/particle_panel.cpp
    src/app/tone_preview.cpp
    src/app/weather_preview.cpp
    src/app/asset_widgets.cpp
    src/app/assets_panel.cpp
    src/app/battle_fields.cpp
    src/app/build_runner.cpp
    src/app/build_window.cpp
    src/app/check_panel.cpp
    src/app/command_editor.cpp
    src/app/command_forms.cpp
    src/app/common_events.cpp
    src/app/console.cpp
    src/app/controls_page.cpp
    src/app/database_fields.cpp
    src/app/database_panel.cpp
    src/app/editor_app.cpp
    src/app/event_panel.cpp
    src/app/features_page.cpp
    src/app/imgui_backend.cpp
    src/app/inspector.cpp
    src/app/filter_preview.cpp
    src/app/lighting_preview.cpp
    src/app/key_focus.cpp
    src/app/main.cpp
    src/app/map_events.cpp
    src/app/map_view.cpp
    src/app/menu_icons.cpp
    src/app/message_preview.cpp
    src/app/migration.cpp
    src/app/panels.cpp
    src/app/playtest.cpp
    src/app/plugin_shaders.cpp
    src/app/plugins_panel.cpp
    src/app/profiler_panel.cpp
    src/app/project_fields.cpp
    src/app/section_window.cpp
    src/app/settings.cpp
    src/app/sheet_form.cpp
    src/app/sound_convert.cpp
    src/app/sound_panel.cpp
    src/app/effects_panel.cpp
    src/app/strings_panel.cpp
    src/app/test_battle.cpp
    src/app/tile_images.cpp
    src/app/tile_palette.cpp
    src/app/tilemapper_panel.cpp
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
    rccfrg::editor_core rccfrg::build rccfrg::shaders rccfrg::core rccfrg::render rccfrg::data rccfrg::anim rccfrg::physics rccfrg::gameplay
    rccfrg::input rccfrg::ui rccfrg::audio rccfrg::transcode rccfrg::imgui)
target_compile_features(rccfrg_editor PRIVATE cxx_std_20)
rccfrg_set_warnings(rccfrg_editor)
rccfrg_precompile_headers(rccfrg_editor ${RCCFRG_PCH_ENTT} <imgui.h>)

# Окно «Собрать игру…» запускает rccfrg-build из той же папки.
add_dependencies(rccfrg_editor rccfrg_build_cli)

# Ресурсы редактора — в папку editor/ рядом с программой: термины интерфейса (lang/), значки строк меню
# (icons/), шрифт (Inter из демо-проекта), шаблон нового проекта (template/, графика и SoundFont демо; template-en/ — файлы
# английского проекта поверх него), шаблон нового плагина (plugin-template/ и описание API
# engine/script/rccfrg.d.ts; plugin-template-en/ — английский, с rccfrg.en.d.ts), лицензии библиотек
# движка (licenses/) и значок плеера для Linux-игры без своего значка (players/player-icon.png). Плееры
# других ОС и шаблон APK (players/windows, players/linux, players/android) кладёт в пакет редактора CI.
add_custom_command(TARGET rccfrg_editor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:rccfrg_editor>/editor
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lang $<TARGET_FILE_DIR:rccfrg_editor>/editor/lang
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/icons $<TARGET_FILE_DIR:rccfrg_editor>/editor/icons
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/template $<TARGET_FILE_DIR:rccfrg_editor>/editor/template
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/template-en
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template-en
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/plugin-template
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/engine/script/rccfrg.d.ts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template/rccfrg.d.ts
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/plugin-template-en
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template-en
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/engine/script/rccfrg.en.d.ts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/plugin-template-en/rccfrg.d.ts
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/fonts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/fonts
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/tilesets
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/characters
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/audio/soundfonts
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
    # SoundFont по умолчанию (M15d) — мелодии MIDI нового проекта звучат сразу.
    COMMAND ${CMAKE_COMMAND} -E copy
        ${PROJECT_SOURCE_DIR}/samples/demo/assets/audio/soundfonts/default.sf2
        $<TARGET_FILE_DIR:rccfrg_editor>/editor/template/assets/audio/soundfonts/default.sf2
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
