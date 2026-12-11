# Сторонние ресурсы демо-проекта

Здесь перечислены все ресурсы, которые сделаны не в проекте. Графику (тайлсет, листы персонажей, скин окна, лист иконок, портреты, фон титула, врагов, фон боя, листы эффектов боя и значок игры) рисует скрипт [`tools/make_demo_assets.py`](../../../tools/make_demo_assets.py) — это собственная работа проекта, в этом списке её нет. SoundFont и мелодию шкатулки синтезирует тот же скрипт (M15d) — они тоже собственная работа, но, как всякий звук демо, записаны с источником и лицензией в [раздел ниже](#soundfont-и-мелодия-midi).

Ресурсы RPG Maker не используются ни в каком виде ([ADR-0003](../../../docs/decisions/0003-own-formats-no-mz.md)).

## Шрифт

| Файл | Название | Автор | Источник | Лицензия |
|---|---|---|---|---|
| `fonts/Inter-Regular.ttf` | Inter 4.1 | The Inter Project Authors | https://github.com/rsms/inter | SIL Open Font License 1.1 (текст — `fonts/OFL.txt`) |

## Музыка и звуки

Вся музыка и все звуки — CC0 (общественное достояние): их можно использовать, менять и распространять без указания автора, в том числе в коммерческих играх. Лицензия проверена на странице каждого файла 28.11.2026, а у звуков меню, музыки титула, музыки боя, фанфар и звуков боя — 29.11.2026. Авторы указаны из уважения к их работе.

| Файл | Название | Автор | Источник | Лицензия | Что изменено |
|---|---|---|---|---|---|
| `audio/music/meadow.ogg` | Exploration1 — Grasslands (из «JRPG Music Pack #1 [Exploration]») | Juhani Junkala (SubspaceAudio) | https://opengameart.org/content/jrpg-pack-1-exploration | CC0 1.0 | перекодировано в Ogg Vorbis, качество 1 |
| `audio/music/title.ogg` | Exploration4 — Prairie Nights (из «JRPG Music Pack #1 [Exploration]») | Juhani Junkala (SubspaceAudio) | https://opengameart.org/content/jrpg-pack-1-exploration | CC0 1.0 | перекодировано в Ogg Vorbis, качество 1 (музыка титула) |
| `audio/music/house.ogg` | The Old Tower Inn (полная версия и версия-петля) | RandomMind | https://opengameart.org/content/medieval-the-old-tower-inn | CC0 1.0 | вступление (отсчёты 0–215890) из `The_Old_Tower_Inn.mp3`, дальше петля `Loop_The_Old_Tower_Inn.wav`, последние 4096 отсчётов петли сведены с концом вступления — стык без щелчка; теги LOOPSTART=215891 и LOOPLENGTH=2202856 (M15b), Ogg Vorbis, качество 1 (лицензия проверена 10.12.2026) |
| `audio/sounds/cursor.ogg` | beep-03 (из «Interface beeps») | bart | https://opengameart.org/content/interface-beeps | CC0 1.0 | моно, первые 0,2 с с затуханием, Ogg Vorbis |
| `audio/sounds/cancel.ogg` | beep-01 (из «Interface beeps») | bart | https://opengameart.org/content/interface-beeps | CC0 1.0 | моно, первые 0,22 с с затуханием, Ogg Vorbis |
| `audio/sounds/ok.ogg` | 8bit Menu Select | Fupi | https://opengameart.org/content/8bit-menu-select | CC0 1.0 | моно, первые 0,3 с с затуханием, Ogg Vorbis |
| `audio/sounds/buy.ogg` | item_coins_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, затухание с 0,3 с, Ogg Vorbis |
| `audio/sounds/use.ogg` | item_gem_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis |
| `audio/sounds/equip.ogg` | metal_03 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, затухание с 0,33 с, Ogg Vorbis |
| `audio/sounds/error.ogg` | beep-00 (из «Interface beeps») | bart | https://opengameart.org/content/interface-beeps | CC0 1.0 | первые 0,09 с на октаву ниже и громче, дважды с паузой — «нельзя», моно, Ogg Vorbis |
| `audio/music/battle.ogg` | Action3 — Preparing For Battle (из «JRPG Music Pack #5 [Action]») | Juhani Junkala (SubspaceAudio) | https://opengameart.org/content/jrpg-pack-5-action | CC0 1.0 | 44,1 кГц, Ogg Vorbis, качество 1 (музыка боя по умолчанию) |
| `audio/music/boss.ogg` | Action1 — Encounter With The Witches (из «JRPG Music Pack #5 [Action]») | Juhani Junkala (SubspaceAudio) | https://opengameart.org/content/jrpg-pack-5-action | CC0 1.0 | 44,1 кГц, Ogg Vorbis, качество 1 (бой с вороной) |
| `audio/music/defeat.ogg` | Medieval Defeat Theme (`defeat.wav`) | RandomMind | https://opengameart.org/content/medieval-defeat-theme | CC0 1.0 | из WAV в Ogg Vorbis, качество 1 (музыка окна «Поражение»; лицензия проверена 29.11.2026) |
| `audio/jingles/victory.ogg` | Victory Fanfare Short (`Heavy_ConceptB.wav`) | cynicmusic | https://opengameart.org/content/victory-fanfare-short | CC0 1.0 | из WAV в Ogg Vorbis, качество 2 (джингл победы; до M15a — `audio/music/victory.ogg`) |
| `audio/sounds/slash.ogg` | blade_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (анимация «Удар») |
| `audio/sounds/thump.ogg` | wood_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Удар хвостом») |
| `audio/sounds/heal.ogg` | spell_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Исцеление») |
| `audio/sounds/lullaby.ogg` | spell_02 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Колыбельная») |
| `audio/sounds/thorns.ogg` | stones_04 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Шипы») |
| `audio/sounds/splash.ogg` | creature_slime_02 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Слизь») |
| `audio/sounds/peck.ogg` | wood_03 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Клевок») |
| `audio/sounds/caw.ogg` | creature_roar_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Карканье») |
| `audio/sounds/thunder.ogg` | sfx100v2_thunder_01 (из «100 CC0 SFX #2») | rubberduck | https://opengameart.org/content/100-cc0-sfx-2 | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (гром грозы, «Система → Звуки»; лицензия проверена 08.12.2026) |
| `audio/sounds/cheer.ogg` | item_gem_04 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Клич») |
| `audio/sounds/bite.ogg` | creature_monster_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Укус») |
| `audio/sounds/dew.ogg` | item_gem_03 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis («Роса») |
| `audio/sounds/encounter.ogg` | blade_03 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (встреча с врагом) |
| `audio/sounds/enemy_damage.ogg` | creature_hurt_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (враг получил урон) |
| `audio/sounds/actor_damage.ogg` | creature_hurt_02 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (боец партии получил урон) |
| `audio/sounds/enemy_collapse.ogg` | creature_die_01 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (враг повержен) |
| `audio/sounds/actor_collapse.ogg` | creature_misc_05 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (боец без сил) |
| `audio/sounds/recovery.ogg` | item_gem_02 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (лечение) |
| `audio/sounds/miss.ogg` | blade_02 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (промах и уклонение) |
| `audio/sounds/escape.ogg` | wood_04 (из «80 CC0 RPG SFX») | rubberduck | https://opengameart.org/content/80-cc0-rpg-sfx | CC0 1.0 | моно, 44,1 кГц, Ogg Vorbis (побег) |
| `audio/ambience/birds.ogg` | Forest Ambience (`Forest_Ambience.mp3`) | TinyWorlds | https://opengameart.org/content/forest-ambience | CC0 1.0 | 44,1 кГц, громче на 25 дБ (пик −3 дБ), Ogg Vorbis, качество 1 (фон луга — птицы; лицензия проверена 10.12.2026) |
| `audio/ambience/wind.ogg` | wind1 (`wind1.wav`) | Luke.RUSTLTD | https://opengameart.org/content/wind1 | CC0 1.0 | первые 30 с, начало (0–2 с) смешано с отрезком 30–32 с — бесшовная петля, громче на 18 дБ, Ogg Vorbis, качество 0 (ветер луга и дома; лицензия проверена 10.12.2026) |
| `audio/ambience/fire.ogg` | Fireplace Sound loop (`fire.wav`) | PagDev | https://opengameart.org/content/fireplace-sound-loop | CC0 1.0 | моно, первые 20 с (без первых 8192 отсчётов), конец сведён с началом — бесшовная петля, громче на 17 дБ, Ogg Vorbis, качество 1 (треск очага в доме — источник звука, M15b; лицензия проверена 10.12.2026) |
| `audio/ambience/brook.ogg` | water_flowing (из «30 CC0 SFX loops», `sfx_loops.zip`) | rubberduck | https://opengameart.org/content/30-cc0-sfx-loops | CC0 1.0 | моно, 44,1 кГц, конец сведён с началом — бесшовная петля, громче на 13 дБ, Ogg Vorbis, качество 1 (ручей у мостика на лугу — источник звука, M15b; лицензия проверена 10.12.2026) |
| `audio/sounds/step-grass.ogg` | Fantozzi-SandL1 (из «Fantozzi's Footsteps (Grass/Sand & Stone)», `Fantozzi-footsteps.7z`) | Fantozzi | https://opengameart.org/content/fantozzis-footsteps-grasssand-stone | CC0 1.0 | моно, тише на 3 дБ, Ogg Vorbis, качество 1 (шаг по траве и земле, M15b; лицензия проверена 10.12.2026) |
| `audio/sounds/step-floor.ogg` | Fantozzi-StoneL1 (оттуда же) | Fantozzi | https://opengameart.org/content/fantozzis-footsteps-grasssand-stone | CC0 1.0 | моно, тише на 4 дБ, Ogg Vorbis, качество 1 (шаг по полу дома и мостику, M15b; лицензия проверена 10.12.2026) |
| `audio/sounds/neighbor-call.ogg` | greet0 (из «Voice Clip Pack - Male Adventurer RPG», `RPG Male Adventurer.zip`) | wolfwoot (Brandon Song) | https://opengameart.org/content/voice-clip-pack-male-adventurer-rpg | CC0 1.0 | моно, тише на 1 дБ, Ogg Vorbis, качество 3 (оклик Соседа сверху в погребе — эхо «Пещеры», M15c; лицензия проверена 10.12.2026) |
| `audio/ambience/drip.wav` | Dripping water loop (`atmosbasement.mp3_.flac`) | Independent.nu (выложил qubodup) | https://opengameart.org/content/dripping-water-loop | CC0 1.0 | моно, 22,05 кГц, громче на 2 дБ, 210 блоков IMA ADPCM (19,44 с), последние 0,5 с сведены с первыми — петля с 0,5 с до конца без щелчка, петля — в блоке `smpl` (WAV IMA ADPCM, M15e; делает [`tools/make_cellar_drip.py`](../../../tools/make_cellar_drip.py); капель в погребе — фон карты с эхом «Пещеры»; лицензия проверена 11.12.2026) |
| `audio/jingles/item.ogg` | Win Jingle, вариант WinHarpsichord (из `winjingle.zip`) | Fupi | https://opengameart.org/content/win-jingle | CC0 1.0 | 44,1 кГц, без тишины в конце, затухание с 2,6 с, громче на 11 дБ, Ogg Vorbis, качество 3 (джингл «Находка» у сундука; лицензия проверена 10.12.2026) |
| `audio/jingles/levelup.ogg` | jingles_STEEL02 (из «85 Short music jingles») | Kenney | https://opengameart.org/content/85-short-music-jingles | CC0 1.0 | 44,1 кГц, тише на 1 дБ, Ogg Vorbis, качество 3 (джингл нового уровня; лицензия проверена 10.12.2026) |

## SoundFont и мелодия MIDI

Собственная работа проекта (M15d), отдана в общественное достояние — CC0 1.0. Оба файла синтезирует скрипт [`tools/demo_audio.py`](../../../tools/demo_audio.py) (его зовёт `tools/make_demo_assets.py`): простые волны с огибающими, без чужих сэмплов. Тот же SoundFont кладётся в шаблон нового проекта.

| Файл | Название | Автор | Источник | Лицензия | Что изменено |
|---|---|---|---|---|---|
| `audio/soundfonts/default.sf2` | Raccoon GM — SoundFont по умолчанию: 15 инструментов на все 128 программ General MIDI и набор ударных | Raccoon RPG Forge | `tools/demo_audio.py` | CC0 1.0 | — |
| `audio/music/musicbox.mid` | Мелодия шкатулки (вальс 3/4, 100 ударов в минуту, петля с метки CC111) | Raccoon RPG Forge | `tools/demo_audio.py` | CC0 1.0 | — |

Перекодирование (ffmpeg и oggenc из vorbis-tools):

```bash
ffmpeg -i "Exploration1 - Grasslands.ogg" -f wav - | oggenc -q 1 -o music/meadow.ogg -
# музыка дома (M15b): вступление из полной версии + петля; конец петли сведён с концом вступления (4096 отсчётов)
ffmpeg -i The_Old_Tower_Inn.mp3 -i Loop_The_Old_Tower_Inn.wav -filter_complex "[0]asplit[a][b];[a]atrim=end_sample=215891[i];[b]atrim=start_sample=211795:end_sample=215891,asetpts=PTS-STARTPTS,afade=t=in:ns=4096:curve=qsin[p];[1]asplit[c][d];[c]atrim=end_sample=2198760[m];[d]atrim=start_sample=2198760,asetpts=PTS-STARTPTS,afade=t=out:ns=4096:curve=qsin[t];[t][p]amix=inputs=2:normalize=0[x];[i][m][x]concat=n=3:v=0:a=1" -f wav - | oggenc -q 1 -c LOOPSTART=215891 -c LOOPLENGTH=2202856 -o music/house.ogg -
ffmpeg -i "Exploration4 - Prairie Nights.ogg" -f wav - | oggenc -q 1 -o music/title.ogg -
ffmpeg -i beep-03.wav -ac 1 -t 0.2 -af "afade=t=out:st=0.12:d=0.08" -f wav - | oggenc -q 3 -o sounds/cursor.ogg -
ffmpeg -i beep-01.wav -ac 1 -t 0.22 -af "afade=t=out:st=0.14:d=0.08" -f wav - | oggenc -q 3 -o sounds/cancel.ogg -
ffmpeg -i vgmenuselect_0.ogg -ac 1 -t 0.3 -af "afade=t=out:st=0.2:d=0.1" -f wav - | oggenc -q 3 -o sounds/ok.ogg -
ffmpeg -i item_coins_01.ogg -ac 1 -ar 44100 -af "afade=t=out:st=0.3:d=0.1" -f wav - | oggenc -q 3 -o sounds/buy.ogg -
ffmpeg -i item_gem_01.ogg -ac 1 -ar 44100 -f wav - | oggenc -q 3 -o sounds/use.ogg -
ffmpeg -i metal_03.ogg -ac 1 -ar 44100 -af "afade=t=out:st=0.33:d=0.09" -f wav - | oggenc -q 3 -o sounds/equip.ogg -
ffmpeg -i "Action3 - Preparing For Battle.ogg" -ar 44100 -f wav - | oggenc -q 1 -o music/battle.ogg -
ffmpeg -i "Action1 - Encounter With The Witches.ogg" -ar 44100 -f wav - | oggenc -q 1 -o music/boss.ogg -
ffmpeg -i Heavy_ConceptB.wav -ar 44100 -f wav - | oggenc -q 2 -o jingles/victory.ogg -
ffmpeg -i defeat.wav -ar 44100 -f wav - | oggenc -q 1 -o music/defeat.ogg -
# фон и джинглы (M15a); ветер — петля: начало вплетено в отрезок 30–32 с (четверть синуса), стык без щелчка
ffmpeg -i Forest_Ambience.mp3 -ar 44100 -af "volume=25dB" -f wav - | oggenc -q 1 -o ambience/birds.ogg -
ffmpeg -i wind1.wav -i wind1.wav -i wind1.wav -filter_complex "[0]atrim=0:2,afade=t=in:d=2:curve=qsin[h];[1]atrim=30:32,asetpts=PTS-STARTPTS,afade=t=out:d=2:curve=qsin[t];[h][t]amix=inputs=2:normalize=0[x];[2]atrim=2:30,asetpts=PTS-STARTPTS[m];[x][m]concat=n=2:v=0:a=1,volume=18dB" -f wav - | oggenc -q 0 -o ambience/wind.ogg -
ffmpeg -i WinHarpsichord.ogg -ar 44100 -af "silenceremove=stop_periods=1:stop_duration=0.3:stop_threshold=-55dB,afade=t=out:st=2.6:d=0.4,volume=11dB" -f wav - | oggenc -q 3 -o jingles/item.ogg -
ffmpeg -i jingles_STEEL02.ogg -ar 44100 -af "volume=-1dB" -f wav - | oggenc -q 3 -o jingles/levelup.ogg -
# источники звука и шаги (M15b); петли — конец сведён с началом (четверть синуса), стык без щелчка
ffmpeg -i fire.wav -filter_complex "[0]pan=mono|c0=0.5*c0+0.5*c1,asplit=3[a][b][c];[a]atrim=start_sample=8192:end_sample=882000,asetpts=PTS-STARTPTS[m];[b]atrim=start_sample=882000:end_sample=890192,asetpts=PTS-STARTPTS,afade=t=out:ns=8192:curve=qsin[t];[c]atrim=end_sample=8192,afade=t=in:ns=8192:curve=qsin[h];[t][h]amix=inputs=2:normalize=0[x];[m][x]concat=n=2:v=0:a=1,volume=17dB" -f wav - | oggenc -q 1 -o ambience/fire.ogg -
ffmpeg -i water_flowing.ogg -filter_complex "[0]pan=mono|c0=0.5*c0+0.5*c1,aresample=44100,asplit=3[a][b][c];[a]atrim=start_sample=1024:end_sample=82026,asetpts=PTS-STARTPTS[m];[b]atrim=start_sample=82026:end_sample=83050,asetpts=PTS-STARTPTS,afade=t=out:ns=1024:curve=qsin[t];[c]atrim=end_sample=1024,afade=t=in:ns=1024:curve=qsin[h];[t][h]amix=inputs=2:normalize=0[x];[m][x]concat=n=2:v=0:a=1,volume=13dB" -f wav - | oggenc -q 1 -o ambience/brook.ogg -
ffmpeg -i Fantozzi-SandL1.ogg -af "pan=mono|c0=0.5*c0+0.5*c1,volume=-3dB" -f wav - | oggenc -q 1 -o sounds/step-grass.ogg -
ffmpeg -i Fantozzi-StoneL1.ogg -af "pan=mono|c0=0.5*c0+0.5*c1,volume=-4dB" -f wav - | oggenc -q 1 -o sounds/step-floor.ogg -
# голос Соседа (M15c)
ffmpeg -i greet0.wav -af "pan=mono|c0=0.5*c0+0.5*c1,volume=-1dB" -f wav - | oggenc -q 3 -o sounds/neighbor-call.ogg -
# звуки боя из «80 CC0 RPG SFX»: slash ← blade_01, thump ← wood_01, heal ← spell_01 … (см. таблицу)
ffmpeg -i blade_01.ogg -ac 1 -ar 44100 -f wav - | oggenc -q 3 -o sounds/slash.ogg -
ffmpeg -i beep-00.wav -filter_complex "[0]atrim=0:0.09,asetrate=44100*0.5,aresample=44100,volume=1.6,afade=t=out:st=0.12:d=0.06,asplit[b][c];[c]adelay=200[d];[b][d]amix=inputs=2:normalize=0,pan=mono|c0=c0,alimiter=limit=0.95" -f wav - | oggenc -q 3 -o sounds/error.ogg -
```
