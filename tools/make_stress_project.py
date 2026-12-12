#!/usr/bin/env python3
"""Большой проект для замеров (решение 4 плана M7): копия демо samples/demo и к ней —

- карта «stress» 256×256 в три слоя (земля с водой и дорожками, деревья и цветы — и на ветру, кроны),
  с регионами;
- 2000 событий на ней: жители со случайным ходом и маршрутами, неподвижные, таблички;
- событие из 2000 команд (последнее событие карты, рядом со стартом героя);
- по 1000 записей в каждом разделе базы данных со списком (персонажи, классы, предметы, оружие,
  экипировка, аксессуары, наборы, навыки, состояния, враги, группы, анимации) и по 1000 имён
  переменных и переключателей.

Новые записи — копии записей демо с новыми ID и именами «… N». Проект проходит проверку редактора
(rccfrg-editor --project OUT --check). Карта «stress» — дочерняя у «meadow»; старт игры — на ней. На лугу слева
от старта демо (клетка 19, 18) — касание с переходом на «stress»: замер перехода на большую карту (шаг M12b,
rccfrg-player --project OUT --start-map meadow --start-pos 20,18 --press left@10).

    python3 tools/make_stress_project.py build/stress
    rccfrg-editor --project build/stress --map stress
    rccfrg-player --project build/stress --new-game

Размеры — параметрами (--size, --events, --commands, --records); случайность — с зерном (--seed):
один и тот же вызов даёт те же файлы.
"""

import argparse
import copy
import json
import random
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DEMO = REPO / "samples" / "demo"

# Разделы базы данных со списком записей: файл → ключ списка.
LIST_SECTIONS = {
    "actors.json": "actors",
    "classes.json": "classes",
    "items.json": "items",
    "weapons.json": "weapons",
    "armors.json": "armors",
    "accessories.json": "accessories",
    "sets.json": "sets",
    "skills.json": "skills",
    "states.json": "states",
    "enemies.json": "enemies",
    "troops.json": "troops",
    "animations.json": "animations",
}

# Тайлмап «field» демо: коды клеток карты версии 3 (engine/data/include/rccfrg/data/map.hpp). Тайл —
# строка × 64 + столбец ячейки тайлсета слота 0 (тайлсет 1 «field»); автотайл — 65536 + слот, анитайл —
# 65552 + слот из назначений слоя (LAYER_SLOTS); -1 — пусто.
def tile(column, row):
    return row * 64 + column


GRASS = [tile(0, 0)] * 4 + [tile(1, 0)] * 2 + [tile(2, 0)]
WATER = 65536  # автотайл слота 0 земли — «Вода»
PATH = 65537  # слот 1 — «Дорожка»
EMPTY = -1
# Клетка луга с переходом на большую карту: слева от старта демо (20, 18).
PORTAL = (19, 18)
TREES = [tile(1, 1), tile(2, 1), tile(3, 1)]  # непроходимые
FLOWERS = [tile(4, 0), tile(4, 2), tile(5, 2), tile(1, 3), 65552, 65553]  # два последних — анитайлы на ветру
CROWN = tile(0, 2)  # над героем
FIELD_TILESET = [{"tilemap": "field", "tileset": 1}]
LAYER_SLOTS = {
    "ground": {"tilesets": FIELD_TILESET,
               "autotiles": [{"tilemap": "field", "autotile": 1}, {"tilemap": "field", "autotile": 2}]},
    "decor": {"tilesets": FIELD_TILESET,
              "anitiles": [{"tilemap": "field", "anitile": 2}, {"tilemap": "field", "anitile": 3}]},
    "over": {"tilesets": FIELD_TILESET},
}
SIGNPOST = {"tilemap": "field", "tileset": 1, "at": [7, 3]}  # табличка — графика события

SHEETS = ["villager", "hero", "squirrel", "slime", "crow"]
DIRECTIONS = ["down", "left", "right", "up"]


