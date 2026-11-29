#!/usr/bin/env python3
"""Генератор демо-проекта (развивается от этапа к этапу): тайлсет, листы персонажей, скин окна,
иконки предметов, портреты и карта «Луговая поляна» с событиями.

Вся графика рисуется этим скриптом с нуля (собственная работа проекта, см. ADR-0003),
поэтому её можно свободно менять и пересоздавать:

    python3 tools/make_demo_assets.py

Скрипт пишет в samples/demo/ изображения, скин окна с метаданными, карты с событиями (реплики —
ключи "str:" из data/strings/ru.json), общие события и базу данных (data/database/, кроме
tilesets.json), враги и фон боя. Файлы проекта, тайлсетов, строк и метаданные листов лежат рядом и правятся руками; номера тайлов в карте должны совпадать
с раскладкой тайлсета ниже (TILES) и со свойствами в data/database/tilesets.json.

Тайлсет field.png: 8 столбцов × 4 строки по 48 px, поле 1 px по краю (margin) и 2 px между
тайлами (spacing), поля заполнены копией крайних пикселей.
"""

import json
import math
import pathlib
import random

from PIL import Image, ImageDraw, ImageOps

ROOT = pathlib.Path(__file__).resolve().parent.parent
SAMPLE = ROOT / "samples" / "demo"

TILE = 48
COLUMNS = 8
ROWS = 4
MARGIN = 1
SPACING = 2

FRAME_W = 48
FRAME_H = 64

# Раскладка тайлсета (номер тайла → что это).
GRASS_A, GRASS_B, FLOWERS, PATH, BRIDGE, WATER, WATER_2, WATER_3 = range(8)
STONE_WALL, ROCK, BUSH, STUMP, FENCE_TOP, FENCE_LEFT, FENCE_CORNER, TALL_FLOWERS = range(8, 16)
TREE_CROWN, TREE_TRUNK = 16, 17
ROOF, HOUSE_WALL, DOOR, WINDOW_WALL, FLOOR, INNER_WALL = range(18, 24)
DOORMAT, TABLE, BED, BOOKSHELF, RUG, PLANT = range(24, 30)
TALL_GRASS = 30  # высокая трава у пруда: случайные встречи (регион 1)

TRANSPARENT = (0, 0, 0, 0)


# --------------------------------------------------------------------------- тайлы

def noise_tile(rng, base, dark, light, density=0.12):
    tile = Image.new("RGBA", (TILE, TILE), base)
    px = tile.load()
    for y in range(TILE):
        for x in range(TILE):
            r = rng.random()
            if r < density / 2:
                px[x, y] = dark
            elif r < density:
                px[x, y] = light
    return tile


def grass(rng, base):
    tile = noise_tile(rng, base, (72, 132, 60, 255), (124, 190, 98, 255))
    d = ImageDraw.Draw(tile)
    for _ in range(6):  # пучки травы
        x = rng.randrange(2, TILE - 4)
        y = rng.randrange(4, TILE - 2)
        d.line([x, y, x - 1, y - 3], fill=(60, 116, 52, 255))
        d.line([x + 2, y, x + 3, y - 3], fill=(60, 116, 52, 255))
    return tile


def sprinkle_flowers(rng, tile, count):
    d = ImageDraw.Draw(tile)
    colors = [(250, 250, 240, 255), (250, 214, 80, 255), (240, 128, 160, 255), (170, 150, 250, 255)]
    for i in range(count):
        color = colors[i % len(colors)]
        x = rng.randrange(4, TILE - 6)
        y = rng.randrange(4, TILE - 6)
        d.rectangle([x - 1, y, x + 1, y], fill=color)
        d.rectangle([x, y - 1, x, y + 1], fill=color)
        d.point([x, y], fill=(240, 180, 40, 255))
    return tile


def path(rng):
    tile = noise_tile(rng, (186, 146, 98, 255), (160, 120, 76, 255), (208, 172, 122, 255), 0.18)
    d = ImageDraw.Draw(tile)
    for _ in range(5):
        x = rng.randrange(3, TILE - 5)
        y = rng.randrange(3, TILE - 5)
        d.rectangle([x, y, x + 2, y + 1], fill=(138, 108, 76, 255))
    return tile


def water(frame):
    tile = Image.new("RGBA", (TILE, TILE), (58, 120, 196, 255))
    d = ImageDraw.Draw(tile)
    # Волны сдвигаются от кадра к кадру; период — ровно тайл, поэтому соседние тайлы стыкуются.
    for row in range(4):
        y = 5 + row * 12
        offset = (frame * 8 + row * 13) % TILE
        for x0 in range(-TILE, TILE, 24):
            x = x0 + offset
            d.line([x, y, x + 6, y], fill=(120, 180, 236, 255))
            d.line([x + 6, y + 1, x + 10, y + 1], fill=(88, 150, 220, 255))
    for i in range(3):  # блики
        x = (7 + i * 17 + frame * 5) % (TILE - 2)
        y = (9 + i * 14) % (TILE - 2)
        d.point([x, y], fill=(220, 240, 255, 255))
    return tile


def bridge():
    tile = Image.new("RGBA", (TILE, TILE), (58, 120, 196, 255))
    d = ImageDraw.Draw(tile)
    d.rectangle([0, 6, TILE - 1, TILE - 7], fill=(150, 104, 62, 255))
    for x in range(0, TILE, 8):  # доски поперёк
        d.line([x, 6, x, TILE - 7], fill=(110, 74, 42, 255))
        d.line([x + 1, 7, x + 1, TILE - 8], fill=(178, 132, 84, 255))
    for y in (4, TILE - 6):  # перила
        d.rectangle([0, y, TILE - 1, y + 2], fill=(92, 60, 34, 255))
        d.line([0, y, TILE - 1, y], fill=(140, 98, 58, 255))
    return tile


