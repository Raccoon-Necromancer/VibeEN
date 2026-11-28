// Временная точка входа плеера: проверяет, что модули движка собираются и линкуются
// на всех платформах. Окно, Vulkan и игровой цикл появятся в этапе M0.

#include <vibeen/core/version.hpp>
#include <vibeen/render/viewport.hpp>

#include <cstdio>

int main() {
    std::printf("VibeEN player %s\n", vibeen::core::versionString());

    const auto viewport = vibeen::render::computeViewport(1920, 1080);
    std::printf("1920x1080: scale %.2f, visible %.0fx%.0f lp\n", viewport.scale, viewport.visibleWidth,
                viewport.visibleHeight);
    return 0;
}
