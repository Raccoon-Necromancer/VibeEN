rccfrg_add_module(scene
    LAYER 2
    DEPENDS core render data
    SOURCES
        src/components.cpp
        src/scene_manager.cpp
    LIBS
        rccfrg::entt
    TESTS
        tests/components_tests.cpp
        tests/scene_manager_tests.cpp)
