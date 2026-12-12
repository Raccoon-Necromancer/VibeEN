#!/usr/bin/env python3
"""Генератор демо-проекта (развивается от этапа к этапу): тайлсет, листы персонажей, скин окна,
иконки предметов, портреты, враги, анимации эффектов, фон боя, слои параллакса и значок игры; с M15d —
SoundFont по умолчанию и мелодия шкатулки в MIDI (модуль tools/demo_audio.py).

Вся графика рисуется этим скриптом с нуля (собственная работа проекта, см. ADR-0003),
поэтому её можно свободно менять и пересоздавать:

    python3 tools/make_demo_assets.py

Скрипт пишет в samples/demo/ только изображения и скин окна с метаданными. Карты и события на них
(с M5a), общие события (с M5b) и база данных (с M5c, решение 10 плана M5c) правятся редактором
(rccfrg-editor) — скрипт их не трогает. Файлы проекта, тайлмапов (data/tilemaps/, с M11a — окно
«Тайлмаппер»), строк и метаданные листов правятся руками или редактором; ячейки мастер-файлов в
тайлмапах должны совпадать с раскладкой изображений ниже, номера иконок в базе данных — с листом
иконок (ICON_*).

Мастер-файл field.png: 8 столбцов × 7 строк по 48 px, поле 1 px по краю (margin) и 2 px между
тайлами (spacing), поля заполнены копией крайних пикселей. Строки 4–6 — наборы автотайлов (M5e,
раскладка «четвертинки»: блок 2×3 тайла — значок, внутренние углы, рамка 2×2): дорожка от тайла 32,
вода от тайла 34 — три кадра анимации блоками правее (34, 36, 38). Мастер-файлы interior.png и
flowers.png (M11a) — сетка 48 без зазоров, кадры анитайлов подряд (раздел «мастер-файлы M11a»); так же lamps.png
(M13d) — кадры фонаря на столбе (раздел «фонари»).
Мастер-файл skyfield.png (M13c) — набор «Обрыв» и путевой камень, слои параллакса — assets/parallax
(раздел «бескрайнее поле»). Мастер-файл hedge.png (ещё штрих M13d) — набор «Живая изгородь» (раздел «живая изгородь»).
Таблица цветов plugins/daynight-grade/shaders/grade_lut.png (M13e) — краски суток плагина (раздел «краски суток»).
"""

import json
import math
import pathlib
import random

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageOps

import demo_audio

ROOT = pathlib.Path(__file__).resolve().parent.parent
SAMPLE = ROOT / "samples" / "demo"

TILE = 48
COLUMNS = 8
ROWS = 7
MARGIN = 1
SPACING = 2

FRAME_W = 48
FRAME_H = 48  # кадр персонажа на карте — клетка (план M9)

# Раскладка тайлсета (номер тайла → что это).
GRASS_A, GRASS_B, FLOWERS, PATH, BRIDGE, WATER, WATER_2, WATER_3 = range(8)
STONE_WALL, ROCK, BUSH, STUMP, FENCE_TOP, FENCE_LEFT, FENCE_CORNER, TALL_FLOWERS = range(8, 16)
TREE_CROWN, TREE_TRUNK = 16, 17
ROOF, HOUSE_WALL, DOOR, WINDOW_WALL, FLOOR, INNER_WALL = range(18, 24)
DOORMAT, TABLE, BED, BOOKSHELF, RUG, PLANT = range(24, 30)
TALL_GRASS = 30  # высокая трава у пруда: случайные встречи (регион 1)
SIGNPOST = 31    # табличка на столбике: графика события «тайл» (M5b), не слой карты
# Наборы автотайлов (M5e): левый верхний тайл блока 2×3; кадры воды — блоки правее.
PATH_SET = 32
WATER_SET = 34
WATER_FRAMES = 3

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
    # Мост лежит на слое decor поверх воды-автотайла (M5e): вне досок и перил — прозрачно, под ним
    # видна живая вода.
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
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


def signpost():
    """Табличка на столбике — графика события-таблички ("graphic": { "tile": 31 })."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([14, 40, 34, 46], fill=(0, 0, 0, 60))
    d.rectangle([21, 22, 26, 43], fill=(92, 58, 34, 255))  # столбик
    d.line([22, 22, 22, 43], fill=(130, 86, 50, 255))
    d.rounded_rectangle([5, 6, 42, 26], 3, fill=(92, 58, 34, 255))  # доска с рамкой
    d.rounded_rectangle([7, 8, 40, 24], 2, fill=(176, 124, 72, 255))
    for y in (12, 16, 20):  # строчки надписи
        d.line([11, y, 36 - (y % 8), y], fill=(96, 62, 36, 255), width=2)
    d.line([8, 9, 39, 9], fill=(206, 154, 98, 255))
    return tile


# --------------------------------------------------------------------------- мастер-файлы M11a
#
# Сетка 48 × 48 без поля и промежутков. Кадры анитайлов (анимированных тайлов) — ячейки подряд; какие
# ячейки берёт анитайл и с какой скоростью, задаётся в окне «Тайлмаппер» редактора (data/tilemaps/*.json).

ANIM_FRAMES = 4   # кадров огня, свечи и цветов: полный цикл, кадры идут по кругу 0, 1, 2, 3
# interior.png — 4 × 3: строка 0 — огонь в камине, строка 1 — свеча на столе, строка 2 — картина,
# часы, полка с горшками и холодный камин.
INTERIOR_COLUMNS = 4
INTERIOR_ROWS = 3
# flowers.png — 4 × 2: строка 0 — ромашки, строка 1 — колокольчики; кадры — наклон на ветру.
FLOWERS_COLUMNS = 4
FLOWERS_ROWS = 2


def fireplace(frame):
    """Камин в стене (кладка во всю клетку), огонь кадра frame; frame None — холодный камин."""
    tile = Image.new("RGBA", (TILE, TILE), (124, 70, 54, 255))
    d = ImageDraw.Draw(tile)
    for row, y in enumerate(range(0, TILE, 6)):  # кирпичи
        shift = 0 if row % 2 else 6
        d.line([0, y, TILE - 1, y], fill=(96, 52, 40, 255))
        for x in range(shift, TILE, 12):
            d.line([x, y, x, y + 5], fill=(96, 52, 40, 255))
    d.rectangle([0, 4, TILE - 1, 9], fill=(88, 58, 40, 255))  # полка
    d.line([0, 4, TILE - 1, 4], fill=(132, 92, 60, 255))
    d.rounded_rectangle([9, 18, 38, TILE + 6], 9, fill=(36, 26, 26, 255))  # топка
    d.rectangle([9, 42, 38, TILE - 1], fill=(58, 46, 42, 255))
    d.line([12, 41, 35, 37], fill=(92, 56, 34, 255), width=4)  # поленья
    d.line([12, 37, 35, 41], fill=(110, 68, 40, 255), width=4)
    if frame is None:
        return tile
    # Языки пламени: высота и наклон каждого — своя фаза полного цикла (кадр 4 = кадр 0).
    phase = frame / ANIM_FRAMES * 2 * math.pi
    glow = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    ImageDraw.Draw(glow).ellipse([8, 22, 39, 50], fill=(255, 140, 40, 70 + int(20 * math.sin(phase))))
    tile.alpha_composite(glow)
    for i, (x, height, colour) in enumerate([(15, 14, (226, 92, 34)), (24, 19, (240, 120, 40)),
                                             (32, 13, (226, 92, 34)), (20, 11, (252, 196, 72)),
                                             (28, 10, (252, 196, 72)), (24, 6, (255, 244, 190))]):
        top = 39 - height - 3 * math.sin(phase + i * 1.7)
        lean = 2.5 * math.sin(phase + i * 2.3)
        half = 3 + height // 6
        d.polygon([(x - half, 40), (x + half, 40), (x + lean, top)], fill=colour + (255,))
    return tile


def table_candle(frame):
    """Свеча в подсвечнике (прозрачный фон): стоит на столе слоя ниже — рядом с чашкой тайла стола."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    phase = frame / ANIM_FRAMES * 2 * math.pi
    glow = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    radius = 9 + math.sin(phase)
    ImageDraw.Draw(glow).ellipse([36 - radius, 6 - radius, 36 + radius, 6 + radius],
                                 fill=(255, 220, 120, 60))
    tile.alpha_composite(glow)
    d.ellipse([31, 19, 41, 23], fill=(176, 140, 60, 255))  # блюдце подсвечника
    d.rectangle([34, 8, 38, 20], fill=(246, 240, 220, 255))  # свеча
    d.line([34, 8, 34, 20], fill=(255, 255, 248, 255))
    lean = round(1.2 * math.sin(phase))
    height = 6 + round(1.5 * math.sin(phase * 2 + 0.6))
    d.polygon([(34, 7), (38, 7), (36 + lean, 7 - height)], fill=(250, 168, 52, 255))
    d.polygon([(35, 7), (37, 7), (36 + lean, 9 - height)], fill=(255, 240, 170, 255))
    return tile


