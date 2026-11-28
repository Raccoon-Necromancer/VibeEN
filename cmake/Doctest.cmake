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

add_library(rccfrg_doctest_main STATIC ${PROJECT_SOURCE_DIR}/tests/doctest_main.cpp)
add_library(rccfrg::doctest_main ALIAS rccfrg_doctest_main)
target_link_libraries(rccfrg_doctest_main PUBLIC rccfrg::doctest)
target_compile_features(rccfrg_doctest_main PUBLIC cxx_std_20)
