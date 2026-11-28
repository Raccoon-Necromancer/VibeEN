rccfrg_add_module(ai
    LAYER 2
    DEPENDS core data physics
    SOURCES
        src/pathfinding.cpp
    TESTS
        tests/pathfinding_tests.cpp)