def wall_picture():
    """Картина на стене (прозрачный фон поверх тайла стены)."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.rectangle([8, 4, 39, 26], fill=(128, 86, 44, 255))
    d.rectangle([11, 7, 36, 23], fill=(150, 196, 230, 255))  # небо
    d.polygon([(11, 23), (19, 13), (26, 23)], fill=(92, 140, 96, 255))  # холмы
    d.polygon([(20, 23), (29, 11), (36, 23)], fill=(74, 120, 82, 255))
    d.ellipse([29, 9, 33, 13], fill=(252, 226, 120, 255))  # солнце
    return tile


def wall_clock():
    """Часы с маятником на стене (прозрачный фон)."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle([15, 2, 32, 28], 3, fill=(110, 70, 40, 255))
    d.ellipse([17, 4, 30, 17], fill=(244, 236, 214, 255))
    d.line([23, 10, 23, 6], fill=(40, 34, 30, 255))
    d.line([23, 10, 27, 11], fill=(40, 34, 30, 255))
    d.line([23, 18, 23, 25], fill=(214, 178, 70, 255))
    d.ellipse([21, 23, 25, 27], fill=(214, 178, 70, 255))
    return tile


def pot_shelf():
    """Полка с горшками на стене (прозрачный фон). Справа — место шкатулки (событие «Шкатулка» дома, M15d)."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.rectangle([4, 20, 43, 23], fill=(110, 70, 40, 255))
    d.polygon([(8, 20), (12, 26), (14, 23)], fill=(92, 58, 34, 255))
    d.polygon([(39, 20), (35, 26), (33, 23)], fill=(92, 58, 34, 255))
    for x, colour in ((6, (176, 96, 60)), (16, (90, 120, 170))):
        d.rounded_rectangle([x, 9, x + 8, 19], 3, fill=colour + (255,))
        d.rectangle([x + 1, 8, x + 7, 10], fill=tuple(min(255, c + 30) for c in colour) + (255,))
    return tile


def make_interior():
    tiles = [fireplace(frame) for frame in range(ANIM_FRAMES)]
    tiles += [table_candle(frame) for frame in range(ANIM_FRAMES)]
    tiles += [wall_picture(), wall_clock(), pot_shelf(), fireplace(None)]
    image = Image.new("RGBA", (INTERIOR_COLUMNS * TILE, INTERIOR_ROWS * TILE), TRANSPARENT)
    for index, tile in enumerate(tiles):
        image.paste(tile, ((index % INTERIOR_COLUMNS) * TILE, (index // INTERIOR_COLUMNS) * TILE))
    return image


def swaying_flowers(frame, colours, centre, shape):
    """Куст цветов (прозрачный фон) на ветру: стебли гнутся от основания, верх уходит на lean пикселей."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    rng = random.Random(41 if shape == "daisy" else 57)  # одно зерно на все кадры — меняется только наклон
    wind = math.sin(frame / ANIM_FRAMES * 2 * math.pi)
    for i in range(7):
        base_x = 6 + i * 6 + rng.randrange(-1, 2)
        base_y = 44 - rng.randrange(0, 6)
        height = rng.randrange(16, 26)
        lean = wind * (2.5 + height / 10) + rng.uniform(-0.5, 0.5)
        top_x = base_x + lean
        top_y = base_y - height
        mid_x = base_x + lean * 0.35
        d.line([base_x, base_y, mid_x, (base_y + top_y) / 2, top_x, top_y], fill=(54, 120, 50, 255))
        d.line([mid_x, (base_y + top_y) / 2 + 3, mid_x - 3, (base_y + top_y) / 2], fill=(70, 140, 60, 255))
        colour = colours[i % len(colours)]
        if shape == "daisy":
            for dx, dy in ((-2, 0), (2, 0), (0, -2), (0, 2)):
                d.ellipse([top_x + dx - 1.5, top_y + dy - 1.5, top_x + dx + 1.5, top_y + dy + 1.5], fill=colour)
            d.point([round(top_x), round(top_y)], fill=centre)
        else:  # колокольчик: чашечка вниз от изгиба стебля
            d.polygon([(top_x - 3, top_y + 4), (top_x + 3, top_y + 4), (top_x, top_y - 1)], fill=colour)
            d.point([round(top_x), round(top_y + 4)], fill=centre)
    return tile


def make_flowers():
    rows = [
        ([(250, 250, 240, 255), (250, 214, 80, 255), (240, 128, 160, 255)], (240, 180, 40, 255), "daisy"),
        ([(120, 120, 232, 255), (150, 140, 246, 255), (104, 150, 236, 255)], (240, 240, 255, 255), "bell"),
    ]
    image = Image.new("RGBA", (FLOWERS_COLUMNS * TILE, FLOWERS_ROWS * TILE), TRANSPARENT)
    for row, (colours, centre, shape) in enumerate(rows):
        for frame in range(ANIM_FRAMES):
            image.paste(swaying_flowers(frame, colours, centre, shape), (frame * TILE, row * TILE))
    return image


# --------------------------------------------------------------------------- фонари (M13d)
#
# Мастер-файл lamps.png — 4 × 1, сетка 48 без зазоров: кадры анитайла «Фонарь» (фонарь на столбе, огонёк за стеклом
# колышется). Свет фонаря — свойство анитайла в тайлмапе field (окно «Тайлмаппер»): светит ночью на картах с
# освещением, яркость мерцает по кадру.

LAMP_COLUMNS = 4
LAMP_ROWS = 1


