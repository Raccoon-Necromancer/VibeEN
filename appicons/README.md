# Значки приложений

Исходники значков редактора, плеера (решение 2 [плана M6](../docs/milestones/M6.md)), сборщика игры `rccfrg-build` и строк меню редактора (M11a). Имя файла называет приложение и ОС. Чтобы заменить значок, положите сюда файл **с тем же именем** и запустите

```bash
python3 tools/make_app_icons.py
```

Скрипту нужен Pillow (как и `tools/make_demo_assets.py`). Всё, что он создаёт, лежит в репозитории, поэтому сборке Pillow не нужен.

| Файл | Что это | Куда идёт |
|---|---|---|
| `EditorIconWindows.ico` | редактор, Windows: `.ico` с размерами 16–256 | как есть — ресурс `rccfrg-editor.exe` (`editor/res/editor.rc.in`): значок в Проводнике, на панели задач, в Alt+Tab и у окна |
| `PlayerIconWindows.ico` | плеер, Windows | как есть — ресурс `rccfrg-player.exe` (`player/res/player.rc.in`) |
| `BuilderIconWindows.ico` | сборщик игры, Windows | как есть — ресурс `rccfrg-build.exe` (`editor/res/build.rc.in`): значок в Проводнике и в заголовке окна консоли |
| `EditorIconLinux.png` | редактор, PNG около 834×834 с прозрачным фоном | `editor/res/editor_icon.png.inc` — значок окна (PNG 256, встроен в программу); `packaging/linux/icons/hicolor/<N>x<N>/apps/rccfrg-editor.png` — меню приложений Linux (16–512) |
| `PlayerIconLinux.png` | плеер, PNG | `player/res/player_icon.png.inc` — значок окна; `packaging/linux/icons/…/rccfrg-player.png`; **значок APK** — `android/app/src/main/res/mipmap-*` (обычный 48–192 px, круглый, адаптивный: рисунок в безопасной зоне на фоне цвета его края — `values/ic_launcher_background.xml`) |
| `BuilderIconLinux.png` | сборщик игры, PNG | `editor/res/build_icon.png.inc` — значок в шапке окна «Собрать игру…» редактора (PNG 128, на всех ОС: у консольной программы Linux своего значка нет); `packaging/linux/icons/…/rccfrg-build.png` — `install.sh` ставит его в тему значков (ярлыка у сборщика нет) |
| `EditorMenuIcons.webp` | лист значков строк меню редактора: верхний ряд — 10 значков в золотых рамках (Проект, Правка, Карта, Вид, Игра; База данных, Тайлмаппер, Строки, Ресурсы, Плагины), ниже — те же значки мельче (скрипт их не берёт). Значков окон «Геймплей», «Технологии» и «Графика» (M14a) на листе пока нет: скрипт рисует затычки в том же виде (меч и щит, шестерня, палитра). Когда они появятся в конце верхнего ряда (13 значков в том же порядке), скрипт возьмёт их | `editor/icons/menu.png` — атлас: 13 значков (10 листа, затем три окна M14a), углы за скруглением прозрачны, размеры 16, 20, 24, 32, 40, 48, 64, 80, 96, 128; редактор берёт размер под масштаб интерфейса |

Плейтест и тестовый бой редактора — окна плеера, у них значок плеера.

## Linux: меню приложений

В архиве CI `rccfrg-linux.tar.gz` рядом с программами лежат `icons/`, `rccfrg-editor.desktop`, `rccfrg-player.desktop` и `install.sh` (из `packaging/linux/`). `./install.sh` добавляет редактор и плеер в меню приложений текущего пользователя (`~/.local/share`) и ставит значок сборщика в тему значков, `./install.sh --uninstall` убирает их оттуда. Ярлык называется по идентификатору программы (`dev.raccoonforge.editor`, `dev.raccoonforge.player` — класс окна X11 и `app_id` Wayland): на Wayland GNOME значок окна берётся только из установленного ярлыка.
