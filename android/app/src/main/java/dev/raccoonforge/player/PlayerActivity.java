package dev.raccoonforge.player;

import org.libsdl.app.SDLActivity;

/**
 * Активность плеера Raccoon RPG Forge.
 *
 * Всю работу делает Java-обвязка SDL: она загружает libSDL3.so и libmain.so (движок)
 * и вызывает main() из player/src/main.cpp. Здесь появятся настройки, специфичные для игры.
 */
public class PlayerActivity extends SDLActivity {
}
