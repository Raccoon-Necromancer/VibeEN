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

# --- nlohmann/json: JSON и CBOR (MIT) ------------------------------------------
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR single_include)  # без CMakeLists: нужен только заголовок

# --- EnTT: сущности и компоненты (MIT) -------------------------------------------
FetchContent_Declare(entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG v3.16.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR src)             # без CMakeLists: нужны только заголовки

# --- FreeType: растеризация глифов (FTL) ------------------------------------------
# Без внешних библиотек: шрифты TTF/OTF без сжатия, строки собирает HarfBuzz.
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)

FetchContent_Declare(freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-15-0
    GIT_SHALLOW TRUE
    SYSTEM)

# --- HarfBuzz: сборка строк из глифов (MIT) --------------------------------------
# Свой CMake HarfBuzz не подключаем: собираем единицу src/harfbuzz.cc без hb-ft.
# Глифы и метрики HarfBuzz берёт из собственных функций OpenType, FreeType только
# растеризует глифы по номеру — так между библиотеками нет циклической зависимости.
FetchContent_Declare(harfbuzz
    GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
    GIT_TAG 15.1.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR docs)

# --- miniaudio: вывод звука и декодеры (public domain / MIT-0) --------------------
# Ogg Vorbis декодирует stb_vorbis из уже подключённого stb (см. third_party/miniaudio_impl.c).
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR website)         # свой CMake miniaudio не подключаем

# --- QuickJS-ng: движок JavaScript для плагинов (MIT) ----------------------------------
# Свой CMake QuickJS-ng собирает ещё консоль, компилятор и тесты — собираем только библиотеку.
FetchContent_Declare(quickjs
    GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
    GIT_TAG v0.18.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR docs)

# --- zstd: сжатие сохранений (BSD) -------------------------------------------------------
# v1.6.0 (23.11.2026) моложе двух недель — берём v1.5.7. Свой CMake zstd лежит в build/cmake и
# собирает программы — подключаем только исходники библиотеки.
FetchContent_Declare(zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG v1.5.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR doc)

# --- Dear ImGui, ветка docking: интерфейс редактора (MIT) ----------------------------
# Только для редактора (Windows и Linux). Свой CMake у ImGui нет — цель собирается ниже.
# v1.93.1-docking (26.11.2026) моложе двух недель на 29.11.2026 — берём v1.93.0-docking.
if(RCCFRG_BUILD_EDITOR)
    FetchContent_Declare(imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.93.0-docking
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(imgui)
endif()

# --- wasmtime: среда WebAssembly для плагинов редактора (Apache-2.0 WITH LLVM-exception) -----------------
# Только редактор (Windows и Linux x86-64; плеер и Android её не содержат) — ADR-0005. Сборка wasmtime
# требует Rust, поэтому берётся готовый архив C API релиза (заголовки и библиотеки), закреплённый
# версией и SHA-256. Linux — статическая библиотека, Windows — wasmtime.dll рядом с программой
# (импорт-библиотека не зависит от библиотеки времени выполнения MSVC — Debug и Release одинаково).
# v50.0.3 (19.11.2026) и v51.0.0 (20.11.2026) моложе двух недель на 01.12.2026 — берём v50.0.2.
if(RCCFRG_BUILD_EDITOR)
    set(RCCFRG_WASMTIME_VERSION 50.0.2)
    if(WIN32)
        set(_rccfrg_wasmtime_asset x86_64-windows-c-api.zip)
        set(_rccfrg_wasmtime_sha256 6fae50cdf9ff3c9796fba89612c5e7439b49a27ffdd53c93c5de085555a029c6)
    else()
        set(_rccfrg_wasmtime_asset x86_64-linux-c-api.tar.xz)
        set(_rccfrg_wasmtime_sha256 6e41f86b5d3bc2bf4517d54795d6bea5b28a61ed30529000896a82c6d94618f3)
    endif()
    FetchContent_Declare(wasmtime
        URL https://github.com/bytecodealliance/wasmtime/releases/download/v${RCCFRG_WASMTIME_VERSION}/wasmtime-v${RCCFRG_WASMTIME_VERSION}-${_rccfrg_wasmtime_asset}
        URL_HASH SHA256=${_rccfrg_wasmtime_sha256}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(wasmtime) # своего CMake в архиве нет — только распаковка
endif()

FetchContent_MakeAvailable(SDL3 vulkan_headers volk vma stb nlohmann_json entt freetype harfbuzz miniaudio quickjs zstd)

# --- Tracy: профайлер для разработчиков движка (BSD-3) — только с -DRCCFRG_TRACY=ON -------------------
# Клиент Tracy (TracyClient) с TRACY_ENABLE; сервер (окно Tracy) ставится отдельно той же версии.
# v0.15.0 (05.11.2026) — последний релиз старше двух недель на 01.12.2026.
if(RCCFRG_TRACY)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG v0.15.0
        GIT_SHALLOW TRUE
        SYSTEM)
    set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE) # данные собираются, только пока подключено окно Tracy
    FetchContent_MakeAvailable(tracy)
