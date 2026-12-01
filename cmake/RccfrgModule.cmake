# Общие функции для модулей движка.
#
# rccfrg_add_module(<имя>
#     LAYER <0..4>                 слой модуля, см. docs/architecture/README.md
#     SOURCES <файлы...>           исходники библиотеки
#     [DEPENDS <модули...>]        модули движка, от которых зависит этот (без префикса rccfrg_)
#     [LIBS <цели...>]             сторонние библиотеки, видимые пользователям модуля (PUBLIC)
#     [PRIVATE_LIBS <цели...>]     сторонние библиотеки только для реализации (PRIVATE)
#     [TESTS <файлы...>]           исходники тестов на doctest
#     [TESTS_NO_SIGNALS])          тестам — main doctest без обработчиков сигналов (ловушки wasmtime)
#
# Создаёт статическую библиотеку rccfrg_<имя> с псевдонимом rccfrg::<имя>.
# Публичные заголовки лежат в <модуль>/include/rccfrg/<имя>/, исходники — в <модуль>/src/.
# Модуль может зависеть только от модулей своего или нижнего слоя: нарушение
# правила останавливает конфигурацию.

function(rccfrg_set_warnings target)
    if(MSVC)
        # /utf-8 — исходники в UTF-8 (в комментариях есть кириллица).
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        # sscanf и т.п. — стандартные функции; предупреждения MSVC о «небезопасности» отключаем.
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(RCCFRG_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
        if(RCCFRG_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(rccfrg_add_module name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "TESTS_NO_SIGNALS" "LAYER" "SOURCES;DEPENDS;LIBS;PRIVATE_LIBS;TESTS")

    if(NOT DEFINED ARG_LAYER)
        message(FATAL_ERROR "rccfrg_add_module(${name}): не указан LAYER")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "rccfrg_add_module(${name}): не указаны SOURCES")
    endif()

    set(target rccfrg_${name})
    add_library(${target} STATIC ${ARG_SOURCES})
    add_library(rccfrg::${name} ALIAS ${target})
    set_target_properties(${target} PROPERTIES RCCFRG_LAYER ${ARG_LAYER})

    target_include_directories(${target}
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_features(${target} PUBLIC cxx_std_20)
    rccfrg_set_warnings(${target})

    foreach(dep IN LISTS ARG_DEPENDS)
        if(NOT TARGET rccfrg_${dep})
            message(FATAL_ERROR
                "Модуль '${name}' зависит от '${dep}', но '${dep}' ещё не объявлен. "
                "Проверьте порядок add_subdirectory в engine/CMakeLists.txt.")
        endif()
        get_target_property(dep_layer rccfrg_${dep} RCCFRG_LAYER)
        if(dep_layer GREATER ARG_LAYER)
            message(FATAL_ERROR
                "Модуль '${name}' (слой ${ARG_LAYER}) не может зависеть от '${dep}' "
                "(слой ${dep_layer}): зависимости идут только вниз по слоям.")
        endif()
        target_link_libraries(${target} PUBLIC rccfrg::${dep})
    endforeach()
    if(ARG_LIBS)
        target_link_libraries(${target} PUBLIC ${ARG_LIBS})
    endif()
    if(ARG_PRIVATE_LIBS)
        target_link_libraries(${target} PRIVATE ${ARG_PRIVATE_LIBS})
    endif()

    if(RCCFRG_BUILD_TESTS AND ARG_TESTS)
        add_executable(${target}_tests ${ARG_TESTS})
        if(ARG_TESTS_NO_SIGNALS)
            target_link_libraries(${target}_tests PRIVATE ${target} rccfrg::doctest_main_nosignals)
        else()
            target_link_libraries(${target}_tests PRIVATE ${target} rccfrg::doctest_main)
        endif()
        rccfrg_set_warnings(${target}_tests)
        # При кросс-сборке (Android) тесты только компилируются: запустить их на хосте нельзя.
        if(NOT CMAKE_CROSSCOMPILING)
            add_test(NAME ${name} COMMAND ${target}_tests)
        endif()
    endif()
endfunction()