def lamp_post(frame):
    """Фонарь на столбе (прозрачный фон): кованый столб, фонарь со стеклом и огоньком кадра frame."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    iron, iron_light = (52, 50, 58, 255), (92, 90, 104, 255)
    d.rectangle([17, 43, 30, 47], fill=iron)  # основание
    d.rectangle([19, 40, 28, 43], fill=iron)
    d.rectangle([22, 18, 25, 40], fill=iron)  # столб
    d.line([22, 18, 22, 40], fill=iron_light)
    d.line([18, 20, 29, 20], fill=iron, width=2)  # перекладина под фонарём
    # Фонарь: крышка, стекло с тёплым светом, огонёк.
    phase = frame / ANIM_FRAMES * 2 * math.pi
    glow = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    radius = 9 + 0.8 * math.sin(phase)
    ImageDraw.Draw(glow).ellipse([24 - radius, 11 - radius, 24 + radius, 11 + radius],
                                 fill=(255, 214, 120, 70 + int(14 * math.sin(phase))))
    tile.alpha_composite(glow)
    d = ImageDraw.Draw(tile)
    d.rectangle([17, 5, 30, 18], fill=iron)  # рамка
    d.rectangle([19, 7, 28, 17], fill=(255, 226, 150, 255))  # стекло
    d.line([23, 7, 23, 17], fill=(206, 160, 90, 255))
    d.polygon([(15, 6), (32, 6), (24, 0)], fill=iron)  # крышка
    d.line([15, 6, 32, 6], fill=iron_light)
    d.ellipse([22, 0, 25, 2], fill=iron_light)
    lean = round(1.2 * math.sin(phase + 0.7))
    height = 6 + round(1.5 * math.sin(phase * 2))
    d.polygon([(22, 16), (26, 16), (24 + lean, 16 - height)], fill=(250, 150, 46, 255))
    d.polygon([(23, 16), (25, 16), (24 + lean, 18 - height)], fill=(255, 248, 200, 255))
    return tile


def make_lamps():
    image = Image.new("RGBA", (LAMP_COLUMNS * TILE, LAMP_ROWS * TILE), TRANSPARENT)
    for frame in range(ANIM_FRAMES):
        image.paste(lamp_post(frame), (frame * TILE, 0))
    return image


# --------------------------------------------------------------------------- автотайлы (M5e)
#
# Блок набора 2×3 тайла (96×144): строка 0 — значок (одиночная клетка) и внутренние углы, строки 1–2 —
# рамка 2×2 (маленький «пруд»: внешние углы, края, середина). Движок собирает клетку из четырёх
# четвертинок 24×24 по соседям (engine/data/src/autotile.cpp). Узор середины и травы берётся по
# координатам внутри тайла (x % 48, y % 48), поэтому четвертинки стыкуются с соседними клетками.

SET_BAND = 6     # ширина полосы «чужой» земли у края рамки
SET_RADIUS = 10  # скругление внешних углов (вместе с полосой — в пределах угловой четвертинки)
NOTCH_RADIUS = 3 # скругление выступа земли во внутреннем углу


def rounded_inside(x, y, left, top, right, bottom, radius):
    """Точка (центр пикселя) внутри прямоугольника [left, right) × [top, bottom) со скруглёнными углами."""
    px, py = x + 0.5, y + 0.5
    if px < left or py < top or px > right or py > bottom:
        return False
    cx = min(max(px, left + radius), right - radius)
    cy = min(max(py, top + radius), bottom - radius)
    return (px - cx) ** 2 + (py - cy) ** 2 <= radius * radius


def frame_mask():
    """Рамка 96×96: свой набор внутри скруглённого прямоугольника, по краю — полоса земли."""
    size = TILE * 2
    return [[rounded_inside(x, y, SET_BAND, SET_BAND, size - SET_BAND, size - SET_BAND, SET_RADIUS)
             for x in range(size)] for y in range(size)]


def inner_corners_mask():
    """Тайл внутренних углов: свой набор везде, кроме выступов земли SET_BAND × SET_BAND в углах."""
    def own(x, y):
        # Расстояние до ближайшего угла тайла по каждой оси — выступ в любом углу одинаковый.
        dx = x if x < TILE // 2 else TILE - 1 - x
        dy = y if y < TILE // 2 else TILE - 1 - y
        return not rounded_inside(dx, dy, -TILE, -TILE, SET_BAND, SET_BAND, NOTCH_RADIUS)
    return [[own(x, y) for x in range(TILE)] for y in range(TILE)]


def distance_to_other(mask, x, y, limit=3):
    """Расстояние (по Чебышёву) от пикселя до ближайшего пикселя другого вида, не больше limit."""
    h, w = len(mask), len(mask[0])
    own = mask[y][x]
    for r in range(1, limit + 1):
        for dy in range(-r, r + 1):
            for dx in range(-r, r + 1):
                if max(abs(dx), abs(dy)) != r:
                    continue
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and 0 <= ny < h and mask[ny][nx] != own:
                    return r
    return limit + 1


def paint_set(mask, inside, outside, inside_band, outside_band):
    """Картинка по маске: узор inside / outside (тайлы 48×48 по x % 48, y % 48) и полосы у границы —
    цвета inside_band[d - 1] и outside_band[d - 1] на расстоянии d от другого вида."""
    h, w = len(mask), len(mask[0])
    image = Image.new("RGBA", (w, h))
    px = image.load()
    inner, outer = inside.load(), outside.load()
    for y in range(h):
        for x in range(w):
            d = distance_to_other(mask, x, y)
            if mask[y][x]:
                color = inside_band[d - 1] if d <= len(inside_band) else inner[x % TILE, y % TILE]
            else:
                color = outside_band[d - 1] if d <= len(outside_band) else outer[x % TILE, y % TILE]
            px[x, y] = color
    return image


def set_block(inside, outside, inside_band, outside_band):
    """Блок 2×3 тайла: значок (одиночная клетка из внешних углов рамки), внутренние углы, рамка 2×2."""
    frame = paint_set(frame_mask(), inside, outside, inside_band, outside_band)
    corners = paint_set(inner_corners_mask(), inside, outside, inside_band, outside_band)
    return block_tiles(frame, corners)


def block_tiles(frame, corners):
    """Тайлы блока 2×3 из рамки 96×96 и тайла внутренних углов: (столбец, строка) → картинка."""
    half = TILE // 2
    icon = Image.new("RGBA", (TILE, TILE))
    for qx, qy, fx, fy in ((0, 0, 0, 0), (1, 0, 3, 0), (0, 1, 0, 3), (1, 1, 3, 3)):
        icon.paste(frame.crop((fx * half, fy * half, fx * half + half, fy * half + half)), (qx * half, qy * half))
    tiles = {(0, 0): icon, (1, 0): corners}
    for row in range(2):
        for column in range(2):
            tiles[(column, row + 1)] = frame.crop((column * TILE, row * TILE, column * TILE + TILE, row * TILE + TILE))
    return tiles


WATER_FOAM = [(204, 232, 250, 255), (132, 186, 236, 255)]        # вода у берега: пена, светлая вода
WATER_BANK = [(118, 92, 60, 255), (150, 120, 80, 255)]           # берег: сырая земля
PATH_RIM = [(158, 120, 78, 255), (174, 136, 90, 255)]            # край дорожки темнее
PATH_GRASS = [(70, 128, 58, 255)]                                # трава у дорожки — тень


def make_set_tiles(tiles):
    """Тайлы наборов: номер тайла → картинка. Узор середины — простые тайлы дорожки и воды, земля — трава."""
    result = {}
    blocks = [(PATH_SET, set_block(tiles[PATH], tiles[GRASS_A], PATH_RIM, PATH_GRASS))]
    for frame in range(WATER_FRAMES):
        blocks.append((WATER_SET + frame * 2, set_block(water(frame), tiles[GRASS_A], WATER_FOAM, WATER_BANK)))
    for base, block in blocks:
        for (column, row), image in block.items():
            result[base + column + row * COLUMNS] = image
    return result


def base_tiles():
    """Простые тайлы field.png (без наборов автотайлов): номер тайла → картинка."""
    rng = random.Random(20261128)
    return {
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
        SIGNPOST: signpost(),
    }


def make_tileset():
    tiles = base_tiles()
    tiles.update(make_set_tiles(tiles))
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


# --------------------------------------------------------------------------- бескрайнее поле (M13c)
#
# Мастер-файл skyfield.png: 3 столбца × 3 строки по 48 px, поле и промежутки — как у field.png. Столбцы 0–1 — набор
# автотайлов «Обрыв» (раскладка «четвертинки», как у дорожки и воды): внутри набора — пусто, сквозь дыру в земле
# видно нижний слой параллакса; по краю — земляной срез и светлая кромка травы. Ячейка (2, 0) — путевой камень
# (графика события). Слои параллакса — assets/parallax: небо с дальними холмами (повтор по X) и облака (повтор по
# обеим осям); узор у краёв картинки стыкуется с противоположным краем.

SKYFIELD_COLUMNS = 3
SKYFIELD_ROWS = 3
CLIFF_FACE = [(64, 46, 30, 255), (104, 76, 48, 255), (132, 98, 62, 255)]  # срез земли: от кромки вглубь дыры
CLIFF_GRASS = [(138, 196, 104, 255)]                                        # светлая кромка травы над срезом


def waystone():
    """Путевой камень: серый столб с тёплой руной — графика события на «Бескрайнем поле»."""
    tile = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    d = ImageDraw.Draw(tile)
    d.ellipse([9, 39, 39, 47], fill=(0, 0, 0, 80))
    d.rounded_rectangle([13, 4, 35, 44], 7, fill=(54, 58, 70, 255))  # контур
    d.rounded_rectangle([15, 6, 33, 42], 6, fill=(124, 130, 144, 255))
    d.rounded_rectangle([16, 7, 22, 40], 3, fill=(160, 166, 180, 255))  # свет слева
    d.line([(31, 12), (31, 40)], fill=(98, 102, 116, 255), width=2)  # тень справа
    for x, y in ((18, 34), (27, 30), (21, 16)):  # мох
        d.ellipse([x - 2, y - 1, x + 2, y + 1], fill=(92, 140, 72, 255))
    rune = [(24, 14), (24, 30), (24, 22), (19, 18), (24, 22), (29, 26)]  # руна-«дорога»: ствол и две ветви
    d.line(rune[:2], fill=(255, 214, 120, 255), width=2)
    d.line(rune[2:4], fill=(255, 214, 120, 255), width=2)
    d.line(rune[4:], fill=(255, 214, 120, 255), width=2)
    d.point([(24, 13), (24, 31)], fill=(255, 244, 200, 255))
    return tile


def make_skyfield(tiles):
    """Мастер-файл skyfield.png: набор «Обрыв» и путевой камень."""
    empty = Image.new("RGBA", (TILE, TILE), TRANSPARENT)
    cells = dict(set_block(empty, tiles[GRASS_A], CLIFF_FACE, CLIFF_GRASS))
    cells[(2, 0)] = waystone()
    step = TILE + SPACING
    image = Image.new("RGBA", (MARGIN * 2 + SKYFIELD_COLUMNS * step - SPACING,
                               MARGIN * 2 + SKYFIELD_ROWS * step - SPACING), TRANSPARENT)
    for (column, row), tile in cells.items():
        paste_extruded(image, tile, MARGIN + column * step, MARGIN + row * step)
    return image


# --------------------------------------------------------------------------- живая изгородь (ещё штрих M13d)
#
# Мастер-файл hedge.png: 2 столбца × 3 строки по 48 px, поле и промежутки — как у field.png: набор автотайлов «Живая
# изгородь» (раскладка «четвертинки», маски — как у дорожки и воды). Подстриженный кустарник сверху и чуть спереди:
# верх листвы светлее, у нижнего края — передняя грань темнее книзу, по краю — тёмная кайма. Вне изгороди прозрачно:
# тень от солнца и фонарей даёт движок (автотайл с тенью).

HEDGE_COLUMNS = 2
HEDGE_ROWS = 3
HEDGE_FACE = 10                   # высота передней грани, px
HEDGE_RIM = (26, 62, 32, 255)     # кайма
HEDGE_EDGE = (36, 84, 40, 255)    # ребро между верхом и гранью


def hedge_leaves(rng, base, dark, light):
    """Узор листвы 48 × 48 — шум и пучки листьев, бесшовный: пучки переходят через край."""
    tile = noise_tile(rng, base, dark, light, density=0.3)
    for _ in range(28):
        x, y = rng.randrange(TILE), rng.randrange(TILE)
        for dx, dy in ((0, 0), (1, 0), (0, 1), (-1, 0), (0, -1)):
            tile.putpixel(((x + dx) % TILE, (y + dy) % TILE), light)
    return tile


def shade(color, factor):
    return tuple(min(255, int(round(c * factor))) for c in color[:3]) + (color[3],)


def paint_hedge(mask, top, face):
    """Изгородь по маске: кайма, передняя грань над «чужим» снизу, светлый край у «чужого» сверху, верх листвы."""
    h, w = len(mask), len(mask[0])
    image = Image.new("RGBA", (w, h), TRANSPARENT)
    px = image.load()
    top_px, face_px = top.load(), face.load()
    for y in range(h):
        for x in range(w):
            if not mask[y][x]:
                continue
            if distance_to_other(mask, x, y, 1) == 1:
                px[x, y] = HEDGE_RIM
                continue
            below = next((k for k in range(1, HEDGE_FACE + 1) if y + k < h and not mask[y + k][x]), None)
            if below is not None:
                if below == HEDGE_FACE:
                    px[x, y] = HEDGE_EDGE
                else:  # грань темнее книзу
                    px[x, y] = shade(face_px[x % TILE, y % TILE], 0.7 + 0.3 * below / HEDGE_FACE)
                continue
            above = next((k for k in range(1, 4) if y - k >= 0 and not mask[y - k][x]), None)
            color = top_px[x % TILE, y % TILE]
            px[x, y] = shade(color, 1.18) if above is not None else color
    return image


def make_hedge():
    """Мастер-файл hedge.png: набор «Живая изгородь»."""
    rng = random.Random(20261209)
    top = hedge_leaves(rng, (58, 126, 62, 255), (42, 100, 50, 255), (96, 168, 84, 255))
    face = hedge_leaves(rng, (38, 88, 44, 255), (28, 70, 36, 255), (54, 112, 56, 255))
    cells = block_tiles(paint_hedge(frame_mask(), top, face), paint_hedge(inner_corners_mask(), top, face))
    step = TILE + SPACING
    image = Image.new("RGBA", (MARGIN * 2 + HEDGE_COLUMNS * step - SPACING,
                               MARGIN * 2 + HEDGE_ROWS * step - SPACING), TRANSPARENT)
    for (column, row), tile in cells.items():
        paste_extruded(image, tile, MARGIN + column * step, MARGIN + row * step)
    return image


def lerp_color(a, b, t):
    return tuple(round(x + (y - x) * t) for x, y in zip(a, b))


def ridge(width, base, harmonics):
    """Высота гряды по столбцам: base минус сумма синусов с целым числом волн на ширину — стык бесшовный."""
    heights = []
    for x in range(width):
        phase = 2 * math.pi * x / width
        heights.append(base - sum(amplitude * math.sin(waves * phase + shift)
                                  for waves, amplitude, shift in harmonics))
    return heights


SKY_W, SKY_H = 768, 960  # высота — не меньше видимой области на экране 4:3 (960 лп), слой стоит по Y


def make_parallax_sky():
    """Небо с дальними холмами: градиент, бледные облачка, две гряды холмов; повторяется по X."""
    rng = random.Random(1313)
    img = Image.new("RGBA", (SKY_W, SKY_H), (0, 0, 0, 255))
    d = ImageDraw.Draw(img)
    horizon = 560
    top, low = (92, 150, 220), (214, 232, 242)
    for y in range(SKY_H):
        d.line([(0, y), (SKY_W, y)], fill=lerp_color(top, low, min(1.0, y / horizon)) + (255,))
    # Бледные облачка у горизонта: каждое — и со сдвигом на ширину, чтобы стык был бесшовным.
    for _ in range(9):
        cx, cy = rng.randrange(SKY_W), rng.randrange(170, 470)
        w = rng.randrange(50, 110)
        for shift in (-SKY_W, 0, SKY_W):
            for dx, dy, r in ((0, 0, 1.0), (0.6, 0.15, 0.7), (-0.6, 0.15, 0.65)):
                rx, ry = w * 0.5 * r, w * 0.2 * r
                x, y = cx + shift + dx * w * 0.5, cy + dy * w * 0.5
                d.ellipse([x - rx, y - ry, x + rx, y + ry], fill=(246, 250, 252, 255))
    # Две гряды: дальняя — голубоватая, ближняя — зеленее; ниже ближней — луг до низа картинки.
    for base, harmonics, color_top, color_low in (
            (500, ((1, 26, 0.4), (3, 18, 1.9), (5, 9, 0.7), (8, 4, 2.6)), (150, 186, 206), (170, 200, 212)),
            (600, ((2, 30, 2.2), (3, 14, 0.3), (6, 8, 1.1), (11, 3, 0.2)), (104, 156, 128), (82, 132, 100))):
        heights = ridge(SKY_W, base, harmonics)
        for x, h in enumerate(heights):
            y0 = round(h)
            for y in range(y0, SKY_H):
                t = min(1.0, (y - y0) / 140)
                img.putpixel((x, y), lerp_color(color_top, color_low, t) + (255,))
    # Деревья-точки на ближней гряде.
    near = ridge(SKY_W, 600, ((2, 30, 2.2), (3, 14, 0.3), (6, 8, 1.1), (11, 3, 0.2)))
    for _ in range(70):
        x = rng.randrange(SKY_W)
        y = near[x] + rng.randrange(6, 60)
        r = rng.randrange(4, 8)
        for shift in (-SKY_W, 0, SKY_W):
            d.ellipse([x + shift - r, y - r, x + shift + r, y + r], fill=(66, 112, 86, 255))
    return img


CLOUDS = 512


def tileable_noise(rng, size, cells):
    """Гладкий шум size × size из сетки cells × cells случайных значений, бесшовный по обеим осям: сетка
    повторяется 3 × 3, растягивается бикубически, в картинку идёт середина."""
    grid = Image.new("L", (cells, cells))
    grid.putdata([rng.randrange(256) for _ in range(cells * cells)])
    tiled = Image.new("L", (cells * 3, cells * 3))
    for tx in range(3):
        for ty in range(3):
            tiled.paste(grid, (tx * cells, ty * cells))
    return tiled.resize((size * 3, size * 3), Image.BICUBIC).crop((size, size, size * 2, size * 2))


def make_parallax_clouds():
    """Облака над миром: мягкие белые клочья с прозрачностью; повторяются по обеим осям. Клочья — круги,
    рисуются 3 × 3 и размываются (в картинку идёт середина), край неровный от шума."""
    rng = random.Random(4711)
    big = Image.new("L", (CLOUDS * 3, CLOUDS * 3), 0)
    d = ImageDraw.Draw(big)
    for _ in range(5):
        cx, cy = rng.randrange(CLOUDS), rng.randrange(CLOUDS)
        size = rng.randrange(40, 70)
        puffs = [(0, 0, 1.0)] + [(rng.uniform(-1.6, 1.6), rng.uniform(-0.7, 0.5), rng.uniform(0.45, 0.8))
                                 for _ in range(7)]
        for tx in range(3):
            for ty in range(3):
                for dx, dy, r in puffs:
                    x, y, radius = cx + tx * CLOUDS + dx * size, cy + ty * CLOUDS + dy * size, size * r
                    d.ellipse([x - radius, y - radius * 0.8, x + radius, y + radius * 0.8], fill=255)
    density = big.filter(ImageFilter.GaussianBlur(16)).crop((CLOUDS, CLOUDS, CLOUDS * 2, CLOUDS * 2))
    noise = ImageOps.autocontrast(Image.blend(tileable_noise(rng, CLOUDS, 8), tileable_noise(rng, CLOUDS, 16), 0.35))
    density = ImageChops.multiply(density, noise.point(lambda v: round(150 + 105 * v / 255)))
    # Порог: ниже — чистое небо, выше — облако с мягким краем; середина облака плотнее.
    alpha = density.point(lambda v: 0 if v < 70 else min(225, round((v - 70) * 2.5)))
    shade = density.point(lambda v: min(255, max(0, (v - 70) * 2)))  # 0 — край, 255 — середина
    img = Image.new("RGBA", (CLOUDS, CLOUDS))
    px, a, s = img.load(), alpha.load(), shade.load()
    for y in range(CLOUDS):
        for x in range(CLOUDS):
            # Края облака — чуть голубее, середина — белая.
            px[x, y] = lerp_color((200, 216, 236), (255, 255, 255), s[x, y] / 255) + (a[x, y],)
    return img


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


# Раскладка рисунка персонажа (план M9): высота кадра, тень, лапы, туловище и голова — по вертикали.
# CRITTER_MAP — кадр карты 48×48 размером с клетку (голова чуть меньше, туловище короче, тень и лапы внутри
# клетки); CRITTER_TALL — прежний кадр 48×64, из него — портреты, значок игры и персонажи на титуле.
CRITTER_MAP = dict(height=48, shadow=(13, 42, 35, 47), feet=39, body=28, body_h=15, belly=(4, 14), arm=6,
                   side_arm=(5, 12), tail_side=9, tail_down=7, tail_back=12, head=4, head_h=24, eye=12)
CRITTER_TALL = dict(height=64, shadow=(12, 56, 36, 63), feet=54, body=38, body_h=18, belly=(4, 17), arm=7,
                    side_arm=(6, 14), tail_side=12, tail_down=10, tail_back=17, head=10, head_h=27, eye=13)


def draw_critter(p, direction, frame, layout=CRITTER_MAP):
    """Персонаж в кадре 48 × layout["height"]: direction 0 вниз, 1 влево, 3 вверх (вправо — зеркало
    левого); frame 0 стоит, 1 шаг левой, 2 стоит (покачивание), 3 шаг правой."""
    L = layout
    img = Image.new("RGBA", (FRAME_W, L["height"]), TRANSPARENT)
    d = ImageDraw.Draw(img)
    bob = [0, -1, 1, -1][frame]
    cx = 24

    d.ellipse(list(L["shadow"]), fill=(0, 0, 0, 72))  # тень

    # Ноги: при шаге одна выдвигается вперёд (ниже/выше на пару пикселей).
    lift = {1: (-2, 1), 3: (1, -2)}.get(frame, (0, 0))
    feet = L["feet"]
    if direction in (0, 3):
        for i, fx in enumerate((cx - 7, cx + 3)):
            fy = feet + lift[i]
            d.ellipse([fx - 1, fy - 1, fx + 5, fy + 6], fill=OUTLINE)
            d.ellipse([fx, fy, fx + 4, fy + 5], fill=p["fur_dark"])
    else:
        for i, fx in enumerate((cx - 6 + lift[0] * 2, cx + 1 + lift[1] * 2)):
            d.ellipse([fx - 1, feet - 1, fx + 6, feet + 6], fill=OUTLINE)
            d.ellipse([fx, feet, fx + 5, feet + 5], fill=p["fur_dark"])

    body_top = L["body"] + bob
    body_h = L["body_h"]
    if direction == 1:
        draw_tail(d, p, cx + 6, body_top + L["tail_side"], side=1)
    elif direction == 0:
        draw_tail(d, p, cx + 6, body_top + L["tail_down"], side=1)

    # Туловище.
    d.ellipse([cx - 11, body_top - 1, cx + 11, body_top + body_h + 1], fill=OUTLINE)
    d.ellipse([cx - 10, body_top, cx + 10, body_top + body_h], fill=p["fur"])
    if direction == 0:
        top, bottom = L["belly"]
        d.ellipse([cx - 6, body_top + top, cx + 6, body_top + bottom], fill=p["muzzle"])

    # Лапки.
    swing = {1: 2, 3: -2}.get(frame, 0)
    if direction in (0, 3):
        for side in (-1, 1):
            ax = cx + side * 10
            ay = body_top + L["arm"] + side * swing // 2
            d.ellipse([ax - 3, ay - 2, ax + 3, ay + 6], fill=OUTLINE)
            d.ellipse([ax - 2, ay - 1, ax + 2, ay + 5], fill=p["fur_dark"])
    else:
        ax = cx - 1 + swing
        top, bottom = L["side_arm"]
        d.ellipse([ax - 3, body_top + top, ax + 3, body_top + bottom], fill=OUTLINE)
        d.ellipse([ax - 2, body_top + top + 1, ax + 2, body_top + bottom - 1], fill=p["fur_dark"])

    # Шарф.
    d.rectangle([cx - 9, body_top - 1, cx + 9, body_top + 3], fill=p["scarf"])
    d.line([cx - 9, body_top + 3, cx + 9, body_top + 3], fill=p["scarf_dark"])
    if direction == 3:
        d.rectangle([cx + 2, body_top + 3, cx + 6, body_top + 10], fill=p["scarf"])

    # Голова.
    head_top = L["head"] + bob
    head_h = L["head_h"]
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
    d.ellipse([hx - 15, head_top + 1, hx + 15, head_top + head_h], fill=OUTLINE)
    d.ellipse([hx - 14, head_top + 2, hx + 14, head_top + head_h - 1], fill=p["fur"])
    d.ellipse([hx - 10, head_top + 3, hx + 6, head_top + 10], fill=p["fur_light"])  # блик

    eye_y = head_top + L["eye"]
    if direction == 0:
        if p["mask"]:
            d.ellipse([hx - 13, eye_y - 4, hx - 1, eye_y + 5], fill=p["mask"])
            d.ellipse([hx + 1, eye_y - 4, hx + 13, eye_y + 5], fill=p["mask"])
        d.ellipse([hx - 8, eye_y + 2, hx + 8, head_top + head_h - 1], fill=p["muzzle"])
        for ex in (hx - 7, hx + 4):
            d.rectangle([ex, eye_y - 1, ex + 3, eye_y + 3], fill=(16, 14, 20, 255))
            d.point([ex + 1, eye_y], fill=(255, 255, 255, 255))
        d.rectangle([hx - 2, eye_y + 5, hx + 1, eye_y + 7], fill=(24, 20, 28, 255))
        mouth = eye_y + head_h - 17
        d.line([hx - 3, mouth, hx + 2, mouth], fill=(90, 70, 70, 255))
    elif direction == 1:
        if p["mask"]:
            d.ellipse([hx - 14, eye_y - 4, hx + 2, eye_y + 5], fill=p["mask"])
        d.ellipse([hx - 19, eye_y + 1, hx - 4, head_top + head_h - 3], fill=OUTLINE)
        d.ellipse([hx - 18, eye_y + 2, hx - 5, head_top + head_h - 4], fill=p["muzzle"])
        d.rectangle([hx - 20, eye_y + 3, hx - 17, eye_y + 6], fill=(24, 20, 28, 255))
        d.rectangle([hx - 8, eye_y - 1, hx - 5, eye_y + 3], fill=(16, 14, 20, 255))
        d.point([hx - 7, eye_y], fill=(255, 255, 255, 255))
    else:  # спиной: полоски по шее
        d.ellipse([hx - 9, head_top + head_h - 11, hx + 9, head_top + head_h - 1], fill=p["fur_dark"])
        draw_tail(d, p, cx + 3, body_top + L["tail_back"], side=1, up=0.6)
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
    """Сундук 48×48 (кадр персонажа — клетка): закрытый или открытый."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    wood, wood_dark, wood_light = (150, 96, 52, 255), (104, 62, 32, 255), (186, 128, 74, 255)
    metal, metal_dark = (214, 186, 92, 255), (150, 120, 50, 255)
    d.ellipse([6, 38, 42, 47], fill=(0, 0, 0, 72))  # тень
    # Корпус.
    d.rectangle([7, 22, 40, 43], fill=OUTLINE)
    d.rectangle([8, 23, 39, 42], fill=wood)
    for y in (29, 36):
        d.line([9, y, 38, y], fill=wood_dark)
    d.line([9, 23, 38, 23], fill=wood_light)
    for x in (8, 37):
        d.rectangle([x, 23, x + 2, 42], fill=metal_dark)
    if opened:
        # Крышка откинута назад, видно тёмное нутро и блеск внутри.
        d.rectangle([7, 6, 40, 23], fill=OUTLINE)
        d.rectangle([8, 7, 39, 15], fill=wood_dark)
        d.line([9, 8, 38, 8], fill=wood)
        d.rectangle([9, 16, 38, 22], fill=(48, 30, 18, 255))
        d.ellipse([20, 17, 27, 21], fill=(250, 230, 140, 255))
    else:
        # Крышка с полукруглым верхом, железная полоса и замок.
        d.rounded_rectangle([7, 10, 40, 25], radius=6, fill=OUTLINE)
        d.rounded_rectangle([8, 11, 39, 24], radius=5, fill=wood)
        d.line([12, 13, 35, 13], fill=wood_light)
        d.line([8, 21, 39, 21], fill=metal)
        d.line([8, 22, 39, 22], fill=metal_dark)
        d.rectangle([21, 19, 26, 27], fill=OUTLINE)
        d.rectangle([22, 20, 25, 26], fill=metal)
        d.point((23, 23), fill=OUTLINE)
    return img


