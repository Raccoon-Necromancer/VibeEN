# Цели фаззинга libFuzzer (решение 2 плана M7): читатели того, что приходит из файлов.
# Только Clang, вместе с санитайзерами:
#   cmake --preset linux-asan -DRCCFRG_FUZZ=ON && cmake --build --preset linux-asan
#   build/linux-asan/tests/fuzz/rccfrg_fuzz_data -max_total_time=60 corpus/ samples/demo/data/database
# Найденный вход libFuzzer пишет в crash-<хеш>: исправление ошибки — вместе с тестом на этот вход.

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
rccfrg_add_fuzzer(pak LIBS rccfrg::core)
rccfrg_add_fuzzer(markup LIBS rccfrg::ui)
rccfrg_add_fuzzer(image LIBS rccfrg::render)
