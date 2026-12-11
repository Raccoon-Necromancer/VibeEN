package dev.raccoonforge.player;

import android.content.Context;
import android.os.Build;
import android.view.View;
import android.view.WindowInsets;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * Активность плеера Raccoon RPG Forge.
 *
 * Всю работу делает Java-обвязка SDL: она загружает libSDL3.so и libmain.so (движок)
 * и вызывает main() из player/src/main.cpp. Здесь — то, чего обвязка SDL не умеет:
 * высота экранной клавиатуры для движка (M16b, player/src/screen_keyboard.cpp).
 */
public class PlayerActivity extends SDLActivity {

    /** Высота экранной клавиатуры в пикселях окна от нижнего края; 0 — клавиатура не видна. */
    private static native void nativeKeyboardInset(int pixels);

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new PlayerSurface(context);
    }

    /**
     * Поверхность SDL, которая сообщает движку, сколько окна закрывает экранная клавиатура (инсеты IME,
     * Android 11+): экран ввода имени поднимает поле над ней. На Android 9 и 10 инсетов IME нет —
     * поле и так в верхней части экрана.
     */
    static class PlayerSurface extends SDLSurface {
        private int mKeyboardInset = -1;

        PlayerSurface(Context context) {
            super(context);
        }

        @Override
        public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
            WindowInsets result = super.onApplyWindowInsets(v, insets);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                int bottom = insets.isVisible(WindowInsets.Type.ime())
                        ? insets.getInsets(WindowInsets.Type.ime()).bottom : 0;
                if (bottom != mKeyboardInset) {
                    mKeyboardInset = bottom;
                    try {
                        nativeKeyboardInset(bottom);
                    } catch (UnsatisfiedLinkError e) {
                        // libmain.so не загрузилась: об этом скажет сама обвязка SDL.
                    }
                }
            }
            return result;
        }
    }
}