def draw_music_box(opened):
    """Музыкальная шкатулка 48×48 (M15d): стоит на полке с горшками (тайл pot_shelf, планка — y 20), справа.
    Закрытая — крышка с золотой каймой и ключик завода сбоку; открытая — крышка откинута, видно гребёнку и
    барабан, над шкатулкой — нота."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    wood, wood_dark, wood_light = (120, 58, 70, 255), (78, 34, 44, 255), (164, 92, 100, 255)
    gold, gold_dark = (232, 198, 96, 255), (164, 126, 46, 255)
    d.line([27, 20, 42, 20], fill=(70, 44, 26, 255))  # тень на планке
    # Корпус.
    d.rectangle([27, 11, 42, 19], fill=OUTLINE)
    d.rectangle([28, 12, 41, 18], fill=wood)
    d.line([28, 16, 41, 16], fill=gold_dark)
    d.line([28, 12, 41, 12], fill=wood_light)
    d.point((34, 14), fill=gold)
    d.point((35, 14), fill=gold)
    # Ключик завода справа.
    d.line([43, 15, 44, 15], fill=gold_dark)
    d.rectangle([45, 13, 46, 17], fill=gold)
    if opened:
        # Крышка откинута назад: тёмная изнанка, внутри — гребёнка и барабан.
        d.rectangle([27, 3, 42, 10], fill=OUTLINE)
        d.rectangle([28, 4, 41, 9], fill=wood_dark)
        d.line([29, 5, 40, 5], fill=(196, 150, 160, 255))  # зеркальце на изнанке
        d.rectangle([28, 11, 41, 13], fill=(40, 22, 26, 255))
        d.line([29, 12, 34, 12], fill=gold)  # барабан
        for x in range(36, 41, 2):  # зубцы гребёнки
            d.point((x, 12), fill=(220, 220, 228, 255))
        # Нота над шкатулкой.
        d.ellipse([21, 3, 24, 6], fill=gold)
        d.line([24, 0, 24, 5], fill=gold)
        d.line([24, 0, 26, 2], fill=gold)
    else:
        # Крышка с золотой каймой.
        d.rectangle([26, 8, 43, 11], fill=OUTLINE)
        d.rectangle([27, 9, 42, 10], fill=wood_light)
        d.line([27, 11, 42, 11], fill=gold)
        d.rectangle([33, 10, 36, 12], fill=gold)  # застёжка
    return img


def make_music_box():
    """Лист шкатулки: строки down, left, right — закрыта, up — открыта (как у сундука, страница с directionFix)."""
    sheet = Image.new("RGBA", (FRAME_W, FRAME_H * 4), TRANSPARENT)
    for row in range(4):
        img = draw_music_box(opened=row == 3)
        sheet.paste(img, (0, row * FRAME_H), img)
    return sheet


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
# Номера иконок (поле "icon" в items.json, weapons.json, armors.json и accessories.json).
ICON_CARROT, ICON_PIE = 0, 1
ICON_SWORD, ICON_HAT, ICON_CLOAK = 8, 9, 10
ICON_TAIL, ICON_SONG = 4, 5  # навыки (поле "icon" в skills.json)
ICON_DEW, ICON_CHAMOMILE, ICON_LULLABY, ICON_THORNS = 2, 3, 6, 7
ICON_KO, ICON_POISON, ICON_SLEEP, ICON_STUN, ICON_CHEER = 11, 12, 13, 14, 15  # состояния
ICON_ROUSE = 16  # «Растормошить» (третий ряд листа)
ICON_HONEYCOMB = 17  # «Соты» — предмет M5c, создан в редакторе
ICON_AMULET = 18     # «Желудёвый оберег» — аксессуар M5d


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


def icon_honeycomb():
    """Соты: шестиугольные ячейки мёда, одна — с каплей."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)

    def hexagon(cx, cy, r):
        return [(cx + r * math.cos(math.radians(60 * k)), cy + r * math.sin(math.radians(60 * k))) for k in range(6)]

    cells = [(20, 18), (38, 18), (11, 33), (29, 33), (47, 33), (20, 48), (38, 48)]
    for cx, cy in cells:
        d.polygon(hexagon(cx, cy, 10.5), fill=OUTLINE)
    for i, (cx, cy) in enumerate(cells):
        d.polygon(hexagon(cx, cy, 8.5), fill=(236, 172, 48, 255) if i % 3 else (250, 204, 86, 255))
        d.polygon(hexagon(cx - 1.5, cy - 1.5, 4), fill=(255, 226, 132, 255))
    # Капля мёда.
    d.ellipse([44, 50, 54, 60], fill=OUTLINE)
    d.polygon([(46, 53), (49, 44), (52, 53)], fill=OUTLINE)
    d.ellipse([45, 51, 53, 59], fill=(232, 150, 30, 255))
    d.polygon([(47, 53), (49, 47), (51, 53)], fill=(232, 150, 30, 255))
    return img


