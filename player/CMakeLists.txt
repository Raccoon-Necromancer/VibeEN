# Плеер — программа, которая запускает игру.
# На десктопе это исполняемый файл rccfrg-player с папкой assets рядом.
# На Android — общая библиотека libmain.so: её загружает Java-обвязка SDL (android/).

set(PLAYER_SOURCES
    src/command_input.cpp
    src/game_flow.cpp
    src/input_recording.cpp
    src/main.cpp
    src/screen_keyboard.cpp)

if(ANDROID)
    add_library(main SHARED ${PLAYER_SOURCES})
    set(PLAYER_TARGET main)
else()
    add_executable(rccfrg_player ${PLAYER_SOURCES})
    set(PLAYER_TARGET rccfrg_player)
    set_target_properties(rccfrg_player PROPERTIES OUTPUT_NAME rccfrg-player)
    # Демо-проект (samples/demo) — в папку assets рядом с исполняемым файлом (старые файлы убираем,
    # чтобы в assets не оставалось лишнего после переименований).
    add_custom_command(TARGET rccfrg_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:rccfrg_player>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${PROJECT_SOURCE_DIR}/samples/demo $<TARGET_FILE_DIR:rccfrg_player>/assets
        COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:rccfrg_player>/assets/README.md
        COMMENT "Копирование демо-проекта")
endif()

# Значки (решение 2 плана M6): res/player_icon.png.inc — значок окна (Linux), res/player.rc — значок
# .exe и окна на Windows. Делает их tools/make_app_icons.py из appicons/.
target_include_directories(${PLAYER_TARGET} PRIVATE res)
if(WIN32)
    set(RCCFRG_PLAYER_ICON "${PROJECT_SOURCE_DIR}/appicons/PlayerIconWindows.ico")
    configure_file(res/player.rc.in ${CMAKE_CURRENT_BINARY_DIR}/player.rc @ONLY)
    target_sources(${PLAYER_TARGET} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/player.rc)
endif()

target_link_libraries(${PLAYER_TARGET} PRIVATE rccfrg::core rccfrg::render rccfrg::input rccfrg::scene rccfrg::audio rccfrg::gameplay rccfrg::ui rccfrg::script)
# Счётчик выделений памяти (M12d): строка «Память» панели отладки и сводка профайлера.
target_link_libraries(${PLAYER_TARGET} PRIVATE rccfrg::core_alloc_counter)
target_compile_features(${PLAYER_TARGET} PRIVATE cxx_std_20)
rccfrg_set_warnings(${PLAYER_TARGET})
