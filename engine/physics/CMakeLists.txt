rccfrg_add_module(physics
    LAYER 2
    DEPENDS core data
    SOURCES
        src/collision.cpp
    TESTS
        tests/collision_tests.cpp)
