rccfrg_add_module(script
    LAYER 3
    DEPENDS core data gameplay
    SOURCES
        src/expression_engine.cpp
        src/plugin_api.cpp
        src/script_engine.cpp
    PRIVATE_LIBS
        rccfrg::quickjs
        rccfrg::json
    TESTS
        tests/expression_tests.cpp
        tests/script_tests.cpp)

# Тесты API плагинов: база данных демо (inventory, party) и описание API rccfrg.d.ts.
if(TARGET rccfrg_script_tests)
    target_compile_definitions(rccfrg_script_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_API_DTS="${CMAKE_CURRENT_SOURCE_DIR}/rccfrg.d.ts")
endif()
