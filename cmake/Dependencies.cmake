# Сторонние библиотеки движка. Версии закреплены тегами или коммитами (см. ADR-0001).
#
# Для сборки без сети любой источник можно подменить локальной копией:
#   -DFETCHCONTENT_SOURCE_DIR_SDL3=/путь/к/SDL
#
# Сторонний код собирается без наших строгих предупреждений, а его заголовки
# подключаются как SYSTEM, чтобы предупреждения из них не мешали.

include(FetchContent)

# --- SDL3: окно, события, ввод, платформа (zlib) ----------------------------------
# На десктопе SDL линкуется статически (один исполняемый файл). На Android нужен
# libSDL3.so: Java-обвязка SDL загружает "SDL3" и "main" по именам.
if(ANDROID)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.4.20
    GIT_SHALLOW TRUE
    SYSTEM)

# --- Vulkan: заголовки (Apache-2.0) и загрузчик функций volk (MIT) -------------------
# Тег у обоих одинаковый, чтобы версия заголовков совпадала с volk.
FetchContent_Declare(vulkan_headers
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG vulkan-sdk-1.4.363.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR include)  # без CMakeLists: нужны только заголовки

FetchContent_Declare(volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG vulkan-sdk-1.4.363.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR cmake)    # свой CMake volk не подключаем, собираем volk.c сами

# --- Vulkan Memory Allocator (MIT) ---------------------------------------------
FetchContent_Declare(vma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG v3.5.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR include)

# --- stb_image / stb_image_write (public domain / MIT) ---------------------------
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 9f755b604db3492df2cbeb39bf84b81e3e3932e3 # 2026-11-12, обновление версий
    SOURCE_SUBDIR docs)

FetchContent_MakeAvailable(SDL3 vulkan_headers volk vma stb)

function(vibeen_third_party_quiet target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

# Заголовки Vulkan. VK_NO_PROTOTYPES: все функции загружаются через volk.
add_library(vibeen_vulkan_headers INTERFACE)
add_library(vibeen::vulkan_headers ALIAS vibeen_vulkan_headers)
target_include_directories(vibeen_vulkan_headers SYSTEM INTERFACE ${vulkan_headers_SOURCE_DIR}/include)
target_compile_definitions(vibeen_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

add_library(vibeen_volk STATIC ${volk_SOURCE_DIR}/volk.c)
add_library(vibeen::volk ALIAS vibeen_volk)
target_include_directories(vibeen_volk SYSTEM PUBLIC ${volk_SOURCE_DIR})
target_link_libraries(vibeen_volk PUBLIC vibeen::vulkan_headers PRIVATE ${CMAKE_DL_LIBS})
vibeen_third_party_quiet(vibeen_volk)

# VMA получает адреса функций Vulkan во время выполнения (через volk), а не при линковке.
add_library(vibeen_vma STATIC ${PROJECT_SOURCE_DIR}/third_party/vma_impl.cpp)
add_library(vibeen::vma ALIAS vibeen_vma)
target_include_directories(vibeen_vma SYSTEM PUBLIC ${vma_SOURCE_DIR}/include)
target_compile_definitions(vibeen_vma PUBLIC VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
target_link_libraries(vibeen_vma PUBLIC vibeen::vulkan_headers)
target_compile_features(vibeen_vma PUBLIC cxx_std_20)
vibeen_third_party_quiet(vibeen_vma)

add_library(vibeen_stb STATIC ${PROJECT_SOURCE_DIR}/third_party/stb_impl.c)
add_library(vibeen::stb ALIAS vibeen_stb)
target_include_directories(vibeen_stb SYSTEM PUBLIC ${stb_SOURCE_DIR})
vibeen_third_party_quiet(vibeen_stb)
