rccfrg_add_module(core
    LAYER 0
    SOURCES
        src/async.cpp
        src/event_bus.cpp
        src/file.cpp
        src/fixed_step_clock.cpp
        src/frame_arena.cpp
        src/jobs.cpp
        src/log.cpp
        src/memory.cpp
        src/message.cpp
        src/pak.cpp
        src/platform.cpp
        src/pool.cpp
        src/profiler.cpp
        src/random.cpp
        src/reflect.cpp
        src/resources.cpp
        src/version.cpp
        src/vfs.cpp
    LIBS
        SDL3::SDL3
    PRIVATE_LIBS
        rccfrg::zstd # архив .rccpak
    TESTS
        tests/async_tests.cpp
        tests/event_bus_tests.cpp
        tests/file_tests.cpp
        tests/fixed_step_clock_tests.cpp
        tests/frame_arena_tests.cpp
        tests/jobs_tests.cpp
        tests/log_tests.cpp
        tests/message_tests.cpp
        tests/pak_tests.cpp
        tests/pool_tests.cpp
        tests/profiler_tests.cpp
        tests/random_tests.cpp
        tests/reflect_tests.cpp
        tests/resources_tests.cpp
        tests/version_tests.cpp
        tests/vfs_tests.cpp)

target_compile_definitions(rccfrg_core PRIVATE RCCFRG_VERSION_STRING="${PROJECT_VERSION}")

# Счётчик обычных выделений памяти (M12d): замена operator new — в программу, которая его подключает (плеер,
# тесты ядра). Объектная библиотека: её файл попадает в программу всегда, хотя его символы никто не зовёт.
add_library(rccfrg_core_alloc_counter OBJECT src/alloc_counter.cpp)
add_library(rccfrg::core_alloc_counter ALIAS rccfrg_core_alloc_counter)
target_link_libraries(rccfrg_core_alloc_counter PRIVATE rccfrg_core)
rccfrg_set_warnings(rccfrg_core_alloc_counter)
if(TARGET rccfrg_core_tests)
    target_link_libraries(rccfrg_core_tests PRIVATE rccfrg_core_alloc_counter)
endif()

# Зоны профайлера — ещё и зоны Tracy (опция RCCFRG_TRACY, по умолчанию выключена).
if(RCCFRG_TRACY)
    target_link_libraries(rccfrg_core PUBLIC Tracy::TracyClient)
    target_compile_definitions(rccfrg_core PUBLIC RCCFRG_TRACY=1)
endif()
