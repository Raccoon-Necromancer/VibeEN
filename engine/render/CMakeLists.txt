rccfrg_add_module(render
    LAYER 1
    DEPENDS core
    SOURCES
        src/camera.cpp
        src/image.cpp
        src/tilemap.cpp
        src/viewport.cpp
        src/vulkan_renderer.cpp
    PRIVATE_LIBS
        rccfrg::volk
        rccfrg::vma
        rccfrg::stb
    TESTS
        tests/camera_tests.cpp
        tests/image_tests.cpp
        tests/tilemap_tests.cpp
        tests/viewport_tests.cpp)