def icon_amulet():
    """Желудёвый оберег: жёлудь со шляпкой на шнурке."""
    img = Image.new("RGBA", (ICON, ICON), TRANSPARENT)
    d = ImageDraw.Draw(img)
    # Шнурок — дуга сверху.
    d.arc([12, 2, 52, 40], 200, 340, fill=OUTLINE, width=5)
    d.arc([12, 2, 52, 40], 200, 340, fill=(190, 140, 80, 255), width=3)
    # Жёлудь: тело и шляпка.
    d.ellipse([20, 26, 44, 60], fill=OUTLINE)
    d.ellipse([22, 28, 42, 58], fill=(196, 124, 52, 255))
    d.ellipse([26, 34, 32, 50], fill=(226, 164, 88, 255))
    d.pieslice([16, 16, 48, 44], 180, 360, fill=OUTLINE)
    d.rectangle([16, 29, 48, 33], fill=OUTLINE)
    d.pieslice([18, 18, 46, 42], 180, 360, fill=(120, 84, 44, 255))
    d.rectangle([18, 29, 46, 31], fill=(120, 84, 44, 255))
    for x in range(21, 45, 5):  # сетка шляпки
        d.line([(x, 22), (x + 2, 30)], fill=(150, 108, 60, 255), width=1)
    d.rectangle([30, 10, 34, 19], fill=OUTLINE)  # хвостик
    d.rectangle([31, 11, 33, 18], fill=(120, 84, 44, 255))
    return img


