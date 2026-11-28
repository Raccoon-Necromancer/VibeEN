# Плеер — исполняемый файл игры. В M0 здесь появятся окно SDL3 и Vulkan;
# на Android плеер станет общей библиотекой, которую загружает Java-обвязка SDL.

add_executable(vibeen_player src/main.cpp)
target_link_libraries(vibeen_player PRIVATE vibeen::core vibeen::render)
vibeen_set_warnings(vibeen_player)
set_target_properties(vibeen_player PROPERTIES OUTPUT_NAME vibeen-player)
