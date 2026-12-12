#!/usr/bin/env python3
"""Замеры плеера, редактора и правки проекта (решение 4 плана M7, шаг M7b) — таблица для плана этапа.

Плеер и редактор запускаются под Xvfb с --profile: раз в секунду они пишут сводку кадра "##profile {…}",
а время долгих операций — "##time {…}" (запуск, загрузка карты, сохранения, открытие и проверка проекта,
разбор карты). Правку большого проекта меряет замер-тест набора editor_core
(editor/tests/measure_tests.cpp): мазки, отмена, проверка после правки, поиск мест использования, память
шага истории. Сборку игры под Linux (rccfrg-build) меряет время работы сборщика. Первый и второй запуск плеера
с одной папкой сохранений (--only start) — кэш пайплайнов на диске (M13b). Большой проект —
tools/make_stress_project.py (создаётся, если его нет).

    python3 tools/measure.py --build build/linux-release --json before.json
    python3 tools/measure.py --build build/linux-release --compare before.json

Время ЦП кадра — логика (с событиями и плагинами) и построение кадра: под Xvfb рисует программный Vulkan
(llvmpipe), и время GPU (оно в фазе «отправка») не показательно; фаза «ввод» там — ожидание X-сервера, который
копирует кадр в экран (с окном 640×360 — 0,15 мс вместо 2 мс у 1920×1080), её нет на телефоне. Каждый сценарий идёт --runs раз (по умолчанию 3),
в таблице — медиана.
"""

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
XVFB = ["xvfb-run", "-a", "-s", "-screen 0 1920x1080x24"]

# Сценарии --press — как в одноимённых шагах CI (.github/workflows/ci.yml), на демо.
WALK_TO_GARDENER = "up@10,up@24,ok@160,up@170,up@184,up@198,up@212," + ",".join(
    f"left@{230 + 14 * k}" for k in range(12)) + ",up@400,up@414,up@428,up@442,up@460,ok@470"
DIALOG = WALK_TO_GARDENER + ",ok@580,down@660"
GIFT = WALK_TO_GARDENER + ",ok@580,ok@700,ok@820,ok@940,ok@1060"
MENU = GIFT + ",menu@1150,ok@1180,ok@1210,ok@1240,ok@1270"
SHOP = (GIFT + "," + ",".join(f"down@{1100 + 14 * k}" for k in range(9)) + "," +
        ",".join(f"right@{1226 + 14 * k}" for k in range(8)) + ",ok@1340,ok@1520,ok@1545,down@1555,ok@1565,ok@1580")
BATTLE = "right@10,right@24,right@38,right@52,right@66,up@90,up@104,up@118,up@132,up@146," + ",".join(
    f"ok@{200 + 25 * k}" for k in range(31))
SAVE_LOAD = ("up@10,up@24,ok@160,menu@200,down@206,down@214,down@222,down@230,down@238,ok@250,ok@270,"
             "cancel@290,down@300,down@310,ok@320,left@330,ok@340,ok@420")
# Переход в дом и автозапуск: герой идёт к двери дома Соседа, событие «касание» переносит его в дом.
HOUSE = "down@10,down@24,down@38," + ",".join(f"right@{52 + 14 * k}" for k in range(11)) + ",up@210"
STROLL = "right@30,right@60,up@90,up@120,left@150,left@180,down@210,down@240"
# Дождь у Рыбака (M13b): герой поднимается к мосту и говорит с Рыбаком — команда «Погода», дождь силой 5.
RAIN = ("up@10,up@24,ok@160,up@170,up@184,up@198,up@212,up@226,up@240,up@254,up@268,"
        "right@282,right@296,right@310,right@324,right@338,ok@600,ok@680,ok@740,ok@800,ok@860,ok@920,ok@980")

