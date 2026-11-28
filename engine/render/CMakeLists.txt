vibeen_add_module(render
    LAYER 1
    DEPENDS core
    SOURCES
        src/image.cpp
        src/viewport.cpp
        src/vulkan_renderer.cpp
    PRIVATE_LIBS
        vibeen::volk
        vibeen::vma
        vibeen::stb
    TESTS
        tests/image_tests.cpp
        tests/viewport_tests.cpp)
