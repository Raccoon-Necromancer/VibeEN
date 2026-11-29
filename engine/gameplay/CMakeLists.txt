rccfrg_add_module(gameplay
    LAYER 3
    DEPENDS core render input audio data scene physics anim ai
    SOURCES
        src/event_interpreter.cpp
        src/game_data.cpp
        src/game_state.cpp
        src/map_events.cpp
        src/map_movement.cpp
        src/map_scene.cpp
        src/map_world.cpp
        src/party.cpp
    TESTS
        tests/event_tests.cpp
        tests/map_world_tests.cpp
        tests/party_tests.cpp)
