# Общие функции для модулей движка.
#
# vibeen_add_module(<имя>
#     LAYER <0..4>                 слой модуля, см. docs/architecture/README.md
#     SOURCES <файлы...>           исходники библиотеки
#     [DEPENDS <модули...>]        модули движка, от которых зависит этот (без префикса vibeen_)
#     [LIBS <цели...>]             сторонние библиотеки, видимые пользователям модуля (PUBLIC)
#     [PRIVATE_LIBS <цели...>]     сторонние библиотеки только для реализации (PRIVATE)
#     [TESTS <файлы...>])          исходники тестов на doctest
#
# Создаёт статическую библиотеку vibeen_<имя> с псевдонимом vibeen::<имя>.
# Публичные заголовки лежат в <модуль>/include/vibeen/<имя>/, исходники — в <модуль>/src/.
# Модуль может зависеть только от модулей своего или нижнего слоя: нарушение
# правила останавливает конфигурацию.

function(vibeen_set_warnings target)
    if(MSVC)
        # /utf-8 — исходники в UTF-8 (в комментариях есть кириллица).
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        # sscanf и т.п. — стандартные функции; предупреждения MSVC о «небезопасности» отключаем.
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(VIBEEN_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
        if(VIBEEN_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(vibeen_add_module name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "LAYER" "SOURCES;DEPENDS;LIBS;PRIVATE_LIBS;TESTS")

    if(NOT DEFINED ARG_LAYER)
        message(FATAL_ERROR "vibeen_add_module(${name}): не указан LAYER")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "vibeen_add_module(${name}): не указаны SOURCES")
    endif()

    set(target vibeen_${name})
    add_library(${target} STATIC ${ARG_SOURCES})
    add_library(vibeen::${name} ALIAS ${target})
    set_target_properties(${target} PROPERTIES VIBEEN_LAYER ${ARG_LAYER})

    target_include_directories(${target}
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_features(${target} PUBLIC cxx_std_20)
    vibeen_set_warnings(${target})

    foreach(dep IN LISTS ARG_DEPENDS)
        if(NOT TARGET vibeen_${dep})
            message(FATAL_ERROR
                "Модуль '${name}' зависит от '${dep}', но '${dep}' ещё не объявлен. "
                "Проверьте порядок add_subdirectory в engine/CMakeLists.txt.")
        endif()
        get_target_property(dep_layer vibeen_${dep} VIBEEN_LAYER)
        if(dep_layer GREATER ARG_LAYER)
            message(FATAL_ERROR
                "Модуль '${name}' (слой ${ARG_LAYER}) не может зависеть от '${dep}' "
                "(слой ${dep_layer}): зависимости идут только вниз по слоям.")
        endif()
        target_link_libraries(${target} PUBLIC vibeen::${dep})
    endforeach()
    if(ARG_LIBS)
        target_link_libraries(${target} PUBLIC ${ARG_LIBS})
    endif()
    if(ARG_PRIVATE_LIBS)
        target_link_libraries(${target} PRIVATE ${ARG_PRIVATE_LIBS})
    endif()

    if(VIBEEN_BUILD_TESTS AND ARG_TESTS)
        add_executable(${target}_tests ${ARG_TESTS})
        target_link_libraries(${target}_tests PRIVATE ${target} vibeen::doctest_main)
        vibeen_set_warnings(${target}_tests)
        # При кросс-сборке (Android) тесты только компилируются: запустить их на хосте нельзя.
        if(NOT CMAKE_CROSSCOMPILING)
            add_test(NAME ${name} COMMAND ${target}_tests)
        endif()
    endif()
endfunction()
