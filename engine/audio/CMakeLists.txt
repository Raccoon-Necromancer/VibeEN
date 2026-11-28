rccfrg_add_module(audio
    LAYER 1
    DEPENDS core
    SOURCES
        src/audio.cpp
    PRIVATE_LIBS
        rccfrg::miniaudio
    TESTS
        tests/audio_tests.cpp)