PLAYER_SCENARIOS = [
    # (ключ, подпись, проект: demo|stress, аргументы)
    ("map", "Карта луга (демо)", "demo", ["--new-game", "--press", STROLL, "--steps", "420"]),
    ("dialog", "Диалог с выбором", "demo", ["--new-game", "--press", DIALOG, "--steps", "680"]),
    ("menu", "Меню, предметы", "demo", ["--new-game", "--press", MENU, "--steps", "1300"]),
    ("shop", "Магазин", "demo", ["--new-game", "--press", SHOP, "--steps", "1600"]),
    ("battle", "Бой со слаймами", "demo", ["--new-game", "--press", BATTLE, "--steps", "1600"]),
    ("save", "Сохранение и загрузка", "demo", ["--new-game", "--press", SAVE_LOAD, "--steps", "520"]),
    ("house", "Переход в дом", "demo", ["--new-game", "--press", HOUSE, "--steps", "560"]),
    # С M13b: сводки — и до дождя, и под дождём (с шага 1000 — 10 с).
    ("rain", "Дождь у Рыбака", "demo", ["--new-game", "--press", RAIN, "--steps", "1600"]),
    # С M13d: луг у дома Соседа в полдень (тени деревьев, дома и персонажей) и ночью (фонари, окна). Плеер до M13d
    # параметр --start-time не знает и показывает то же место без освещения — «до».
    ("noon", "Луг в полдень (тени)", "demo",
     ["--start-map", "meadow", "--start-pos", "31,21", "--start-time", "12:00", "--press", STROLL, "--steps", "420"]),
    ("night", "Луг ночью (фонари)", "demo",
     ["--start-map", "meadow", "--start-pos", "31,21", "--start-time", "22:00", "--press", STROLL, "--steps", "420"]),
    ("stress", "Большая карта (2000 жителей)", "stress", ["--new-game", "--press", STROLL, "--steps", "420"]),
    # Переход с луга на большую карту (M12b): шаг влево — на событие-переход большого проекта, через 2 с после запуска
    # (первая секунда в сводки не идёт).
    ("transfer", "Переход на большую карту", "stress",
     ["--start-map", "meadow", "--start-pos", "20,18", "--press", "left@120", "--steps", "600"]),
]

START_SCENARIOS = [("cold", "первый запуск (кэша пайплайнов нет)"), ("warm", "второй запуск (кэш пайплайнов)")]

EDITOR_SCENARIOS = [
    ("demo", "Демо, карта луга", "demo", []),
    ("stress-map", "Большая карта 256×256", "stress", ["--map", "stress"]),
    ("stress-db", "БД: 1000 персонажей", "stress", ["--database", "actors:1"]),
    ("stress-event", "Событие из 2000 команд", "stress", ["--map", "stress", "--event", "2001"]),
    ("stress-names", "БД: имена, 1000 переменных", "stress", ["--database", "names"]),
]

CPU_PHASES = ["logic", "events", "plugins", "draw"]


def parse_log(text):
    """Сводки ##profile и записи ##time (что → список мс) из лога."""
    profiles, times, memory = [], {}, {}
    for line in text.splitlines():
        if "##profile " in line:
            profiles.append(json.loads(line.split("##profile ", 1)[1]))
        elif "##time " in line:
            record = json.loads(line.split("##time ", 1)[1])
            times.setdefault(record["what"], []).append(record["ms"])
        elif "##memory " in line:
            record = json.loads(line.split("##memory ", 1)[1])
            memory[record["what"]] = record["bytes"]
    return profiles, times, memory


