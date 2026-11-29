rccfrg_add_module(script
    LAYER 3
    DEPENDS core data gameplay
    SOURCES
        src/expression_engine.cpp
        src/script_engine.cpp
    PRIVATE_LIBS
        rccfrg::quickjs
        rccfrg::json
    TESTS
        tests/expression_tests.cpp
        tests/script_tests.cpp)
