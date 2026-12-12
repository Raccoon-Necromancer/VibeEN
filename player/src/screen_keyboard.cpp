#include "screen_keyboard.hpp"

#include <SDL3/SDL_platform_defines.h>

#include <algorithm>
#include <atomic>

#if defined(SDL_PLATFORM_ANDROID)
#include <jni.h>
#endif

namespace rccfrg::player {

namespace {

// Пишет поток интерфейса Android, читает главный поток игры.
std::atomic<int> g_keyboardHeight{0};

} // namespace

int screenKeyboardHeight() noexcept {
    return g_keyboardHeight.load(std::memory_order_relaxed);
}

} // namespace rccfrg::player

#if defined(SDL_PLATFORM_ANDROID)
// dev.raccoonforge.player.PlayerActivity.nativeKeyboardInset(int): инсет IME снизу в пикселях окна.
extern "C" JNIEXPORT void JNICALL Java_dev_raccoonforge_player_PlayerActivity_nativeKeyboardInset(JNIEnv* /*env*/,
                                                                                                  jclass /*cls*/,
                                                                                                  jint pixels) {
    rccfrg::player::g_keyboardHeight.store(std::max(0, static_cast<int>(pixels)), std::memory_order_relaxed);
}
#endif
