rccfrg_add_module(core
    LAYER 0
    SOURCES
        src/async.cpp
        src/file.cpp
        src/fixed_step_clock.cpp
        src/log.cpp
        src/message.cpp
        src/pak.cpp
        src/platform.cpp
        src/profiler.cpp
        src/random.cpp
        src/resources.cpp
        src/version.cpp
        src/vfs.cpp
    LIBS
        SDL3::SDL3
    PRIVATE_LIBS
        rccfrg::zstd # архив .rccpak
    TESTS
        tests/async_tests.cpp
        tests/file_tests.cpp
        tests/fixed_step_clock_tests.cpp
        tests/log_tests.cpp
        tests/message_tests.cpp
        tests/pak_tests.cpp
        tests/profiler_tests.cpp
        tests/random_tests.cpp
        tests/resources_tests.cpp
        tests/version_tests.cpp
        tests/vfs_tests.cpp)

target_compile_definitions(rccfrg_core PRIVATE RCCFRG_VERSION_STRING="${PROJECT_VERSION}")

# Зоны профайлера — ещё и зоны Tracy (опция RCCFRG_TRACY, по умолчанию выключена).
if(RCCFRG_TRACY)
    target_link_libraries(rccfrg_core PUBLIC Tracy::TracyClient)
    target_compile_definitions(rccfrg_core PUBLIC RCCFRG_TRACY=1)
endif()