def summarize(profiles, skip_first=True):
    """Средние по секундам: ЦП кадра (мс), фазы, самый долгий кадр, счётчики (наибольшие)."""
    seconds = profiles[1:] if skip_first and len(profiles) > 2 else profiles
    if not seconds:
        return {}
    cpu = [sum(s["phases"].get(p, 0.0) for p in CPU_PHASES) for s in seconds]
    result = {
        "cpu": statistics.mean(cpu),
        "cpuMax": max(cpu),
        "logic": statistics.mean(s["phases"]["logic"] + s["phases"]["events"] + s["phases"]["plugins"]
                                 for s in seconds),
        "draw": statistics.mean(s["phases"]["draw"] for s in seconds),
        "input": statistics.mean(s["phases"]["input"] for s in seconds),
        "frameMax": max(s["frame"]["max"] for s in seconds),
        "drawCalls": max(s["counters"]["drawCalls"] for s in seconds),
        "textureMB": max(s["counters"]["textureBytes"] for s in seconds) / 2**20,
        "bufferMB": max(s["counters"]["bufferBytes"] for s in seconds) / 2**20,
    }
    # Время GPU (M13d): кадр и освещение карты — под Xvfb это программный Vulkan, сравнивать только «до / после».
    gpu = [s["gpu"] for s in seconds if s.get("gpu", -1) >= 0]
    if gpu:
        result["gpu"] = statistics.mean(gpu)
    light = [s["lightGpu"] for s in seconds if s.get("lightGpu", -1) >= 0]
    if light:
        result["lightGpu"] = statistics.mean(light)
    # Выделения памяти за кадр (M12d): медиана по кадрам секунды — средняя по секундам, больше всего за кадр.
    counted = [s["memory"] for s in seconds if s.get("memory", {}).get("counting")]
    if counted:
        result["allocs"] = statistics.mean(m["allocs"] for m in counted)
        result["allocsMax"] = max(m["allocsMax"] for m in counted)
        result["frameKB"] = max(m["frameBytes"] for m in counted) / 1024
    return result


def run(command, cwd=None, env=None, timeout=600):
    completed = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True, timeout=timeout)
    return completed.returncode, completed.stdout + completed.stderr


def median_dicts(runs):
    keys = set().union(*(r.keys() for r in runs)) if runs else set()
    return {k: statistics.median(r[k] for r in runs if k in r) for k in keys}


def median_times(runs, reducer=statistics.median):
    """Время операции: по каждому прогону — медиана записей (или наибольшее), затем медиана прогонов."""
    keys = set().union(*(r.keys() for r in runs)) if runs else set()
    out = {}
    for key in keys:
        values = [reducer(r[key]) for r in runs if key in r]
        out[key] = statistics.median(values)
    return out


def projects(args):
    demo = REPO / "samples" / "demo"
    stress = Path(args.stress)
    if not (stress / "game.rccfrg").exists():
        subprocess.run([sys.executable, str(REPO / "tools" / "make_stress_project.py"), str(stress)], check=True)
    return {"demo": demo, "stress": stress}


def measure_player(args, paths, work):
    player = Path(args.build) / "player" / "rccfrg-player"
    results = {}
    for key, label, project, extra in PLAYER_SCENARIOS:
        if args.only and key not in args.only:
            continue
        summaries, timings = [], []
        for attempt in range(args.runs):
            saves = work / f"saves-{key}-{attempt}"
            shutil.rmtree(saves, ignore_errors=True)
            command = XVFB + [str(player), "--no-validation", "--no-audio", "--profile", "--size", "1920x1080",
                              "--project", str(paths[project]), "--save-dir", str(saves)] + extra
            code, log = run(command)
            if code != 0:
                print(f"плеер, «{label}»: код {code}\n{log[-2000:]}", file=sys.stderr)
            profiles, times, _ = parse_log(log)
            summaries.append(summarize(profiles))
            timings.append(times)
        results[key] = {"label": label, "frame": median_dicts([s for s in summaries if s]),
                        "time": median_times(timings), "timeLast": median_times(timings, lambda v: v[-1])}
        print(f"плеер · {label}: {fmt_frame(results[key]['frame'])}", file=sys.stderr)
    return results


