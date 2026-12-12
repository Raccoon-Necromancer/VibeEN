rccfrg_add_module(physics
    LAYER 2
    DEPENDS core data
    SOURCES
        src/collision.cpp
    TESTS
        tests/collision_tests.cpp)
# Тест «шаг тела не выделяет память» (M12d) считает выделения.
if(TARGET rccfrg_physics_tests)
    target_link_libraries(rccfrg_physics_tests PRIVATE rccfrg::core_alloc_counter)
endif()
