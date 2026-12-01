rccfrg_add_module(core
    LAYER 0
    SOURCES
        src/file.cpp
        src/fixed_step_clock.cpp
        src/log.cpp
        src/pak.cpp
        src/platform.cpp
        src/random.cpp
        src/version.cpp
    LIBS
        SDL3::SDL3
    PRIVATE_LIBS
        rccfrg::zstd # архив .rccpak
    TESTS
        tests/file_tests.cpp
        tests/fixed_step_clock_tests.cpp
        tests/pak_tests.cpp
        tests/random_tests.cpp
        tests/version_tests.cpp)

target_compile_definitions(rccfrg_core PRIVATE RCCFRG_VERSION_STRING="${PROJECT_VERSION}")
