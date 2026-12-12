rccfrg_add_module(scene
    LAYER 2
    DEPENDS core render data
    SOURCES
        src/components.cpp
        src/particles.cpp
        src/scene_manager.cpp
    LIBS
        rccfrg::entt
    TESTS
        tests/components_tests.cpp
        tests/particles_tests.cpp
        tests/scene_manager_tests.cpp)
# Тест «шаг и рисование частиц не выделяют память» (M13a) считает выделения.
if(TARGET rccfrg_scene_tests)
    target_link_libraries(rccfrg_scene_tests PRIVATE rccfrg::core_alloc_counter)
endif()
