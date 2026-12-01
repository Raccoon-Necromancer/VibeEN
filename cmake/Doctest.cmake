# doctest — фреймворк модульных тестов (MIT), подключается только при RCCFRG_BUILD_TESTS.
#
# Версия зафиксирована коммитом. SOURCE_SUBDIR указывает на папку без CMakeLists.txt,
# поэтому собственный CMake-проект doctest не подключается: нужен только заголовок.

include(FetchContent)

FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG ae7a13539fb71f270b87eb2e874fbac80bc8dda2 # v2.4.11
    SOURCE_SUBDIR doctest)
FetchContent_MakeAvailable(doctest)

add_library(rccfrg_doctest INTERFACE)
add_library(rccfrg::doctest ALIAS rccfrg_doctest)
# SYSTEM — чтобы наши строгие предупреждения не срабатывали на код doctest.
target_include_directories(rccfrg_doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR})
# Настоящие <ostream>/<istream> вместо забегающих объявлений std: иначе на MSVC
# сравнение std::string_view в CHECK не собирается — doctest печатает значение через
# operator<<, а basic_ostream там остаётся неполным типом (GCC и Clang подключают
# <ostream> транзитивно, поэтому на Linux ошибка не видна).
target_compile_definitions(rccfrg_doctest INTERFACE DOCTEST_CONFIG_USE_STD_HEADERS)

add_library(rccfrg_doctest_main STATIC ${PROJECT_SOURCE_DIR}/tests/doctest_main.cpp)
add_library(rccfrg::doctest_main ALIAS rccfrg_doctest_main)
target_link_libraries(rccfrg_doctest_main PUBLIC rccfrg::doctest)
target_compile_features(rccfrg_doctest_main PUBLIC cxx_std_20)

# Тот же main без своих обработчиков сигналов и SEH: ловушки WebAssembly (wasmtime) приходят сигналами
# (SIGILL, SIGSEGV), и обработчик doctest принял бы их за падение теста. Для тестов плагинов редактора.
add_library(rccfrg_doctest_main_nosignals STATIC ${PROJECT_SOURCE_DIR}/tests/doctest_main.cpp)
add_library(rccfrg::doctest_main_nosignals ALIAS rccfrg_doctest_main_nosignals)
target_link_libraries(rccfrg_doctest_main_nosignals PUBLIC rccfrg::doctest)
target_compile_definitions(rccfrg_doctest_main_nosignals PRIVATE DOCTEST_CONFIG_NO_POSIX_SIGNALS DOCTEST_CONFIG_NO_WINDOWS_SEH)
target_compile_features(rccfrg_doctest_main_nosignals PUBLIC cxx_std_20)
