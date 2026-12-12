rccfrg_add_module(gameplay
    LAYER 3
    DEPENDS core render input audio data scene physics anim ai
    SOURCES
        src/asset_refs.cpp
        src/battle/battle.cpp
        src/controls.cpp
        src/day_time.cpp
        src/event_interpreter.cpp
        src/events.cpp
        src/game_audio.cpp
        src/sound_sources.cpp
        src/formula.cpp
        src/game_data.cpp
        src/game_state.cpp
        src/input_record.cpp
        src/map_events.cpp
        src/map_lighting.cpp
        src/map_movement.cpp
        src/map_scene.cpp
        src/map_tiles.cpp
        src/map_world.cpp
        src/parallax.cpp
        src/plugin_shaders.cpp
        src/party.cpp
        src/project_check.cpp
        src/resource_cache.cpp
        src/save_game.cpp
        src/state_hash.cpp
        src/screen_effects.cpp
        src/shadowtiles.cpp
        src/tile_atlas.cpp
        src/traits.cpp
        src/weather.cpp
    PCH ${RCCFRG_PCH_ENTT}
    TESTS
        tests/battle_tests.cpp
        tests/controls_tests.cpp
        tests/day_time_tests.cpp
        tests/demo_project_tests.cpp
        tests/event_tests.cpp
        tests/game_audio_tests.cpp
        tests/input_record_tests.cpp
        tests/map_scene_tests.cpp
        tests/map_world_tests.cpp
        tests/party_tests.cpp
        tests/project_check_tests.cpp
        tests/save_tests.cpp
        tests/weather_tests.cpp)

target_link_libraries(rccfrg_gameplay PRIVATE rccfrg::json)

# Тесты на демо-проекте: правка документов редактора и разбор движком.
if(TARGET rccfrg_gameplay_tests)
    target_link_libraries(rccfrg_gameplay_tests PRIVATE rccfrg::json)
    target_compile_definitions(rccfrg_gameplay_tests PRIVATE RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_TEST_AUDIO_DATA_DIR="${PROJECT_SOURCE_DIR}/engine/audio/tests/data")
endif()
