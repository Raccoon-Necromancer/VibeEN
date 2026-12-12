# Raccoon RPG Forge

2D-движок для создания ролевых игр. Игру собирают в редакторе из карт, событий и базы данных без программирования, а плеер запускает её на Windows, Linux и Android. Плагины на JavaScript нужны тем, кому мало стандартных возможностей.

## Статус

Движок делается этапами, каждый заканчивается работающим демо ([дорожная карта](docs/architecture/README.md#дорожная-карта)). История шагов, принятые решения и итоги — в планах этапов.

| Этап | Что появилось | Состояние |
|---|---|---|
| M0 · Каркас | Окно SDL3 и рендер на Vulkan на Windows, Linux и Android, игровой цикл 60 Гц, ввод с клавиатуры, мыши, касаний и геймпада | ✅ |
| M1 · Карта | Карты и тайлсеты в JSON, ходьба по клеткам, камера, «пиксель-арт» с целым увеличением, текст FreeType + HarfBuzz | ✅ |
| [M2 · События](docs/milestones/M2.md) | События и окно сообщений, выбор вариантов, переходы между картами, музыка и звуки, поиск пути, плагины на JavaScript | ✅ |
| [M3 · Меню и данные](docs/milestones/M3.md) | База данных, партия, инвентарь, главное меню, магазин, титул, сохранения и настройки | ✅ |
| [M4 · Бой](docs/milestones/M4.md) | Пошаговый бой: навыки, формулы урона, состояния, ИИ врагов, анимации эффектов, случайные встречи | ✅ |
| [M5 · Редактор v1](docs/milestones/M5.md) | Редактор карт, событий и базы данных, плейтест, проверка проекта, автотайлы | ✅ |
| [M6 · Продукт](docs/milestones/M6.md) | Вся база данных в формах, менеджер плагинов, сборка игры под Windows, Linux и Android, профайлер, панель ресурсов, горячая перезагрузка | ✅ |
| [M7 · Шлифовка](docs/milestones/M7.md) | Отладка (санитайзеры, фаззинг и clang-tidy в CI), оптимизация, английский язык редактора, документация | ✅ |
| [M8 · Управление](docs/milestones/M8.md) | Клавиатура и геймпад на Windows, Linux и Android; на телефоне — экранный геймпад с настройками размера, прозрачности и расположения; мышь и касания по игре убраны | ✅ |
| [M9 · Графика](docs/milestones/M9.md) | Персонажи на карте — кадр 48×48 по клетке тайлсета, опора необязательна; картинки до 2048×2048 в игре и редакторе, горизонтальная прокрутка там, где не влезает | ✅ |
| [M10 · Окна редактора](docs/milestones/M10.md) | В главном окне редактора — карта, список карт, тайлы и слои; под меню — строка окон «База данных», «Строки», «Ресурсы», «Плагины»; свойства карты, события и «Консоль · Проверка · Профайлер» — отдельными окнами, общие события — раздел базы данных | ✅ |
| [M11 · Тайлмаппер](docs/milestones/M11.md) | Тайлсеты — из базы данных в окно «Тайлмаппер»: тайлмапы из 1–5 мастер-файлов — тайлсеты, автотайлы и анитайлы (анимированные тайлы) со свойствами тайлов; карта берёт до 10 тайлмапов, слоям назначаются до 16 тайлсетов, автотайлов и анитайлов; старые проекты переводятся | ✅ |
| [M12 · Ядро](docs/milestones/M12.md) | Лог в файл, единые пути и асинхронное чтение, ресурсный менеджер, пулы и кадровый аллокатор, система задач, рефлексия типов, шина событий | ✅ |
| [M13 · Рендер](docs/milestones/M13.md) | Рисование в текстуру, фильтры экрана, частицы и погода; кэш пайплайнов на диске, вытеснение глифов и обводка текста; зацикленные карты, параллакс, плавная камера с масштабом; 2D-освещение, тени и время суток; шейдеры плагинов и SDF-шрифты | ✅ |
| [M14 · Окна возможностей](docs/milestones/M14.md) | Окна «Геймплей», «Технологии» и «Графика» в строке engineer редактора, выключатели возможностей движка | ✅ |
| [M15 · Аудио](docs/milestones/M15.md) | Фон и джинглы, точки зацикливания, панорама и позиционный звук, эффекты на шинах, MIDI, AAC, WAV, MP3 и FLAC | ✅ |
| [M16 · Управление](docs/milestones/M16.md) | Ввод текста и IME, запись и воспроизведение ввода, переназначение клавиш, подсказки по устройству | шаги M16a–M16e ✅, M16e ждёт проверки пользователем |
| [M17 · Данные](docs/milestones/M17.md) | Ключ строк у каждого текста игры, выбор языка игроком, инструменты для переводчиков, расширение схемы плагинами | план готов, ждёт команды |
| [M18 · Физика](docs/milestones/M18.md) | Куст, стойка, урон от пола, регионы как зоны, слой коллизий, отладка проходимости, радиус и линия видимости, попиксельное движение, Box2D | план готов, ждёт команды |
| [M19 · Сцена](docs/milestones/M19.md) | Спутники, транспорт, шаблоны событий, префабы | план готов, ждёт команды |
| [M20 · Анимации](docs/milestones/M20.md) | Твины и картинки, иконки эмоций, переключаемые боевые системы и бой сбоку, портреты в сообщениях | план готов, ждёт команды |
| [M21 · ИИ](docs/milestones/M21.md) | Восприятие, автоматы, патрули и расписания, деревья поведения в редакторе, navmesh | план готов, ждёт команды |
| [M22 · Геймплей](docs/milestones/M22.md) | Все команды событий и правила RPG Maker MZ и сверх того, видео, бой по шкале времени, среда JS на плагин, отладчики событий и плагинов | план готов, ждёт команды |
| [M23 · Интерфейс](docs/milestones/M23.md) | Теги текста и окна ввода, темы, экраны и HUD из данных, экраны из JS, редактор интерфейса | план готов, ждёт команды |
| [M24 · Утилиты](docs/milestones/M24.md) | Плейтест на Android по USB, редакторы частиц, шейдеров и эффектов, установщики, AppImage, APK и AAB | план готов, ждёт команды |

Архитектура и модули — в [docs/architecture](docs/architecture/README.md), ключевые решения — в [docs/decisions](docs/decisions/README.md), руководства — [редактор](docs/editor.md) и [плеер](docs/player.md).

## Технологии

C++20, CMake, SDL3, Vulkan 1.1 (volk, Vulkan Memory Allocator), stb_image, stb_vorbis, nlohmann/json, EnTT, FreeType + HarfBuzz, miniaudio, zstd, QuickJS-ng (плагины на JavaScript и формулы в данных), Dear ImGui (интерфейс редактора). Обоснование — в [ADR-0001](docs/decisions/0001-tech-stack.md), список библиотек и версий — в [third_party/README.md](third_party/README.md).

## Демо: «Луговая поляна»

Плеер без параметров запускает демо-проект [`samples/demo`](samples/demo/README.md): поляна с прудом, огородом и развалинами, дом Соседа, жители с разговорами и выбором, Енотёнок в партии, сундук, магазин Белки-лавочницы, бои со слаймами, вороной-задирой и жуком-вонючкой в высокой траве, сохранение в дневнике. Всё это сделано данными проекта в редакторе, графику рисует скрипт, музыка и звуки — CC0. Управление (клавиатура, геймпад, касания) — в [docs/player.md](docs/player.md).

## Сборка

Зависимости (SDL3, Vulkan-Headers, volk, VMA, stb, nlohmann/json, EnTT, FreeType, HarfBuzz, miniaudio, QuickJS-ng, zstd, Dear ImGui, doctest) CMake скачивает сам при первой настройке — нужен доступ к GitHub. Готовые плеер и редактор собирает CI: артефакты `rccfrg-windows`, `rccfrg-linux` и `rccfrg-player-android` во вкладке Actions.

### Windows

Нужны Visual Studio 2022 с компонентом «Разработка классических приложений на C++» и драйвер видеокарты с Vulkan 1.1. Откройте папку в Visual Studio или в Developer PowerShell выполните:

```powershell
cmake --preset windows-msvc
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
build\windows-msvc\player\Debug\rccfrg-player.exe
build\windows-msvc\player\Debug\rccfrg-editor.exe --project samples\demo
```

Редактор лежит рядом с плеером — так работает плейтест.

### Linux

Нужны CMake 3.25+, Ninja, GCC 13+ или Clang 17+ и заголовки X11 и Wayland для SDL; заголовки libusb — для геймпадов Switch 2 по USB (без них SDL соберётся и без этой поддержки). Для Ubuntu 24.04:

```bash
sudo apt-get install ninja-build libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev \
  libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev libegl-dev libdecor-0-dev \
  libudev-dev libdbus-1-dev libusb-1.0-0-dev
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
./build/linux-debug/player/rccfrg-player
./build/linux-debug/player/rccfrg-editor --project samples/demo
```

Артефакт `rccfrg-linux` собран на Ubuntu 24.04 (Release). `./install.sh` в распакованной папке добавляет редактор и плеер в меню приложений со значками, `./install.sh --uninstall` убирает их. В отладочной сборке слой проверки Vulkan включён по умолчанию, если установлен пакет `vulkan-validationlayers`.

### Android

Нужны JDK 17 и Android SDK с NDK 28.2 и CMake 3.25+ (через SDK Manager в Android Studio). Проект Gradle лежит в `android/`: его можно открыть в Android Studio или собрать из командной строки:

```bash
cd android
./gradlew assembleDebug          # APK: android/app/build/outputs/apk/debug/app-debug.apk
```

Если версии NDK или CMake другие, укажите их: `-Prccfrg.ndkVersion=... -Prccfrg.cmakeVersion=...`. Минимальная версия — Android 9 с Vulkan 1.1. Проверка на телефоне или планшете (нужны [adb](https://developer.android.com/tools/adb) и включённая отладка по USB):

```bash
adb install -r app-debug.apk
adb logcat -c && adb shell am start -n dev.raccoonforge.player/.PlayerActivity
adb logcat -s SDL/APP     # строки [core], [render], [input], [player] — пригодятся, если что-то не так
```

## Редактор

`rccfrg-editor` (Windows и Linux): карты на тайлмапах с автотайлами и анитайлами (окно «Тайлмаппер»), события и общие события формами, вся база данных в формах (урон навыков с проверкой на бойцах проекта, расстановка групп врагов, анимации боя), строки, ресурсы с превью и лицензиями, менеджер плагинов, проверка проекта с переходом к месту ошибки, плейтест с горячей перезагрузкой и профайлером, тестовый бой, сборка игры. Язык интерфейса — русский или английский («Вид → Язык»). Главное окно — карта, список карт, тайлы и слои; база данных, строки, ресурсы, плагины, свойства карты и события — в отдельных окнах. Руководство по окнам, горячие клавиши и параметры — в [docs/editor.md](docs/editor.md).

## Сборка игры

«Проект → Собрать игру…» в редакторе или консольный сборщик рядом с ним собирают готовую игру под Windows, Linux и Android (APK) — с названием, значком и версией игры, из любого редактора под любую платформу:

```bash
rccfrg-build --project samples/demo --platform windows --platform linux --platform android --out build-demo
```

Подробно — в [docs/editor.md](docs/editor.md#сборка-игры).

## Инструменты

- `tools/run_ci_steps.py` — шаги задачи `linux` из CI (плеер, редактор, сборщик, сценарии `--press`) локально с любым пресетом: `python3 tools/run_ci_steps.py --preset linux-debug [--only "Магазин"] [--list]`.
- `tools/check_docs.py` — ссылки между документами и якоря заголовков (шаг CI); `--spell` — орфография документов, таблиц языка и комментариев (hunspell `ru_RU` и `en_US` со словарём проекта `tools/spelling.dic`).
- `tools/check_lang.py` — таблицы языка редактора (`editor/lang/*.json`): те же ключи и подстановки, что у русской, сообщения `core::msg` из кода, тексты игры английского шаблона (`--missing en` — чего нет в переводе); шаг CI.
- `tools/compile_shaders.py` — встроенные шейдеры GLSL в SPIR-V (нужен `glslangValidator`; `--check` — шаг CI).
- `tools/make_demo_assets.py` — графика демо-проекта (мастер-файлы тайлмапов, персонажи, враги, иконки, портреты, скин окна); карты, тайлмапы, события и базу данных демо правит редактор.
- `tools/make_app_icons.py` — значки редактора, плеера и сборщика из `appicons/` для окон, меню Linux и APK, значки строк меню редактора ([`appicons/README.md`](appicons/README.md)).
- `tools/make_stress_project.py` — большой проект из копии демо для замеров: карта 256×256 в трёх слоях, 2000 событий, по 1000 записей в разделах базы данных, событие из 2000 команд.
- `tools/make_big_images_project.py` — копия демо с картинками 2048×2048: тайлмап с мастер-файлом 2048×2048 (тайлсет 42×42 тайла) и карта на нём, лист персонажа с кадром 512×512, иконки, листы анимаций, фон боя и враг (шаг CI «Картинки 2048×2048»).
- `tools/measure.py` — замеры плеера, редактора, правки большого проекта и сборки игры (Release, Xvfb): таблица Markdown, `--json` — записать замер, `--compare` — таблица «до / после»: `python3 tools/measure.py --build build/linux-release --compare before.json`.
- `tools/sync_sdl_android.py` — Java-обвязка SDL в `android/` после обновления SDL.
- `tools/make_test_exe.sh` — образец программы Windows `editor/tests/data/tiny.exe` для тестов правки ресурсов `.exe` (`clang`, `lld-link`, `llvm-rc`; файл лежит в репозитории).
- Отладка движка: пресет `linux-asan` (Clang, ASan + UBSan; нужен `libclang-rt-18-dev`), с `-DRCCFRG_FUZZ=ON` — цели фаззинга `build/linux-asan/tests/fuzz/rccfrg_fuzz_*` (данные, сохранения, `.rccpak`, разметка, PNG); пресет `linux-tsan` (Clang, ThreadSanitizer: гонки между главным потоком, рабочими потоками задач и потоком ввода-вывода; запуск плеера — с `TSAN_OPTIONS="suppressions=$PWD/tools/tsan.supp"`); подавления утечек и гонок системных библиотек — `tools/lsan.supp`, `tools/tsan.supp`; сборка с Tracy — `-DRCCFRG_TRACY=ON`. Проверки clang-tidy — `.clang-tidy`, формат кода — `.clang-format` (clang-format 18); и то и другое проверяет CI.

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

Код модулей — в `engine/<модуль>/`, устройство и соглашения — в [engine/README.md](engine/README.md).
