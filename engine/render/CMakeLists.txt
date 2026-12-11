rccfrg_add_module(render
    LAYER 1
    DEPENDS core
    SOURCES
        src/camera.cpp
        src/canvas.cpp
        src/filters.cpp
        src/font.cpp
        src/glyph_atlas.cpp
        src/graphemes.cpp
        src/image.cpp
        src/lighting.cpp
        src/pipeline_cache.cpp
        src/resources.cpp
        src/shader.cpp
        src/text.cpp
        src/tilemap.cpp
        src/viewport.cpp
        src/vulkan_renderer.cpp
    PRIVATE_LIBS
        rccfrg::volk
        rccfrg::vma
        rccfrg::stb
        rccfrg::freetype
        rccfrg::harfbuzz
    TESTS
        tests/camera_tests.cpp
        tests/canvas_tests.cpp
        tests/filters_tests.cpp
        tests/glyph_atlas_tests.cpp
        tests/graphemes_tests.cpp
        tests/image_tests.cpp
        tests/lighting_tests.cpp
        tests/pipeline_cache_tests.cpp
        tests/shader_tests.cpp
        tests/text_tests.cpp
        tests/tilemap_tests.cpp
        tests/viewport_tests.cpp)

# Тесты текста читают шрифт демо-проекта.
if(TARGET rccfrg_render_tests)
    target_compile_definitions(rccfrg_render_tests PRIVATE
        RCCFRG_TEST_FONT="${PROJECT_SOURCE_DIR}/samples/demo/assets/fonts/Inter-Regular.ttf")
endif()
