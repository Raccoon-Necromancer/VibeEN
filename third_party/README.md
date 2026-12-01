# Сторонние библиотеки

Исходники библиотек скачиваются при конфигурации CMake (`cmake/Dependencies.cmake`, `cmake/Doctest.cmake`) и в репозиторий не попадают. Исключение — wasmtime: скачивается готовый архив C API релиза (заголовки и библиотеки), а не исходники. Здесь лежат только единицы трансляции с реализациями header-only библиотек.

FTL требует упомянуть FreeType в документации к распространяемой программе: «Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.» С M6d эта фраза и тексты лицензий библиотек, которые входят в плеер, лежат в папке `licenses/engine/` собранной игры: список — [`packaging/licenses/README.md`](../packaging/licenses/README.md), тексты CMake берёт из исходников библиотек (`editor/CMakeLists.txt`). Новая библиотека в плеере — строка и там. В экран «О программе» фразу ещё предстоит включить.

| Библиотека | Версия | Лицензия | Где используется |
|---|---|---|---|
| [SDL3](https://github.com/libsdl-org/SDL) | release-3.4.20 | zlib | ядро, ввод, окно и Vulkan-поверхность |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | vulkan-sdk-1.4.363.0 | Apache-2.0 | рендер |
| [volk](https://github.com/zeux/volk) | vulkan-sdk-1.4.363.0 | MIT | рендер (загрузка функций Vulkan) |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | v3.5.0 | MIT | рендер (память GPU) |
| [stb_image, stb_image_write](https://github.com/nothings/stb) | коммит 9f755b6 | public domain / MIT | рендер (загрузка PNG, снимки кадра) |
| [nlohmann/json](https://github.com/nlohmann/json) | v3.12.0 | MIT | данные (разбор JSON) |
| [EnTT](https://github.com/skypjack/entt) | v3.16.0 | MIT | сцена и геймплей (сущности и компоненты) |
| [FreeType](https://github.com/freetype/freetype) | VER-2-15-0 | FTL (BSD-подобная) | рендер (растеризация глифов) |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 15.1.0 | MIT | рендер (сборка строк из глифов) |
| [miniaudio](https://github.com/mackron/miniaudio) | 0.11.26 | public domain / MIT-0 | аудио (вывод звука, декодеры; собирается без JACK, FLAC и MP3) |
| stb_vorbis (из того же stb) | коммит 9f755b6 | public domain / MIT | аудио (декодер Ogg Vorbis) |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | v0.18.0 | MIT | плагины на JavaScript и выражения в данных — формулы урона (только библиотека, без консоли и os/std) |
| [zstd](https://github.com/facebook/zstd) | v1.5.7 | BSD-3-Clause | данные (сжатие тела файлов сохранения; только lib/common, compress, decompress, без ассемблера и многопоточности). v1.6.0 (23.11.2026) — моложе двух недель на 29.11.2026 |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.93.0-docking | MIT | редактор (интерфейс с докингом; свой бэкенд отрисовки поверх модуля рендера, ввод — `imgui_impl_sdl3`, растеризация — `imgui_freetype`; только Windows и Linux). v1.93.1-docking (26.11.2026) — моложе двух недель на 29.11.2026 |
| [Tracy](https://github.com/wolfpld/tracy) | v0.15.0 | BSD-3-Clause | профайлер для разработчиков движка — только со сборкой `-DRCCFRG_TRACY=ON` (по умолчанию выключено, в плеер для игроков не входит): зоны профайлера движка (`core/profiler.hpp`) — ещё и зоны Tracy, режим «по запросу» (`TRACY_ON_DEMAND`). Окно Tracy (сервер) той же версии ставится отдельно |
| [wasmtime](https://github.com/bytecodealliance/wasmtime) (C API) | v50.0.2 | Apache-2.0 WITH LLVM-exception | редактор — среда WebAssembly плагинов редактора (план M6f, [ADR-0005](../docs/decisions/0005-editor-plugins-wasm.md)); в плеер и Android не входит. Готовый архив C API релиза (сборка wasmtime требует Rust) — URL и SHA-256 в `cmake/Dependencies.cmake`; Linux — статически, Windows — `wasmtime.dll` рядом с `rccfrg-editor.exe`. v50.0.3 (19.11.2026) и v51.0.0 (20.11.2026) — моложе двух недель на 01.12.2026 |
| [doctest](https://github.com/doctest/doctest) | v2.4.11 | MIT | тесты |

Java-обвязка SDL для Android скопирована из того же релиза SDL в `android/app/src/main/java/org/libsdl/app/` (см. `tools/sync_sdl_android.py`).
