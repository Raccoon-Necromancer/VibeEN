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

# --- TinySoundFont и TinyMidiLoader: синтез MIDI по SoundFont (MIT, zlib) — M15d --------------------
# Релизов нет — закреплён коммит, как у stb: a3621a1 (17.11.2026) — последний старше двух недель на 10.12.2026.
# Своего CMake нет: заголовки tsf.h и tml.h, реализация — third_party/tsf_impl.c.
FetchContent_Declare(tinysoundfont
    GIT_REPOSITORY https://github.com/schellingb/TinySoundFont.git
    GIT_TAG a3621a19c6504885cd9583e6e26c35bc954fc8ec # 2026-11-17, Fix for #134
    SOURCE_SUBDIR examples)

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

# --- glslang: компиляция шейдеров плагинов GLSL → SPIR-V (BSD-3-Clause и др.) --------------------
# Только редактор и rccfrg-build (решение 5 плана M13): плеер получает готовый SPIR-V. Без утилит, тестов,
# HLSL и оптимизатора SPIR-V (SPIRV-Tools не нужны). 16.7.0 (01.12.2026) моложе двух недель на 09.12.2026 —
# берём 16.6.0 (тот же коммит, что vulkan-sdk-1.4.363.0, как у Vulkan-Headers и volk).
if(RCCFRG_BUILD_EDITOR)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_JS OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_PCH OFF CACHE BOOL "" FORCE)
    # С RTTI, как весь наш код: проверке vptr у UBSan (пресет linux-asan) нужны typeinfo классов glslang.
    set(ENABLE_RTTI ON CACHE BOOL "" FORCE)
    FetchContent_Declare(glslang
        GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
        GIT_TAG 16.6.0
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(glslang)
endif()

# --- libogg и libvorbis: кодер Ogg Vorbis (BSD-3-Clause) — M15e ------------------------------------------------
# Только редактор (решение 12 плана M15): перевод AAC и больших WAV в Ogg Vorbis; игра Ogg только декодирует (stb_vorbis).
# Свой CMake библиотек не подключаем (libvorbis ищет libogg среди установленных) — цель rccfrg_vorbisenc ниже.
# libogg v1.3.6 (16.06.2025) и libvorbis v1.3.7 (04.07.2020) — последние релизы на 11.12.2026.
if(RCCFRG_BUILD_EDITOR)
    FetchContent_Declare(ogg
        GIT_REPOSITORY https://github.com/xiph/ogg.git
        GIT_TAG v1.3.6
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR doc)
    FetchContent_Declare(vorbis
        GIT_REPOSITORY https://github.com/xiph/vorbis.git
        GIT_TAG v1.3.7
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR doc)
    FetchContent_MakeAvailable(ogg vorbis)
endif()

FetchContent_MakeAvailable(SDL3 vulkan_headers volk vma stb nlohmann_json entt freetype harfbuzz miniaudio tinysoundfont
    quickjs zstd)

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

# glslang (только редактор и сборщик): предупреждения в нём не наши.
if(RCCFRG_BUILD_EDITOR)
    foreach(glslang_target glslang glslang-default-resource-limits GenericCodeGen MachineIndependent OSDependent SPIRV)
        if(TARGET ${glslang_target})
            get_target_property(glslang_type ${glslang_target} TYPE)
            if(NOT glslang_type STREQUAL "INTERFACE_LIBRARY")
                rccfrg_third_party_quiet(${glslang_target})
            endif()
        endif()
    endforeach()
endif()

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
# Под UBSan (пресет linux-asan): stb_image прибавляет 0 к ещё пустому буферу IDAT (NULL + 0) — формально
# неопределённое поведение, на деле безвредное; нашёл фаззер rccfrg_fuzz_image. Чужой код не правим.
if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND CMAKE_C_FLAGS MATCHES "-fsanitize=[^ ]*undefined")
    target_compile_options(rccfrg_stb PRIVATE -fno-sanitize=pointer-overflow)
endif()
if(RCCFRG_FUZZ)
    target_compile_options(rccfrg_stb PRIVATE ${RCCFRG_FUZZ_COVERAGE_FLAG}) # покрытие для rccfrg_fuzz_image
endif()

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

