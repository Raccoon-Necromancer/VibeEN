rccfrg_add_module(data
    LAYER 1
    DEPENDS core
    SOURCES
        src/animation.cpp
        src/autotile.cpp
        src/character_sheet.cpp
        src/controls.cpp
        src/database.cpp
        src/direction.cpp
        src/event.cpp
        src/features.cpp
        src/json_reader.cpp
        src/json_writer.cpp
        src/lighting.cpp
        src/map.cpp
        src/particles.cpp
        src/plugin.cpp
        src/project.cpp
        src/reflect_json.cpp
        src/save_file.cpp
        src/sound.cpp
        src/sound_meta.cpp
        src/strings.cpp
        src/tile_table.cpp
        src/tilemap.cpp
        src/window_skin.cpp
    LIBS
        rccfrg::json # документы JSON для редактора (json_writer.hpp)
    PRIVATE_LIBS
        rccfrg::zstd
    PCH ${RCCFRG_PCH_JSON}
    TESTS
        tests/autotile_tests.cpp
        tests/controls_tests.cpp
        tests/data_tests.cpp
        tests/database_tests.cpp
        tests/features_tests.cpp
        tests/hostile_input_tests.cpp
        tests/json_writer_tests.cpp
        tests/particles_tests.cpp
        tests/plugin_tests.cpp
        tests/save_file_tests.cpp)

# Тест «загрузить → записать → те же байты» проходит по всем файлам демо-проекта.
if(TARGET rccfrg_data_tests)
    target_compile_definitions(rccfrg_data_tests PRIVATE RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo")
    # Сохранения, которые encodeSaveFile не пишет (слишком глубокие), тест собирает сам.
    target_link_libraries(rccfrg_data_tests PRIVATE rccfrg::zstd)
endif()
