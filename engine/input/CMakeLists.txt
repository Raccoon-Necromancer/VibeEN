rccfrg_add_module(input
    LAYER 1
    DEPENDS core
    SOURCES
        src/input.cpp
        src/text_input.cpp
        src/virtual_pad.cpp
    TESTS
        tests/input_tests.cpp)