def make_icons():
    sheet = Image.new("RGBA", (ICON * ICON_COLUMNS, ICON * ICON_ROWS), TRANSPARENT)
    for index, draw in ((ICON_CARROT, icon_carrot), (ICON_PIE, icon_pie), (ICON_SWORD, icon_sword),
                        (ICON_HAT, icon_hat), (ICON_CLOAK, icon_cloak), (ICON_TAIL, icon_tail),
                        (ICON_SONG, icon_song), (ICON_DEW, icon_dew), (ICON_CHAMOMILE, icon_chamomile),
                        (ICON_LULLABY, icon_lullaby), (ICON_THORNS, icon_thorns),
                        (ICON_KO, lambda: icon_state("ko")), (ICON_POISON, lambda: icon_state("poison")),
                        (ICON_SLEEP, lambda: icon_state("sleep")), (ICON_STUN, lambda: icon_state("stun")),
                        (ICON_CHEER, lambda: icon_state("cheer")), (ICON_ROUSE, icon_rouse),
                        (ICON_HONEYCOMB, icon_honeycomb), (ICON_AMULET, icon_amulet)):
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
    critter = draw_critter(palette, 0, 0, CRITTER_TALL).crop((0, 2, FRAME_W, 2 + 48))
    critter = critter.resize((PORTRAIT, PORTRAIT), Image.NEAREST)
    img.alpha_composite(critter, (0, 12))
    img.putalpha(Image.composite(img.getchannel("A"), Image.new("L", img.size, 0), mask))
    return img


