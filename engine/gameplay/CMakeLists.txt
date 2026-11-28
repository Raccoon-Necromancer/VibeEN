rccfrg_add_module(gameplay
    LAYER 3
    DEPENDS core render input data scene physics anim
    SOURCES
        src/event_interpreter.cpp
        src/game_data.cpp
        src/game_state.cpp
        src/map_scene.cpp
        src/map_world.cpp
    TESTS
        tests/event_tests.cpp
        tests/map_world_tests.cpp)