def measure_start(args, paths, work):
    """Холодный и второй запуск (M13b): первый — без кэша пайплайнов на диске, второй — с ним (та же папка
    сохранений). Время до первого кадра, загрузка карты, самый долгий кадр первых 10 с (с первой секундой)."""
    player = Path(args.build) / "player" / "rccfrg-player"
    collected = {"cold": ([], []), "warm": ([], [])}
    for attempt in range(args.runs):
        saves = work / f"saves-start-{attempt}"
        shutil.rmtree(saves, ignore_errors=True)
        for key in ("cold", "warm"):
            command = XVFB + [str(player), "--no-validation", "--no-audio", "--profile", "--size", "1920x1080",
                              "--project", str(paths["demo"]), "--save-dir", str(saves), "--new-game", "--press",
                              STROLL, "--steps", "620"]
            code, log = run(command)
            if code != 0:
                print(f"плеер, запуск «{key}»: код {code}\n{log[-2000:]}", file=sys.stderr)
            profiles, times, _ = parse_log(log)
            collected[key][0].append(summarize(profiles[:10], skip_first=False))
            collected[key][1].append(times)
    results = {}
    for key, label in START_SCENARIOS:
        summaries, timings = collected[key]
        results[key] = {"label": label, "frame": median_dicts([s for s in summaries if s]),
                        "time": median_times(timings)}
        print(f"плеер · {label}: самый долгий кадр {results[key]['frame'].get('frameMax', 0):.1f} мс",
              file=sys.stderr)
    return results


def measure_editor(args, paths, work):
    editor = Path(args.build) / "player" / "rccfrg-editor"
    results = {}
    for key, label, project, extra in EDITOR_SCENARIOS:
        if args.only and key not in args.only:
            continue
        summaries, timings = [], []
        for attempt in range(args.runs):
            settings = work / f"editor-{key}-{attempt}"
            shutil.rmtree(settings, ignore_errors=True)
            command = XVFB + [str(editor), "--lang", "ru", "--no-validation", "--profile", "--size", "1600x900", "--frames",
                              str(args.editor_frames), "--project", str(paths[project]), "--settings-dir",
                              str(settings)] + extra
            code, log = run(command)
            if code != 0:
                print(f"редактор, «{label}»: код {code}\n{log[-2000:]}", file=sys.stderr)
            profiles, times, _ = parse_log(log)
            # Самый долгий кадр от начала открытия проекта до показа карты (M12b). До M12b проект открывался и карта
            # разбиралась до первого кадра: главный поток стоял всё это время.
            if "open-frame-max" not in times and "project-open" in times:
                times["open-frame-max"] = [times["project-open"][0] + times.get("map-reload", [0.0])[0]]
            summaries.append(summarize(profiles))
            timings.append(times)
        results[key] = {"label": label, "frame": median_dicts([s for s in summaries if s]),
                        "time": median_times(timings)}
        print(f"редактор · {label}: {fmt_frame(results[key]['frame'])}", file=sys.stderr)
    # Сохранение всего большого проекта (--resave на копии).
    if not args.only or "resave" in args.only:
        timings = []
        for attempt in range(args.runs):
            copy = work / f"resave-{attempt}"
            shutil.rmtree(copy, ignore_errors=True)
            shutil.copytree(paths["stress"], copy)
            # --resave закрывается до первого кадра, но окно и Vulkan редактор создаёт — нужен Xvfb.
            code, log = run(XVFB + [str(editor), "--lang", "ru", "--no-validation", "--project", str(copy), "--resave", "--profile",
                                    "--settings-dir", str(work / "editor-resave")])
            if code != 0:
                print(f"редактор, --resave: код {code}\n{log[-2000:]}", file=sys.stderr)
            _, times, _ = parse_log(log)
            timings.append(times)
            shutil.rmtree(copy, ignore_errors=True)
        results["resave"] = {"label": "Сохранение всего большого проекта", "frame": {}, "time": median_times(timings)}
    return results


