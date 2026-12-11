rccfrg_add_module(script
    LAYER 3
    DEPENDS core data input gameplay
    SOURCES
        src/expression_engine.cpp
        src/plugin_api.cpp
        src/script_engine.cpp
    PRIVATE_LIBS
        rccfrg::quickjs
        rccfrg::json
    PCH ${RCCFRG_PCH_JSON}
    TESTS
        tests/expression_tests.cpp
        tests/script_tests.cpp)

# Тесты API плагинов: база данных демо (inventory, party) и описание API rccfrg.d.ts.
if(TARGET rccfrg_script_tests)
    target_compile_definitions(rccfrg_script_tests PRIVATE
        RCCFRG_DEMO_DIR="${PROJECT_SOURCE_DIR}/samples/demo"
        RCCFRG_API_DTS="${CMAKE_CURRENT_SOURCE_DIR}/rccfrg.d.ts")
endif()

# Стек главного потока тестов на Windows — 8 МБ, как у Linux (у MSVC по умолчанию — 1 МБ). Тестам, которым
# нужен стек плагинов больше обычного (глубина значения хранилища, цепочка генераторов), стек плагинов — 4 МБ:
# в отладочной сборке MSVC кадр JS_CallInternal — десятки КБ, и в 256–512 КБ такой тест упирался в стек, а не
# в то, что проверяет.
if(MSVC AND TARGET rccfrg_script_tests)
    target_link_options(rccfrg_script_tests PRIVATE /STACK:8388608)
endif()

# Тест script: ошибка в лимите времени плагинов (например, без предела вывода ошибок задач обещаний) может
# оставить вызов JS идущим вечно — ctest остановит тест через 10 минут и сообщит об ошибке, а не будет ждать
# предела задачи CI. Весь набор идёт секунды, и в сборке с санитайзерами тоже.
if(TEST script)
    set_tests_properties(script PROPERTIES TIMEOUT 600)
endif()
