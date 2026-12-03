cmake_minimum_required(VERSION 3.25)

project(RaccoonRPGForge
    VERSION 0.1.0
    DESCRIPTION "2D-движок для ролевых игр"
    LANGUAGES C CXX)

# Ресурсы Windows (.rc): значки rccfrg-player.exe и rccfrg-editor.exe (решение 2 плана M6).
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RCCFRG_BUILD_TESTS "Собирать модульные тесты" ON)
option(RCCFRG_BUILD_PLAYER "Собирать плеер (исполняемый файл игры)" ON)
# Редактор — только для Windows и Linux (на Android собирается один плеер).
if(ANDROID)
    set(RCCFRG_EDITOR_DEFAULT OFF)
else()
    set(RCCFRG_EDITOR_DEFAULT ON)
endif()
option(RCCFRG_BUILD_EDITOR "Собирать редактор rccfrg-editor (Windows, Linux)" ${RCCFRG_EDITOR_DEFAULT})
option(RCCFRG_WARNINGS_AS_ERRORS "Считать предупреждения компилятора ошибками" OFF)
# Профайлер Tracy для разработчиков движка (решение 6 этапа M6): зоны профайлера движка — ещё и зоны Tracy.
# Для авторов игр не нужен — свой профайлер (F3, панель «Профайлер» редактора) есть всегда.
option(RCCFRG_TRACY "Зоны профайлера Tracy (для разработчиков движка)" OFF)
# Цели фаззинга libFuzzer (решение 2 плана M7): только Clang, лучше вместе с пресетом linux-asan.
option(RCCFRG_FUZZ "Цели фаззинга читателей файлов (libFuzzer, только Clang)" OFF)
if(RCCFRG_FUZZ AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "RCCFRG_FUZZ: libFuzzer есть только у Clang (пресет linux-asan)")
endif()
if(RCCFRG_FUZZ)
    # Флаг покрытия libFuzzer: с ним собираются библиотеки движка (cmake/RccfrgModule.cmake) и stb, а такой
    # код зовёт __sanitizer_cov_*. Их дают рантайм libFuzzer (только у целей фаззинга) и рантаймы
    # санитайзеров: без санитайзера (пресет linux-clang-debug) плеер, редактор и тесты не линковались.
    # С этим же флагом при линковке Clang сам кладёт рантайм покрытия (ubsan_standalone); с санитайзером
    # (linux-asan) набор рантаймов от флага не меняется.
    set(RCCFRG_FUZZ_COVERAGE_FLAG -fsanitize=fuzzer-no-link)
    add_link_options("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${RCCFRG_FUZZ_COVERAGE_FLAG}>")
    # Проверка при настройке: программа из кода с покрытием (как библиотеки) линкуется с флагами линковки
    # этой папки — их и получат программы, вместе с выражением генератора выше (в try_compile цель —
    # программа) — и с флагами сборки (CMAKE_CXX_FLAGS, CMAKE_EXE_LINKER_FLAGS — санитайзеры пресета). Без неё
    # такая ошибка видна только при сборке, а задача CI clang-tidy настраивает с RCCFRG_FUZZ, но не собирает.
    # try_compile, а не check_cxx_source_compiles: у того CMAKE_REQUIRED_FLAGS попадают и в линковку, и
    # проверка проходила бы без флагов линковки программ. Результат — не в кэше: флаги сборки могли смениться.
    get_directory_property(rccfrg_fuzz_link_options LINK_OPTIONS)
    message(CHECK_START "Линковка кода с покрытием libFuzzer")
    try_compile(fuzz_coverage_links
        SOURCE_FROM_CONTENT coverage.cpp [=[
            static int pick(int value) {
                switch (value) {
                case 3: return 1;
                case 7: return 2;
                default: return value < 100 ? 3 : 4;
                }
            }
            int main(int argc, char**) { return pick(argc); }
        ]=]
        COMPILE_DEFINITIONS ${RCCFRG_FUZZ_COVERAGE_FLAG}
        LINK_OPTIONS ${rccfrg_fuzz_link_options}
        NO_CACHE
        OUTPUT_VARIABLE fuzz_coverage_output)
    if(NOT fuzz_coverage_links)
        message(CHECK_FAIL "нет")
        message(FATAL_ERROR
            "RCCFRG_FUZZ: программа из кода с покрытием libFuzzer (${RCCFRG_FUZZ_COVERAGE_FLAG} — так "
            "собираются библиотеки движка) не линкуется с флагами линковки программ (${rccfrg_fuzz_link_options}) "
            "и флагами сборки: нет функций __sanitizer_cov_*. Их дают рантаймы compiler-rt (пакет "
            "libclang-rt-<версия>-dev) — с флагом покрытия при линковке программ или с санитайзером. Вывод "
            "сборки:\n${fuzz_coverage_output}")
    endif()
    message(CHECK_PASS "да")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(RccfrgModule)

if(ANDROID)
    # Предкомпилированные заголовки (RccfrgModule.cmake) — для сборок на компьютере: Android-сборка — только
    # плеер, без тестов и редактора (выигрыш мал), а проверить её можно только в CI.
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    # Google Play требует выравнивание страниц 16 КБ для приложений под Android 15+.
    # NDK r28+ делает так по умолчанию; флаг оставляем явно для более старых NDK.
    add_link_options("LINKER:-z,max-page-size=16384")
endif()

# Объявляется после флагов линковки, чтобы они применялись и к libSDL3.so.
include(Dependencies)

if(RCCFRG_BUILD_TESTS)
    enable_testing()
    include(Doctest)
endif()

add_subdirectory(engine)

if(RCCFRG_BUILD_PLAYER)
    add_subdirectory(player)
endif()

if(RCCFRG_BUILD_EDITOR)
    add_subdirectory(editor)
endif()

# Цели фаззинга — с RCCFRG_FUZZ; тест их входов — в каждой сборке с тестами.
if(RCCFRG_FUZZ OR RCCFRG_BUILD_TESTS)
    add_subdirectory(tests/fuzz)
endif()