def write_json(path: Path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


# Имена переменных и переключателей проекта: var_N и switch_N для N от 11 (меньшие ID заняты демо).
FIRST_NAMED = 11


def name_ref(prefix: str, n: int, records: int):
    return f"{prefix}_{FIRST_NAMED + n % (records - FIRST_NAMED + 1)}"


def make_map(rng: random.Random, size: int, event_count: int, command_count: int, records: int, start):
    cells = size * size
    ground = [rng.choice(GRASS) for _ in range(cells)]
    decor = [EMPTY] * cells
    over = [EMPTY] * cells
    regions = [0] * cells

    def at(x, y):
        return y * size + x

    # Озёра — прямоугольники воды; дорожки — горизонтальные и вертикальные линии через всю карту.
    for _ in range(size * size // 2048):
        w, h = rng.randint(3, 9), rng.randint(3, 7)
        x0, y0 = rng.randint(1, size - w - 1), rng.randint(1, size - h - 1)
        for y in range(y0, y0 + h):
            for x in range(x0, x0 + w):
                ground[at(x, y)] = WATER
    for line in range(8, size, 16):
        for i in range(size):
            ground[at(i, line)] = PATH
            ground[at(line, i)] = PATH
    # Деревья с кронами (крона — клеткой выше, в слое «над героем»), цветы; регион 1 — луга для встреч.
    for y in range(1, size):
        for x in range(size):
            if ground[at(x, y)] in (WATER, PATH):
                continue
            roll = rng.random()
            if roll < 0.06:
                decor[at(x, y)] = rng.choice(TREES)
                over[at(x, y - 1)] = CROWN
            elif roll < 0.10:
                decor[at(x, y)] = rng.choice(FLOWERS)
    for y in range(size):
        for x in range(size):
            if (x // 32 + y // 32) % 2 == 1:
                regions[at(x, y)] = 1

    # Клетки событий: проходимая земля без декора, не на старте героя и не рядом с ним.
    def free(x, y):
        return ground[at(x, y)] not in (WATER,) and decor[at(x, y)] == EMPTY

    sx, sy = start
    candidates = [(x, y) for y in range(1, size - 1) for x in range(1, size - 1)
                  if free(x, y) and (abs(x - sx) > 1 or abs(y - sy) > 1)]
    rng.shuffle(candidates)
    if len(candidates) < event_count + 1:
        sys.exit(f"На карте {size}×{size} мало свободных клеток для {event_count} событий")

    events = []
    for index in range(event_count):
        x, y = candidates[index]
        event_id = index + 1
        kind = index % 4
        page = {"graphic": {"sheet": rng.choice(SHEETS), "direction": rng.choice(DIRECTIONS)}}
        if kind == 0:
            page["movement"] = {"type": "random", "speed": rng.randint(2, 4), "frequency": rng.randint(2, 4)}
        elif kind == 1:
            route = []
            for _ in range(rng.randint(2, 6)):
                route.append({"move": rng.choice(DIRECTIONS)})
            route.append({"wait": rng.randint(30, 90)})
            page["movement"] = {"type": "route", "speed": 2, "route": route}
        elif kind == 3:
            page = {"graphic": {"tile": SIGNPOST}, "directionFix": True}
        page["commands"] = [
            {"cmd": "set-var", "id": name_ref("var", event_id, records), "op": "+=", "value": 1},
            {"cmd": "text", "speaker": f"Житель {event_id}", "text": f"Я житель {event_id}. Клетка ({x}, {y})."},
        ]
        second = {
            "conditions": {"selfSwitch": "A"},
            "graphic": copy.deepcopy(page["graphic"]),
            "commands": [{"cmd": "text", "text": f"Снова здравствуй! — {event_id}"}],
        }
        page["commands"].append({"cmd": "self-switch", "id": "A"})
        events.append({"id": event_id, "name": f"Житель {event_id}", "x": x, "y": y, "pages": [page, second]})

    # Событие из множества команд — у старта героя (клетка справа).
    events.append({
        "id": event_count + 1,
        "name": f"{command_count} команд",
        "x": sx + 1,
        "y": sy,
        "pages": [{"graphic": {"sheet": "squirrel", "direction": "left"}, "commands": long_commands(command_count, records)}],
    })
    decor[at(sx + 1, sy)] = EMPTY
    ground[at(sx + 1, sy)] = 0
    for x, y in ((sx, sy),):
        ground[at(x, y)] = 0
        decor[at(x, y)] = EMPTY

    return {
        "format": "rccfrg.map",
        "version": 3,
        "id": "stress",
        "name": "Большая карта",
        "width": size,
        "height": size,
        "tilemaps": ["field"],
        "music": "assets/audio/music/meadow.ogg",
        "layers": [
            {"name": "ground", **LAYER_SLOTS["ground"], "tiles": ground},
            {"name": "decor", **LAYER_SLOTS["decor"], "tiles": decor},
            {"name": "over", **LAYER_SLOTS["over"], "tiles": over},
        ],
        "regions": regions,
        "events": events,
    }


def long_commands(count: int, records: int):
    """count команд верхнего уровня и вложенных: переменные, условия с ветками, золото, сообщения."""
    commands = []
    produced = 0
    n = 0
    while produced < count:
        n += 1
        kind = n % 5
        if kind == 0:
            commands.append({"cmd": "set-var", "id": name_ref("var", n, records), "op": "+=", "value": n % 7})
            produced += 1
        elif kind == 1:
            commands.append({"cmd": "comment", "text": f"шаг {n}"})
            produced += 1
        elif kind == 2:
            commands.append({
                "cmd": "if",
                "cond": {"variable": {"id": name_ref("var", n, records), "op": ">=", "value": n % 3}},
                "then": [{"cmd": "change-gold", "amount": 1}],
                "else": [{"cmd": "set-switch", "id": name_ref("switch", n, records), "value": True}],
            })
            produced += 3
        elif kind == 3:
            commands.append({"cmd": "change-gold", "op": "-", "amount": 1})
            produced += 1
        else:
            commands.append({"cmd": "set-var", "id": name_ref("var", n * 7, records), "op": "=", "value": n})
            produced += 1
    commands.append({"cmd": "text", "text": f"Готово: {count} команд."})
    return commands


def grow_section(records, key, target):
    """Дополнить список копиями записей до target штук; новые ID — после самого большого."""
    if not records:
        return records
    next_id = max(record["id"] for record in records) + 1
    originals = list(records)
    index = 0
    while len(records) < target:
        record = copy.deepcopy(originals[index % len(originals)])
        record["id"] = next_id
        record["name"] = f"{key[:-1].capitalize()} {next_id}"
        if key == "sets":
            # Вещь входит не больше чем в один набор: копии наборов — без вещей.
            record["items"] = []
        records.append(record)
        next_id += 1
        index += 1
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("out", type=Path, help="папка проекта (будет создана заново)")
    parser.add_argument("--size", type=int, default=256, help="сторона карты в клетках (256)")
    parser.add_argument("--events", type=int, default=2000, help="событий на карте (2000)")
    parser.add_argument("--commands", type=int, default=2000, help="команд в длинном событии (2000)")
    parser.add_argument("--records", type=int, default=1000, help="записей в разделе БД (1000)")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()

    out: Path = args.out
    if out.exists():
        if not (out / "game.rccfrg").exists():
            sys.exit(f"{out} уже есть и это не проект — не трогаю")
        shutil.rmtree(out)
    shutil.copytree(DEMO, out)
    rng = random.Random(args.seed)

    start = (args.size // 2, args.size // 2 + 3)
    if args.records <= FIRST_NAMED:
        sys.exit(f"--records — больше {FIRST_NAMED}")
    stress = make_map(rng, args.size, args.events, args.commands, args.records, start)
    write_json(out / "data/maps/stress.json", stress)
    index = read_json(out / "data/maps/index.json")
    index["maps"].append({"id": "stress", "file": "stress.json", "parent": "meadow"})
    write_json(out / "data/maps/index.json", index)
    # Переход на большую карту (шаг M12b): на лугу слева от старта демо — касание переносит героя на «stress».
    meadow = read_json(out / "data/maps/meadow.json")
    meadow["events"].append({
        "id": max(event["id"] for event in meadow["events"]) + 1, "name": "На большую карту",
        "x": PORTAL[0], "y": PORTAL[1],
        "pages": [{"trigger": "touch", "priority": "below", "commands": [
            {"cmd": "transfer", "map": "stress", "x": start[0], "y": start[1], "direction": "down"}]}]})
    write_json(out / "data/maps/meadow.json", meadow)

    project = read_json(out / "game.rccfrg")
    project["id"] = "stress-demo"
    project["start"] = {"map": "stress", "x": start[0], "y": start[1], "direction": "down"}
    write_json(out / "game.rccfrg", project)

    database = out / "data/database"
    for file, key in LIST_SECTIONS.items():
        data = read_json(database / file)
        data[key] = grow_section(data[key], key, args.records)
        write_json(database / file, data)
    names = read_json(database / "names.json")
    for kind, prefix in (("variables", "var"), ("switches", "switch")):
        table = names.setdefault(kind, {})
        for i in range(FIRST_NAMED, args.records + 1):
            table[str(i)] = f"{prefix}_{i}"
        names[kind] = dict(sorted(table.items(), key=lambda item: int(item[0])))
    write_json(database / "names.json", names)

    print(f"{out}: карта stress {args.size}×{args.size}, событий {args.events + 1} "
          f"(в последнем — {args.commands} команд), записей в разделах БД — по {args.records}")


if __name__ == "__main__":
    main()
