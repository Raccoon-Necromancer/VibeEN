# Сторонние библиотеки

Исходники библиотек скачиваются при настройке CMake (`cmake/Dependencies.cmake`, `cmake/Doctest.cmake`) и в репозиторий не попадают. Здесь лежат только единицы трансляции с реализациями header-only библиотек.

Лицензии библиотек, которые входят в плеер, лежат в папке `licenses/engine/` собранной игры: список — [`packaging/licenses/README.md`](../packaging/licenses/README.md), тексты CMake берёт из исходников библиотек (`RCCFRG_ENGINE_LICENSES` в `editor/CMakeLists.txt`). Новая библиотека в плеере — строка и в этих двух списках. FTL требует упомянуть FreeType в документации к распространяемой программе: «Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.» Эта фраза стоит в начале `packaging/licenses/README.md`. Экрана «О программе» нет ни в плеере, ни в редакторе; если он появится, фразу нужно показать и там.

| Библиотека | Версия | Лицензия | Где используется |
|---|---|---|---|
| [SDL3](https://github.com/libsdl-org/SDL) | release-3.4.20 | zlib | ядро (окно, файлы, лог, Vulkan-поверхность), ввод; на Linux собирается с поддержкой [libusb](https://libusb.info) (LGPL-2.1, M16e): сам libusb в сборку не входит — SDL открывает системный `libusb-1.0.so.0`, если он есть, для геймпадов Switch 2 по USB |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | vulkan-sdk-1.4.363.0 | Apache-2.0 | рендер |
| [volk](https://github.com/zeux/volk) | vulkan-sdk-1.4.363.0 | MIT | рендер (загрузка функций Vulkan) |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | v3.5.0 | MIT | рендер (память GPU) |
| [stb_image, stb_image_write](https://github.com/nothings/stb) | коммит 9f755b6 | public domain / MIT | рендер (загрузка PNG, снимки кадра) |
| [nlohmann/json](https://github.com/nlohmann/json) | v3.12.0 | MIT | данные (разбор и запись JSON), логика, плагины, редактор |
| [EnTT](https://github.com/skypjack/entt) | v3.16.0 | MIT | сцена и геймплей (сущности и компоненты) |
| [FreeType](https://github.com/freetype/freetype) | VER-2-15-0 | FTL (BSD-подобная) | рендер (растеризация глифов) |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 15.1.0 | MIT | рендер (раскладка строки в глифы) |
| [miniaudio](https://github.com/mackron/miniaudio) | 0.11.26 | public domain / MIT-0 | аудио (вывод звука, декодеры WAV, FLAC и MP3 — с M15a; собирается без JACK) |
| stb_vorbis (из того же stb) | коммит 9f755b6 | public domain / MIT | аудио (декодер Ogg Vorbis) |
| [TinySoundFont и TinyMidiLoader](https://github.com/schellingb/TinySoundFont) | коммит a3621a1 (17.11.2026; релизов нет) | MIT (TinyMidiLoader — zlib) | аудио (M15d): разбор MIDI и синтез по SoundFont в потоке звука. Реализация — `third_party/tsf_impl.c`, память библиотеки — через счётчик `third_party/tsf_alloc.cpp` (тесты: синтез её не выделяет) |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | v0.18.0 + правки | MIT | плагины на JavaScript и выражения в данных — формулы урона (только библиотека, без консоли и os/std). `quickjs.c` собирается с правками `cmake/PatchQuickJS.cmake` (копия в папке сборки): лимит времени плагинов (1–4), исправления из master, которых нет в 0.18.0 (5–25), свои исправления порчи памяти при её нехватке во время компиляции (26–31). При смене версии настройка останавливается на правке, текст которой не найден: каждую правку нужно пересмотреть, а перенесённые из master, которые уже вошли в выпуск, — убрать |
| [zstd](https://github.com/facebook/zstd) | v1.5.7 | BSD-3-Clause | данные (сжатие тела файлов сохранения; только lib/common, compress, decompress, без ассемблера и многопоточности). v1.6.0 (23.11.2026) — моложе двух недель на 29.11.2026 |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.93.0-docking | MIT | редактор (интерфейс с докингом; свой бэкенд отрисовки поверх модуля рендера, ввод — `imgui_impl_sdl3`, растеризация — `imgui_freetype`; только Windows и Linux). v1.93.1-docking (26.11.2026) — моложе двух недель на 29.11.2026 |
| [glslang](https://github.com/KhronosGroup/glslang) | 16.6.0 | BSD-3-Clause (части — BSD-2-Clause, MIT, Apache-2.0; `LICENSE.txt` в исходниках) | **только редактор и `rccfrg-build`**: компиляция шейдеров плагинов GLSL → SPIR-V (M13e, `editor/src/shaders/`), с отражением для проверки интерфейса шейдера. Без утилит, тестов, HLSL и оптимизатора SPIR-V (SPIRV-Tools не нужны); в плеер не входит — плеер получает готовый SPIR-V. 16.7.0 (01.12.2026) — моложе двух недель на 09.12.2026 |
| [libogg](https://github.com/xiph/ogg) и [libvorbis](https://github.com/xiph/vorbis) | v1.3.6 и v1.3.7 | BSD-3-Clause | **только редактор** (M15e): кодер Ogg Vorbis — перевод AAC (при импорте) и больших WAV и FLAC («Ресурсы» → «Перевести в Ogg») в Ogg Vorbis, модуль `editor/src/transcode/`. Только libogg (`bitwise.c`, `framing.c`) и кодер libvorbis с `vorbisenc.c`, без vorbisfile (Ogg в редакторе, как и в игре, декодирует stb_vorbis); свой CMake библиотек не подключается. В плеер и `rccfrg-build` не входит. AAC декодирует система: Media Foundation (Windows) или программа ffmpeg (Linux) — их код в редактор не входит |
| [Tracy](https://github.com/wolfpld/tracy) | v0.15.0 | BSD-3-Clause | профайлер для разработчиков движка — только со сборкой `-DRCCFRG_TRACY=ON` (по умолчанию выключено, в плеер для игроков не входит): зоны профайлера движка (`core/profiler.hpp`) — ещё и зоны Tracy, режим «по запросу» (`TRACY_ON_DEMAND`). Окно Tracy (сервер) той же версии ставится отдельно |
| [doctest](https://github.com/doctest/doctest) | v2.4.11 | MIT | тесты |

Java-обвязка SDL для Android скопирована из того же релиза SDL в `android/app/src/main/java/org/libsdl/app/` (см. `tools/sync_sdl_android.py`).
