rccfrg_add_module(data
    LAYER 1
    DEPENDS core
    SOURCES
        src/animation.cpp
        src/character_sheet.cpp
        src/database.cpp
        src/direction.cpp
        src/event.cpp
        src/json_reader.cpp
        src/map.cpp
        src/project.cpp
        src/save_file.cpp
        src/strings.cpp
        src/tileset.cpp
        src/window_skin.cpp
    PRIVATE_LIBS
        rccfrg::json
        rccfrg::zstd
    TESTS
        tests/data_tests.cpp
        tests/database_tests.cpp
        tests/save_file_tests.cpp)