# --------------------------------------------------------------------------- значок игры

GAME_ICON = 512


def make_game_icon():
    """Значок игры 512×512 (поле "icon" проекта, план M6d): голова Енота (кадр «вниз», увеличен ×9 без
    сглаживания) на скруглённом квадрате — небо с солнцем, холм и луг. Из него сборщик делает значки
    .exe, ярлыка Linux и APK."""
    size = GAME_ICON
    img = Image.new("RGBA", (size, size), TRANSPARENT)
    d = ImageDraw.Draw(img)
    horizon = round(size * 0.6)

    def mix(a, b, t):
        return tuple(round(x + (y - x) * t) for x, y in zip(a, b)) + (255,)

    for y in range(size):
        if y < horizon:
            color = mix((96, 160, 232), (196, 226, 246), y / horizon)
        else:
            color = mix((98, 176, 74), (58, 126, 54), (y - horizon) / (size - horizon))
        d.line([(0, y), (size - 1, y)], fill=color)
    d.ellipse([round(size * 0.64), round(size * 0.08), round(size * 0.92), round(size * 0.36)], fill=(255, 224, 118, 255))
    d.ellipse([round(-size * 0.25), horizon - round(size * 0.07), round(size * 0.75), horizon + round(size * 0.35)],
              fill=(112, 186, 82, 255))
    scale = 9
    critter = draw_critter(RACCOON, 0, 0, CRITTER_TALL).crop((0, 2, FRAME_W, 2 + 48))
    critter = critter.resize((FRAME_W * scale, 48 * scale), Image.NEAREST)
    img.alpha_composite(critter, ((size - critter.width) // 2, size - critter.height + 8))
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, size - 1, size - 1], radius=96, fill=255)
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
        tall = CRITTER_TALL["height"]
        sprite = draw_critter(palette, 0, frame, CRITTER_TALL).resize((FRAME_W * 2, tall * 2), Image.NEAREST)
        img.alpha_composite(sprite, (x, horizon + path_row * TILE - tall * 2 + TILE + 6))
    return img


# --------------------------------------------------------------------------- враги и фон боя

SLIME = {"body": (104, 196, 120, 255), "dark": (52, 128, 72, 255), "light": (196, 244, 196, 255)}
CROW = {"body": (56, 58, 78, 255), "dark": (30, 30, 44, 255), "light": (112, 118, 150, 255),
        "beak": (240, 178, 64, 255), "beak_dark": (176, 116, 32, 255)}