def measure_build(args, paths, work):
    """Сборка игры под Linux сборщиком rccfrg-build (M12d: файлы архива сжимаются параллельно)."""
    builder = Path(args.build) / "player" / "rccfrg-build"
    results = {}
    for key in ("demo", "stress"):
        if args.only and f"build-{key}" not in args.only:
            continue
        timings = []
        for attempt in range(args.runs):
            out = work / f"build-{key}-{attempt}"
            shutil.rmtree(out, ignore_errors=True)
            start = time.monotonic()
            code, log = run([str(builder), "--lang", "ru", "--project", str(paths[key]), "--platform", "linux", "--out",
                             str(out)])
            elapsed = (time.monotonic() - start) * 1000.0
            if code != 0:
                print(f"сборка ({key}): код {code}\n{log[-2000:]}", file=sys.stderr)
                continue
            timings.append({"build-linux": [elapsed]})
            shutil.rmtree(out, ignore_errors=True)
        results[key] = {"time": median_times(timings)}
    return results


def measure_core(args, paths):
    tests = Path(args.build) / "editor" / "rccfrg_editor_core_tests"
    results = {}
    for key, project, map_id in (("stress", "stress", "stress"), ("demo", "demo", "meadow")):
        timings, memories = [], []
        for _ in range(args.runs):
            env = dict(os.environ, RCCFRG_MEASURE_PROJECT=str(paths[project]), RCCFRG_MEASURE_MAP=map_id)
            code, log = run([str(tests), "-tc=Замеры*", "--no-skip"], env=env)
            if code != 0:
                print(f"замер-тест ({key}): код {code}\n{log[-2000:]}", file=sys.stderr)
            _, times, memory = parse_log(log)
            timings.append(times)
            memories.append(memory)
        results[key] = {"time": median_times(timings),
                        "memory": {k: statistics.median(m[k] for m in memories if k in m)
                                   for k in set().union(*(m.keys() for m in memories))}}
    return results


def fmt_frame(frame):
    if not frame:
        return "нет сводок"
    return (f"ЦП {frame['cpu']:.2f} мс (логика {frame['logic']:.2f}, кадр {frame['draw']:.2f}), "
            f"вызовов {frame['drawCalls']:.0f}")


def fmt(value, digits=1, unit=""):
    if value is None:
        return "—"
    return f"{value:.{digits}f}{unit}".replace(".", ",")


