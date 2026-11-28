# Сторонние ресурсы демо-проекта

Здесь перечислены все ресурсы, которые сделаны не в проекте. Графику (тайлсет, персонажей, скин окна) рисует скрипт [`tools/make_demo_assets.py`](../../../tools/make_demo_assets.py) — это собственная работа проекта, в этом списке её нет.

Ресурсы RPG Maker не используются ни в каком виде ([ADR-0003](../../../docs/decisions/0003-own-formats-no-mz.md)).

## Шрифт

| Файл | Название | Автор | Источник | Лицензия |
|---|---|---|---|---|
| `fonts/Inter-Regular.ttf` | Inter 4.1 | The Inter Project Authors | https://github.com/rsms/inter | SIL Open Font License 1.1 (текст — `fonts/OFL.txt`) |

## Звук

Все звуки — CC0 (общественное достояние): их можно использовать, менять и распространять без указания автора, в том числе в коммерческих играх. Лицензия проверена на странице каждого файла 28.11.2026. Авторы указаны из уважения к их работе.

| Файл | Название | Автор | Источник | Лицензия | Что изменено |
|---|---|---|---|---|---|
| `audio/music/meadow.ogg` | Exploration1 — Grasslands (из «JRPG Music Pack #1 [Exploration]») | Juhani Junkala (SubspaceAudio) | https://opengameart.org/content/jrpg-pack-1-exploration | CC0 1.0 | перекодировано в Ogg Vorbis, качество 1 |
| `audio/music/house.ogg` | The Old Tower Inn (версия-петля) | RandomMind | https://opengameart.org/content/medieval-the-old-tower-inn | CC0 1.0 | из `Loop_The_Old_Tower_Inn.wav` в Ogg Vorbis, качество 1 |
| `audio/sounds/cursor.ogg` | beep-03 (из «Interface beeps») | bart | https://opengameart.org/content/interface-beeps | CC0 1.0 | моно, первые 0,2 с с затуханием, Ogg Vorbis |
| `audio/sounds/cancel.ogg` | beep-01 (из «Interface beeps») | bart | https://opengameart.org/content/interface-beeps | CC0 1.0 | моно, первые 0,22 с с затуханием, Ogg Vorbis |
| `audio/sounds/ok.ogg` | 8bit Menu Select | Fupi | https://opengameart.org/content/8bit-menu-select | CC0 1.0 | моно, первые 0,3 с с затуханием, Ogg Vorbis |

Перекодирование (ffmpeg и oggenc из vorbis-tools):

```bash
ffmpeg -i "Exploration1 - Grasslands.ogg" -f wav - | oggenc -q 1 -o music/meadow.ogg -
ffmpeg -i Loop_The_Old_Tower_Inn.wav -f wav - | oggenc -q 1 -o music/house.ogg -
ffmpeg -i beep-03.wav -ac 1 -t 0.2 -af "afade=t=out:st=0.12:d=0.08" -f wav - | oggenc -q 3 -o sounds/cursor.ogg -
ffmpeg -i beep-01.wav -ac 1 -t 0.22 -af "afade=t=out:st=0.14:d=0.08" -f wav - | oggenc -q 3 -o sounds/cancel.ogg -
ffmpeg -i vgmenuselect_0.ogg -ac 1 -t 0.3 -af "afade=t=out:st=0.2:d=0.1" -f wav - | oggenc -q 3 -o sounds/ok.ogg -
```
