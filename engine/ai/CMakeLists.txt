rccfrg_add_module(ai
    LAYER 2
    DEPENDS core data physics
    SOURCES
        src/battle_ai.cpp
        src/pathfinding.cpp
    TESTS
        tests/battle_ai_tests.cpp
        tests/pathfinding_tests.cpp)
