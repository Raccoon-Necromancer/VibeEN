rccfrg_add_module(audio
    LAYER 1
    DEPENDS core
    SOURCES
        src/audio.cpp
        src/effects.cpp
        src/loop_tags.cpp
        src/midi.cpp
        src/wav_format.cpp
    PRIVATE_LIBS
        rccfrg::miniaudio
        rccfrg::tsf
    TESTS
        tests/audio_tests.cpp
        tests/midi_tests.cpp)

# Тесты разбирают звуки демо-проекта (Ogg Vorbis через stb_vorbis), короткие тоны MP3 и FLAC и тоны WAV всех видов,
# которые играет движок (tests/data, M15e).
if(TARGET rccfrg_audio_tests)
    target_compile_definitions(rccfrg_audio_tests PRIVATE
        RCCFRG_TEST_AUDIO_DIR="${PROJECT_SOURCE_DIR}/samples/demo/assets/audio"
        RCCFRG_TEST_AUDIO_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
endif()
