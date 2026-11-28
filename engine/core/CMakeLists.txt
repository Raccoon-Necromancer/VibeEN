vibeen_add_module(core
    LAYER 0
    SOURCES
        src/fixed_step_clock.cpp
        src/version.cpp
    TESTS
        tests/fixed_step_clock_tests.cpp
        tests/version_tests.cpp)

target_compile_definitions(vibeen_core PRIVATE VIBEEN_VERSION_STRING="${PROJECT_VERSION}")