# TinySoundFont и TinyMidiLoader одной единицей трансляции (M15d): синтез MIDI в потоке звука. Выделения памяти
# библиотеки идут через счётчик (rccfrg_tsf_allocations) — тесты проверяют, что синтез память не выделяет.
add_library(rccfrg_tsf STATIC ${PROJECT_SOURCE_DIR}/third_party/tsf_impl.c ${PROJECT_SOURCE_DIR}/third_party/tsf_alloc.cpp)
add_library(rccfrg::tsf ALIAS rccfrg_tsf)
target_include_directories(rccfrg_tsf SYSTEM PUBLIC ${tinysoundfont_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/third_party)
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(rccfrg_tsf PUBLIC m)
endif()
rccfrg_third_party_quiet(rccfrg_tsf)

# QuickJS-ng: те же настройки, что в его собственном CMake (C11 с расширениями, атомарные операции
# C11 на MSVC), без консоли и стандартной библиотеки os/std — плагинам они не нужны. quickjs.c — с правками
# для лимита времени плагинов, исправлениями из master QuickJS-ng и своими исправлениями нехватки памяти
# (cmake/PatchQuickJS.cmake), из папки сборки; его #include "…" находят заголовки в папке исходников
# QuickJS-ng — она в путях заголовков.
include(PatchQuickJS)
rccfrg_patch_quickjs(${quickjs_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/quickjs-patched/quickjs.c)
add_library(rccfrg_quickjs STATIC
    ${quickjs_SOURCE_DIR}/dtoa.c
    ${quickjs_SOURCE_DIR}/libregexp.c
    ${quickjs_SOURCE_DIR}/libunicode.c
    ${CMAKE_CURRENT_BINARY_DIR}/quickjs-patched/quickjs.c)
add_library(rccfrg::quickjs ALIAS rccfrg_quickjs)
set_target_properties(rccfrg_quickjs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS ON)
target_include_directories(rccfrg_quickjs SYSTEM PUBLIC ${quickjs_SOURCE_DIR})
target_compile_definitions(rccfrg_quickjs PRIVATE _GNU_SOURCE QUICKJS_NG_BUILD)
if(WIN32)
    target_compile_definitions(rccfrg_quickjs PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif()
if(MSVC)
    # /utf-8: комментарии правок в quickjs.c — по-русски (в кодовой странице системы MSVC читал бы их иначе).
    target_compile_options(rccfrg_quickjs PRIVATE /experimental:c11atomics /utf-8)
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

# Кодер Ogg Vorbis (M15e, только редактор): libogg (bitwise.c, framing.c) и libvorbis с vorbisenc.c, без vorbisfile —
# декодирует Ogg в редакторе, как и в игре, stb_vorbis. config_types.h libogg — из его шаблона, типы — <stdint.h>.
if(RCCFRG_BUILD_EDITOR)
    set(INCLUDE_INTTYPES_H 0)
    set(INCLUDE_STDINT_H 1)
    set(INCLUDE_SYS_TYPES_H 0)
    set(SIZE16 int16_t)
    set(USIZE16 uint16_t)
    set(SIZE32 int32_t)
    set(USIZE32 uint32_t)
    set(SIZE64 int64_t)
    set(USIZE64 uint64_t)
    configure_file(${ogg_SOURCE_DIR}/include/ogg/config_types.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/ogg-config/ogg/config_types.h @ONLY)
    set(rccfrg_vorbis_sources mdct.c smallft.c block.c envelope.c window.c lsp.c lpc.c analysis.c synthesis.c psy.c
        info.c floor1.c floor0.c res0.c mapping0.c registry.c codebook.c sharedbook.c lookup.c bitrate.c vorbisenc.c)
    list(TRANSFORM rccfrg_vorbis_sources PREPEND ${vorbis_SOURCE_DIR}/lib/)
    add_library(rccfrg_vorbisenc STATIC
        ${ogg_SOURCE_DIR}/src/bitwise.c
        ${ogg_SOURCE_DIR}/src/framing.c
        ${rccfrg_vorbis_sources})
    add_library(rccfrg::vorbisenc ALIAS rccfrg_vorbisenc)
    target_include_directories(rccfrg_vorbisenc SYSTEM PUBLIC
        ${ogg_SOURCE_DIR}/include ${CMAKE_CURRENT_BINARY_DIR}/ogg-config ${vorbis_SOURCE_DIR}/include)
    target_include_directories(rccfrg_vorbisenc PRIVATE ${vorbis_SOURCE_DIR}/lib)
    if(MSVC)
        target_compile_definitions(rccfrg_vorbisenc PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    else()
        target_compile_definitions(rccfrg_vorbisenc PRIVATE HAVE_ALLOCA_H)
        target_link_libraries(rccfrg_vorbisenc PUBLIC m)
    endif()
    rccfrg_third_party_quiet(rccfrg_vorbisenc)
    # Под UBSan (пресет linux-asan) у libvorbis два формальных нарушения в _vp_psy_init (psy.c), оба безвредны,
    # нашёл тест transcode: сдвиг влево отрицательного числа в таблице барков (((lo-1)<<16) — обычный сдвиг
    # дополнительного кода) и чтение noiseoff[j][P_BANDS] на последней полосе — с множителем 0, внутри той же
    # структуры. Чужой код не правим — как у stb, снимаем только эти проверки и только у этой цели.
    if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND CMAKE_C_FLAGS MATCHES "-fsanitize=[^ ]*undefined")
        target_compile_options(rccfrg_vorbisenc PRIVATE -fno-sanitize=shift-base,array-bounds)
    endif()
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