def stone_wall():
    tile = Image.new("RGBA", (TILE, TILE), (92, 94, 108, 255))
    d = ImageDraw.Draw(tile)
    brick_h = 12
    for row in range(TILE // brick_h):
        y0 = row * brick_h
        offset = 0 if row % 2 == 0 else 12
        for col in range(-1, 3):
            x0 = col * 24 + offset
            d.rectangle([x0 + 1, y0 + 1, x0 + 22, y0 + brick_h - 2], fill=(126, 128, 142, 255))
            d.line([x0 + 1, y0 + 1, x0 + 22, y0 + 1], fill=(156, 158, 172, 255))
            d.line([x0 + 1, y0 + brick_h - 2, x0 + 22, y0 + brick_h - 2], fill=(104, 106, 120, 255))
    return tile


def rock():
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([6, 38, 42, 46], fill=(0, 0, 0, 70))
    d.polygon([(8, 40), (10, 22), (20, 12), (32, 13), (40, 24), (41, 40)], fill=(56, 58, 70, 255))
    d.polygon([(10, 39), (12, 23), (21, 14), (31, 15), (38, 25), (39, 39)], fill=(132, 134, 146, 255))
    d.polygon([(13, 24), (21, 16), (29, 17), (24, 25)], fill=(176, 178, 190, 255))
    d.line([(24, 26), (31, 34)], fill=(96, 98, 110, 255), width=2)
    return tile


def bush(rng):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([5, 36, 43, 46], fill=(0, 0, 0, 70))
    for box, color in [([4, 14, 30, 42], (34, 96, 44, 255)), ([18, 10, 44, 42], (34, 96, 44, 255)),
                       ([6, 16, 28, 40], (66, 146, 62, 255)), ([20, 12, 42, 40], (66, 146, 62, 255)),
                       ([12, 6, 36, 34], (34, 96, 44, 255)), ([14, 8, 34, 32], (90, 172, 76, 255))]:
        d.ellipse(box, fill=color)
    for _ in range(14):
        x = rng.randrange(10, 38)
        y = rng.randrange(10, 36)
        d.point([x, y], fill=(150, 210, 110, 255))
    for x, y in [(14, 22), (30, 18), (24, 30)]:  # ягоды
        d.rectangle([x, y, x + 2, y + 2], fill=(214, 60, 70, 255))
    return tile


def stump():
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([8, 36, 40, 46], fill=(0, 0, 0, 70))
    d.rectangle([12, 22, 36, 40], fill=(110, 72, 40, 255))
    d.ellipse([12, 34, 36, 44], fill=(110, 72, 40, 255))
    for x in (16, 22, 29):
        d.line([x, 26, x, 40], fill=(84, 54, 30, 255))
    d.ellipse([11, 16, 37, 28], fill=(84, 54, 30, 255))
    d.ellipse([13, 17, 35, 27], fill=(214, 172, 112, 255))
    d.ellipse([18, 19, 30, 25], outline=(176, 132, 82, 255))
    return tile


def fence(top, left):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    wood, dark, light = (168, 118, 70, 255), (96, 64, 36, 255), (206, 160, 104, 255)
    if top:  # забор по верхнему краю клетки: стоящий в клетке персонаж оказывается перед ним
        for y in (4, 12):
            d.rectangle([0, y, TILE - 1, y + 3], fill=dark)
            d.rectangle([0, y, TILE - 1, y + 2], fill=wood)
            d.line([0, y, TILE - 1, y], fill=light)
        for x in (4, 28):
            d.rectangle([x, 0, x + 6, 20], fill=dark)
            d.rectangle([x + 1, 0, x + 5, 19], fill=wood)
            d.line([x + 1, 0, x + 1, 19], fill=light)
    if left:
        for x in (2, 8):
            d.rectangle([x, 0, x + 3, TILE - 1], fill=dark)
            d.rectangle([x, 0, x + 2, TILE - 1], fill=wood)
        for y in (6, 30):
            d.rectangle([0, y, 12, y + 8], fill=dark)
            d.rectangle([1, y + 1, 11, y + 6], fill=wood)
            d.line([1, y + 1, 11, y + 1], fill=light)
    return tile


def tall_flowers(rng):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    for i in range(9):
        x = 6 + i * 4 + rng.randrange(-1, 2)
        top = rng.randrange(14, 26)
        d.line([x, 44, x, top], fill=(54, 120, 50, 255))
        d.line([x, 36, x - 3, 32], fill=(54, 120, 50, 255))
        color = [(250, 214, 80, 255), (240, 128, 160, 255), (250, 250, 240, 255)][i % 3]
        d.ellipse([x - 3, top - 3, x + 3, top + 3], fill=color)
        d.point([x, top], fill=(200, 130, 40, 255))
    return tile


def tall_grass(rng):
    """Высокая трава (слой decor, прозрачный фон): густые травинки выше героя по пояс."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    shades = [(52, 118, 54, 255), (70, 142, 62, 255), (92, 164, 72, 255), (120, 186, 88, 255)]
    for row, base in enumerate((20, 30, 40, 48)):
        for i in range(10):
            x = rng.randrange(0, TILE)
            top = base - rng.randrange(14, 22)
            lean = rng.randrange(-5, 6)
            d.line([x, base, x + lean, top], fill=shades[(row + i) % 4], width=2)
    return tile


def foliage(img, rng, boxes):
    d = ImageDraw.Draw(img)
    dark, mid, light = (30, 88, 46, 255), (52, 128, 58, 255), (86, 166, 76, 255)
    for box in boxes:
        d.ellipse(box, fill=dark)
    for x0, y0, x1, y1 in boxes:
        d.ellipse([x0 + 2, y0 + 1, x1 - 2, y1 - 3], fill=mid)
    for x0, y0, x1, y1 in boxes:
        d.ellipse([x0 + 5, y0 + 3, x1 - 8, y1 - 9], fill=light)
    for _ in range(20):
        x = rng.randrange(6, 42)
        y = rng.randrange(4, 44)
        if img.getpixel((x, y))[3]:
            d.point([x, y], fill=(130, 200, 100, 255))


def tree_crown(rng):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    foliage(tile, rng, [[4, 10, 30, 40], [18, 8, 44, 40], [10, 0, 38, 30], [2, 22, 46, 54]])
    return tile


def tree_trunk(rng):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([8, 36, 40, 46], fill=(0, 0, 0, 80))
    d.rectangle([18, 10, 30, 42], fill=(90, 58, 32, 255))
    d.rectangle([20, 10, 26, 42], fill=(126, 84, 48, 255))
    d.line([(18, 42), (14, 44)], fill=(90, 58, 32, 255), width=3)
    d.line([(30, 42), (34, 44)], fill=(90, 58, 32, 255), width=3)
    foliage(tile, rng, [[2, -24, 46, 22], [8, -10, 40, 18]])  # нижняя часть кроны
    return tile


# --------------------------------------------------------------------------- дом

def planks(base, dark, light, vertical=False):
    tile = Image.new("RGBA", (TILE, TILE), base)
    d = ImageDraw.Draw(tile)
    for i in range(0, TILE, 12):
        if vertical:
            d.line([i, 0, i, TILE - 1], fill=dark)
            d.line([i + 1, 0, i + 1, TILE - 1], fill=light)
            d.point([(i + 6, (i * 7) % TILE), (i + 5, (i * 13 + 20) % TILE)], fill=dark)
        else:
            d.line([0, i, TILE - 1, i], fill=dark)
            d.line([0, i + 1, TILE - 1, i + 1], fill=light)
            d.point([((i * 7) % TILE, i + 6), ((i * 13 + 20) % TILE, i + 5)], fill=dark)
    return tile


def roof():
    tile = Image.new("RGBA", (TILE, TILE), (150, 62, 48, 255))
    d = ImageDraw.Draw(tile)
    for row in range(4):
        y0 = row * 12
        offset = 0 if row % 2 == 0 else 8
        for col in range(-1, 4):
            x0 = col * 16 + offset
            d.rounded_rectangle([x0 + 1, y0, x0 + 15, y0 + 11], 3, fill=(178, 76, 58, 255))
            d.line([x0 + 2, y0 + 10, x0 + 14, y0 + 10], fill=(120, 48, 38, 255))
            d.line([x0 + 3, y0 + 1, x0 + 12, y0 + 1], fill=(206, 104, 82, 255))
    return tile


def house_wall():
    return planks((196, 160, 112, 255), (150, 116, 76, 255), (220, 188, 140, 255))


def door():
    tile = house_wall()
    d = ImageDraw.Draw(tile)
    d.rectangle([9, 4, 38, TILE - 1], fill=(92, 58, 34, 255))
    d.rectangle([12, 7, 35, TILE - 1], fill=(124, 80, 46, 255))
    for x in (19, 27):
        d.line([x, 7, x, TILE - 1], fill=(100, 64, 36, 255))
    d.ellipse([30, 26, 34, 30], fill=(232, 200, 96, 255))
    return tile


def window_wall():
    tile = house_wall()
    d = ImageDraw.Draw(tile)
    d.rectangle([8, 10, 39, 37], fill=(110, 76, 46, 255))
    d.rectangle([11, 13, 36, 34], fill=(126, 182, 224, 255))
    d.polygon([(13, 15), (22, 15), (13, 26)], fill=(196, 228, 248, 255))
    d.line([23, 13, 23, 34], fill=(110, 76, 46, 255), width=2)
    d.line([11, 23, 36, 23], fill=(110, 76, 46, 255), width=2)
    d.rectangle([6, 37, 41, 40], fill=(140, 98, 58, 255))
    return tile


def floor():
    return planks((168, 120, 76, 255), (128, 88, 54, 255), (190, 142, 94, 255), vertical=True)


def inner_wall():
    tile = Image.new("RGBA", (TILE, TILE), (232, 214, 178, 255))
    d = ImageDraw.Draw(tile)
    for y in range(0, 30, 6):
        d.line([0, y + 3, TILE - 1, y + 3], fill=(222, 202, 166, 255))
    d.rectangle([0, 30, TILE - 1, TILE - 1], fill=(134, 92, 56, 255))
    d.line([0, 30, TILE - 1, 30], fill=(96, 64, 38, 255), width=2)
    for x in range(4, TILE, 12):
        d.line([x, 33, x, TILE - 3], fill=(112, 76, 46, 255))
    return tile


def doormat():
    tile = floor()
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle([6, 10, 41, 38], 4, fill=(150, 52, 44, 255))
    d.rounded_rectangle([10, 14, 37, 34], 3, outline=(214, 170, 96, 255), width=2)
    return tile


def table():
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([6, 38, 42, 46], fill=(0, 0, 0, 60))
    for x in (9, 36):
        d.rectangle([x, 24, x + 3, 42], fill=(92, 58, 34, 255))
    d.rounded_rectangle([3, 12, 44, 28], 4, fill=(112, 72, 42, 255))
    d.rounded_rectangle([3, 10, 44, 24], 4, fill=(156, 104, 62, 255))
    d.ellipse([18, 8, 30, 16], fill=(240, 236, 226, 255))  # чашка
    d.ellipse([21, 9, 27, 13], fill=(140, 90, 50, 255))
    return tile


def bed():
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle([4, 2, 43, 46], 4, fill=(110, 70, 40, 255))
    d.rounded_rectangle([7, 6, 40, 43], 3, fill=(244, 240, 230, 255))
    d.rounded_rectangle([10, 8, 37, 17], 4, fill=(255, 255, 250, 255))
    d.rectangle([7, 22, 40, 43], fill=(76, 120, 186, 255))
    d.line([7, 22, 40, 22], fill=(120, 160, 220, 255), width=2)
    return tile


def bookshelf():
    tile = Image.new("RGBA", (TILE, TILE), (104, 66, 38, 255))
    d = ImageDraw.Draw(tile)
    d.rectangle([3, 3, 44, 44], fill=(70, 44, 26, 255))
    colors = [(176, 64, 56), (64, 110, 170), (214, 178, 70), (90, 150, 90), (150, 90, 160), (220, 220, 210)]
    for shelf, y in enumerate((4, 18, 32)):
        x = 5
        i = shelf
        while x < 42:
            w = 4 + (i * 3) % 4
            h = 10 + (i * 5) % 4
            d.rectangle([x, y + 13 - h, x + w - 1, y + 12], fill=colors[i % len(colors)] + (255,))
            x += w + 1
            i += 1
        d.rectangle([3, y + 13, 44, y + 14], fill=(104, 66, 38, 255))
    return tile


def rug():
    tile = Image.new("RGBA", (TILE, TILE), (166, 60, 52, 255))
    d = ImageDraw.Draw(tile)
    d.rectangle([0, 0, TILE - 1, TILE - 1], outline=(214, 170, 96, 255), width=1)
    d.polygon([(24, 8), (40, 24), (24, 40), (8, 24)], outline=(214, 170, 96, 255))
    d.polygon([(24, 16), (32, 24), (24, 32), (16, 24)], fill=(120, 40, 36, 255))
    return tile


def plant(rng):
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([12, 40, 36, 46], fill=(0, 0, 0, 60))
    d.polygon([(14, 30), (34, 30), (31, 44), (17, 44)], fill=(176, 96, 60, 255))
    d.rectangle([13, 28, 35, 31], fill=(200, 118, 76, 255))
    foliage(tile, rng, [(10, 6, 26, 26), (22, 8, 38, 28), (16, 0, 32, 20)])
    return tile


def make_tileset():
    rng = random.Random(20261128)
    tiles = {
        GRASS_A: grass(rng, (96, 164, 80, 255)),
        GRASS_B: grass(rng, (102, 172, 84, 255)),
        FLOWERS: sprinkle_flowers(rng, grass(rng, (92, 160, 76, 255)), 8),
        PATH: path(rng),
        BRIDGE: bridge(),
        WATER: water(0),
        WATER_2: water(1),
        WATER_3: water(2),
        STONE_WALL: stone_wall(),
        ROCK: rock(),
        BUSH: bush(rng),
        STUMP: stump(),
        FENCE_TOP: fence(top=True, left=False),
        FENCE_LEFT: fence(top=False, left=True),
        FENCE_CORNER: fence(top=True, left=True),
        TALL_FLOWERS: tall_flowers(rng),
        TREE_CROWN: tree_crown(rng),
        TREE_TRUNK: tree_trunk(rng),
        ROOF: roof(),
        HOUSE_WALL: house_wall(),
        DOOR: door(),
        WINDOW_WALL: window_wall(),
        FLOOR: floor(),
        INNER_WALL: inner_wall(),
        DOORMAT: doormat(),
        TABLE: table(),
        BED: bed(),
        BOOKSHELF: bookshelf(),
        RUG: rug(),
        PLANT: plant(rng),
        TALL_GRASS: tall_grass(random.Random(30)),  # своё зерно — остальные тайлы не меняются
    }
    step = TILE + SPACING
    image = Image.new("RGBA", (MARGIN * 2 + COLUMNS * step - SPACING, MARGIN * 2 + ROWS * step - SPACING), TRANSPARENT)
    for index, tile in tiles.items():
        x = MARGIN + (index % COLUMNS) * step
        y = MARGIN + (index // COLUMNS) * step
        paste_extruded(image, tile, x, y)
    return image


def paste_extruded(image, tile, x, y):
    """Тайл и его крайние пиксели на 1 px наружу — от «подтекания» соседей при масштабировании."""
    image.paste(tile, (x, y))
    image.paste(tile.crop((0, 0, TILE, 1)), (x, y - 1))
    image.paste(tile.crop((0, TILE - 1, TILE, TILE)), (x, y + TILE))
    image.paste(tile.crop((0, 0, 1, TILE)), (x - 1, y))
    image.paste(tile.crop((TILE - 1, 0, TILE, TILE)), (x + TILE, y))
    for cx, cy, sx, sy in [(x - 1, y - 1, 0, 0), (x + TILE, y - 1, TILE - 1, 0),
                           (x - 1, y + TILE, 0, TILE - 1), (x + TILE, y + TILE, TILE - 1, TILE - 1)]:
        image.putpixel((cx, cy), tile.getpixel((sx, sy)))


# --------------------------------------------------------------------------- персонажи

OUTLINE = (38, 34, 46, 255)

RACCOON = {
    "fur": (146, 146, 158, 255),
    "fur_dark": (106, 106, 120, 255),
    "fur_light": (196, 196, 206, 255),
    "muzzle": (232, 228, 220, 255),
    "mask": (50, 46, 58, 255),
    "ear_inner": (70, 64, 76, 255),
    "tail_ring": (58, 54, 66, 255),
    "tail_tip": (58, 54, 66, 255),
    "scarf": (206, 70, 64, 255),
    "scarf_dark": (150, 44, 44, 255),
}

FOX = {
    "fur": (220, 126, 58, 255),
    "fur_dark": (170, 86, 36, 255),
    "fur_light": (244, 170, 98, 255),
    "muzzle": (250, 240, 226, 255),
    "mask": None,
    "ear_inner": (90, 50, 36, 255),
    "tail_ring": None,
    "tail_tip": (250, 240, 226, 255),
    "scarf": (72, 140, 96, 255),
    "scarf_dark": (44, 100, 66, 255),
}


# Енотёнок: шерсть светлее, синий шарф — чтобы в доме и в меню его не путали с Енотом.
KIT = dict(RACCOON, **{
    "fur": (168, 166, 176, 255),
    "fur_dark": (126, 124, 138, 255),
    "fur_light": (214, 212, 222, 255),
    "scarf": (70, 120, 206, 255),
    "scarf_dark": (44, 80, 150, 255),
})

# Белка-лавочница: рыжевато-бурая, кисточки на ушах не рисуем — хватает пушистого хвоста; фартук жёлтый.
SQUIRREL = {
    "fur": (164, 88, 52, 255),
    "fur_dark": (118, 58, 32, 255),
    "fur_light": (206, 132, 88, 255),
    "muzzle": (244, 226, 198, 255),
    "mask": None,
    "ear_inner": (96, 52, 36, 255),
    "tail_ring": (186, 104, 62, 255),
    "tail_tip": (214, 148, 96, 255),
    "scarf": (232, 196, 84, 255),
    "scarf_dark": (176, 140, 44, 255),
}


def draw_tail(d, p, base_x, base_y, side, up=1.0):
    """Пушистый хвост из перекрывающихся кругов; side — куда он отходит (-1 влево, 1 вправо),
    up — насколько он задран вверх."""
    offsets = [(2, 0), (6, 4 * up + 2), (8, 9 * up + 4), (9, 15 * up + 6)]
    points = [(base_x + side * dx, round(base_y - dy)) for dx, dy in offsets]
    radii = [6, 7, 7, 6]
    for (x, y), r in zip(points, radii):
        d.ellipse([x - r - 1, y - r - 1, x + r + 1, y + r + 1], fill=OUTLINE)
    for i, ((x, y), r) in enumerate(zip(points, radii)):
        color = p["fur"]
        if p["tail_ring"] and i % 2 == 1:
            color = p["tail_ring"]
        if i == len(points) - 1 and p["tail_tip"]:
            color = p["tail_tip"]
        d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def draw_critter(p, direction, frame):
    """Персонаж 48×64: direction 0 вниз, 1 влево, 3 вверх (вправо — зеркало левого);
    frame 0 стоит, 1 шаг левой, 2 стоит (покачивание), 3 шаг правой."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    bob = [0, -1, 1, -1][frame]
    cx = 24

    d.ellipse([12, 56, 36, 63], fill=(0, 0, 0, 72))  # тень

    # Ноги: при шаге одна выдвигается вперёд (ниже/выше на пару пикселей).
    lift = {1: (-2, 1), 3: (1, -2)}.get(frame, (0, 0))
    if direction in (0, 3):
        for i, fx in enumerate((cx - 7, cx + 3)):
            fy = 54 + lift[i]
            d.ellipse([fx - 1, fy - 1, fx + 5, fy + 6], fill=OUTLINE)
            d.ellipse([fx, fy, fx + 4, fy + 5], fill=p["fur_dark"])
    else:
        for i, fx in enumerate((cx - 6 + lift[0] * 2, cx + 1 + lift[1] * 2)):
            d.ellipse([fx - 1, 53, fx + 6, 60], fill=OUTLINE)
            d.ellipse([fx, 54, fx + 5, 59], fill=p["fur_dark"])

    body_top = 38 + bob
    if direction == 1:
        draw_tail(d, p, cx + 6, body_top + 12, side=1)
    elif direction == 0:
        draw_tail(d, p, cx + 6, body_top + 10, side=1)

    # Туловище.
    d.ellipse([cx - 11, body_top - 1, cx + 11, body_top + 19], fill=OUTLINE)
    d.ellipse([cx - 10, body_top, cx + 10, body_top + 18], fill=p["fur"])
    if direction == 0:
        d.ellipse([cx - 6, body_top + 4, cx + 6, body_top + 17], fill=p["muzzle"])

    # Лапки.
    swing = {1: 2, 3: -2}.get(frame, 0)
    if direction in (0, 3):
        for side in (-1, 1):
            ax = cx + side * 10
            ay = body_top + 7 + side * swing // 2
            d.ellipse([ax - 3, ay - 2, ax + 3, ay + 6], fill=OUTLINE)
            d.ellipse([ax - 2, ay - 1, ax + 2, ay + 5], fill=p["fur_dark"])
    else:
        ax = cx - 1 + swing
        d.ellipse([ax - 3, body_top + 6, ax + 3, body_top + 14], fill=OUTLINE)
        d.ellipse([ax - 2, body_top + 7, ax + 2, body_top + 13], fill=p["fur_dark"])

    # Шарф.
    d.rectangle([cx - 9, body_top - 1, cx + 9, body_top + 3], fill=p["scarf"])
    d.line([cx - 9, body_top + 3, cx + 9, body_top + 3], fill=p["scarf_dark"])
    if direction == 3:
        d.rectangle([cx + 2, body_top + 3, cx + 6, body_top + 10], fill=p["scarf"])

    # Голова.
    head_top = 10 + bob
    hx = cx - 2 if direction == 1 else cx
    # Уши.
    for side in (-1, 1):
        ex = hx + side * 10
        if direction == 1 and side == 1:
            ex = hx + 7
        ear = [(ex - 6, head_top + 8), (ex - side * 1 + side * 2, head_top - 4), (ex + 6, head_top + 8)]
        d.polygon([(x, y) for x, y in ear], fill=OUTLINE)
        inner = [(ex - 3, head_top + 7), (ex + side, head_top), (ex + 3, head_top + 7)]
        d.polygon(inner, fill=p["ear_inner"] if direction != 3 else p["fur_dark"])
    d.ellipse([hx - 15, head_top + 1, hx + 15, head_top + 27], fill=OUTLINE)
    d.ellipse([hx - 14, head_top + 2, hx + 14, head_top + 26], fill=p["fur"])
    d.ellipse([hx - 10, head_top + 3, hx + 6, head_top + 10], fill=p["fur_light"])  # блик

    eye_y = head_top + 13
    if direction == 0:
        if p["mask"]:
            d.ellipse([hx - 13, eye_y - 4, hx - 1, eye_y + 5], fill=p["mask"])
            d.ellipse([hx + 1, eye_y - 4, hx + 13, eye_y + 5], fill=p["mask"])
        d.ellipse([hx - 8, eye_y + 2, hx + 8, head_top + 26], fill=p["muzzle"])
        for ex in (hx - 7, hx + 4):
            d.rectangle([ex, eye_y - 1, ex + 3, eye_y + 3], fill=(16, 14, 20, 255))
            d.point([ex + 1, eye_y], fill=(255, 255, 255, 255))
        d.rectangle([hx - 2, eye_y + 5, hx + 1, eye_y + 7], fill=(24, 20, 28, 255))
        d.line([hx - 3, eye_y + 10, hx + 2, eye_y + 10], fill=(90, 70, 70, 255))
    elif direction == 1:
        if p["mask"]:
            d.ellipse([hx - 14, eye_y - 4, hx + 2, eye_y + 5], fill=p["mask"])
        d.ellipse([hx - 19, eye_y + 1, hx - 4, head_top + 24], fill=OUTLINE)
        d.ellipse([hx - 18, eye_y + 2, hx - 5, head_top + 23], fill=p["muzzle"])
        d.rectangle([hx - 20, eye_y + 3, hx - 17, eye_y + 6], fill=(24, 20, 28, 255))
        d.rectangle([hx - 8, eye_y - 1, hx - 5, eye_y + 3], fill=(16, 14, 20, 255))
        d.point([hx - 7, eye_y], fill=(255, 255, 255, 255))
    else:  # спиной: полоски по шее
        d.ellipse([hx - 9, head_top + 16, hx + 9, head_top + 26], fill=p["fur_dark"])
        draw_tail(d, p, cx + 3, body_top + 17, side=1, up=0.6)
    return img


def make_character(palette):
    sheet = Image.new("RGBA", (FRAME_W * 4, FRAME_H * 4), TRANSPARENT)
    rows = {0: 0, 1: 1, 2: 2, 3: 3}  # down, left, right, up
    for frame in range(4):
        down = draw_critter(palette, 0, frame)
        left = draw_critter(palette, 1, frame)
        right = ImageOps.mirror(draw_critter(palette, 1, [0, 3, 2, 1][frame]))
        up = draw_critter(palette, 3, frame)
        for direction, img in ((0, down), (1, left), (2, right), (3, up)):
            sheet.paste(img, (frame * FRAME_W, rows[direction] * FRAME_H), img)
    return sheet


def draw_chest(opened):
    """Сундук 48×64 (как кадр персонажа, опора — низ): закрытый или открытый."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    wood, wood_dark, wood_light = (150, 96, 52, 255), (104, 62, 32, 255), (186, 128, 74, 255)
    metal, metal_dark = (214, 186, 92, 255), (150, 120, 50, 255)
    d.ellipse([6, 54, 42, 63], fill=(0, 0, 0, 72))  # тень
    # Корпус.
    d.rectangle([7, 38, 40, 59], fill=OUTLINE)
    d.rectangle([8, 39, 39, 58], fill=wood)
    for y in (45, 52):
        d.line([9, y, 38, y], fill=wood_dark)
    d.line([9, 39, 38, 39], fill=wood_light)
    for x in (8, 37):
        d.rectangle([x, 39, x + 2, 58], fill=metal_dark)
    if opened:
        # Крышка откинута назад, видно тёмное нутро и блеск внутри.
        d.rectangle([7, 22, 40, 39], fill=OUTLINE)
        d.rectangle([8, 23, 39, 31], fill=wood_dark)
        d.line([9, 24, 38, 24], fill=wood)
        d.rectangle([9, 32, 38, 38], fill=(48, 30, 18, 255))
        d.ellipse([20, 33, 27, 37], fill=(250, 230, 140, 255))
    else:
        # Крышка с полукруглым верхом, железная полоса и замок.
        d.rounded_rectangle([7, 26, 40, 41], radius=6, fill=OUTLINE)
        d.rounded_rectangle([8, 27, 39, 40], radius=5, fill=wood)
        d.line([12, 29, 35, 29], fill=wood_light)
        d.line([8, 37, 39, 37], fill=metal)
        d.line([8, 38, 39, 38], fill=metal_dark)
        d.rectangle([21, 35, 26, 43], fill=OUTLINE)
        d.rectangle([22, 36, 25, 42], fill=metal)
        d.point((23, 39), fill=OUTLINE)
    return img


def make_chest():
    """Лист сундука: строки down, left, right — закрыт, up — открыт (страница с directionFix)."""
    sheet = Image.new("RGBA", (FRAME_W, FRAME_H * 4), TRANSPARENT)
    for row in range(4):
        img = draw_chest(opened=row == 3)
        sheet.paste(img, (0, row * FRAME_H), img)
    return sheet


# --------------------------------------------------------------------------- иконки и портреты

ICON = 64          # клетка листа иконок (рисуется 32 лп — запас для экранов высокой плотности)
ICON_COLUMNS = 8
ICON_ROWS = 3
# Номера иконок (поле "icon" в items.json и equipment.json).
ICON_CARROT, ICON_PIE = 0, 1
ICON_SWORD, ICON_HAT, ICON_CLOAK = 8, 9, 10
ICON_TAIL, ICON_SONG = 4, 5  # навыки (поле "icon" в skills.json)
ICON_DEW, ICON_CHAMOMILE, ICON_LULLABY, ICON_THORNS = 2, 3, 6, 7
ICON_KO, ICON_POISON, ICON_SLEEP, ICON_STUN, ICON_CHEER = 11, 12, 13, 14, 15  # состояния
ICON_ROUSE = 16  # «Растормошить» (третий ряд листа)


def icon_carrot():
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    # Ботва.
    for dx, angle in ((-8, -10), (0, 0), (8, 10)):
        d.polygon([(30 + dx, 22), (26 + dx + angle // 2, 4), (36 + dx + angle // 2, 6), (34 + dx, 22)], fill=OUTLINE)
        d.polygon([(31 + dx, 21), (28 + dx + angle // 2, 7), (34 + dx + angle // 2, 8), (33 + dx, 21)],
                  fill=(92, 170, 72, 255))
    # Корнеплод — треугольник остриём вниз.
    d.polygon([(16, 22), (48, 22), (32, 60)], fill=OUTLINE)
    d.polygon([(19, 24), (45, 24), (32, 56)], fill=(236, 128, 40, 255))
    d.polygon([(21, 25), (30, 25), (31, 50)], fill=(250, 168, 82, 255))
    for y in (32, 40, 47):
        d.line([(24 + (y - 24) // 4, y), (30, y)], fill=(176, 84, 24, 255), width=2)
    return img


def icon_pie():
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    d.ellipse([6, 34, 58, 58], fill=OUTLINE)            # блюдо
    d.ellipse([8, 36, 56, 56], fill=(226, 226, 232, 255))
    d.pieslice([8, 14, 56, 54], 180, 360, fill=OUTLINE)  # пирог
    d.rectangle([8, 33, 56, 44], fill=OUTLINE)
    d.pieslice([10, 16, 54, 52], 180, 360, fill=(214, 150, 74, 255))
    d.rectangle([10, 33, 54, 42], fill=(196, 128, 58, 255))
    for x in (18, 28, 38, 46):                            # надрезы
        d.line([(x, 22 + abs(32 - x) // 4), (x + 3, 30)], fill=(150, 92, 40, 255), width=2)
    d.rectangle([10, 38, 54, 39], fill=(170, 60, 60, 255))  # ягодная начинка
    return img


def icon_sword():
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    # Деревянный меч по диагонали: клинок, гарда, рукоять.
    blade = [(14, 50), (46, 10), (54, 10), (54, 18), (22, 52)]
    d.polygon([(x + dx, y + dy) for x, y in blade for dx, dy in [(0, 0)]], fill=OUTLINE)
    d.polygon([(17, 49), (47, 13), (51, 13), (51, 17), (21, 49)], fill=(196, 150, 96, 255))
    d.line([(20, 46), (48, 14)], fill=(226, 186, 130, 255), width=2)
    d.line([(8, 40), (24, 56)], fill=OUTLINE, width=8)      # гарда
    d.line([(9, 41), (23, 55)], fill=(132, 84, 46, 255), width=5)
    d.line([(6, 58), (16, 48)], fill=OUTLINE, width=7)      # рукоять
    d.line([(7, 57), (15, 49)], fill=(96, 60, 34, 255), width=4)
    return img


def icon_hat():
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    straw, straw_dark, straw_light = (232, 200, 110, 255), (186, 148, 64, 255), (250, 226, 156, 255)
    d.ellipse([2, 34, 62, 56], fill=OUTLINE)        # поля
    d.ellipse([4, 36, 60, 54], fill=straw)
    d.rounded_rectangle([16, 14, 48, 46], radius=10, fill=OUTLINE)  # тулья
    d.rounded_rectangle([18, 16, 46, 44], radius=9, fill=straw)
    d.rectangle([18, 34, 46, 40], fill=(206, 70, 64, 255))  # лента
    for x in range(8, 58, 6):
        d.point((x, 45), fill=straw_dark)
    d.line([(22, 20), (30, 18)], fill=straw_light, width=2)
    return img


def icon_cloak():
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    shape = [(22, 8), (42, 8), (54, 56), (32, 60), (10, 56)]
    d.polygon(shape, fill=OUTLINE)
    d.polygon([(23, 11), (41, 11), (51, 54), (32, 57), (13, 54)], fill=(92, 156, 74, 255))
    # Листья-чешуйки.
    for row, y in enumerate(range(18, 54, 9)):
        for x in range(16 + (row % 2) * 5, 50, 10):
            if 14 + (y - 8) // 5 <= x <= 50 - (y - 8) // 5:
                d.ellipse([x - 4, y - 3, x + 4, y + 4], fill=(70, 128, 56, 255))
                d.line([(x, y - 2), (x, y + 3)], fill=(124, 186, 96, 255))
    d.ellipse([28, 8, 36, 15], fill=(206, 170, 80, 255))  # застёжка
    return img


def icon_tail():
    """Удар хвостом: полосатый хвост енота дугой и «вжух»."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    for i, (r, color) in enumerate(((26, OUTLINE), (24, (150, 146, 140, 255)))):
        d.arc([8 - i, 10 - i, 60 + i, 62 + i], 100, 260, fill=color, width=14 - i * 4)
    for angle in (130, 170, 210, 245):  # тёмные полосы
        a = math.radians(angle)
        x, y = 34 + 25 * math.cos(a), 36 + 25 * math.sin(a)
        d.ellipse([x - 5, y - 5, x + 5, y + 5], fill=(58, 54, 62, 255))
    for k, y in enumerate((14, 24, 34)):  # «вжух»
        d.line([(40 + k * 3, y), (58, y - 4)], fill=(250, 250, 255, 255), width=3)
    return img


def icon_song():
    """Целебная песенка: две ноты и сердечко."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    note = (90, 120, 210, 255)
    for x, y in ((14, 44), (36, 38)):
        d.ellipse([x - 1, y - 1, x + 13, y + 11], fill=OUTLINE)
        d.ellipse([x, y, x + 12, y + 10], fill=note)
        d.line([(x + 11, y + 4), (x + 11, y - 26)], fill=OUTLINE, width=4)
    d.polygon([(25, 12), (49, 6), (49, 14), (25, 20)], fill=OUTLINE)
    heart = [(50, 58), (40, 48), (40, 42), (45, 38), (50, 42), (55, 38), (60, 42), (60, 48)]
    d.polygon(heart, fill=OUTLINE)
    d.polygon([(50, 55), (42, 47), (42, 43), (45, 40), (50, 44), (55, 40), (58, 43), (58, 47)],
              fill=(236, 96, 120, 255))
    return img


def icon_dew():
    """Живая роса: светящаяся капля на листке."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    d.ellipse([8, 36, 56, 58], fill=OUTLINE)
    d.ellipse([10, 38, 54, 56], fill=(98, 170, 78, 255))
    d.line([(14, 47), (50, 47)], fill=(62, 128, 56, 255), width=2)
    drop = [(32, 4), (46, 28), (44, 38), (32, 46), (20, 38), (18, 28)]
    d.polygon(drop, fill=OUTLINE)
    d.polygon([(32, 8), (43, 28), (41, 36), (32, 42), (23, 36), (21, 28)], fill=(150, 220, 250, 255))
    d.ellipse([25, 24, 31, 32], fill=(240, 252, 255, 255))
    return img


def icon_rouse():
    """Растормошить: енотовая лапка и жёлтая искорка."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    paw = (88, 84, 96, 255)
    d.ellipse([14, 28, 46, 58], fill=OUTLINE)
    d.ellipse([17, 31, 43, 55], fill=paw)
    for cx, cy in ((14, 22), (24, 14), (36, 14), (46, 22)):
        d.ellipse([cx - 7, cy - 7, cx + 7, cy + 7], fill=OUTLINE)
        d.ellipse([cx - 5, cy - 5, cx + 5, cy + 5], fill=paw)
    d.ellipse([22, 38, 38, 50], fill=(196, 170, 160, 255))
    cx, cy, r = 50, 46, 11
    pts = []
    for k in range(8):
        a = math.radians(-90 + k * 45)
        rr = r if k % 2 == 0 else r * 0.38
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, fill=(255, 220, 90, 255))
    return img


def icon_chamomile():
    """Отвар ромашки: чашка с цветком."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([10, 26, 46, 58], radius=8, fill=OUTLINE)
    d.rounded_rectangle([12, 28, 44, 56], radius=7, fill=(236, 230, 214, 255))
    d.arc([40, 32, 58, 50], 270, 90, fill=OUTLINE, width=4)
    d.rectangle([14, 30, 42, 36], fill=(214, 172, 80, 255))
    for k in range(6):
        a = math.radians(k * 60)
        x, y = 30 + 9 * math.cos(a), 14 + 9 * math.sin(a)
        d.ellipse([x - 5, y - 5, x + 5, y + 5], fill=(255, 255, 255, 255), outline=OUTLINE)
    d.ellipse([25, 9, 35, 19], fill=(250, 210, 60, 255), outline=OUTLINE)
    return img


def icon_lullaby():
    """Колыбельная: месяц и нота."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    d.ellipse([6, 8, 50, 52], fill=OUTLINE)
    d.ellipse([8, 10, 48, 50], fill=(250, 226, 120, 255))
    d.ellipse([20, 4, 58, 42], fill=TRANSPARENT)  # вырез — получается месяц
    d.ellipse([40, 44, 52, 54], fill=(110, 130, 220, 255), outline=OUTLINE)
    d.line([(51, 48), (51, 26)], fill=OUTLINE, width=3)
    return img


def icon_thorns():
    """Шипы лопуха: колючий шар-репей."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    for k in range(12):
        a = math.radians(k * 30)
        d.line([(32, 32), (32 + 26 * math.cos(a), 32 + 26 * math.sin(a))], fill=OUTLINE, width=4)
        d.line([(32, 32), (32 + 24 * math.cos(a), 32 + 24 * math.sin(a))], fill=(146, 98, 170, 255), width=2)
    d.ellipse([16, 16, 48, 48], fill=OUTLINE)
    d.ellipse([18, 18, 46, 46], fill=(120, 168, 82, 255))
    d.ellipse([24, 22, 32, 30], fill=(170, 210, 120, 255))
    return img


def icon_state(kind):
    """Иконки состояний: «Без сил», яд, сон, оглушение, бодрость — кружок с символом."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    colors = {"ko": (150, 60, 64), "poison": (124, 70, 168), "sleep": (64, 98, 178), "stun": (196, 150, 40),
              "cheer": (206, 82, 52)}
    d.ellipse([4, 4, 60, 60], fill=OUTLINE)
    d.ellipse([7, 7, 57, 57], fill=colors[kind] + (255,))
    white = (250, 248, 240, 255)
    if kind == "ko":  # крестик
        d.line([(20, 20), (44, 44)], fill=white, width=7)
        d.line([(44, 20), (20, 44)], fill=white, width=7)
    elif kind == "poison":  # капля и пузырьки
        d.polygon([(32, 14), (44, 34), (40, 46), (24, 46), (20, 34)], fill=(186, 236, 120, 255))
        d.ellipse([40, 14, 48, 22], fill=white)
        d.ellipse([16, 18, 22, 24], fill=white)
    elif kind == "sleep":  # «Zz»
        for x, y, size in ((16, 18, 18), (34, 32, 12)):
            d.line([(x, y), (x + size, y)], fill=white, width=4)
            d.line([(x + size, y), (x, y + size)], fill=white, width=4)
            d.line([(x, y + size), (x + size, y + size)], fill=white, width=4)
    elif kind == "stun":  # звёздочки
        for cx, cy, r in ((24, 26, 9), (42, 38, 7)):
            pts = []
            for k in range(10):
                a = math.radians(-90 + k * 36)
                rr = r if k % 2 == 0 else r * 0.45
                pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
            d.polygon(pts, fill=white)
    else:  # бодрость — стрелка вверх
        d.polygon([(32, 12), (48, 32), (38, 32), (38, 50), (26, 50), (26, 32), (16, 32)], fill=white)
    return img


def make_icons():
    sheet = Image.new("RGBA", (ICON * ICON_COLUMNS, ICON * ICON_ROWS), TRANSPARENT)
    for index, draw in ((ICON_CARROT, icon_carrot), (ICON_PIE, icon_pie), (ICON_SWORD, icon_sword),
                        (ICON_HAT, icon_hat), (ICON_CLOAK, icon_cloak), (ICON_TAIL, icon_tail),
                        (ICON_SONG, icon_song), (ICON_DEW, icon_dew), (ICON_CHAMOMILE, icon_chamomile),
                        (ICON_LULLABY, icon_lullaby), (ICON_THORNS, icon_thorns),
                        (ICON_KO, lambda: icon_state("ko")), (ICON_POISON, lambda: icon_state("poison")),
                        (ICON_SLEEP, lambda: icon_state("sleep")), (ICON_STUN, lambda: icon_state("stun")),
                        (ICON_CHEER, lambda: icon_state("cheer")), (ICON_ROUSE, icon_rouse)):
        img = draw()
        sheet.paste(img, ((index % ICON_COLUMNS) * ICON, (index // ICON_COLUMNS) * ICON), img)
    return sheet


PORTRAIT = 192


def make_portrait(palette, top, bottom):
    """Портрет 192×192: голова персонажа (кадр «вниз», увеличен ×4 без сглаживания) на круглом фоне."""
    img = Image.new("RGBA", (PORTRAIT, PORTRAIT), TRANSPARENT)
    d = ImageDraw.Draw(img)
    for y in range(PORTRAIT):  # фон — вертикальный переход цвета
        t = y / (PORTRAIT - 1)
        color = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,)
        d.line([(0, y), (PORTRAIT - 1, y)], fill=color)
    mask = Image.new("L", (PORTRAIT, PORTRAIT), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, PORTRAIT - 1, PORTRAIT - 1], radius=28, fill=255)
    img.putalpha(mask)
    critter = draw_critter(palette, 0, 0).crop((0, 2, FRAME_W, 2 + 48))
    critter = critter.resize((PORTRAIT, PORTRAIT), Image.NEAREST)
    img.alpha_composite(critter, (0, 12))
    img.putalpha(Image.composite(img.getchannel("A"), Image.new("L", img.size, 0), mask))
    return img


# --------------------------------------------------------------------------- титул

TITLE_W, TITLE_H = 1280, 720


def tile_from(tileset, index):
    step = TILE + SPACING
    x = MARGIN + (index % COLUMNS) * step
    y = MARGIN + (index // COLUMNS) * step
    return tileset.crop((x, y, x + TILE, y + TILE))


def make_title(tileset):
    """Фон титула 1280×720: рассветное небо, холмы, луг с тропой к домику, Енот и Енотёнок.
    Верхняя треть свободна — там движок пишет название игры."""
    rng = random.Random(1129)
    img = Image.new("RGBA", (TITLE_W, TITLE_H), (0, 0, 0, 255))
    d = ImageDraw.Draw(img)
    horizon = 360
    top, bottom = (104, 160, 222), (250, 210, 164)
    for y in range(horizon):
        t = y / (horizon - 1)
        d.line([(0, y), (TITLE_W, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    # Солнце и облака.
    for r, alpha in ((90, 40), (70, 70), (52, 255)):
        d.ellipse([1040 - r, 250 - r, 1040 + r, 250 + r], fill=(255, 236, 170, alpha))
    for cx, cy, scale in ((210, 120, 1.0), (560, 70, 0.8), (880, 150, 0.7), (1180, 90, 0.9)):
        for dx, dy, r in ((0, 0, 34), (34, 8, 28), (-34, 8, 26), (14, -16, 26), (-12, -12, 22)):
            rr = r * scale
            d.ellipse([cx + dx * scale - rr, cy + dy * scale - rr, cx + dx * scale + rr, cy + dy * scale + rr],
                      fill=(255, 250, 242, 230))
    # Холмы: дальние темнее.
    for color, base, amp, phase in (((92, 140, 110, 255), 330, 36, 0.0), ((84, 150, 82, 255), 352, 26, 1.7)):
        points = [(0, TITLE_H)]
        for x in range(0, TITLE_W + 1, 16):
            points.append((x, base - amp * (0.5 + 0.5 * math.sin(x / 170.0 + phase))))
        points.append((TITLE_W, TITLE_H))
        d.polygon(points, fill=color)
    # Луг тайлами от горизонта вниз.
    tiles = {i: tile_from(tileset, i) for i in range(COLUMNS * ROWS)}
    rows = (TITLE_H - horizon) // TILE + 1
    grid = [[GRASS_A if rng.random() < 0.6 else GRASS_B for _ in range(TITLE_W // TILE + 1)] for _ in range(rows)]
    path_row = 4
    for x in range(len(grid[0])):
        grid[path_row][x] = PATH
    for x, y in ((3, 1), (6, 2), (10, 5), (14, 1), (17, 6), (22, 2), (1, 6)):
        if y < rows and grid[y][x] != PATH:
            grid[y][x] = FLOWERS
    for y, row in enumerate(grid):
        for x, index in enumerate(row):
            img.alpha_composite(tiles[index], (x * TILE, horizon + y * TILE))
    # Домик справа: крыша в два ряда, стена с окнами и дверью — дверь у тропы.
    house_x, house_y = 19 * TILE, horizon + 1 * TILE
    for col in range(5):
        for r, index in ((0, ROOF), (1, ROOF)):
            img.alpha_composite(tiles[index], (house_x + col * TILE, house_y + r * TILE))
        wall = DOOR if col == 2 else (WINDOW_WALL if col in (0, 4) else HOUSE_WALL)
        img.alpha_composite(tiles[wall], (house_x + col * TILE, house_y + 2 * TILE))
    # Деревья и кусты по краям, забор у огорода слева.
    for x, y in ((0, 0), (2, 2), (5, 0), (16, 0), (25, 1), (24, 5), (16, 6)):
        px, py = x * TILE, horizon + y * TILE
        img.alpha_composite(tiles[TREE_TRUNK], (px, py))
        img.alpha_composite(tiles[TREE_CROWN], (px, py - TILE))
    for x in range(6, 11):
        img.alpha_composite(tiles[FENCE_TOP], (x * TILE, horizon + 2 * TILE))
    for x, y, index in ((8, 1, TALL_FLOWERS), (9, 1, TALL_FLOWERS), (13, 2, BUSH), (9, 6, ROCK), (20, 6, STUMP)):
        img.alpha_composite(tiles[index], (x * TILE, horizon + y * TILE))
    # Енот и Енотёнок на тропе слева — вдвое крупнее, как на обложке (середину внизу занимают
    # команды титула).
    for palette, frame, x in ((RACCOON, 0, 150), (KIT, 2, 250)):
        sprite = draw_critter(palette, 0, frame).resize((FRAME_W * 2, FRAME_H * 2), Image.NEAREST)
        img.alpha_composite(sprite, (x, horizon + path_row * TILE - FRAME_H * 2 + TILE + 6))
    return img


# --------------------------------------------------------------------------- враги и фон боя

SLIME = {"body": (104, 196, 120, 255), "dark": (52, 128, 72, 255), "light": (196, 244, 196, 255)}
CROW = {"body": (56, 58, 78, 255), "dark": (30, 30, 44, 255), "light": (112, 118, 150, 255),
        "beak": (240, 178, 64, 255), "beak_dark": (176, 116, 32, 255)}


def draw_slime_frame(direction, frame):
    """Слайм на карте 48×64: капля, которая дышит (сжимается и вытягивается по кадрам)."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    squash = [0, 2, 0, -2][frame]
    d.ellipse([10, 56, 38, 63], fill=(0, 0, 0, 72))  # тень
    top = 36 + squash
    d.rounded_rectangle([8 - squash // 2, top, 40 + squash // 2, 60], radius=12, fill=OUTLINE)
    d.rounded_rectangle([9 - squash // 2, top + 1, 39 + squash // 2, 59], radius=11, fill=SLIME["body"])
    d.rounded_rectangle([11, 52, 37, 58], radius=4, fill=SLIME["dark"])
    d.ellipse([13, top + 4, 21, top + 9], fill=SLIME["light"])  # блик
    if direction != 3:  # глаза — кроме вида со спины
        shift = {0: 0, 1: -5, 2: 5}[direction]
        for ex in (19 + shift, 28 + shift):
            d.rectangle([ex - 1, top + 9, ex + 1, top + 13], fill=OUTLINE)
            d.point((ex, top + 10), fill=(255, 255, 255, 255))
    return img


def draw_crow_frame(direction, frame):
    """Ворона на карте 48×64: сидит, переминаясь; клюв смотрит в сторону взгляда."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    bob = [0, -1, 0, 1][frame]
    d.ellipse([12, 56, 36, 63], fill=(0, 0, 0, 72))
    # Лапы.
    for fx in (19, 27):
        d.line([fx, 52, fx, 59], fill=CROW["beak_dark"], width=2)
    # Туловище и хвост.
    d.ellipse([11, 30 + bob, 37, 56 + bob], fill=OUTLINE)
    d.ellipse([12, 31 + bob, 36, 55 + bob], fill=CROW["body"])
    d.polygon([(16, 50 + bob), (32, 50 + bob), (24, 60 + bob)], fill=CROW["dark"])
    d.arc([14, 35 + bob, 34, 53 + bob], 200, 330, fill=CROW["light"], width=2)  # крыло
    # Голова.
    hx = {0: 24, 1: 20, 2: 28, 3: 24}[direction]
    d.ellipse([hx - 9, 18 + bob, hx + 9, 36 + bob], fill=OUTLINE)
    d.ellipse([hx - 8, 19 + bob, hx + 8, 35 + bob], fill=CROW["body"])
    if direction == 0:
        d.polygon([(hx - 3, 28 + bob), (hx + 3, 28 + bob), (hx, 34 + bob)], fill=CROW["beak"])
        for ex in (hx - 4, hx + 4):
            d.rectangle([ex - 1, 24 + bob, ex, 26 + bob], fill=(250, 240, 200, 255))
    elif direction in (1, 2):
        sign = -1 if direction == 1 else 1
        d.polygon([(hx + 6 * sign, 25 + bob), (hx + 14 * sign, 28 + bob), (hx + 6 * sign, 30 + bob)],
                  fill=CROW["beak"])
        d.rectangle([hx + 2 * sign - 1, 23 + bob, hx + 2 * sign, 25 + bob], fill=(250, 240, 200, 255))
    return img


def make_sheet(draw_frame):
    sheet = Image.new("RGBA", (FRAME_W * 4, FRAME_H * 4), TRANSPARENT)
    for frame in range(4):
        for direction in range(4):
            img = draw_frame(direction, frame)
            sheet.paste(img, (frame * FRAME_W, direction * FRAME_H), img)
    return sheet


BATTLE_SS = 4  # изображения врагов рисуются вчетверо крупнее и сглаживаются уменьшением


def make_enemy_slime():
    """Слайм для боя 200×160 (под экран высотой 720): блестящая капля с глазами и улыбкой."""
    w, h, s = 200, 160, BATTLE_SS
    img = Image.new("RGBA", (w * s, h * s), TRANSPARENT)
    d = ImageDraw.Draw(img)
    S = lambda *v: [round(x * s) for x in v]
    d.ellipse(S(28, 138, 172, 158), fill=(0, 0, 0, 70))
    d.rounded_rectangle(S(18, 36, 182, 150), radius=60 * s, fill=OUTLINE)
    d.rounded_rectangle(S(22, 40, 178, 146), radius=56 * s, fill=SLIME["body"])
    d.rounded_rectangle(S(30, 112, 170, 144), radius=20 * s, fill=SLIME["dark"])
    d.rounded_rectangle(S(26, 44, 174, 128), radius=50 * s, fill=SLIME["body"])
    d.ellipse(S(46, 54, 86, 76), fill=SLIME["light"])  # блик
    d.ellipse(S(92, 52, 104, 60), fill=SLIME["light"])
    for ex in (74, 126):  # глаза
        d.ellipse(S(ex - 13, 76, ex + 13, 106), fill=OUTLINE)
        d.ellipse(S(ex - 10, 79, ex + 10, 103), fill=(250, 252, 246, 255))
        d.ellipse(S(ex - 6, 86, ex + 6, 102), fill=OUTLINE)
        d.ellipse(S(ex - 3, 88, ex + 1, 93), fill=(255, 255, 255, 255))
    d.arc(S(84, 98, 116, 122), 20, 160, fill=OUTLINE, width=3 * s)  # улыбка
    return img.resize((w, h), Image.LANCZOS)


def make_enemy_crow():
    """Ворона-задира для боя 230×230: распахнутые крылья, жёлтый клюв, сердитые брови."""
    w, h, s = 230, 230, BATTLE_SS
    img = Image.new("RGBA", (w * s, h * s), TRANSPARENT)
    d = ImageDraw.Draw(img)
    S = lambda *v: [round(x * s) for x in v]
    P = lambda pts: [(round(x * s), round(y * s)) for x, y in pts]
    d.ellipse(S(55, 210, 175, 228), fill=(0, 0, 0, 70))
    # Крылья.
    for sign in (-1, 1):
        cx = 115
        wing = [(cx + sign * 30, 90), (cx + sign * 108, 60), (cx + sign * 112, 96), (cx + sign * 100, 132),
                (cx + sign * 84, 150), (cx + sign * 40, 160)]
        d.polygon(P(wing), fill=OUTLINE)
        inner = [(cx + sign * 34, 96), (cx + sign * 102, 68), (cx + sign * 104, 98), (cx + sign * 94, 128),
                 (cx + sign * 80, 144), (cx + sign * 42, 152)]
        d.polygon(P(inner), fill=CROW["body"])
        for k in range(3):
            y = 104 + k * 14
            d.line(P([(cx + sign * 46, y + 10), (cx + sign * (96 - k * 8), y)]), fill=CROW["light"], width=3 * s)
    # Хвост и лапы.
    d.polygon(P([(92, 178), (138, 178), (128, 212), (102, 212)]), fill=CROW["dark"])
    for fx in (100, 130):
        d.line(S(fx, 190, fx, 214), fill=CROW["beak_dark"], width=5 * s)
        d.line(S(fx - 8, 214, fx + 8, 214), fill=CROW["beak_dark"], width=4 * s)
    # Туловище.
    d.ellipse(S(66, 84, 164, 196), fill=OUTLINE)
    d.ellipse(S(70, 88, 160, 192), fill=CROW["body"])
    d.ellipse(S(88, 120, 142, 184), fill=CROW["light"][:3] + (120,))
    # Голова.
    d.ellipse(S(78, 30, 152, 104), fill=OUTLINE)
    d.ellipse(S(82, 34, 148, 100), fill=CROW["body"])
    d.polygon(P([(100, 70), (130, 70), (115, 98)]), fill=CROW["beak"])
    d.line(P([(102, 72), (128, 72)]), fill=CROW["beak_dark"], width=2 * s)
    for ex, sign in ((98, 1), (132, -1)):
        d.ellipse(S(ex - 9, 50, ex + 9, 66), fill=(250, 240, 200, 255))
        d.ellipse(S(ex - 4, 54, ex + 4, 64), fill=OUTLINE)
        d.line(P([(ex - 12 * sign, 42), (ex + 10 * sign, 50)]), fill=OUTLINE, width=4 * s)  # брови
    return img.resize((w, h), Image.LANCZOS)


def make_enemy_beetle():
    """Жук-вонючка для боя 200×150: блестящий панцирь, усы, зелёное облачко запаха."""
    w, h, s = 200, 150, BATTLE_SS
    img = Image.new("RGBA", (w * s, h * s), TRANSPARENT)
    d = ImageDraw.Draw(img)
    S = lambda *v: [round(x * s) for x in v]
    P = lambda pts: [(round(x * s), round(y * s)) for x, y in pts]
    d.ellipse(S(30, 128, 170, 146), fill=(0, 0, 0, 70))
    for k, cy in enumerate((22, 34, 40)):  # облачко запаха
        d.ellipse(S(140 + k * 14, cy, 166 + k * 14, cy + 22), fill=(150, 196, 90, 120))
    for side in (-1, 1):  # лапки
        for k in range(3):
            x0 = 100 + side * (34 + k * 8)
            d.line(P([(x0, 100), (x0 + side * 26, 118 + k * 6), (x0 + side * 34, 134)]), fill=OUTLINE, width=5 * s)
    d.ellipse(S(40, 48, 160, 134), fill=OUTLINE)            # панцирь
    d.ellipse(S(44, 52, 156, 130), fill=(64, 94, 70, 255))
    d.line(P([(100, 54), (100, 128)]), fill=OUTLINE, width=3 * s)
    d.ellipse(S(60, 62, 92, 84), fill=(120, 160, 120, 255))  # блики
    d.ellipse(S(110, 66, 130, 80), fill=(110, 148, 112, 255))
    d.ellipse(S(70, 22, 130, 70), fill=OUTLINE)             # голова
    d.ellipse(S(74, 26, 126, 66), fill=(46, 62, 52, 255))
    for ex in (88, 112):
        d.ellipse(S(ex - 8, 36, ex + 8, 52), fill=(250, 240, 200, 255))
        d.ellipse(S(ex - 3, 41, ex + 4, 50), fill=OUTLINE)
    d.line(P([(88, 28), (70, 6), (60, 8)]), fill=OUTLINE, width=3 * s)  # усы
    d.line(P([(112, 28), (130, 6), (140, 8)]), fill=OUTLINE, width=3 * s)
    return img.resize((w, h), Image.LANCZOS)


BATTLEBACK_W, BATTLEBACK_H = 1280, 720


def make_battleback():
    """Фон боя 1280×720: небо, лес на горизонте, луг с травой и цветами, кусочек пруда.
    Враги стоят в средней полосе (между журналом сверху и окнами снизу)."""
    rng = random.Random(4242)
    img = Image.new("RGBA", (BATTLEBACK_W, BATTLEBACK_H), (0, 0, 0, 255))
    d = ImageDraw.Draw(img)
    horizon = 300
    top, bottom = (118, 176, 228), (214, 232, 236)
    for y in range(horizon):
        t = y / (horizon - 1)
        d.line([(0, y), (BATTLEBACK_W, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    for cx, cy, scale in ((180, 90, 1.0), (520, 60, 0.7), (900, 110, 0.9), (1180, 70, 0.8)):
        for dx, dy, r in ((0, 0, 34), (34, 8, 28), (-34, 8, 26), (14, -16, 26)):
            rr = r * scale
            d.ellipse([cx + dx * scale - rr, cy + dy * scale - rr, cx + dx * scale + rr, cy + dy * scale + rr],
                      fill=(255, 252, 246, 220))
    # Лес на горизонте: кроны-круги в два ряда.
    for row, (color, base) in enumerate((((70, 118, 88, 255), horizon - 30), ((58, 104, 70, 255), horizon - 8))):
        x = -20
        while x < BATTLEBACK_W + 40:
            r = rng.randint(28, 46)
            d.ellipse([x - r, base - r, x + r, base + r], fill=color)
            x += rng.randint(30, 52)
        d.rectangle([0, base, BATTLEBACK_W, horizon + 4], fill=color)
    # Луг: полосы от светлого у горизонта к насыщенному внизу.
    for y in range(horizon, BATTLEBACK_H):
        t = (y - horizon) / (BATTLEBACK_H - horizon)
        c0, c1 = (148, 196, 108), (78, 142, 70)
        d.line([(0, y), (BATTLEBACK_W, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(c0, c1)) + (255,))
    # Пруд справа у горизонта.
    d.ellipse([900, horizon + 14, 1320, horizon + 92], fill=(64, 132, 190, 255))
    d.ellipse([930, horizon + 24, 1300, horizon + 70], fill=(96, 168, 220, 255))
    for k in range(5):
        x = 960 + k * 60
        d.line([(x, horizon + 44 + (k % 2) * 8), (x + 30, horizon + 44 + (k % 2) * 8)], fill=(200, 232, 250, 255),
               width=2)
    # Травинки и цветы — крупнее ближе к зрителю.
    for _ in range(900):
        y = rng.randint(horizon + 6, BATTLEBACK_H - 1)
        x = rng.randint(0, BATTLEBACK_W)
        t = (y - horizon) / (BATTLEBACK_H - horizon)
        length = 3 + t * 14
        shade = rng.choice(((60, 120, 58), (96, 160, 80), (120, 182, 92)))
        d.line([(x, y), (x + rng.uniform(-3, 3), y - length)], fill=shade + (255,), width=1 + round(t * 2))
    for _ in range(110):
        y = rng.randint(horizon + 30, BATTLEBACK_H - 10)
        x = rng.randint(0, BATTLEBACK_W)
        t = (y - horizon) / (BATTLEBACK_H - horizon)
        r = 2 + t * 4
        color = rng.choice(((250, 240, 120), (248, 160, 190), (255, 255, 255), (190, 170, 250)))
        d.ellipse([x - r, y - r, x + r, y + r], fill=color + (255,))
    return img.convert("RGB")


# --------------------------------------------------------------------------- эффекты боя

EFFECT_CELL = 192   # клетка листа эффекта (под высоту экрана 720, как враги)
EFFECT_FRAMES = 6
SS = 2              # рисуем вдвое крупнее и уменьшаем — сглаженные края


def effect_sheet(draw_frame, frames=EFFECT_FRAMES, seed=1):
    """Лист эффекта: кадры в ряд по EFFECT_CELL. draw_frame(d, f, rng) рисует кадр f на холсте
    2×EFFECT_CELL (координаты — в пикселях холста)."""
    size = EFFECT_CELL * SS
    sheet = Image.new("RGBA", (EFFECT_CELL * frames, EFFECT_CELL), TRANSPARENT)
    for f in range(frames):
        canvas = Image.new("RGBA", (size, size), TRANSPARENT)
        draw_frame(ImageDraw.Draw(canvas), f, random.Random(seed * 100 + f))
        sheet.paste(canvas.resize((EFFECT_CELL, EFFECT_CELL), Image.LANCZOS), (f * EFFECT_CELL, 0))
    return sheet


def fade(color, alpha):
    return color[:3] + (max(0, min(255, round(alpha))),)


def star4(d, cx, cy, r, color):
    """Четырёхлучевая искра."""
    w = r * 0.28
    d.polygon([(cx, cy - r), (cx + w, cy - w), (cx + r, cy), (cx + w, cy + w), (cx, cy + r), (cx - w, cy + w),
               (cx - r, cy), (cx - w, cy - w)], fill=color)


def note(d, cx, cy, s, color):
    """Нота: головка и штиль с флажком."""
    d.ellipse([cx - s, cy - s * 0.7, cx + s, cy + s * 0.7], fill=color)
    d.line([(cx + s * 0.9, cy), (cx + s * 0.9, cy - s * 3.2)], fill=color, width=max(2, round(s * 0.35)))
    d.line([(cx + s * 0.9, cy - s * 3.2), (cx + s * 2.0, cy - s * 2.4)], fill=color, width=max(2, round(s * 0.35)))


def anim_slash(d, f, rng):
    """Удар когтями или мечом: три косые полосы прочерчивают цель сверху вниз и гаснут."""
    c = EFFECT_CELL * SS / 2
    progress = min(1.0, (f + 1) / 3)
    alpha = 255 if f < 3 else (190, 110, 40)[f - 3]
    for k in range(3):
        ox = (k - 1) * 46
        x0, y0 = c + 120 + ox, c - 130 + abs(k - 1) * 14
        x1, y1 = c - 120 + ox, c + 130 - abs(k - 1) * 14
        xe, ye = x0 + (x1 - x0) * progress, y0 + (y1 - y0) * progress
        d.line([(x0, y0), (xe, ye)], fill=fade((170, 205, 255), alpha), width=22)
        d.line([(x0, y0), (xe, ye)], fill=fade((255, 255, 255), alpha), width=9)
    if 1 <= f <= 3:
        for _ in range(5):
            star4(d, c + rng.uniform(-110, 110), c + rng.uniform(-110, 110), rng.uniform(8, 16),
                  fade((255, 255, 255), alpha))


def anim_tail(d, f, rng):
    """Удар хвостом: полосатый взмах снизу вверх, на ударе — облачка пыли."""
    c = EFFECT_CELL * SS / 2
    if f <= 3:
        progress = (f + 1) / 4
        for k in range(5):
            r = 110 + k * 14
            color = (126, 102, 84) if k % 2 == 0 else (60, 48, 42)
            d.arc([c - r, c - r + 30, c + r, c + r + 30], 150, 150 + 200 * progress, fill=fade(color, 235), width=12)
    if f >= 3:
        alpha = (230, 180, 110)[f - 3]
        for _ in range(7):
            x, y = c + rng.uniform(-110, 110), c + rng.uniform(20, 130)
            r = rng.uniform(16, 30) * (1 + (f - 3) * 0.3)
            d.ellipse([x - r, y - r, x + r, y + r], fill=fade((236, 226, 206), alpha))
        star4(d, c, c, 60 + (f - 3) * 14, fade((255, 250, 220), alpha))


def anim_heal(d, f, rng, color=(120, 240, 140), note_color=(250, 255, 250)):
    """Исцеление: искры и ноты всплывают, круг света вспыхивает и гаснет."""
    c = EFFECT_CELL * SS / 2
    alpha = (160, 230, 255, 230, 150, 70)[f]
    r = 60 + f * 22
    d.ellipse([c - r, c - r * 0.45 + 90, c + r, c + r * 0.45 + 90], outline=fade(color, alpha), width=8)
    for k in range(9):
        x = c + math.cos(k * 2.1) * (40 + k * 12)
        y = c + 120 - f * 34 - (k % 3) * 30
        star4(d, x, y, 10 + (k % 3) * 6, fade(color if k % 2 else (255, 255, 255), alpha))
    for k in range(2):
        note(d, c - 70 + k * 130, c + 40 - f * 26 - k * 30, 12, fade(note_color, alpha))


def anim_dew(d, f, rng):
    """Живая роса: голубые капли падают и вспыхивают искрами."""
    c = EFFECT_CELL * SS / 2
    alpha = (200, 255, 255, 230, 150, 70)[f]
    for k in range(7):
        x = c - 120 + k * 40
        y = -40 + f * 70 + (k % 3) * 30
        if y < c + 140:
            d.ellipse([x - 9, y - 9, x + 9, y + 12], fill=fade((140, 210, 255), alpha))
            d.polygon([(x - 8, y), (x + 8, y), (x, y - 22)], fill=fade((140, 210, 255), alpha))
    if f >= 2:
        anim_heal(d, f, rng, color=(150, 220, 255), note_color=(220, 245, 255))


def z_letter(d, x, y, s, color):
    w = max(3, round(s * 0.22))
    d.line([(x, y), (x + s, y), (x, y + s), (x + s, y + s)], fill=color, width=w, joint="curve")


def anim_sleep(d, f, rng):
    """Колыбельная: синие «Z» и ноты плывут вверх и растут."""
    c = EFFECT_CELL * SS / 2
    alpha = (170, 230, 255, 255, 190, 90)[f]
    for k in range(3):
        t = f + k * 0.8
        z_letter(d, c - 60 + k * 50 + t * 6, c + 50 - t * 30, 26 + k * 10 + f * 3, fade((150, 180, 255), alpha))
    note(d, c + 90, c + 70 - f * 22, 11, fade((210, 220, 255), alpha))
    note(d, c - 110, c + 20 - f * 18, 9, fade((210, 220, 255), alpha))


def anim_thorns(d, f, rng):
    """Шипы лопуха: зелёные шипы вырастают из земли и уходят обратно."""
    c = EFFECT_CELL * SS / 2
    height = (60, 170, 230, 210, 140, 60)[f]
    alpha = (220, 255, 255, 255, 200, 120)[f]
    base = c + 150
    for k in range(7):
        x = c - 150 + k * 50
        h = height * (0.65 + 0.35 * ((k * 37) % 10) / 10)
        d.polygon([(x - 18, base), (x + 18, base), (x + 4, base - h)], fill=fade((70, 150, 70), alpha))
        d.line([(x - 4, base - h * 0.4), (x - 16, base - h * 0.5)], fill=fade((40, 110, 50), alpha), width=5)
    if 1 <= f <= 3:
        for _ in range(5):
            star4(d, c + rng.uniform(-120, 120), c + rng.uniform(-40, 100), rng.uniform(10, 18),
                  fade((220, 255, 200), alpha))


def anim_splash(d, f, rng):
    """Плевок слизью: зелёный комок прилетает и разлетается брызгами."""
    c = EFFECT_CELL * SS / 2
    color = (110, 210, 120)
    if f < 2:
        x, y = c - 110 + f * 100, c - 110 + f * 100
        d.ellipse([x - 40, y - 40, x + 40, y + 40], fill=fade(color, 255))
        d.ellipse([x - 20, y - 26, x + 4, y - 6], fill=(220, 255, 220, 220))
        return
    alpha = (255, 235, 170, 90)[f - 2]
    spread = 40 + (f - 2) * 36
    d.ellipse([c - 80 - spread * 0.4, c - 46, c + 80 + spread * 0.4, c + 46], fill=fade(color, alpha))
    d.ellipse([c - 40, c - 30, c + 10, c - 8], fill=fade((220, 255, 220), alpha))
    for k in range(10):
        a = k * 0.63 + 0.3
        x, y = c + math.cos(a) * spread * 2.2, c + math.sin(a) * spread * 1.6
        r = 18 - (f - 2) * 3
        d.ellipse([x - r, y - r, x + r, y + r], fill=fade(color, alpha))


def anim_impact(d, f, rng):
    """Клевок или удар врага: жёлто-оранжевая звезда с лучами расширяется и гаснет."""
    c = EFFECT_CELL * SS / 2
    r = (40, 110, 150, 175, 190, 200)[f]
    alpha = (255, 255, 240, 190, 120, 50)[f]
    points = []
    for k in range(16):
        a = math.pi * 2 * k / 16
        rr = r if k % 2 == 0 else r * 0.45
        points.append((c + math.cos(a) * rr, c + math.sin(a) * rr))
    d.polygon(points, fill=fade((255, 190, 80), alpha))
    star4(d, c, c, r * 0.55, fade((255, 250, 210), alpha))
    for k in range(8):
        a = math.pi * 2 * k / 8 + 0.2
        d.line([(c + math.cos(a) * r * 1.05, c + math.sin(a) * r * 1.05),
                (c + math.cos(a) * r * 1.35, c + math.sin(a) * r * 1.35)], fill=fade((255, 230, 150), alpha), width=8)


def anim_caw(d, f, rng):
    """Карканье: тёмные дуги звука расходятся волнами."""
    c = EFFECT_CELL * SS / 2
    for k in range(3):
        t = f - k
        if t < 0:
            continue
        r = 40 + t * 30
        alpha = max(0, 230 - t * 50)
        d.arc([c - r, c - r, c + r, c + r], 200, 340, fill=fade((50, 40, 70), alpha), width=12)
        d.arc([c - r, c - r, c + r, c + r], 20, 160, fill=fade((50, 40, 70), alpha), width=12)


def anim_cheer(d, f, rng):
    """Боевой клич: оранжевые лучи вспыхивают вокруг."""
    c = EFFECT_CELL * SS / 2
    length = (60, 130, 170, 180, 170, 150)[f]
    alpha = (220, 255, 255, 220, 150, 70)[f]
    for k in range(12):
        a = math.pi * 2 * k / 12
        d.line([(c + math.cos(a) * 40, c + math.sin(a) * 40), (c + math.cos(a) * length, c + math.sin(a) * length)],
               fill=fade((255, 170, 60) if k % 2 else (255, 230, 120), alpha), width=14)
    star4(d, c, c, 36 + f * 6, fade((255, 250, 220), alpha))


def anim_bite(d, f, rng):
    """Укус: челюсти с зубами смыкаются, потом — фиолетовые пузырьки яда."""
    c = EFFECT_CELL * SS / 2
    gap = (130, 80, 10, 10, 30, 50)[f]
    alpha = (230, 255, 255, 230, 150, 70)[f]
    for side in (-1, 1):
        y = c + side * gap
        d.chord([c - 140, y - 60, c + 140, y + 60], 180 if side < 0 else 0, 360 if side < 0 else 180,
                fill=fade((90, 60, 60), alpha))
        for k in range(6):
            x = c - 110 + k * 44
            d.polygon([(x - 14, y), (x + 14, y), (x, y - side * 34)], fill=fade((250, 250, 240), alpha))
    if f >= 3:
        for k in range(6):
            x, y = c - 90 + k * 36, c + 60 - (f - 3) * 40 - (k % 2) * 25
            r = 10 + (k % 3) * 4
            d.ellipse([x - r, y - r, x + r, y + r], outline=fade((190, 110, 230), alpha), width=5)


EFFECTS = [  # имя файла, рисование, зерно
    ("slash", anim_slash, 1), ("tail", anim_tail, 2), ("heal", anim_heal, 3), ("sleep", anim_sleep, 4),
    ("thorns", anim_thorns, 5), ("splash", anim_splash, 6), ("impact", anim_impact, 7), ("caw", anim_caw, 8),
    ("cheer", anim_cheer, 9), ("bite", anim_bite, 10), ("dew", anim_dew, 11),
]


# --------------------------------------------------------------------------- карта

MAP_W = 40
MAP_H = 30
SQUIRREL_X, SQUIRREL_Y = 17, 17  # лавочница


def make_map():
    rng = random.Random(7)
    ground = [[GRASS_A if rng.random() < 0.6 else GRASS_B for _ in range(MAP_W)] for _ in range(MAP_H)]
    decor = [[-1] * MAP_W for _ in range(MAP_H)]
    over = [[-1] * MAP_W for _ in range(MAP_H)]
    reserved = set()  # клетки, куда не ставим случайные украшения

    def tree(x, y):
        decor[y][x] = TREE_TRUNK
        if y > 0:
            over[y - 1][x] = TREE_CROWN
        reserved.add((x, y))

    # Лес по краю карты. Верхний ряд — под кронами, туда не пройти.
    for x in range(MAP_W):
        tree(x, 1)
        tree(x, MAP_H - 1)
    for y in range(2, MAP_H - 1):
        tree(0, y)
        tree(MAP_W - 1, y)

    # Тропы: вертикальная и горизонтальная, плюс тропа к мосту.
    for y in range(2, MAP_H - 1):
        ground[y][20] = PATH
        reserved.add((20, y))
    for x in range(1, MAP_W - 1):
        ground[16][x] = PATH
        reserved.add((x, 16))
    for x in range(21, 38):
        ground[8][x] = PATH
        reserved.add((x, 8))

    # Пруд с мостом.
    cx, cy, rx, ry = 29.5, 8.0, 6.6, 4.4
    for y in range(2, 15):
        for x in range(22, 38):
            if ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                ground[y][x] = BRIDGE if y == 8 else WATER
                reserved.add((x, y))
    for y in range(2, 15):  # вокруг пруда тоже без украшений
        for x in range(21, 39):
            if ((x - cx) / (rx + 1.2)) ** 2 + ((y - cy) / (ry + 1.2)) ** 2 <= 1.0:
                reserved.add((x, y))

    # Огород за забором: вход снизу, в клетке (8, 11).
    gx0, gy0, gx1, gy1 = 4, 4, 12, 10
    for y in range(gy0, gy1 + 1):
        for x in range(gx0, gx1 + 1):
            ground[y][x] = FLOWERS if (x + y) % 3 == 0 else GRASS_B
            reserved.add((x, y))
    for x in range(gx0, gx1 + 1):
        decor[gy0][x] = FENCE_TOP
        if x != 8:
            decor[gy1 + 1][x] = FENCE_TOP
        reserved.add((x, gy1 + 1))
    for y in range(gy0, gy1 + 1):
        decor[y][gx0] = FENCE_CORNER if y == gy0 else FENCE_LEFT
        decor[y][gx1 + 1] = FENCE_LEFT
        reserved.add((gx1 + 1, y))
    for x in (6, 7, 10):
        decor[6][x] = TALL_FLOWERS
        decor[9][x] = TALL_FLOWERS
    reserved.add((8, gy1 + 2))

    # Развалины каменной стены.
    for x in range(5, 14):
        for y in (21, 22):
            if x != 9:
                ground[y][x] = STONE_WALL
            reserved.add((x, y))
    for x in range(4, 15):
        reserved.add((x, 23))
        reserved.add((x, 20))

    # Деревья внутри поляны и мелкие украшения (детерминированно).
    for x, y in [(15, 4), (17, 11), (3, 13), (26, 20), (33, 23), (35, 18), (14, 26), (6, 26), (24, 26), (30, 27)]:
        tree(x, y)
    spots = [(x, y) for y in range(3, MAP_H - 2) for x in range(2, MAP_W - 2) if (x, y) not in reserved]
    rng.shuffle(spots)
    placed = 0
    for x, y in spots:
        if placed >= 34:
            break
        if decor[y][x] != -1 or decor[y - 1][x] == TREE_TRUNK or decor[y + 1][x] == TREE_TRUNK:
            continue
        roll = rng.random()
        if roll < 0.35:
            ground[y][x] = FLOWERS
            continue
        decor[y][x] = [ROCK, BUSH, STUMP, TALL_FLOWERS][placed % 4]
        placed += 1

    # Дом Соседа: крыша в два ряда, стена с окнами и дверью (31, 20). Ставится после украшений,
    # чтобы их случайная расстановка на остальной поляне не менялась.
    for y in range(17, 22):
        for x in range(28, 35):
            decor[y][x] = -1
    for x in range(29, 34):
        decor[18][x] = ROOF
        decor[19][x] = ROOF
        decor[20][x] = DOOR if x == 31 else (WINDOW_WALL if x in (29, 33) else HOUSE_WALL)

    # Лавка белки у тропы, левее перекрёстка: прилавок (стол) справа от неё. Подходят к ней с тропы
    # сверху — клетки, по которым ходят сценарии CI (столбец 20 и строка 12), не задеты.
    for x, y in [(16, 17), (17, 17), (18, 17)]:
        decor[y][x] = -1
        reserved.add((x, y))
    decor[17][18] = TABLE

    # Старт героя и жители держатся свободными.
    for x, y in [(20, 18), (8, 7), (23, 17), (31, 22), (26, 8), (SQUIRREL_X, SQUIRREL_Y)]:
        decor[y][x] = -1
    # Высокая трава юго-восточнее пруда — случайные встречи (регион 1). Только на траве, без украшений
    # и подальше от путей сценариев CI.
    regions = [[0] * MAP_W for _ in range(MAP_H)]
    for y in range(GRASS_Y0, GRASS_Y1 + 1):
        for x in range(GRASS_X0, GRASS_X1 + 1):
            if ground[y][x] in (GRASS_A, GRASS_B, FLOWERS) and decor[y][x] == -1 and over[y][x] == -1:
                decor[y][x] = TALL_GRASS
                regions[y][x] = REGION_GRASS

    # Враги и подходы к ним (сценарий CI «Бой со слаймами» идёт по строке 18 и столбцу 25).
    # Чистится после украшений — их расстановка на остальной поляне не меняется.
    for x, y in ([(x, 18) for x in range(21, SLIME_X + 1)] + [(SLIME_X, y) for y in range(SLIME_Y, 18)] +
                 [(CROW_X, CROW_Y - 2), (CROW_X, CROW_Y - 1), (CROW_X, CROW_Y), (CROW_X, CROW_Y + 1)]):
        decor[y][x] = -1

    flat = lambda layer: [tile for row in layer for tile in row]
    return {
        "format": "rccfrg.map",
        "version": 2,
        "id": "meadow",
        "name": "str:map.meadow",
        "width": MAP_W,
        "height": MAP_H,
        "tileset": "field",
        "music": "assets/audio/music/meadow.ogg",
        "layers": [
            {"name": "ground", "tiles": flat(ground)},
            {"name": "decor", "tiles": flat(decor)},
            {"name": "over", "tiles": flat(over)},
        ],
        "regions": flat(regions),
        "encounters": {"steps": 12, "troops": [
            {"troop": TROOP_BEETLE, "weight": 6, "regions": [REGION_GRASS]},
            {"troop": TROOP_BEETLE_SLIME, "weight": 3, "regions": [REGION_GRASS]},
        ]},
        "events": make_events(),
    }


# --------------------------------------------------------------------------- события

def text(key, speaker=None):
    command = {"cmd": "text"}
    if speaker:
        command["speaker"] = speaker
    command["text"] = key
    return command


def choice(options, branches, cancel=None):
    command = {"cmd": "choice", "options": options}
    if cancel is not None:
        command["cancel"] = cancel
    command["branches"] = branches
    return command


def set_var(var_id, value, op="="):
    return {"cmd": "set-var", "id": var_id, "op": op, "value": value}


def var_is(var_id, value, op="=="):
    return {"variable": {"id": var_id, "op": op, "value": value}}


# Переменные и переключатели демо: номер и имя (data/database/names.json). В командах — по имени,
# в коде JavaScript и плагине — по номеру.
VARIABLES = {
    1: "garden_answer",   # ответ Огороднице: 0 — не спрашивала, 1 — помог, 2 — отказался
    2: "neighbor_talks",  # сколько раз говорили с Соседом
    3: "house_seconds",   # секунд с первого визита в дом (общее событие «Часы»)
    4: "next_story",      # какую историю Хозяйка рассказывает следующей
    5: "hero_steps",      # шагов героя — считает плагин «Болтовня» (plugins/chatter)
    6: "fisher_talks",    # сколько раз говорили с Рыбаком (команда "script")
}
SWITCHES = {
    1: "clock",           # часы идут: включает Хозяйка при первой встрече
}
VAR_GARDEN, VAR_NEIGHBOR, VAR_WALK, VAR_STORY = "garden_answer", "neighbor_talks", "house_seconds", "next_story"
VAR_FISHER_ID = 6
SWITCH_CLOCK = "clock"
COMMON_CLOCK = 1   # параллельное общее событие: раз в секунду house_seconds += 1
COMMON_DOOR = 2    # общее событие без триггера: скрип двери

# База данных демо (data/database): персонажи, предметы, снаряжение, навыки, враги, группы.
ACTOR_HERO, ACTOR_KIT = 1, 2
ITEM_CARROT, ITEM_PIE = 1, 2
EQUIP_SWORD, EQUIP_HAT, EQUIP_CLOAK = 1, 2, 3
SKILL_ATTACK, SKILL_TAIL, SKILL_SONG, SKILL_SPIT, SKILL_PECK, SKILL_CAW = 1, 2, 3, 4, 5, 6
SKILL_LULLABY, SKILL_THORNS, SKILL_CHEER, SKILL_BITE, SKILL_STUN_PECK = 7, 8, 9, 10, 11
SKILL_ROUSE = 12  # поднять товарища «Без сил» — в бою и из меню
STATE_KO, STATE_POISON, STATE_SLEEP, STATE_STUN, STATE_CHEER = 1, 2, 3, 4, 5
ITEM_DEW, ITEM_CHAMOMILE = 3, 4
ENEMY_SLIME, ENEMY_CROW = 1, 2
TROOP_SLIMES, TROOP_CROW = 1, 2
TROOP_BEETLE, TROOP_BEETLE_SLIME = 3, 4
ENEMY_BEETLE = 3
# Анимации эффектов боя (animations.json, листы — EFFECTS).
(ANIM_SLASH, ANIM_TAIL, ANIM_HEAL, ANIM_SLEEP, ANIM_THORNS, ANIM_SPLASH, ANIM_IMPACT, ANIM_CAW, ANIM_CHEER,
 ANIM_BITE, ANIM_DEW) = range(1, 12)
REGION_GRASS = 1
GRASS_X0, GRASS_X1, GRASS_Y0, GRASS_Y1 = 32, 37, 11, 15  # высокая трава у пруда
SLIME_X, SLIME_Y = 25, 13  # слаймы в траве у пруда; подход — по строке 18 вправо и вверх по столбцу 25
CROW_X, CROW_Y = 9, 22     # ворона-задира в проходе развалин


def make_events():
    gardener = "str:npc.gardener"
    agree = [
        set_var(VAR_GARDEN, 1), text("str:gardener.thanks", gardener),
        # Подарок за помощь: морковка, жёлуди и опыт всей партии.
        {"cmd": "change-items", "item": ITEM_CARROT, "amount": 2},
        {"cmd": "change-gold", "amount": 30},
        {"cmd": "change-exp", "actor": "party", "amount": 40},
        {"cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "volume": 90, "pitch": 120},
        text("str:gardener.gift", gardener),
        text("str:gardener.exp"),
    ]
    refuse = [set_var(VAR_GARDEN, 2), text("str:gardener.sad", gardener)]
    villager = lambda direction: {"sheet": "villager", "direction": direction}
    return [
        {"id": 1, "name": "Огородница", "x": 8, "y": 7, "pages": [
            # Первая встреча: просит помочь, ответ запоминается в переменной.
            {"graphic": villager("down"), "commands": [
                text("str:gardener.hello", gardener),
                text("str:gardener.ask", gardener),
                choice(["str:choice.help", "str:choice.busy"], [agree, refuse], cancel=1),
            ]},
            # Отказался: спрашивает ещё раз.
            {"conditions": var_is(VAR_GARDEN, 2), "graphic": villager("down"), "commands": [
                text("str:gardener.again", gardener),
                text("str:gardener.ask_again", gardener),
                choice(["str:choice.help", "str:choice.busy"], [agree, refuse], cancel=1),
            ]},
            # Помог: благодарит.
            {"conditions": var_is(VAR_GARDEN, 1), "graphic": villager("down"), "commands": [
                text("str:gardener.after_help", gardener),
            ]},
        ]},
        {"id": 2, "name": "Путница", "x": 23, "y": 17, "pages": [
            {"graphic": villager("left"), "commands": [
                text("str:traveler.hello", "str:npc.traveler"),
                text("str:traveler.tip", "str:npc.traveler"),
                {"cmd": "self-switch", "id": "A"},
            ]},
            # Уже знакомы: случайная фраза от плагина «Болтовня» (plugins/chatter).
            {"conditions": {"selfSwitch": "A"}, "graphic": villager("left"), "commands": [
                {"cmd": "plugin", "id": "chatter.phrase", "speaker": "str:npc.traveler"},
            ]},
        ]},
        {"id": 3, "name": "Сосед", "x": 31, "y": 22, "pages": [
            {"graphic": {"sheet": "hero", "direction": "up"}, "commands": [
                set_var(VAR_NEIGHBOR, 1, "+="),
                text("str:neighbor.hello", "str:npc.neighbor"),
                {"cmd": "if", "cond": var_is(VAR_GARDEN, 1),
                 "then": [text("str:neighbor.helped", "str:npc.neighbor")],
                 "else": [{"cmd": "if", "cond": var_is(VAR_GARDEN, 2),
                           "then": [text("str:neighbor.refused", "str:npc.neighbor")],
                           "else": [text("str:neighbor.not_helped", "str:npc.neighbor")]}]},
                text("str:neighbor.count", "str:npc.neighbor"),
                text("str:neighbor.house", "str:npc.neighbor"),
            ]},
        ]},
        # Дверь дома Соседа: наступил — скрип (общее событие) и перенос в дом с затемнением.
        {"id": 5, "name": "Дверь", "x": 31, "y": 20, "pages": [
            {"trigger": "touch", "priority": "below", "commands": [
                {"cmd": "call-common", "id": COMMON_DOOR},
                {"cmd": "transfer", "map": "house", "x": 5, "y": 7, "direction": "up"},
            ]},
        ]},
        # Рыбак ходит по мосту туда и обратно (маршрут страницы, повторяется).
        {"id": 6, "name": "Рыбак", "x": 26, "y": 8, "pages": [
            {"graphic": villager("right"),
             "movement": {"type": "route", "speed": 2, "route":
                          [{"move": "right"}] * 6 + [{"turn": "down"}, {"wait": 90}] +
                          [{"move": "left"}] * 6 + [{"turn": "down"}, {"wait": 90}]},
             "commands": [
                 # Счётчик разговоров — кодом JavaScript (команда "script").
                 {"cmd": "script",
                  "code": f"rccfrg.state.setVariable({VAR_FISHER_ID}, rccfrg.state.getVariable({VAR_FISHER_ID}) + 1)"},
                 text("str:fisher.hello", "str:npc.fisher"),
                 text("str:fisher.count", "str:npc.fisher"),
             ]},
        ]},
        # Белка-лавочница: магазин (команда shop) — продаёт еду и вещи, покупает всё, что продаётся.
        {"id": 7, "name": "Лавочница", "x": SQUIRREL_X, "y": SQUIRREL_Y, "pages": [
            {"graphic": {"sheet": "squirrel", "direction": "down"}, "commands": [
                text("str:squirrel.hello", "str:npc.squirrel"),
                {"cmd": "shop", "goods": [{"item": ITEM_CARROT}, {"item": ITEM_PIE},
                                          {"equipment": EQUIP_SWORD}, {"equipment": EQUIP_HAT},
                                          {"item": ITEM_DEW}, {"item": ITEM_CHAMOMILE}]},
                text("str:squirrel.bye", "str:npc.squirrel"),
            ]},
        ]},
        # Слаймы в траве у пруда: упёрся в них — бой (вдвоём с Енотёнком, если он в партии).
        # Победа — слаймы пропадают (локальный переключатель), побег — остаются.
        {"id": 8, "name": "Слаймы", "x": SLIME_X, "y": SLIME_Y, "pages": [
            {"graphic": {"sheet": "slime", "direction": "down"}, "trigger": "touch", "commands": [
                {"cmd": "battle", "troop": TROOP_SLIMES, "canEscape": True,
                 "win": [{"cmd": "self-switch", "id": "A"}]},
            ]},
            {"conditions": {"selfSwitch": "A"}, "priority": "below"},
        ]},
        # Ворона-задира сторожит проход в развалинах: сильный противник — можно проиграть или сбежать.
        {"id": 9, "name": "Ворона", "x": CROW_X, "y": CROW_Y, "pages": [
            {"graphic": {"sheet": "crow", "direction": "down"}, "commands": [
                text("str:crow.hello", "str:npc.crow"),
                text("str:crow.ask", "str:npc.crow"),
                choice(["str:choice.fight", "str:choice.leave"], [
                    [{"cmd": "battle", "troop": TROOP_CROW, "canEscape": True,
                      "win": [text("str:crow.lost", "str:npc.crow"), {"cmd": "self-switch", "id": "A"}],
                      "escape": [text("str:crow.escaped", "str:npc.crow")]}],
                    [text("str:crow.bye", "str:npc.crow")],
                ], cancel=1),
            ]},
            {"conditions": {"selfSwitch": "A"}, "priority": "below"},
        ]},
        # Невидимое событие на перекрёстке: срабатывает, когда герой наступает на клетку, один раз.
        {"id": 4, "name": "Перекрёсток", "x": 20, "y": 16, "pages": [
            {"trigger": "touch", "priority": "below", "commands": [
                {"cmd": "comment", "text": "герой останавливается и принюхивается"},
                {"cmd": "wait", "frames": 20},
                text("str:crossroads.smell"),
                {"cmd": "self-switch", "id": "A"},
            ]},
            {"conditions": {"selfSwitch": "A"}, "trigger": "touch", "priority": "below"},
        ]},
    ]


def make_house_map():
    """Дом Соседа: 11×9, стены по краю, коврик у выхода в нижней стене."""
    w, h = 11, 9
    ground = [[FLOOR] * w for _ in range(h)]
    decor = [[-1] * w for _ in range(h)]
    for x in range(w):
        ground[0][x] = INNER_WALL
        ground[1][x] = INNER_WALL
        ground[h - 1][x] = INNER_WALL
    for y in range(h):
        ground[y][0] = INNER_WALL
        ground[y][w - 1] = INNER_WALL
    ground[h - 1][5] = DOORMAT
    for y in (5, 6):
        for x in (4, 5, 6):
            ground[y][x] = RUG
    decor[1][2] = BOOKSHELF
    decor[1][3] = BOOKSHELF
    decor[2][9] = BED
    decor[3][9] = BED
    decor[4][5] = TABLE
    decor[2][1] = PLANT
    decor[7][9] = PLANT

    flat = lambda layer: [tile for row in layer for tile in row]
    hostess = "str:npc.hostess"
    story = lambda n: {"cmd": "if", "cond": var_is(VAR_STORY, n), "then": [text(f"str:hostess.story{n}", hostess)]}
    return {
        "format": "rccfrg.map",
        "version": 2,
        "id": "house",
        "name": "str:map.house",
        "width": w,
        "height": h,
        "tileset": "field",
        "music": "assets/audio/music/house.ogg",
        "layers": [
            {"name": "ground", "tiles": flat(ground)},
            {"name": "decor", "tiles": flat(decor)},
        ],
        "events": [
            # Хозяйка: рассказывает истории по кругу, пока не надоест (loop + choice + break).
            {"id": 1, "name": "Хозяйка", "x": 3, "y": 4, "pages": [
                {"graphic": {"sheet": "villager", "direction": "down"},
                 "movement": {"type": "random", "speed": 2, "frequency": 2},
                 "commands": [
                     text("str:hostess.offer", hostess),
                     {"cmd": "loop", "commands": [
                         set_var(VAR_STORY, 1, "+="),
                         {"cmd": "if", "cond": var_is(VAR_STORY, 4), "then": [set_var(VAR_STORY, 1)]},
                         story(1), story(2), story(3),
                         text("str:hostess.more", hostess),
                         choice(["str:choice.more", "str:choice.enough"],
                                [[], [{"cmd": "break"}]], cancel=1),
                     ]},
                     text("str:hostess.bye", hostess),
                     # Енотёнок ещё дома — Хозяйка отпускает его гулять с героем.
                     {"cmd": "if", "cond": {"actor": {"id": ACTOR_KIT, "inParty": False}}, "then": [
                         text("str:hostess.kit_ask", hostess),
                         choice(["str:choice.take_kit", "str:choice.not_now"], [
                             [{"cmd": "change-party", "actor": ACTOR_KIT},
                              {"cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "pitch": 130},
                              text("str:hostess.kit_joined", hostess)],
                             [text("str:hostess.kit_later", hostess)],
                         ], cancel=1),
                     ]},
                 ]},
            ]},
            # Енотёнок бежит к герою и «ловит» его (event-touch), потом убегает — и так по кругу.
            {"id": 2, "name": "Енотёнок", "x": 8, "y": 6, "pages": [
                {"graphic": {"sheet": "kit", "direction": "left"}, "trigger": "event-touch",
                 "movement": {"type": "toward-player", "speed": 3, "frequency": 3},
                 "commands": [text("str:kit.caught", "str:npc.kit"), {"cmd": "self-switch", "id": "A"}]},
                {"conditions": {"selfSwitch": "A"}, "graphic": {"sheet": "kit", "direction": "left"},
                 "movement": {"type": "away-from-player", "speed": 4, "frequency": 4},
                 "commands": [text("str:kit.run", "str:npc.kit"),
                              {"cmd": "self-switch", "id": "A", "value": False}]},
                # Ушёл гулять с героем: в доме его больше нет.
                {"conditions": {"actor": ACTOR_KIT}, "priority": "below"},
            ]},
            # Дневник на книжной полке: экран сохранения (команда save-menu) — «точка сохранения».
            {"id": 6, "name": "Дневник", "x": 2, "y": 1, "pages": [
                {"commands": [
                    text("str:diary.open"),
                    {"cmd": "save-menu"},
                ]},
            ]},
            # Сундук у кровати: деревянный меч (снаряжение), потом пусто.
            {"id": 5, "name": "Сундук", "x": 7, "y": 2, "pages": [
                {"graphic": {"sheet": "chest", "direction": "down"}, "directionFix": True, "commands": [
                    {"cmd": "play-sound", "file": "assets/audio/sounds/cursor.ogg", "pitch": 70},
                    {"cmd": "self-switch", "id": "A"},
                    {"cmd": "change-items", "equipment": EQUIP_SWORD},
                    text("str:chest.sword"),
                ]},
                {"conditions": {"selfSwitch": "A"}, "graphic": {"sheet": "chest", "direction": "up"},
                 "directionFix": True, "commands": [text("str:chest.empty")]},
            ]},
            # Первый визит: автозапуск — приветствие, Хозяйка подходит к гостю (маршрут), часы идут.
            {"id": 3, "name": "Приветствие", "x": 1, "y": 7, "pages": [
                {"trigger": "autorun", "priority": "below", "commands": [
                    {"cmd": "move-route", "target": 1, "route": [{"move": "down"}, {"move": "down"}, {"move": "down"},
                                                                {"move": "right"}, {"turn": "toward-player"}]},
                    text("str:hostess.welcome", hostess),
                    {"cmd": "set-switch", "id": SWITCH_CLOCK},
                    {"cmd": "self-switch", "id": "A"},
                ]},
                {"conditions": {"selfSwitch": "A"}, "priority": "below"},
            ]},
            # Выход: коврик в нижней стене.
            {"id": 4, "name": "Выход", "x": 5, "y": h - 1, "pages": [
                {"trigger": "touch", "priority": "below", "commands": [
                    {"cmd": "call-common", "id": COMMON_DOOR},
                    {"cmd": "transfer", "map": "meadow", "x": 31, "y": 21, "direction": "down"},
                ]},
            ]},
        ],
    }


def make_common_events():
    return {
        COMMON_CLOCK: {"format": "rccfrg.common-event", "version": 1, "id": COMMON_CLOCK, "name": "Часы",
                       "trigger": "parallel", "switch": SWITCH_CLOCK,
                       "commands": [{"cmd": "wait", "frames": 60}, set_var(VAR_WALK, 1, "+=")]},
        COMMON_DOOR: {"format": "rccfrg.common-event", "version": 1, "id": COMMON_DOOR, "name": "Скрип двери",
                      "trigger": "none",
                      "commands": [{"cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "volume": 80,
                                    "pitch": 60}]},
    }


def curve(base, growth):
    return {"base": base, "growth": growth}


def make_database():
    """Разделы data/database/ (кроме tilesets.json, он правится руками)."""
    def records(fmt, key, items):
        return {"format": fmt, "version": 1, key: items}

    classes = records("rccfrg.classes", "classes", [
        {"id": 1, "name": "str:class.wanderer", "exp": curve(30, 20), "params": {
            "maxHp": curve(120, 18), "maxMp": curve(20, 4), "attack": curve(12, 2.5), "defense": curve(10, 2),
            "magicAttack": curve(8, 1.5), "magicDefense": curve(8, 1.5), "agility": curve(11, 1.5),
            "luck": curve(10, 1)},
         "learnings": [{"level": 2, "skill": SKILL_ROUSE}, {"level": 3, "skill": SKILL_CHEER}]},
        {"id": 2, "name": "str:class.scamp", "exp": curve(25, 15), "params": {
            "maxHp": curve(80, 12), "maxMp": curve(30, 6), "attack": curve(8, 1.5), "defense": curve(7, 1),
            "magicAttack": curve(12, 2.5), "magicDefense": curve(11, 2), "agility": curve(16, 2.5),
            "luck": curve(14, 1.5)},
         "learnings": [{"level": 2, "skill": SKILL_LULLABY}, {"level": 3, "skill": SKILL_THORNS}]},
    ])
    actors = records("rccfrg.actors", "actors", [
        {"id": ACTOR_HERO, "name": "str:actor.hero", "class": 1, "level": 1, "sheet": "hero",
         "portrait": "assets/portraits/hero.png", "equipment": {"body": EQUIP_CLOAK}, "skills": [SKILL_TAIL]},
        {"id": ACTOR_KIT, "name": "str:actor.kit", "class": 2, "level": 1, "sheet": "kit",
         "portrait": "assets/portraits/kit.png", "equipment": {"head": EQUIP_HAT}, "skills": [SKILL_SONG]},
    ])
    items = records("rccfrg.items", "items", [
        {"id": ITEM_CARROT, "name": "str:item.carrot", "description": "str:item.carrot.desc", "icon": ICON_CARROT,
         "price": 10, "effects": [{"type": "recover-hp", "value": 40}], "animation": ANIM_HEAL},
        {"id": ITEM_PIE, "name": "str:item.pie", "description": "str:item.pie.desc", "icon": ICON_PIE, "price": 30,
         "effects": [{"type": "recover-hp", "percent": 50}, {"type": "recover-mp", "value": 10}], "animation": ANIM_HEAL},
        # «Живая роса» поднимает «Без сил» (решение 1 M4b): снять состояние — 1 HP, затем лечение.
        # Охват "dead-actor" — только на выбывшего: живого не лечит.
        {"id": ITEM_DEW, "name": "str:item.dew", "description": "str:item.dew.desc", "icon": ICON_DEW, "price": 60,
         "scope": "dead-actor",
         "effects": [{"type": "remove-state", "state": STATE_KO}, {"type": "recover-hp", "percent": 50}],
         "animation": ANIM_DEW},
        {"id": ITEM_CHAMOMILE, "name": "str:item.chamomile", "description": "str:item.chamomile.desc",
         "icon": ICON_CHAMOMILE, "price": 15, "effects": [{"type": "remove-state", "state": STATE_POISON}],
         "animation": ANIM_HEAL},
    ])
    equipment = records("rccfrg.equipment", "equipment", [
        {"id": EQUIP_SWORD, "name": "str:equip.wooden_sword", "description": "str:equip.wooden_sword.desc",
         "icon": ICON_SWORD, "price": 40, "slot": "weapon", "params": {"attack": 5}, "classes": [1],
         "traits": [{"type": "attack-element", "element": "physical"}], "animation": ANIM_SLASH},
        {"id": EQUIP_HAT, "name": "str:equip.straw_hat", "description": "str:equip.straw_hat.desc",
         "icon": ICON_HAT, "price": 20, "slot": "head", "params": {"defense": 2, "luck": 1},
         "traits": [{"type": "state-rate", "state": STATE_SLEEP, "percent": 50}]},
        {"id": EQUIP_CLOAK, "name": "str:equip.leaf_cloak", "description": "str:equip.leaf_cloak.desc",
         "icon": ICON_CLOAK, "price": 25, "slot": "body", "params": {"defense": 3, "agility": 1},
         "traits": [{"type": "evasion", "value": 5}]},
    ])
    def damage(kind, formula, variance=20, critical=False):
        result = {"type": kind, "formula": formula, "variance": variance}
        if critical:
            result["critical"] = True
        return result

    skills = records("rccfrg.skills", "skills", [
        {"id": SKILL_ATTACK, "name": "str:skill.attack", "description": "str:skill.attack.desc",
         "scope": "enemy", "hitType": "physical", "successRate": 95, "message": "str:skill.attack.message",
         "damage": dict(damage("hp-damage", "user.atk * 4 - target.def * 2", critical=True), element="attack"),
         "animation": -1},
        {"id": SKILL_TAIL, "name": "str:skill.tail", "description": "str:skill.tail.desc", "icon": ICON_TAIL,
         "mpCost": 4, "scope": "enemy", "hitType": "physical", "message": "str:skill.tail.message",
         "damage": damage("hp-damage", "user.atk * 5 - target.def * 2", 15, critical=True), "animation": ANIM_TAIL},
        {"id": SKILL_SONG, "name": "str:skill.song", "description": "str:skill.song.desc", "icon": ICON_SONG,
         "mpCost": 5, "scope": "ally", "occasion": "always", "message": "str:skill.song.message",
         "damage": damage("hp-recover", "user.mat * 3 + 15", 10), "animation": ANIM_HEAL},
        {"id": SKILL_SPIT, "name": "str:skill.spit", "scope": "enemy", "hitType": "physical", "successRate": 90,
         "message": "str:skill.spit.message", "damage": damage("hp-damage", "user.atk * 3 - target.def"),
         "animation": ANIM_SPLASH},
        {"id": SKILL_PECK, "name": "str:skill.peck", "scope": "enemy", "hitType": "physical", "successRate": 95,
         "message": "str:skill.peck.message",
         "damage": damage("hp-damage", "user.atk * 4 - target.def * 2", critical=True), "animation": ANIM_IMPACT},
        {"id": SKILL_CAW, "name": "str:skill.caw", "mpCost": 6, "scope": "all-enemies", "hitType": "magical",
         "message": "str:skill.caw.message", "damage": damage("hp-damage", "user.mat * 2 + 10 - target.mdf"),
         "animation": ANIM_CAW},
        {"id": SKILL_LULLABY, "name": "str:skill.lullaby", "description": "str:skill.lullaby.desc",
         "icon": ICON_LULLABY, "mpCost": 6, "scope": "all-enemies", "hitType": "magical",
         "message": "str:skill.lullaby.message", "effects": [{"type": "add-state", "state": STATE_SLEEP, "chance": 70}],
         "animation": ANIM_SLEEP},
        {"id": SKILL_THORNS, "name": "str:skill.thorns", "description": "str:skill.thorns.desc",
         "icon": ICON_THORNS, "mpCost": 5, "scope": "enemy", "hitType": "magical",
         "message": "str:skill.thorns.message",
         "damage": dict(damage("hp-damage", "user.mat * 3 + 10 - target.mdf", 15), element="nature"),
         "animation": ANIM_THORNS},
        {"id": SKILL_CHEER, "name": "str:skill.cheer", "description": "str:skill.cheer.desc", "icon": ICON_CHEER,
         "mpCost": 5, "scope": "user", "message": "str:skill.cheer.message",
         "effects": [{"type": "add-state", "state": STATE_CHEER}], "animation": ANIM_CHEER},
        {"id": SKILL_BITE, "name": "str:skill.bite", "scope": "enemy", "hitType": "physical", "successRate": 90,
         "message": "str:skill.bite.message", "damage": damage("hp-damage", "user.atk * 3 - target.def"),
         "effects": [{"type": "add-state", "state": STATE_POISON, "chance": 60}], "animation": ANIM_BITE},
        {"id": SKILL_STUN_PECK, "name": "str:skill.stunPeck", "scope": "enemy", "hitType": "physical",
         "successRate": 90, "message": "str:skill.stunPeck.message",
         "damage": damage("hp-damage", "user.atk * 2 - target.def"),
         "effects": [{"type": "add-state", "state": STATE_STUN, "chance": 80}], "animation": ANIM_IMPACT},
        # «Растормошить» (Енот, 2-й уровень): поднимает «Без сил» с 25 % HP — в бою и из меню; охват
        # "dead-ally" — только на выбывшего, живого не лечит.
        {"id": SKILL_ROUSE, "name": "str:skill.rouse", "description": "str:skill.rouse.desc", "icon": ICON_ROUSE,
         "mpCost": 6, "scope": "dead-ally", "occasion": "always", "message": "str:skill.rouse.message",
         "effects": [{"type": "remove-state", "state": STATE_KO}, {"type": "recover-hp", "percent": 25}],
         "animation": ANIM_DEW},
    ])
    states = records("rccfrg.states", "states", [
        {"id": STATE_KO, "name": "str:state.ko", "icon": ICON_KO, "priority": 100, "restriction": "cannot-act"},
        {"id": STATE_POISON, "name": "str:state.poison", "icon": ICON_POISON, "priority": 60,
         "turns": {"min": 4, "max": 6}, "removeBySteps": 100, "slip": {"hp": -10},
         "messages": {"inflicted": "str:state.poison.on", "removed": "str:state.poison.off"}},
        {"id": STATE_SLEEP, "name": "str:state.sleep", "icon": ICON_SLEEP, "priority": 70, "restriction": "cannot-act",
         "removeAtBattleEnd": True, "turns": {"min": 2, "max": 3}, "removeByDamage": 100,
         "traits": [{"type": "evasion", "value": -100}],
         "messages": {"inflicted": "str:state.sleep.on", "persist": "str:state.sleep.persist",
                      "removed": "str:state.sleep.off"}},
        {"id": STATE_STUN, "name": "str:state.stun", "icon": ICON_STUN, "priority": 80, "restriction": "cannot-act",
         "removeAtBattleEnd": True, "turns": {"min": 1},
         "messages": {"inflicted": "str:state.stun.on", "persist": "str:state.stun.persist",
                      "removed": "str:state.stun.off"}},
        # «Бодрость»: +6 к броску d20 за очередь (решение 3 M4b) и атака ×120 %.
        {"id": STATE_CHEER, "name": "str:state.cheer", "icon": ICON_CHEER, "priority": 40, "removeAtBattleEnd": True,
         "turns": {"min": 3},
         "traits": [{"type": "initiative", "value": 6}, {"type": "param-rate", "param": "attack", "percent": 120}],
         "messages": {"inflicted": "str:state.cheer.on", "removed": "str:state.cheer.off"}},
    ])
    enemies = records("rccfrg.enemies", "enemies", [
        {"id": ENEMY_SLIME, "name": "str:enemy.slime", "image": "assets/enemies/slime.png",
         "params": {"maxHp": 36, "maxMp": 0, "attack": 10, "defense": 6, "magicAttack": 4, "magicDefense": 4,
                    "agility": 6, "luck": 4},
         "exp": 15, "gold": 6, "drops": [{"item": ITEM_CARROT, "chance": 50}],
         "actions": [{"skill": SKILL_ATTACK, "weight": 4}, {"skill": SKILL_SPIT, "weight": 1}],
         "attackAnimation": ANIM_SPLASH},
        {"id": ENEMY_CROW, "name": "str:enemy.crow", "image": "assets/enemies/crow.png", "level": 5,
         # Подобрано симуляцией (300 боёв на автобое, Енот 2-го уровня, Енотёнок 1-го или 2-го): ворону
         # доводят до половины HP в 74–92 % боёв, карканье — в 58–79 %, победа — в 19–53 %.
         "params": {"maxHp": 260, "maxMp": 30, "attack": 24, "defense": 14, "magicAttack": 20, "magicDefense": 10,
                    "agility": 20, "luck": 10},
         "exp": 120, "gold": 50, "drops": [{"item": ITEM_PIE, "chance": 100}],
         # Карканье — только когда ворону потрепали (HP ≤ 60 %), оглушающий клевок — на ходах 2, 5, 8…
         "actions": [{"skill": SKILL_PECK, "weight": 5},
                     {"skill": SKILL_CAW, "weight": 4, "condition": {"hp": {"max": 60}}},
                     {"skill": SKILL_STUN_PECK, "weight": 6, "condition": {"turn": {"a": 2, "b": 3}},
                      "target": "weakest"}],
         "traits": [{"type": "element-rate", "element": "physical", "percent": 80}], "attackAnimation": ANIM_IMPACT},
        {"id": ENEMY_BEETLE, "name": "str:enemy.beetle", "image": "assets/enemies/beetle.png", "level": 2,
         "params": {"maxHp": 50, "maxMp": 0, "attack": 12, "defense": 8, "magicAttack": 6, "magicDefense": 4,
                    "agility": 9, "luck": 5},
         "exp": 14, "gold": 7, "drops": [{"item": ITEM_CHAMOMILE, "chance": 40}],
         "actions": [{"skill": SKILL_ATTACK, "weight": 3}, {"skill": SKILL_BITE, "weight": 2}],
         "traits": [{"type": "element-rate", "element": "nature", "percent": 200}], "attackAnimation": ANIM_IMPACT},
    ])
    troops = records("rccfrg.troops", "troops", [
        {"id": TROOP_SLIMES, "name": "str:troop.slimes",
         "members": [{"enemy": ENEMY_SLIME, "x": 0.36}, {"enemy": ENEMY_SLIME, "x": 0.64}]},
        # Боевые события вороны: реплика в начале боя и когда её потрепали.
        {"id": TROOP_CROW, "name": "str:troop.crow", "music": "assets/audio/music/boss.ogg",
         "members": [{"enemy": ENEMY_CROW, "x": 0.5}], "pages": [
            {"conditions": {"turn": {"a": 0}}, "commands": [text("str:crow.battle_start", "str:npc.crow")]},
            {"conditions": {"enemyHp": {"enemy": 0, "max": 50}},
             "commands": [text("str:crow.battle_hurt", "str:npc.crow")]},
        ]},
        {"id": TROOP_BEETLE, "name": "str:troop.beetle", "members": [{"enemy": ENEMY_BEETLE, "x": 0.5}]},
        {"id": TROOP_BEETLE_SLIME, "name": "str:troop.beetleSlime",
         "members": [{"enemy": ENEMY_BEETLE, "x": 0.36}, {"enemy": ENEMY_SLIME, "x": 0.64}]},
    ])
    # Имена в формулах (решение 3 плана M4): ключ → характеристика бойца; редактор будет их переименовывать.
    formula_params = [{"key": key, "stat": stat, "name": f"str:param.{stat}"} for key, stat in (
        ("mhp", "maxHp"), ("mmp", "maxMp"), ("atk", "attack"), ("def", "defense"), ("mat", "magicAttack"),
        ("mdf", "magicDefense"), ("agi", "agility"), ("luk", "luck"))]
    formula_params += [{"key": "hp", "stat": "hp"}, {"key": "mp", "stat": "mp"}, {"key": "level", "stat": "level"}]

    system = {
        "format": "rccfrg.system", "version": 1,
        "party": [ACTOR_HERO], "gold": 0, "currency": "str:term.currency",
        "equipSlots": [{"id": slot, "name": f"str:slot.{slot}"}
                       for slot in ("weapon", "shield", "head", "body", "accessory")],
        "sounds": {kind: f"assets/audio/sounds/{kind}.ogg" for kind in ("buy", "use", "equip", "error")},
        "icons": {"image": "assets/system/icons.png", "size": ICON},
        "saveSlots": 8, "saveInMenu": True,
        "battle": {"view": "front", "turnOrder": "d20", "attackSkill": SKILL_ATTACK, "criticalRate": 5,
                   "background": "assets/battlebacks/meadow.png", "knockoutState": STATE_KO,
                   "slipDeathOnMap": False, "params": formula_params,
                   # Подача (M4c): анимация атаки без оружия, музыка боя и фанфары, звуки боя.
                   "attackAnimation": ANIM_SLASH, "music": "assets/audio/music/battle.ogg",
                   "victoryMusic": "assets/audio/music/victory.ogg", "defeatMusic": "assets/audio/music/defeat.ogg",
                   "sounds": {key: f"assets/audio/sounds/{file}.ogg" for key, file in (
                       ("start", "encounter"), ("enemyDamage", "enemy_damage"), ("enemyCollapse", "enemy_collapse"),
                       ("actorDamage", "actor_damage"), ("actorCollapse", "actor_collapse"),
                       ("recovery", "recovery"), ("miss", "miss"), ("evade", "miss"), ("escape", "escape"))}},
        "elements": [{"id": "physical", "name": "str:element.physical"},
                     {"id": "nature", "name": "str:element.nature"}],
    }
    # Анимации: лист 6 кадров по 192 px, кадр — 4 шага; звук, вспышка цели и тряска на кадрах.
    def animation(anim_id, name, image, sound, sound_frame, hit, flash=None, shake=0, screen=None, pitch=100):
        events = [{"frame": sound_frame, "type": "sound", "file": f"assets/audio/sounds/{sound}.ogg", "volume": 90,
                   "pitch": pitch}]
        if flash:
            events.append({"frame": hit, "type": "flash-target", "color": flash, "steps": 12})
        if screen:
            events.append({"frame": hit, "type": "flash-screen", "color": screen, "steps": 10})
        if shake:
            events.append({"frame": hit, "type": "shake", "power": shake, "steps": 14})
        return {"id": anim_id, "name": name, "image": f"assets/animations/{image}.png", "cellWidth": EFFECT_CELL,
                "frameSteps": 4, "hit": hit, "frames": list(range(EFFECT_FRAMES)), "events": events}

    animations = records("rccfrg.animations", "animations", [
        animation(ANIM_SLASH, "Удар", "slash", "slash", 0, 2, flash="#ffffffc0"),
        animation(ANIM_TAIL, "Удар хвостом", "tail", "thump", 3, 3, flash="#fff4d0c0", shake=4),
        animation(ANIM_HEAL, "Исцеление", "heal", "heal", 0, 2, flash="#90ff9c90"),
        animation(ANIM_SLEEP, "Колыбельная", "sleep", "lullaby", 0, 3, flash="#a0b4ff90"),
        animation(ANIM_THORNS, "Шипы", "thorns", "thorns", 1, 2, flash="#c8ffb0a0", shake=3),
        animation(ANIM_SPLASH, "Слизь", "splash", "splash", 2, 2, flash="#80ff80a0"),
        animation(ANIM_IMPACT, "Клевок", "impact", "peck", 1, 1, flash="#ffe8a0c0", shake=3),
        animation(ANIM_CAW, "Карканье", "caw", "caw", 0, 3, screen="#30204050", shake=5),
        animation(ANIM_CHEER, "Клич", "cheer", "cheer", 0, 2, flash="#ffc06090"),
        animation(ANIM_BITE, "Укус", "bite", "bite", 2, 2, flash="#d090ffa0", shake=2),
        animation(ANIM_DEW, "Роса", "dew", "dew", 0, 2, flash="#a0dcff90"),
    ])
    names = {
        "format": "rccfrg.names", "version": 1,
        "variables": {str(k): v for k, v in VARIABLES.items()},
        "switches": {str(k): v for k, v in SWITCHES.items()},
    }
    return {"classes.json": classes, "actors.json": actors, "items.json": items,
            "equipment.json": equipment, "skills.json": skills, "states.json": states, "enemies.json": enemies,
            "troops.json": troops, "animations.json": animations,
            "system.json": system, "names.json": names}


def write_map(path, data):
    """JSON со строкой карты на строку файла — чтобы диффы в git были читаемыми."""
    lines = ["{"]
    for key in ("format", "version", "id", "name", "width", "height", "tileset", "music"):
        if key in data:
            lines.append(f'  "{key}": {json.dumps(data[key], ensure_ascii=False)},')
    lines.append('  "layers": [')
    for li, layer in enumerate(data["layers"]):
        lines.append(f'    {{ "name": "{layer["name"]}", "tiles": [')
        tiles = layer["tiles"]
        for y in range(data["height"]):
            row = tiles[y * data["width"]:(y + 1) * data["width"]]
            comma = "," if y < data["height"] - 1 else ""
            lines.append("      " + ", ".join(f"{t:2d}" for t in row) + comma)
        lines.append("    ] }" + ("," if li < len(data["layers"]) - 1 else ""))
    lines.append("  ],")
    if "regions" in data:
        lines.append('  "regions": [')
        regions = data["regions"]
        for y in range(data["height"]):
            row = regions[y * data["width"]:(y + 1) * data["width"]]
            comma = "," if y < data["height"] - 1 else ""
            lines.append("    " + ", ".join(str(r) for r in row) + comma)
        lines.append("  ],")
    if "encounters" in data:
        lines.append('  "encounters": ' + json.dumps(data["encounters"], ensure_ascii=False) + ",")
    events = json.dumps(data["events"], ensure_ascii=False, indent=2)
    lines.append('  "events": ' + events.replace("\n", "\n  "))
    lines.append("}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


# --------------------------------------------------------------------------- скин окна

SKIN_SCALE = 2  # пикселей изображения на логический пиксель
SKIN_FRAME = (0, 0, 96, 96)
SKIN_FRAME_BORDER = 24
SKIN_CURSOR = (100, 0, 48, 48)
SKIN_CURSOR_BORDER = 14
SKIN_ARROW = (100, 52, 32, 24)
SUPERSAMPLE = 4


def rounded_panel(size, radius, fill_top, fill_bottom, outline, outline_width, inner=None):
    """Скруглённый прямоугольник с вертикальным градиентом и рамкой, со сглаживанием."""
    w, h = size
    big = (w * SUPERSAMPLE, h * SUPERSAMPLE)
    r = radius * SUPERSAMPLE
    mask = Image.new("L", big, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big[0] - 1, big[1] - 1), r, fill=255)
    gradient = Image.new("RGBA", big)
    gp = gradient.load()
    for y in range(big[1]):
        t = y / max(1, big[1] - 1)
        color = tuple(round(a + (b - a) * t) for a, b in zip(fill_top, fill_bottom))
        for x in range(big[0]):
            gp[x, y] = color
    panel = Image.new("RGBA", big, TRANSPARENT)
    panel.paste(gradient, (0, 0), mask)
    d = ImageDraw.Draw(panel)
    ow = outline_width * SUPERSAMPLE
    d.rounded_rectangle((ow // 2, ow // 2, big[0] - 1 - ow // 2, big[1] - 1 - ow // 2), r - ow // 2,
                        outline=outline, width=ow)
    if inner:
        color, offset = inner
        o = offset * SUPERSAMPLE
        d.rounded_rectangle((o, o, big[0] - 1 - o, big[1] - 1 - o), max(1, r - o), outline=color,
                            width=SUPERSAMPLE)
    return panel.resize(size, Image.LANCZOS)


def make_window_skin():
    image = Image.new("RGBA", (152, 96), TRANSPARENT)
    frame = rounded_panel(SKIN_FRAME[2:], 18, (30, 40, 72, 236), (16, 22, 42, 236), (239, 227, 194, 255), 3,
                          inner=((255, 215, 94, 90), 7))
    image.paste(frame, SKIN_FRAME[:2])
    cursor = rounded_panel(SKIN_CURSOR[2:], 10, (255, 215, 94, 80), (255, 190, 60, 60), (255, 215, 94, 220), 2)
    image.paste(cursor, SKIN_CURSOR[:2])

    # Стрелка «дальше»: треугольник вершиной вниз с тёмной обводкой.
    aw, ah = SKIN_ARROW[2:]
    big = Image.new("RGBA", (aw * SUPERSAMPLE, ah * SUPERSAMPLE), TRANSPARENT)
    d = ImageDraw.Draw(big)
    S = SUPERSAMPLE
    d.polygon([(3 * S, 3 * S), ((aw - 3) * S, 3 * S), (aw / 2 * S, (ah - 3) * S)], fill=(20, 24, 40, 200))
    d.polygon([(6 * S, 5 * S), ((aw - 6) * S, 5 * S), (aw / 2 * S, (ah - 6) * S)], fill=(255, 215, 94, 255))
    image.paste(big.resize((aw, ah), Image.LANCZOS), SKIN_ARROW[:2])
    return image


def skin_meta():
    rect = lambda r: {"x": r[0], "y": r[1], "width": r[2], "height": r[3]}
    return {
        "format": "rccfrg.window-skin",
        "version": 1,
        "image": "assets/system/window.png",
        "scale": SKIN_SCALE,
        "frame": {**rect(SKIN_FRAME), "border": [SKIN_FRAME_BORDER] * 4},
        "cursor": {**rect(SKIN_CURSOR), "border": [SKIN_CURSOR_BORDER] * 4},
        "nextArrow": rect(SKIN_ARROW),
        "padding": {"x": 24, "y": 16},
        "colors": {
            "text": "#f4f1e8",
            "speaker": "#ffd75e",
            "accent": "#ffd75e",
            "selected": "#fff6d8",
            "muted": "#c9c3b5",
            "shadow": "#00000099",
        },
    }


def main():
    outputs = []

    tileset = SAMPLE / "assets" / "tilesets" / "field.png"
    tileset.parent.mkdir(parents=True, exist_ok=True)
    make_tileset().save(tileset, optimize=True)
    outputs.append(tileset)

    characters = SAMPLE / "assets" / "characters"
    characters.mkdir(parents=True, exist_ok=True)
    hero_meta = (characters / "hero.meta.json").read_text(encoding="utf-8")
    for name, palette in (("hero", RACCOON), ("villager", FOX), ("kit", KIT), ("squirrel", SQUIRREL)):
        path = characters / f"{name}.png"
        make_character(palette).save(path, optimize=True)
        outputs.append(path)
        meta = characters / f"{name}.meta.json"
        if not meta.exists():  # раскладка кадров у всех персонажей одна — метаданные как у героя
            meta.write_text(hero_meta, encoding="utf-8")
            outputs.append(meta)

    portraits = SAMPLE / "assets" / "portraits"
    portraits.mkdir(parents=True, exist_ok=True)
    for name, palette, top, bottom in (("hero", RACCOON, (120, 168, 112), (62, 104, 70)),
                                       ("kit", KIT, (126, 158, 210), (66, 92, 150))):
        path = portraits / f"{name}.png"
        make_portrait(palette, top, bottom).save(path, optimize=True)
        outputs.append(path)

    for name, draw in (("slime", draw_slime_frame), ("crow", draw_crow_frame)):
        path = characters / f"{name}.png"
        make_sheet(draw).save(path, optimize=True)
        outputs.append(path)
        # Враги на карте «дышат» и стоя: idle — все четыре кадра по кругу.
        meta = json.loads(hero_meta)
        meta["clips"]["idle"] = {"frames": [0, 1, 2, 3], "frameTime": 12, "loop": True}
        (characters / f"{name}.meta.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n",
                                                      encoding="utf-8")
        outputs.append(characters / f"{name}.meta.json")

    enemies = SAMPLE / "assets" / "enemies"
    enemies.mkdir(parents=True, exist_ok=True)
    for name, make in (("slime", make_enemy_slime), ("crow", make_enemy_crow), ("beetle", make_enemy_beetle)):
        path = enemies / f"{name}.png"
        make().save(path, optimize=True)
        outputs.append(path)
    animations = SAMPLE / "assets" / "animations"
    animations.mkdir(parents=True, exist_ok=True)
    for name, draw, seed in EFFECTS:
        path = animations / f"{name}.png"
        effect_sheet(draw, seed=seed).save(path, optimize=True)
        outputs.append(path)
    battlebacks = SAMPLE / "assets" / "battlebacks"
    battlebacks.mkdir(parents=True, exist_ok=True)
    back_path = battlebacks / "meadow.png"
    make_battleback().save(back_path, optimize=True)
    outputs.append(back_path)

    chest_path = characters / "chest.png"
    make_chest().save(chest_path, optimize=True)
    outputs.append(chest_path)

    system = SAMPLE / "assets" / "system"
    system.mkdir(parents=True, exist_ok=True)
    skin_path = system / "window.png"
    make_window_skin().save(skin_path, optimize=True)
    outputs.append(skin_path)
    title_path = system / "title.png"
    make_title(make_tileset()).convert("RGB").save(title_path, optimize=True)
    outputs.append(title_path)
    icons_path = system / "icons.png"
    make_icons().save(icons_path, optimize=True)
    outputs.append(icons_path)
    meta_path = system / "window.meta.json"
    meta_path.write_text(json.dumps(skin_meta(), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    outputs.append(meta_path)

    map_path = SAMPLE / "data" / "maps" / "meadow.json"
    map_path.parent.mkdir(parents=True, exist_ok=True)
    write_map(map_path, make_map())
    outputs.append(map_path)
    house_path = SAMPLE / "data" / "maps" / "house.json"
    write_map(house_path, make_house_map())
    outputs.append(house_path)

    common_dir = SAMPLE / "data" / "common-events"
    common_dir.mkdir(parents=True, exist_ok=True)
    common = make_common_events()
    for event_id, event in common.items():
        path = common_dir / f"{event_id}.json"
        path.write_text(json.dumps(event, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        outputs.append(path)
    index_path = common_dir / "index.json"
    index = {"format": "rccfrg.common-events", "version": 1, "events": sorted(common)}
    index_path.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    outputs.append(index_path)

    database_dir = SAMPLE / "data" / "database"
    for name, content in make_database().items():
        path = database_dir / name
        path.write_text(json.dumps(content, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        outputs.append(path)

    for path in outputs:
        print(path.relative_to(ROOT))


if __name__ == "__main__":
    main()
