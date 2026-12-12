# Цели фаззинга libFuzzer (решение 2 плана M7): читатели того, что приходит из файлов.
# Только Clang, вместе с санитайзерами:
#   cmake --preset linux-asan -DRCCFRG_FUZZ=ON && cmake --build --preset linux-asan
#   build/linux-asan/tests/fuzz/rccfrg_fuzz_data -max_total_time=60 corpus/ samples/demo/data/database
# Найденный вход libFuzzer пишет в crash-<хеш>: исправление ошибки — вместе с тестом на этот вход.

# Входы целей (fuzz_save_input.hpp) проверяет обычный тест fuzz_inputs — в каждой сборке с тестами, и без
# RCCFRG_FUZZ: иначе цель могла молча перестать доходить до того, что фаззит.
if(RCCFRG_BUILD_TESTS)
    add_executable(rccfrg_fuzz_input_tests fuzz_input_tests.cpp)
    target_link_libraries(rccfrg_fuzz_input_tests PRIVATE rccfrg::gameplay rccfrg::json rccfrg::doctest_main)
    rccfrg_set_warnings(rccfrg_fuzz_input_tests)
    if(NOT CMAKE_CROSSCOMPILING)
        add_test(NAME fuzz_inputs COMMAND rccfrg_fuzz_input_tests)
    endif()
endif()

if(NOT RCCFRG_FUZZ)
    return()
endif()

function(rccfrg_add_fuzzer name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "LIBS")
    set(target rccfrg_fuzz_${name})
    add_executable(${target} fuzz_${name}.cpp)
    target_link_libraries(${target} PRIVATE ${ARG_LIBS})
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer)
    rccfrg_set_warnings(${target})
endfunction()

rccfrg_add_fuzzer(data LIBS rccfrg::data)
rccfrg_add_fuzzer(save LIBS rccfrg::gameplay)
rccfrg_add_fuzzer(record LIBS rccfrg::gameplay rccfrg::json)
rccfrg_add_fuzzer(pak LIBS rccfrg::core)
rccfrg_add_fuzzer(markup LIBS rccfrg::ui)
rccfrg_add_fuzzer(image LIBS rccfrg::render)