endif()

function(rccfrg_third_party_quiet target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

# Заголовки Vulkan. VK_NO_PROTOTYPES: все функции загружаются через volk.
add_library(rccfrg_vulkan_headers INTERFACE)
add_library(rccfrg::vulkan_headers ALIAS rccfrg_vulkan_headers)
target_include_directories(rccfrg_vulkan_headers SYSTEM INTERFACE ${vulkan_headers_SOURCE_DIR}/include)
target_compile_definitions(rccfrg_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

add_library(rccfrg_volk STATIC ${volk_SOURCE_DIR}/volk.c)
add_library(rccfrg::volk ALIAS rccfrg_volk)
target_include_directories(rccfrg_volk SYSTEM PUBLIC ${volk_SOURCE_DIR})
target_link_libraries(rccfrg_volk PUBLIC rccfrg::vulkan_headers PRIVATE ${CMAKE_DL_LIBS})
rccfrg_third_party_quiet(rccfrg_volk)

# VMA получает адреса функций Vulkan во время выполнения (через volk), а не при линковке.
add_library(rccfrg_vma STATIC ${PROJECT_SOURCE_DIR}/third_party/vma_impl.cpp)
add_library(rccfrg::vma ALIAS rccfrg_vma)
target_include_directories(rccfrg_vma SYSTEM PUBLIC ${vma_SOURCE_DIR}/include)
target_compile_definitions(rccfrg_vma PUBLIC VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
target_link_libraries(rccfrg_vma PUBLIC rccfrg::vulkan_headers)
target_compile_features(rccfrg_vma PUBLIC cxx_std_20)
rccfrg_third_party_quiet(rccfrg_vma)

add_library(rccfrg_stb STATIC ${PROJECT_SOURCE_DIR}/third_party/stb_impl.c)
add_library(rccfrg::stb ALIAS rccfrg_stb)
target_include_directories(rccfrg_stb SYSTEM PUBLIC ${stb_SOURCE_DIR})
rccfrg_third_party_quiet(rccfrg_stb)

# JSON. Неявные преобразования выключены: типы полей проверяются явно.
add_library(rccfrg_json INTERFACE)
add_library(rccfrg::json ALIAS rccfrg_json)
target_include_directories(rccfrg_json SYSTEM INTERFACE ${nlohmann_json_SOURCE_DIR}/single_include)
target_compile_definitions(rccfrg_json INTERFACE JSON_USE_IMPLICIT_CONVERSIONS=0)

add_library(rccfrg_entt INTERFACE)
add_library(rccfrg::entt ALIAS rccfrg_entt)
target_include_directories(rccfrg_entt SYSTEM INTERFACE ${entt_SOURCE_DIR}/src)
target_compile_features(rccfrg_entt INTERFACE cxx_std_20)

# FreeType собран своим CMake (цель freetype); предупреждения в нём не наши.
rccfrg_third_party_quiet(freetype)
add_library(rccfrg::freetype ALIAS freetype)

add_library(rccfrg_harfbuzz STATIC ${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc)
add_library(rccfrg::harfbuzz ALIAS rccfrg_harfbuzz)
target_include_directories(rccfrg_harfbuzz SYSTEM PUBLIC ${harfbuzz_SOURCE_DIR}/src)
target_compile_features(rccfrg_harfbuzz PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(rccfrg_harfbuzz PRIVATE /bigobj /utf-8)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID)
    find_package(Threads REQUIRED)
    target_link_libraries(rccfrg_harfbuzz PRIVATE Threads::Threads)
endif()
rccfrg_third_party_quiet(rccfrg_harfbuzz)

# miniaudio + stb_vorbis одной единицей трансляции. Бэкенды (WASAPI, PulseAudio/ALSA, AAudio/
# OpenSL ES) miniaudio загружает во время выполнения, поэтому линковать их не нужно.
add_library(rccfrg_miniaudio STATIC ${PROJECT_SOURCE_DIR}/third_party/miniaudio_impl.c)
add_library(rccfrg::miniaudio ALIAS rccfrg_miniaudio)
target_include_directories(rccfrg_miniaudio SYSTEM PUBLIC ${miniaudio_SOURCE_DIR} PRIVATE ${stb_SOURCE_DIR})
find_package(Threads REQUIRED)
target_link_libraries(rccfrg_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(rccfrg_miniaudio PUBLIC m)
endif()
rccfrg_third_party_quiet(rccfrg_miniaudio)

# QuickJS-ng: те же настройки, что в его собственном CMake (C11 с расширениями, атомарные операции
# C11 на MSVC), без консоли и стандартной библиотеки os/std — плагинам они не нужны.
add_library(rccfrg_quickjs STATIC
    ${quickjs_SOURCE_DIR}/dtoa.c
    ${quickjs_SOURCE_DIR}/libregexp.c
    ${quickjs_SOURCE_DIR}/libunicode.c
    ${quickjs_SOURCE_DIR}/quickjs.c)
add_library(rccfrg::quickjs ALIAS rccfrg_quickjs)
set_target_properties(rccfrg_quickjs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS ON)
target_include_directories(rccfrg_quickjs SYSTEM PUBLIC ${quickjs_SOURCE_DIR})
target_compile_definitions(rccfrg_quickjs PRIVATE _GNU_SOURCE QUICKJS_NG_BUILD)
if(WIN32)
    target_compile_definitions(rccfrg_quickjs PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif()
if(MSVC)
    target_compile_options(rccfrg_quickjs PRIVATE /experimental:c11atomics)
else()
    target_compile_options(rccfrg_quickjs PRIVATE -funsigned-char)
    target_link_libraries(rccfrg_quickjs PUBLIC m)
endif()
target_link_libraries(rccfrg_quickjs PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
rccfrg_third_party_quiet(rccfrg_quickjs)

# zstd: только сжатие и распаковка (lib/common, lib/compress, lib/decompress), без словарей,
# старых форматов, многопоточности и ассемблера (на MSVC и Android он не собирается одинаково).
file(GLOB rccfrg_zstd_sources CONFIGURE_DEPENDS
    ${zstd_SOURCE_DIR}/lib/common/*.c
    ${zstd_SOURCE_DIR}/lib/compress/*.c
    ${zstd_SOURCE_DIR}/lib/decompress/*.c)
add_library(rccfrg_zstd STATIC ${rccfrg_zstd_sources})
add_library(rccfrg::zstd ALIAS rccfrg_zstd)
target_include_directories(rccfrg_zstd SYSTEM PUBLIC ${zstd_SOURCE_DIR}/lib)
target_compile_definitions(rccfrg_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0 ZSTD_MULTITHREAD=0)
rccfrg_third_party_quiet(rccfrg_zstd)

# wasmtime (C API): заголовки wasm.h, wasi.h, wasmtime.h; подключает только модуль editor_plugins.
if(RCCFRG_BUILD_EDITOR)
    if(WIN32)
        add_library(rccfrg_wasmtime SHARED IMPORTED GLOBAL)
        set_target_properties(rccfrg_wasmtime PROPERTIES
            IMPORTED_LOCATION ${wasmtime_SOURCE_DIR}/lib/wasmtime.dll
            IMPORTED_IMPLIB ${wasmtime_SOURCE_DIR}/lib/wasmtime.dll.lib)
    else()
        find_package(Threads REQUIRED)
        add_library(rccfrg_wasmtime STATIC IMPORTED GLOBAL)
        set_target_properties(rccfrg_wasmtime PROPERTIES
            IMPORTED_LOCATION ${wasmtime_SOURCE_DIR}/lib/libwasmtime.a
            INTERFACE_LINK_LIBRARIES "Threads::Threads;${CMAKE_DL_LIBS};m")
    endif()
    set_target_properties(rccfrg_wasmtime PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES ${wasmtime_SOURCE_DIR}/include
        INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${wasmtime_SOURCE_DIR}/include)
    add_library(rccfrg::wasmtime ALIAS rccfrg_wasmtime)
endif()

# Dear ImGui: ядро, ввод через SDL3 (imgui_impl_sdl3 рендер не трогает) и растеризация FreeType.
# Отрисовка — свой бэкенд поверх модуля рендера (editor/src/imgui_backend.cpp, решение 1 плана M5).
# Индексы 32-битные: так их принимает Renderer::uploadGeometry.
if(RCCFRG_BUILD_EDITOR)
    add_library(rccfrg_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp
        ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)
    add_library(rccfrg::imgui ALIAS rccfrg_imgui)
    target_include_directories(rccfrg_imgui SYSTEM PUBLIC
        ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp ${imgui_SOURCE_DIR}/misc/freetype)
    target_compile_definitions(rccfrg_imgui PUBLIC
        IMGUI_ENABLE_FREETYPE IMGUI_DISABLE_OBSOLETE_FUNCTIONS "ImDrawIdx=unsigned int")
    target_link_libraries(rccfrg_imgui PUBLIC SDL3::SDL3 PRIVATE freetype)
    target_compile_features(rccfrg_imgui PUBLIC cxx_std_20)
    rccfrg_third_party_quiet(rccfrg_imgui)
endif()