def draw_slime_frame(direction, frame):
    """Слайм на карте 48×48: капля, которая дышит (сжимается и вытягивается по кадрам)."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    squash = [0, 2, 0, -2][frame]
    d.ellipse([10, 40, 38, 47], fill=(0, 0, 0, 72))  # тень
    top = 20 + squash
    d.rounded_rectangle([8 - squash // 2, top, 40 + squash // 2, 44], radius=12, fill=OUTLINE)
    d.rounded_rectangle([9 - squash // 2, top + 1, 39 + squash // 2, 43], radius=11, fill=SLIME["body"])
    d.rounded_rectangle([11, 36, 37, 42], radius=4, fill=SLIME["dark"])
    d.ellipse([13, top + 4, 21, top + 9], fill=SLIME["light"])  # блик
    if direction != 3:  # глаза — кроме вида со спины
        shift = {0: 0, 1: -5, 2: 5}[direction]
        for ex in (19 + shift, 28 + shift):
            d.rectangle([ex - 1, top + 9, ex + 1, top + 13], fill=OUTLINE)
            d.point((ex, top + 10), fill=(255, 255, 255, 255))
    return img


def draw_crow_frame(direction, frame):
    """Ворона на карте 48×48: сидит, переминаясь; клюв смотрит в сторону взгляда."""
    img = Image.new("RGBA", (FRAME_W, FRAME_H), TRANSPARENT)
    d = ImageDraw.Draw(img)
    bob = [0, -1, 0, 1][frame]
    d.ellipse([12, 40, 36, 47], fill=(0, 0, 0, 72))
    # Лапы.
    for fx in (19, 27):
        d.line([fx, 36, fx, 43], fill=CROW["beak_dark"], width=2)
    # Туловище и хвост.
    d.ellipse([11, 14 + bob, 37, 40 + bob], fill=OUTLINE)
    d.ellipse([12, 15 + bob, 36, 39 + bob], fill=CROW["body"])
    d.polygon([(16, 34 + bob), (32, 34 + bob), (24, 44 + bob)], fill=CROW["dark"])
    d.arc([14, 19 + bob, 34, 37 + bob], 200, 330, fill=CROW["light"], width=2)  # крыло
    # Голова.
    hx = {0: 24, 1: 20, 2: 28, 3: 24}[direction]
    d.ellipse([hx - 9, 2 + bob, hx + 9, 20 + bob], fill=OUTLINE)
    d.ellipse([hx - 8, 3 + bob, hx + 8, 19 + bob], fill=CROW["body"])
    if direction == 0:
        d.polygon([(hx - 3, 12 + bob), (hx + 3, 12 + bob), (hx, 18 + bob)], fill=CROW["beak"])
        for ex in (hx - 4, hx + 4):
            d.rectangle([ex - 1, 8 + bob, ex, 10 + bob], fill=(250, 240, 200, 255))
    elif direction in (1, 2):
        sign = -1 if direction == 1 else 1
        d.polygon([(hx + 6 * sign, 9 + bob), (hx + 14 * sign, 12 + bob), (hx + 6 * sign, 14 + bob)],
                  fill=CROW["beak"])
        d.rectangle([hx + 2 * sign - 1, 7 + bob, hx + 2 * sign, 9 + bob], fill=(250, 240, 200, 255))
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
        # Обводка текста (M13b): баннер карты, числа урона, название игры, [outline] и имена говорящих.
        "outline": {"color": "#1e1408e0", "width": 1.5, "speaker": True},
    }


# --- краски суток (M13e) ---------------------------------------------------------------------------
# Таблица цветов фильтра мира плагина daynight-grade (shaders/grade.frag): 256×16, по горизонтали — яркость серого
# 0…255, по вертикали — 16 часов суток через 1,5 часа (строка 0 — полночь). Пиксель — каким становится серый этой
# яркости в этот час: яркость × множитель канала + подъём теней. Рассвет теплее, полдень нейтральный, закат розовый,
# ночь синяя.
GRADE_KEYS = [
    # час, множители R, G, B, подъём теней R, G, B
    (0.0, (0.80, 0.90, 1.18), (0.00, 0.00, 0.02)),
    (4.5, (0.82, 0.90, 1.16), (0.00, 0.00, 0.02)),
    (6.0, (1.22, 1.00, 0.74), (0.03, 0.01, 0.00)),
    (7.5, (1.10, 1.00, 0.88), (0.02, 0.01, 0.00)),
    (9.0, (1.04, 1.00, 0.96), (0.00, 0.00, 0.00)),
    (10.5, (1.00, 1.00, 1.00), (0.00, 0.00, 0.00)),
    (15.0, (1.00, 1.00, 1.00), (0.00, 0.00, 0.00)),
    (16.5, (1.04, 1.00, 0.96), (0.00, 0.00, 0.00)),
    (18.0, (1.16, 0.90, 1.00), (0.03, 0.00, 0.02)),
    (19.5, (1.02, 0.86, 1.12), (0.02, 0.00, 0.04)),
    (21.0, (0.84, 0.90, 1.14), (0.00, 0.00, 0.02)),
    (24.0, (0.80, 0.90, 1.18), (0.00, 0.00, 0.02)),
]


def grade_key(hour):
    for (h0, m0, l0), (h1, m1, l1) in zip(GRADE_KEYS, GRADE_KEYS[1:]):
        if h0 <= hour <= h1:
            t = (hour - h0) / (h1 - h0)
            return ([a + (b - a) * t for a, b in zip(m0, m1)], [a + (b - a) * t for a, b in zip(l0, l1)])
    return GRADE_KEYS[0][1], GRADE_KEYS[0][2]


def make_grade_lut():
    image = Image.new("RGBA", (256, 16))
    pixels = image.load()
    for row in range(16):
        mult, lift = grade_key(row * 1.5)
        for x in range(256):
            luma = x / 255.0
            # Почти белое тонирует слабее: блики не синеют и не розовеют целиком.
            keep = max(0.0, (luma - 0.85) / 0.15) * 0.5
            channels = []
            for m, l in zip(mult, lift):
                value = luma * m + l * (1.0 - luma)
                value = value * (1.0 - keep) + luma * keep
                channels.append(max(0, min(255, round(value * 255.0))))
            pixels[x, row] = (channels[0], channels[1], channels[2], 255)
    return image


def main():
    outputs = []

    tileset = SAMPLE / "assets" / "tilesets" / "field.png"
    tileset.parent.mkdir(parents=True, exist_ok=True)
    make_tileset().save(tileset, optimize=True)
    outputs.append(tileset)
    for name, make in (("interior", make_interior), ("flowers", make_flowers), ("lamps", make_lamps)):
        path = tileset.parent / f"{name}.png"
        make().save(path, optimize=True)
        outputs.append(path)
    skyfield = tileset.parent / "skyfield.png"
    make_skyfield(base_tiles()).save(skyfield, optimize=True)
    outputs.append(skyfield)
    hedge = tileset.parent / "hedge.png"
    make_hedge().save(hedge, optimize=True)
    outputs.append(hedge)
    parallax = SAMPLE / "assets" / "parallax"
    parallax.mkdir(parents=True, exist_ok=True)
    for name, make in (("sky", make_parallax_sky), ("clouds", make_parallax_clouds)):
        path = parallax / f"{name}.png"
        make().save(path, optimize=True)
        outputs.append(path)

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
        # Враги на карте «дышат» и стоя: idle — все четыре кадра по кругу. Вид файла — как у героя
        # (стиль Compact записи редактора, engine/data/include/rccfrg/data/json_writer.hpp).
        idle = '"idle": { "frames": [0], "loop": true }'
        assert idle in hero_meta
        meta = hero_meta.replace(idle, '"idle": { "frames": [0, 1, 2, 3], "frameTime": 12, "loop": true }')
        (characters / f"{name}.meta.json").write_text(meta, encoding="utf-8")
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
    music_box_path = characters / "musicbox.png"
    make_music_box().save(music_box_path, optimize=True)
    outputs.append(music_box_path)
    music_box_meta = characters / "musicbox.meta.json"
    if not music_box_meta.exists():  # раскладка — как у сундука: один кадр, четыре направления
        music_box_meta.write_text((characters / "chest.meta.json").read_text(encoding="utf-8"), encoding="utf-8")
        outputs.append(music_box_meta)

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
    game_icon_path = system / "icon.png"
    make_game_icon().save(game_icon_path, optimize=True)
    outputs.append(game_icon_path)
    meta_path = system / "window.meta.json"
    meta_path.write_text(json.dumps(skin_meta(), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    outputs.append(meta_path)

    # Звук, который синтезирует скрипт (M15d): SoundFont по умолчанию и мелодия шкатулки в MIDI (tools/demo_audio.py).
    soundfonts = SAMPLE / "assets" / "audio" / "soundfonts"
    soundfonts.mkdir(parents=True, exist_ok=True)
    soundfont_path = soundfonts / "default.sf2"
    soundfont_path.write_bytes(demo_audio.soundfont_bytes())
    outputs.append(soundfont_path)
    music_box_path = SAMPLE / "assets" / "audio" / "music" / "musicbox.mid"
    music_box_path.write_bytes(demo_audio.music_box_midi())
    outputs.append(music_box_path)

    lut_path = SAMPLE / "plugins" / "daynight-grade" / "shaders" / "grade_lut.png"
    lut_path.parent.mkdir(parents=True, exist_ok=True)
    make_grade_lut().save(lut_path, optimize=True)
    outputs.append(lut_path)

    for path in outputs:
        print(path.relative_to(ROOT))


if __name__ == "__main__":
    main()
