# Raccoon RPG Forge

2D-движок для создания ролевых игр. Игру собирают в редакторе из карт, событий и базы данных без программирования, а плеер запускает её на Windows, Linux и Android. Плагины на JavaScript нужны тем, кому мало стандартных возможностей.

## Статус

Этап **M1 (карта)** закончен. Проект игры, карты и тайлсеты в собственных форматах JSON, герой ходит по клеткам с анимацией ходьбы, стены, вода, заборы и жители не пускают, кроны деревьев рисуются поверх героя, камера следует за героем. Мир в режиме «пиксель-арт» рисуется через промежуточную текстуру с целым увеличением, поэтому пиксели одинаковые и на 1080p с масштабом ×1,5. Статичные слои карты лежат в памяти GPU чанками 16×16. Интерфейс рисуется в физическом разрешении экрана, текст — через FreeType + HarfBuzz, поэтому кириллица чёткая на любом экране. Основа из M0: окно SDL3 и рендер на Vulkan на Windows, Linux и Android, игровой цикл 60 Гц, ввод с клавиатуры, мыши, касаний и геймпада.

Следующий шаг — **M2 (события)**: окно сообщений и выбор вариантов, переключатели и переменные, переходы между картами, музыка и звуки, первый плагин на JavaScript. План этапа — [docs/milestones/M2.md](docs/milestones/M2.md).

Архитектура и разбивка на модули описаны в [docs/architecture](docs/architecture/README.md), ключевые решения — в [docs/decisions](docs/decisions/README.md).

## Технологии

C++20, CMake, SDL3, Vulkan 1.1 (volk, Vulkan Memory Allocator), stb_image, nlohmann/json, EnTT, FreeType + HarfBuzz. Дальше подключатся QuickJS-ng (плагины на JavaScript), miniaudio, Dear ImGui (редактор). Обоснование — в [ADR-0001](docs/decisions/0001-tech-stack.md), список библиотек и версий — в [third_party/README.md](third_party/README.md).

## Демо M1: «Луговая поляна»

Плеер запускает демо-проект из [`samples/demo`](samples/demo/README.md): карта 40×30 клеток с прудом, мостом, огородом за забором, развалинами и тремя жителями.

| Действие | Клавиатура и мышь | Геймпад | Сенсорный экран |
|---|---|---|---|
| Шаг по клеткам | стрелки или WASD | левый стик или крестовина | — |
| Бежать | Shift (удерживать) | X / □ (удерживать) | — |
| Идти в сторону указателя | кнопка мыши (удерживать) | — | палец (удерживать): герой шагает в его сторону |
| Рамка безопасной области 1280×720 и панель отладки | Esc, X или Backspace | B / ○ | кнопка «Назад» |

При диагональном вводе герой идёт «лесенкой», а вдоль стены — по свободной оси. При входе на карту вверху на 3 секунды появляется её название. Панель отладки показывает клетку героя, размер области вывода, масштаб, видимую область в логических пикселях, режим вывода мира, FPS, последнее устройство ввода и GPU; то же видно в заголовке окна на десктопе.

## Сборка

Зависимости (SDL3, Vulkan-Headers, volk, VMA, stb, nlohmann/json, EnTT, FreeType, HarfBuzz, doctest) CMake скачивает сам при первой конфигурации, нужен доступ к GitHub.

### Windows

Нужны Visual Studio 2022 с компонентом «Разработка классических приложений на C++» и драйвер видеокарты с Vulkan 1.1. Откройте папку в Visual Studio или в Developer PowerShell выполните:

```powershell
cmake --preset windows-msvc
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
build\windows-msvc\player\Debug\rccfrg-player.exe
```

Готовый плеер для Windows собирается в CI: артефакт `rccfrg-player-windows` во вкладке Actions.

### Linux

Нужны CMake 3.25+, Ninja, GCC 13+ или Clang 17+ и заголовки X11/Wayland для SDL. Для Ubuntu 24.04:

```bash
sudo apt-get install ninja-build libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev \
  libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev libegl-dev libdecor-0-dev \
  libudev-dev libdbus-1-dev
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
./build/linux-debug/player/rccfrg-player
```

Другой проект: `--project путь/к/игре.rccfrg` (или папка с `game.rccfrg`). Параметры плеера для проверок: `--size 2400x1080`, `--seconds 5`, `--frames 100`, `--screenshot кадр.png`, `--show-debug` (сразу показать рамку и панель отладки), `--filter pixel-art|smooth` (вывод мира, по умолчанию — как в проекте), `--validation` / `--no-validation`, `--no-vsync`. В отладочной сборке слой проверки Vulkan включён по умолчанию (если установлен пакет `vulkan-validationlayers`).

### Android

Нужны JDK 17 и Android SDK с NDK 28.2 и CMake 3.25+ (через SDK Manager в Android Studio). Проект Gradle лежит в `android/`: его можно открыть в Android Studio или собрать из командной строки:

```bash
cd android
./gradlew assembleDebug          # APK: android/app/build/outputs/apk/debug/app-debug.apk
```

Если версии NDK или CMake другие, укажите их: `-Prccfrg.ndkVersion=... -Prccfrg.cmakeVersion=...`. Готовый отладочный APK собирается в CI: артефакт `rccfrg-player-android`. Минимальная версия — Android 9 с Vulkan 1.1.

Проверка на телефоне или планшете (нужен [adb](https://developer.android.com/tools/adb) и включённая отладка по USB):

```bash
adb install -r app-debug.apk
adb logcat -c && adb shell am start -n dev.raccoonforge.player/.PlayerActivity
adb logcat -s SDL/APP     # строки [core], [render], [input], [player] — пригодятся, если что-то не так
```

Что стоит проверить: картинка в альбомной ориентации на весь экран, пиксели персонажей и тайлов одинакового размера, при запуске появляется название карты «Луговая поляна» и текст чёткий, палец ведёт героя по клеткам, вода и заборы не пускают, кроны деревьев закрывают героя, «Назад» показывает рамку и панель отладки (в ней — масштаб, режим мира, FPS и GPU), после сворачивания и возврата игра продолжает рисоваться, геймпад (если есть) управляет героем.

## Инструменты

- `tools/compile_shaders.py` — компиляция встроенных шейдеров GLSL в SPIR-V (нужен `glslangValidator`).
- `tools/make_demo_assets.py` — генератор графики и карты демо-проекта (тайлсет, персонажи и карта нарисованы скриптом, это собственные ресурсы проекта).
- `tools/sync_sdl_android.py` — копирование Java-обвязки SDL в `android/` после обновления SDL.

## Модули движка

| # | Модуль | Документ |
|---|---|---|
| 1 | Ядро | [01-core.md](docs/architecture/01-core.md) |
| 2 | Графика / рендерер | [02-renderer.md](docs/architecture/02-renderer.md) |
| 3 | Физика и столкновения | [03-physics.md](docs/architecture/03-physics.md) |
| 4 | Логика, геймплей и скриптинг | [04-gameplay-scripting.md](docs/architecture/04-gameplay-scripting.md) |
| 5 | Сцена и сущности | [05-scene-entities.md](docs/architecture/05-scene-entities.md) |
| 6 | Анимация | [06-animation.md](docs/architecture/06-animation.md) |
| 7 | Аудио | [07-audio.md](docs/architecture/07-audio.md) |
| 8 | Искусственный интеллект | [08-ai.md](docs/architecture/08-ai.md) |
| 9 | Ввод и сеть | [09-input-network.md](docs/architecture/09-input-network.md) |
| 10 | Редактор и инструменты | [10-editor-tools.md](docs/architecture/10-editor-tools.md) |
| 11 | UI и система окон | [11-ui.md](docs/architecture/11-ui.md) |
| 12 | Данные, база данных и сохранения | [12-data.md](docs/architecture/12-data.md) |
