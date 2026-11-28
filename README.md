# VibeEN

2D-движок для создания ролевых игр. Игру собирают в редакторе из карт, событий и базы данных без программирования, а плеер запускает её на Windows, Linux и Android. Плагины на JavaScript нужны тем, кому мало стандартных возможностей.

## Статус

Начало этапа M0 (каркас). Архитектура и разбивка на модули описаны в [docs/architecture](docs/architecture/README.md), ключевые решения — в [docs/decisions](docs/decisions/README.md).

## Технологии

C++20, CMake, SDL3, Vulkan 1.1, QuickJS-ng (плагины на JavaScript), miniaudio, FreeType + HarfBuzz, Dear ImGui (редактор). Обоснование — в [ADR-0001](docs/decisions/0001-tech-stack.md).

## Сборка

Нужны CMake 3.25+ и компилятор C++20: MSVC 2022, GCC 13+ или Clang 17+. Для Android — NDK r28+.

```bash
# Linux
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug

# Windows (Visual Studio 2022)
cmake --preset windows-msvc
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug

# Android (arm64-v8a), путь к NDK — в переменной ANDROID_NDK_HOME
cmake --preset android-arm64
cmake --build --preset android-arm64
```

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
