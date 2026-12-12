# Лицензии библиотек движка

Игра собрана на движке Raccoon RPG Forge. В её программе (плеере) есть код библиотек, перечисленных ниже; их лицензии требуют прикладывать свои тексты к распространяемой программе — они лежат в этой папке.

Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.

| Библиотека | Лицензия | Файл |
|---|---|---|
| SDL3 | zlib | `SDL3-LICENSE.txt` |
| Vulkan-Headers | Apache-2.0 | `Vulkan-Headers-LICENSE.md` |
| volk | MIT | `volk-LICENSE.md` |
| Vulkan Memory Allocator | MIT | `VulkanMemoryAllocator-LICENSE.txt` |
| stb (stb_image, stb_image_write, stb_vorbis) | public domain / MIT | `stb-LICENSE.txt` |
| FreeType | FTL (FreeType License) | `FreeType-LICENSE.txt`, `FreeType-FTL.txt` |
| HarfBuzz | MIT | `HarfBuzz-COPYING.txt` |
| miniaudio | public domain / MIT-0 | `miniaudio-LICENSE.txt` |
| QuickJS-ng | MIT | `QuickJS-ng-LICENSE.txt` |
| zstd | BSD-3-Clause | `zstd-LICENSE.txt` |
| nlohmann/json | MIT | `nlohmann-json-LICENSE.txt` |
| EnTT | MIT | `EnTT-LICENSE.txt` |
| TinySoundFont (с TinyMidiLoader) | MIT (TinyMidiLoader — zlib) | `TinySoundFont-LICENSE.txt` |

Версии библиотек — в `third_party/README.md` исходников движка. Этот файл и тексты лицензий при сборке редактора попадают в папку `editor/licenses/` рядом с ним (`editor/CMakeLists.txt`), а сборщик игры копирует их в папку `licenses/engine/` собранной игры.
