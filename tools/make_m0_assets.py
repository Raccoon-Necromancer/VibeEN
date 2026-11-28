#!/usr/bin/env python3
"""Генератор ресурсов демо-сцены M0: атлас с героем-слаймом, тайлами, тенью и маркером.

Вся графика рисуется этим скриптом с нуля (собственная работа проекта, см. ADR-0003),
поэтому её можно свободно менять и пересоздавать:

    python3 tools/make_m0_assets.py

Раскладка атласа 256×256 (координаты в пикселях) — она же зашита в player/src/demo_scene.cpp:
  * герой: x 0..191, y 0..191 — 4 кадра (столбцы) × 4 направления (строки: вниз, влево, вправо, вверх),
    кадр 48×48;
  * тайлы 48×48 с полями по 1 пикселю (чтобы соседние тайлы не «подтекали» при масштабировании):
    ячейка i начинается в (i*50, 192), тайл — в (i*50+1, 193); i: 0 трава, 1 трава-2, 2 цветы, 3 тропа, 4 стена;
  * тень: (192, 0) 40×14;
  * маркер цели: (192, 16) 24×24.
"""

import pathlib
import random

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUTPUT = ROOT / "samples" / "m0" / "assets" / "atlas.png"

TILE = 48
CELL = 50

OUTLINE = (24, 74, 82, 255)
BODY = (70, 190, 178, 255)
SHADE = (46, 146, 140, 255)
HIGHLIGHT = (196, 246, 236, 255)
EYE = (26, 28, 46, 255)
LEAF = (112, 200, 74, 255)
LEAF_DARK = (62, 140, 52, 255)


