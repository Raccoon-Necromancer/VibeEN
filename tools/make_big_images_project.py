#!/usr/bin/env python3
"""Проект с картинками 2048×2048 (шаг M9a): копия демо samples/demo, в которой

- тайлмап «big» (M11a) с мастер-файлом 2048×2048, тайл 48: 42×42 = 1764 ячейки — и тайлсет 42×42 на
  нём. Первые 56 ячеек — тайлы «field» по порядку номеров прежнего тайлсета (номер i — ячейка
  i % 42, i // 42; с их свойствами), блоки автотайлов «Вода» и «Дорожка» — в строках 10–12, анитайл
  «Вода без берега» — с кадрами в ячейках 5–7, остальные ячейки — цветные с номером. Карта «big» 24×16
  на нём (дочерняя у «meadow»): трава, пруд, дорожка, тайлы с края картинки, событие с последним
  тайлом (ячейка 41, 41);
- лист персонажа «big» — 2048×2048, кадр 512×512 (слайм ×10); событие с ним стоит на карте «big»;
- лист иконок — 2048×2048, иконка 64: 32×32 = 1024 иконки (иконки демо — под теми же номерами);
- листы анимаций — 2048×2048, клетка 192×192: 10×10 (клетки демо — под теми же номерами), так что любой
  бой играет анимации с листов 2048;
- фон боя и враг «Слайм» — 2048×2048 и 2048×1638 (увеличенные картинки демо).

Проект проходит проверку редактора (rccfrg-editor --project OUT --check).

    python3 tools/make_big_images_project.py build/big-images
    rccfrg-editor --project build/big-images --map big
    rccfrg-player --project build/big-images --start-map big --start-pos 12,12
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

REPO = Path(__file__).resolve().parent.parent
DEMO = REPO / "samples" / "demo"
SIDE = 2048

TILE = 48
BIG_COLUMNS = SIDE // TILE  # 42
FIELD_COLUMNS = 8
FIELD_ROWS = 7  # строки палитры «field» из field.png; ниже (M13c) — тайлы других мастер-файлов
AUTOTILE_ROW = 10  # строки 4–6 «field» (блоки наборов) — в строках 10–12 «big»
LAST_TILE = BIG_COLUMNS * BIG_COLUMNS - 1
AUTOTILE = 65536  # код клетки карты версии 3: автотайл слота 0 слоя (data/map.hpp)
ANITILE = 65552

FRAME = 512  # кадр листа «big»
SLIME_FRAME = 48


def write_json(path: Path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def numbered(size, index, columns, alpha=255):
    """Клетка-заглушка: цвет по месту в сетке, рамка и номер."""
    column, row = index % columns, index // columns
    color = (60 + column * 150 // columns, 70 + row * 150 // columns, 150, alpha)
    cell = Image.new("RGBA", (size, size), color)
    draw = ImageDraw.Draw(cell)
    draw.rectangle([0, 0, size - 1, size - 1], outline=(20, 20, 30, alpha))
    draw.text((3, 2), str(index), fill=(255, 255, 255, alpha), font=ImageFont.load_default())
    return cell


def big_cell(index):
    """Ячейка (столбец, строка) мастер-файла и тайлсета «big» прежнего номера тайла index."""
    return index % BIG_COLUMNS, index // BIG_COLUMNS


def tile_code(index):
    """Код клетки слоя (тайлсет слота 0 — «big») прежнего номера тайла index."""
    column, row = big_cell(index)
    return row * 64 + column


def make_tilemap(out: Path):
    field = read_json(out / "data/tilemaps/field.json")
    master = field["images"][0]
    palette = field["tilesets"][0]
    assert master["path"] == "assets/tilesets/field.png"
    assert palette["columns"] == FIELD_COLUMNS and palette["rows"] >= FIELD_ROWS
    source = Image.open(out / master["path"]).convert("RGBA")
    step = TILE + master.get("spacing", 0)
    margin = master.get("margin", 0)

    def field_tile(column, row):
        x = margin + column * step
        y = margin + row * step
        return source.crop((x, y, x + TILE, y + TILE))

    def moved(column, row):
        """Ячейка «big» ячейки «field»: строки 0–3 — по номеру тайла, блоки автотайлов (4–6) — в строки 10–12."""
        if row >= 4:
            return column, AUTOTILE_ROW + row - 4
        return big_cell(row * FIELD_COLUMNS + column)

    image = Image.new("RGBA", (SIDE, SIDE), (0, 0, 0, 0))
    taken = set()
    for row in range(FIELD_ROWS):
        for column in range(FIELD_COLUMNS):
            position = moved(column, row)
            image.paste(field_tile(column, row), (position[0] * TILE, position[1] * TILE))
            taken.add(position)
    for index in range(BIG_COLUMNS * BIG_COLUMNS):
        position = big_cell(index)
        if position not in taken:
            image.paste(numbered(TILE, index, BIG_COLUMNS), (position[0] * TILE, position[1] * TILE))
    image.save(out / "assets/tilesets/big.png")

    # Тайлсет 42×42: все ячейки мастер-файла на своих местах, свойства — от тайлов «field».
    props = {}
    for cell in palette["cells"]:
        if cell["src"][0] != 0:  # тайл другого мастер-файла (обрыв «Бескрайнего поля») в «big» не переносится
            continue
        props[moved(*cell["at"])] = {key: value for key, value in cell.items() if key not in ("at", "src")}
    props[big_cell(LAST_TILE)] = {"passage": "blocked"}
    cells = []
    for row in range(BIG_COLUMNS):
        for column in range(BIG_COLUMNS):
            cells.append({"at": [column, row], "src": [0, column, row], **props.get((column, row), {})})

    def moved_src(src):
        assert src[0] == 0, "кадры из field.png"
        return [0, *moved(src[1], src[2])]

    autotiles = []
    for autotile in field["autotiles"]["items"]:
        if autotile["src"][0] != 0:  # блок из другого мастер-файла («Обрыв» — skyfield.png)
            continue
        copy = dict(autotile)
        assert autotile["src"][2] >= 4, "блоки автотайлов «field» — в строках 4–6"
        copy["src"] = moved_src(autotile["src"])
        autotiles.append(copy)
    anitiles = []
    for anitile in field["anitiles"]["items"]:
        if all(frame[0] == 0 for frame in anitile["frames"]):  # кадры только из field.png
            anitiles.append(dict(anitile, frames=[moved_src(frame) for frame in anitile["frames"]]))
    write_json(out / "data/tilemaps/big.json", {
        "format": "rccfrg.tilemap",
        "version": 1,
        "id": "big",
        "name": "Тайлмап 2048×2048",
        "images": [{"path": "assets/tilesets/big.png"}],
        "tilesets": [{"id": 1, "name": "Тайлсет 2048×2048", "columns": BIG_COLUMNS, "rows": BIG_COLUMNS,
                      "cells": cells}],
        "autotiles": dict(field["autotiles"], items=autotiles),
        "anitiles": dict(field["anitiles"], items=anitiles),
    })
    index = read_json(out / "data/tilemaps/index.json")
    index["tilemaps"].append("big")
    write_json(out / "data/tilemaps/index.json", index)
    return field


def make_map(out: Path, field):
    width, height = 24, 16
    ground = [tile_code((x * 7 + y * 3) % 3) for y in range(height) for x in range(width)]  # трава 0–2
    decor = [-1] * (width * height)
    # Автотайлы слоя земли — как у тайлмапа «field»: слот 0 — «Вода», слот 1 — «Дорожка».
    names = {autotile["name"]: autotile["id"] for autotile in field["autotiles"]["items"]}
    for y in range(3, 7):
        for x in range(3, 9):
            ground[y * width + x] = AUTOTILE + 0
    for x in range(width):
        ground[10 * width + x] = AUTOTILE + 1
    # Тайлы с краёв картинки 2048×2048: последний столбец первой строки, первый столбец последней,
    # середина, последний тайл; анитайл «Вода без берега» — рядом.
    for x, tile in ((19, BIG_COLUMNS - 1), (20, LAST_TILE - BIG_COLUMNS + 1), (21, BIG_COLUMNS * 21 + 21),
                    (22, LAST_TILE)):
        decor[4 * width + x] = tile_code(tile)
    decor[5 * width + 19] = ANITILE
    events = [
        {
            "id": 1,
            "name": "Лист 2048×2048",
            "x": 16,
            "y": 8,
            "pages": [{
                "graphic": {"sheet": "big", "direction": "down"},
                "commands": [{"cmd": "text", "text": "Лист 2048×2048, кадр 512×512."}],
            }],
        },
        {
            "id": 2,
            "name": "Тайл 1763",
            "x": 14,
            "y": 12,
            "pages": [{"graphic": {"tile": {"tilemap": "big", "tileset": 1, "at": list(big_cell(LAST_TILE))}},
                       "directionFix": True}],
        },
    ]
    write_json(out / "data/maps/big.json", {
        "format": "rccfrg.map",
        "version": 3,
        "id": "big",
        "name": "Картинки 2048×2048",
        "width": width,
        "height": height,
        "tilemaps": ["big"],
        "music": "assets/audio/music/meadow.ogg",
        "layers": [
            {"name": "ground", "tilesets": [{"tilemap": "big", "tileset": 1}],
             "autotiles": [{"tilemap": "big", "autotile": names["Вода"]},
                           {"tilemap": "big", "autotile": names["Дорожка"]}],
             "tiles": ground},
            {"name": "decor", "tilesets": [{"tilemap": "big", "tileset": 1}],
             "anitiles": [{"tilemap": "big", "anitile": 1}], "tiles": decor},
        ],
        "events": events,
    })
    index = read_json(out / "data/maps/index.json")
    index["maps"].append({"id": "big", "file": "big.json", "parent": "meadow"})
    write_json(out / "data/maps/index.json", index)


def make_character(out: Path):
    slime = Image.open(out / "assets/characters/slime.png").convert("RGBA")
    meta = read_json(out / "assets/characters/slime.meta.json")
    assert meta["frame"] == {"width": SLIME_FRAME, "height": SLIME_FRAME}
    image = Image.new("RGBA", (SIDE, SIDE), (0, 0, 0, 0))
    scale = 10
    for row in range(slime.height // SLIME_FRAME):
        for column in range(slime.width // SLIME_FRAME):
            frame = slime.crop((column * SLIME_FRAME, row * SLIME_FRAME, (column + 1) * SLIME_FRAME,
                                (row + 1) * SLIME_FRAME))
            frame = frame.resize((SLIME_FRAME * scale, SLIME_FRAME * scale), Image.NEAREST)
            # Низом по центру кадра 512×512.
            image.paste(frame, (column * FRAME + (FRAME - frame.width) // 2, row * FRAME + FRAME - frame.height), frame)
    image.save(out / "assets/characters/big.png")
    meta["frame"] = {"width": FRAME, "height": FRAME}
    write_json(out / "assets/characters/big.meta.json", meta)


def regrid(path: Path, cell: int):
    """Перерисовать лист клеток cell×cell в 2048×2048: клетка i остаётся клеткой i, остальные — с номером."""
    source = Image.open(path).convert("RGBA")
    old_columns = source.width // cell
    old_count = old_columns * (source.height // cell)
    columns = SIDE // cell
    image = Image.new("RGBA", (SIDE, SIDE), (0, 0, 0, 0))
    for index in range(columns * columns):
        x, y = (index % columns) * cell, (index // columns) * cell
        if index < old_count:
            ox, oy = (index % old_columns) * cell, (index // old_columns) * cell
            image.paste(source.crop((ox, oy, ox + cell, oy + cell)), (x, y))
        else:
            image.paste(numbered(cell, index, columns, alpha=110), (x, y))
    image.save(path)
    return old_count, columns * columns


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("out", type=Path, help="папка проекта (будет создана заново)")
    args = parser.parse_args()

    out: Path = args.out
    if out.exists():
        if not (out / "game.rccfrg").exists():
            sys.exit(f"{out} уже есть и это не проект — не трогаю")
        shutil.rmtree(out)
    shutil.copytree(DEMO, out)

    field = make_tilemap(out)
    make_map(out, field)
    make_character(out)

    database = out / "data/database"
    system = read_json(database / "system.json")
    icons, icon_count = regrid(out / system["icons"]["image"], system["icons"]["size"])
    background = out / system["battle"]["background"]
    Image.open(background).convert("RGB").resize((SIDE, SIDE), Image.LANCZOS).save(background)

    # Лист может быть общим у нескольких анимаций (с той же клеткой) — перерисовывается один раз.
    animations = read_json(database / "animations.json")
    sheets = {}
    for record in animations["animations"]:
        cell = record["cellWidth"]
        if sheets.setdefault(record["image"], cell) != cell:
            sys.exit(f"{record['image']}: у анимаций разные клетки — не перерисовываю")
        record["cellHeight"] = cell
    for image, cell in sheets.items():
        regrid(out / image, cell)
    write_json(database / "animations.json", animations)

    enemies = read_json(database / "enemies.json")
    slime = next(record for record in enemies["enemies"] if record["id"] == 1)
    enemy = Image.open(out / slime["image"]).convert("RGBA")
    enemy.resize((SIDE, SIDE * enemy.height // enemy.width), Image.NEAREST).save(out / slime["image"])

    project = read_json(out / "game.rccfrg")
    project["id"] = "big-images-demo"
    write_json(out / "game.rccfrg", project)

    print(f"{out}: тайлмап «big» (тайлсет {BIG_COLUMNS}×{BIG_COLUMNS}) и карта «big», лист «big» (кадр {FRAME}), "
          f"иконок {icon_count} (из них демо — {icons}), листов анимаций {len(sheets)}, фон боя и враг 1 — "
          f"2048 точек")


if __name__ == "__main__":
    main()
