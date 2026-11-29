rccfrg_add_module(anim
    LAYER 2
    DEPENDS core data
    SOURCES
        src/clip_player.cpp
        src/effect_player.cpp
        src/sprite_sheet.cpp
    TESTS
        tests/anim_tests.cpp)
