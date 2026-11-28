# Плеер — программа, которая запускает игру.
# На десктопе это исполняемый файл rccfrg-player с папкой assets рядом.
# На Android — общая библиотека libmain.so: её загружает Java-обвязка SDL (android/).

set(PLAYER_SOURCES
    src/demo_scene.cpp
    src/main.cpp)

if(ANDROID)
    add_library(main SHARED ${PLAYER_SOURCES})
    set(PLAYER_TARGET main)
else()
    add_executable(rccfrg_player ${PLAYER_SOURCES})
    set(PLAYER_TARGET rccfrg_player)
    set_target_properties(rccfrg_player PROPERTIES OUTPUT_NAME rccfrg-player)
    # Ресурсы демо-сцены — в папку assets рядом с исполняемым файлом.
    add_custom_command(TARGET rccfrg_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${PROJECT_SOURCE_DIR}/samples/m0/assets $<TARGET_FILE_DIR:rccfrg_player>/assets
        COMMENT "Копирование ресурсов демо-сцены")
endif()

target_link_libraries(${PLAYER_TARGET} PRIVATE rccfrg::core rccfrg::render rccfrg::input rccfrg::scene)
target_compile_features(${PLAYER_TARGET} PRIVATE cxx_std_20)
rccfrg_set_warnings(${PLAYER_TARGET})
