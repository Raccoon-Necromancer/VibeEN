rccfrg_add_module(gameplay
    LAYER 3
    DEPENDS core render input data scene physics anim
    SOURCES
        src/game_data.cpp
        src/map_scene.cpp
        src/map_world.cpp
    TESTS
        tests/map_world_tests.cpp)