def table(results, before=None):
    """Таблица Markdown; с before — столбцы «до» и «после»."""
    rows = []

    def add(name, key_path, digits=1):
        def get(data):
            node = data
            for part in key_path:
                if not isinstance(node, dict) or part not in node:
                    return None
                node = node[part]
            return node
        after = get(results)
        if after is None and (before is None or get(before) is None):
            return
        rows.append((name, None if before is None else get(before), after, digits))

    for key, label, *_ in PLAYER_SCENARIOS:
        add(f"Плеер · {label}: ЦП кадра, мс", ["player", key, "frame", "cpu"], 2)
        add(f"Плеер · {label}: вызовов рисования", ["player", key, "frame", "drawCalls"], 0)
    # С M13d: время GPU кадра и освещения карты (программный Vulkan под Xvfb — только для сравнения «до / после»).
    for key, label, *_ in PLAYER_SCENARIOS:
        if key in ("map", "noon", "night", "house"):
            add(f"Плеер · {label}: GPU кадра, мс", ["player", key, "frame", "gpu"], 2)
            add(f"Плеер · {label}: освещение и тени, мс GPU", ["player", key, "frame", "lightGpu"], 2)
    # С M12d: выделения памяти за кадр (медиана кадров секунды, среднее по секундам) и больше всего за кадр.
    for key, label, *_ in PLAYER_SCENARIOS:
        add(f"Плеер · {label}: выделений за кадр", ["player", key, "frame", "allocs"], 1)
        add(f"Плеер · {label}: выделений за кадр, больше всего", ["player", key, "frame", "allocsMax"], 0)
    add("Плеер · запуск до первого кадра (демо), мс", ["player", "map", "time", "startup"])
    add("Плеер · загрузка данных игры (демо), мс", ["player", "map", "time", "game-data"])
    add("Плеер · загрузка карты луга, мс", ["player", "map", "time", "map-load"])
    # С M13b: кэш пайплайнов на диске — первый запуск и второй.
    for key, label in START_SCENARIOS:
        add(f"Плеер · {label}: до первого кадра, мс", ["start", key, "time", "startup"])
        add(f"Плеер · {label}: загрузка карты луга, мс", ["start", key, "time", "map-load"])
        add(f"Плеер · {label}: самый долгий кадр за первые 10 с, мс", ["start", key, "frame", "frameMax"])
    add("Плеер · запуск до первого кадра (большой проект), мс", ["player", "stress", "time", "startup"])
    add("Плеер · загрузка данных игры (большой проект), мс", ["player", "stress", "time", "game-data"])
    add("Плеер · загрузка большой карты, мс", ["player", "stress", "time", "map-load"])
    add("Плеер · переход в дом, мс", ["player", "house", "timeLast", "map-load"])
    # С M12b карта готовится в фоне: «загрузка» и «переход» — время целиком, от запроса до готовой сцены (главный
    # поток всё это время рисует кадры), а в главном потоке — только сборка сцены (map-create).
    add("Плеер · переход на большую карту, мс", ["player", "transfer", "timeLast", "map-load"])
    add("Плеер · сборка сцены большой карты в главном потоке, мс", ["player", "transfer", "timeLast", "map-create"])
    add("Плеер · самый долгий кадр при переходе на большую карту, мс", ["player", "transfer", "frame", "frameMax"])
    add("Плеер · начало боя, мс", ["player", "battle", "time", "battle-start"])
    add("Плеер · запись сохранения (демо), мс", ["player", "save", "time", "save-write"], 2)
    add("Плеер · чтение сохранения (демо), мс", ["player", "save", "time", "save-read"], 2)
    # С M7b снимок кодируется в своём потоке: в главном — только копия состояния (save-snapshot).
    add("Плеер · снимок для автосохранения в главном потоке (демо), мс", ["player", "map", "time", "save-snapshot"], 2)
    add("Плеер · снимок для автосохранения в главном потоке (большая карта), мс",
        ["player", "stress", "time", "save-snapshot"], 2)
    add("Плеер · кодирование снимка в фоновом потоке (большая карта), мс",
        ["player", "stress", "time", "save-snapshot-encode"], 2)
    add("Плеер · память текстур (демо), МБ", ["player", "map", "frame", "textureMB"])
    add("Плеер · память буферов (демо), МБ", ["player", "map", "frame", "bufferMB"])
    add("Плеер · память буферов (большая карта), МБ", ["player", "stress", "frame", "bufferMB"])
    for key, label, *_ in EDITOR_SCENARIOS:
        add(f"Редактор · {label}: ЦП кадра, мс", ["editor", key, "frame", "cpu"], 2)
    add("Редактор · открытие демо, мс", ["editor", "demo", "time", "project-open"])
    add("Редактор · открытие большого проекта, мс", ["editor", "stress-map", "time", "project-open"])
    add("Редактор · разбор и показ большой карты, мс", ["editor", "stress-map", "time", "map-reload"])
    add("Редактор · самый долгий кадр при открытии большого проекта, мс", ["editor", "stress-map", "time", "open-frame-max"])
    add("Редактор · сохранение всего большого проекта, мс", ["editor", "resave", "time", "project-save"])
    add("Правка · «Проверка» большого проекта, мс", ["core", "stress", "time", "project-check"])
    add("Правка · проверка после мазка (большой проект), мс", ["core", "stress", "time", "project-check-after-edit"])
    add("Правка · главный поток при проверке после мазка (большой проект), мс", ["core", "stress", "time", "check-start"])
    add("Правка · «Проверка» демо, мс", ["core", "demo", "time", "project-check"])
    add("Правка · разбор большой карты, мс", ["core", "stress", "time", "map-parse"])
    add("Правка · начало мазка по большой карте, мс", ["core", "stress", "time", "edit-begin"], 2)
    add("Правка · конец мазка по большой карте, мс", ["core", "stress", "time", "edit-commit"], 2)
    add("Правка · отмена мазка (большая карта), мс", ["core", "stress", "time", "history-undo"], 2)
    add("Правка · повтор мазка (большая карта), мс", ["core", "stress", "time", "history-redo"], 2)
    add("Правка · поиск мест использования персонажа, мс", ["core", "stress", "time", "find-uses-record"])
    add("Правка · поиск мест использования переменной, мс", ["core", "stress", "time", "find-uses-name"])
    add("Правка · число мест у всех имён переменных (раздел «Имена»), мс", ["core", "stress", "time", "name-use-counts"])
    add("Редактор · раздел «Имена»: подсчёт мест в окне, мс", ["editor", "stress-names", "time", "name-use-counts"])
    add("Сборка игры под Linux (демо), мс", ["build", "demo", "time", "build-linux"], 0)
    add("Сборка игры под Linux (большой проект), мс", ["build", "stress", "time", "build-linux"], 0)
    rows_memory = [
        ("Правка · память шага истории (мазок по большой карте), КБ", ["core", "stress", "memory", "history-step"]),
        ("Правка · память шага истории (мазок по карте луга), КБ", ["core", "demo", "memory", "history-step"]),
    ]
    for name, path in rows_memory:
        def get(data, path=path):
            node = data
            for part in path:
                if not isinstance(node, dict) or part not in node:
                    return None
                node = node[part]
            return node / 1024
        rows.append((name, None if before is None else get(before), get(results), 0))

    lines = []
    if before is None:
        lines += ["| Замер | Значение |", "|---|---|"]
        for name, _, after, digits in rows:
            lines.append(f"| {name} | {fmt(after, digits)} |")
    else:
        lines += ["| Замер | До | После |", "|---|---|---|"]
        for name, old, new, digits in rows:
            lines.append(f"| {name} | {fmt(old, digits)} | {fmt(new, digits)} |")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--build", default=str(REPO / "build" / "linux-release"), help="папка сборки (Release)")
    parser.add_argument("--stress", default=str(REPO / "build" / "stress"), help="большой проект")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--editor-frames", type=int, default=300)
    parser.add_argument("--only", action="append", help="только эти сценарии (ключи) — можно несколько раз")
    parser.add_argument("--part", action="append", choices=["player", "editor", "core", "build"],
                        help="только эти части — можно несколько раз")
    parser.add_argument("--json", help="записать результаты в файл JSON")
    parser.add_argument("--compare", help="файл JSON прошлого замера — таблица «до / после»")
    args = parser.parse_args()

    if shutil.which("xvfb-run") is None:
        sys.exit("Нужен xvfb-run (пакет xvfb)")
    paths = projects(args)
    parts = args.part or ["player", "editor", "core", "build"]
    results = {}
    with tempfile.TemporaryDirectory(prefix="rccfrg-measure-") as temp:
        work = Path(temp)
        if "player" in parts:
            results["player"] = measure_player(args, paths, work)
            if not args.only or "start" in args.only:
                results["start"] = measure_start(args, paths, work)
        if "editor" in parts:
            results["editor"] = measure_editor(args, paths, work)
        if "core" in parts:
            results["core"] = measure_core(args, paths)
        if "build" in parts:
            results["build"] = measure_build(args, paths, work)
    if args.json:
        Path(args.json).write_text(json.dumps(results, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    before = json.loads(Path(args.compare).read_text(encoding="utf-8")) if args.compare else None
    print(table(results, before))


if __name__ == "__main__":
    main()