def draw_slime(img: Image.Image, ox: int, oy: int, direction: int, frame: int) -> None:
    """direction: 0 вниз, 1 влево, 2 вправо, 3 вверх; frame: 0..3 (обычный, сжатый, обычный, вытянутый)."""
    width, height = [(36, 30), (40, 26), (36, 30), (32, 34)][frame]
    d = ImageDraw.Draw(img)
    cx = ox + TILE // 2
    bottom = oy + 45
    top = bottom - height
    left = cx - width // 2
    right = cx + width // 2

    # Контур и тело.
    d.ellipse([left, top, right, bottom + 6], fill=OUTLINE)
    d.ellipse([left + 2, top + 2, right - 2, bottom + 4], fill=BODY)
    # Плоское основание: обрезаем всё ниже bottom.
    d.rectangle([left, bottom + 1, right, bottom + 7], fill=(0, 0, 0, 0))
    d.line([left + 6, bottom, right - 6, bottom], fill=OUTLINE)
    # Тень снизу и блик сверху.
    d.ellipse([left + 4, top + height // 2, right - 4, bottom - 1], fill=SHADE)
    d.ellipse([left + 4, top + height // 2 - 4, right - 4, bottom - 3], fill=BODY)
    d.ellipse([left + 7, top + 5, left + 15, top + 11], fill=HIGHLIGHT)

    # Росток на макушке.
    stem_x = cx + (2 if direction == 2 else -2 if direction == 1 else 0)
    d.line([stem_x, top - 1, stem_x, top + 2], fill=LEAF_DARK, width=2)
    d.ellipse([stem_x - 7, top - 6, stem_x, top - 1], fill=LEAF)
    d.ellipse([stem_x, top - 8, stem_x + 7, top - 2], fill=LEAF)

    if direction == 3:
        return  # вид со спины: без глаз

    eye_y = top + int(height * 0.42)
    if direction == 0:
        eyes = [cx - 7, cx + 4]
    elif direction == 1:
        eyes = [cx - 12, cx - 4]
    else:
        eyes = [cx + 1, cx + 9]
    for ex in eyes:
        d.rectangle([ex, eye_y, ex + 3, eye_y + 5], fill=EYE)
        d.point([ex + 1, eye_y + 1], fill=(255, 255, 255, 255))
    if direction == 0:
        d.line([cx - 2, eye_y + 8, cx + 1, eye_y + 8], fill=EYE)


def noise_tile(rng: random.Random, base, dark, light, density=0.12) -> Image.Image:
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


def grass(rng: random.Random, base) -> Image.Image:
    tile = noise_tile(rng, base, (72, 132, 60, 255), (124, 190, 98, 255))
    d = ImageDraw.Draw(tile)
    for _ in range(6):  # пучки травы
        x = rng.randrange(2, TILE - 4)
        y = rng.randrange(4, TILE - 2)
        d.line([x, y, x - 1, y - 3], fill=(60, 116, 52, 255))
        d.line([x + 2, y, x + 3, y - 3], fill=(60, 116, 52, 255))
    return tile


def flowers(rng: random.Random) -> Image.Image:
    tile = grass(rng, (92, 160, 76, 255))
    d = ImageDraw.Draw(tile)
    for color in [(250, 250, 240, 255), (250, 214, 80, 255), (240, 128, 160, 255)]:
        for _ in range(2):
            x = rng.randrange(4, TILE - 6)
            y = rng.randrange(4, TILE - 6)
            d.rectangle([x - 1, y, x + 1, y], fill=color)
            d.rectangle([x, y - 1, x, y + 1], fill=color)
            d.point([x, y], fill=(240, 180, 40, 255))
    return tile


def path(rng: random.Random) -> Image.Image:
    tile = noise_tile(rng, (186, 146, 98, 255), (160, 120, 76, 255), (208, 172, 122, 255), 0.18)
    d = ImageDraw.Draw(tile)
    for _ in range(5):
        x = rng.randrange(3, TILE - 5)
        y = rng.randrange(3, TILE - 5)
        d.rectangle([x, y, x + 2, y + 1], fill=(138, 108, 76, 255))
    return tile


def wall() -> Image.Image:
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


def paste_extruded(atlas: Image.Image, tile: Image.Image, x: int, y: int) -> None:
    atlas.paste(tile, (x + 1, y + 1))
    # Поля: копируем крайние строки и столбцы наружу на 1 пиксель.
    atlas.paste(tile.crop((0, 0, TILE, 1)), (x + 1, y))
    atlas.paste(tile.crop((0, TILE - 1, TILE, TILE)), (x + 1, y + TILE + 1))
    atlas.paste(tile.crop((0, 0, 1, TILE)), (x, y + 1))
    atlas.paste(tile.crop((TILE - 1, 0, TILE, TILE)), (x + TILE + 1, y + 1))
    for cx, cy, sx, sy in [(x, y, 0, 0), (x + TILE + 1, y, TILE - 1, 0), (x, y + TILE + 1, 0, TILE - 1),
                           (x + TILE + 1, y + TILE + 1, TILE - 1, TILE - 1)]:
        atlas.putpixel((cx, cy), tile.getpixel((sx, sy)))


def main() -> None:
    rng = random.Random(20261128)
    atlas = Image.new("RGBA", (256, 256), (0, 0, 0, 0))

    for direction in range(4):
        for frame in range(4):
            draw_slime(atlas, frame * TILE, direction * TILE, direction, frame)

    tiles = [
        grass(rng, (96, 164, 80, 255)),
        grass(rng, (102, 172, 84, 255)),
        flowers(rng),
        path(rng),
        wall(),
    ]
    for i, tile in enumerate(tiles):
        paste_extruded(atlas, tile, i * CELL, 192)

    d = ImageDraw.Draw(atlas)
    d.ellipse([192, 0, 231, 13], fill=(0, 0, 0, 90))                    # тень
    d.ellipse([192, 16, 215, 39], outline=(255, 255, 255, 230), width=3)  # маркер цели
    d.ellipse([201, 25, 206, 30], fill=(255, 255, 255, 230))

    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    atlas.save(OUTPUT, optimize=True)
    print(OUTPUT.relative_to(ROOT))


if __name__ == "__main__":
    main()
