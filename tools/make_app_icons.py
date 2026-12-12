#!/usr/bin/env python3
"""Значки приложений (решение 2 плана M6): производные размеры из исходников в appicons/.

Исходники — картинки пользователя, имена называют приложение и ОС (appicons/README.md):

    appicons/EditorIconWindows.ico  — значок rccfrg-editor.exe (берётся как есть, ресурсом .rc)
    appicons/PlayerIconWindows.ico  — значок rccfrg-player.exe
    appicons/EditorIconLinux.png    — из него: значок окна редактора и значки Linux 16…512
    appicons/PlayerIconLinux.png    — из него: значок окна плеера, значки Linux и значок APK
    appicons/BuilderIconWindows.ico — значок rccfrg-build.exe (сборщик игры, консольная программа)
    appicons/BuilderIconLinux.png   — из него: значок сборщика в окне «Собрать игру…» редактора и значки Linux
    appicons/EditorMenuIcons.webp   — лист значков строк меню редактора: верхний ряд — 10 значков в рамках
                                      (Проект, Правка, Карта, Вид, Игра — строка system; База данных, Тайлмаппер,
                                      Строки, Ресурсы, Плагины — строка engineer). Значков окон «Геймплей»,
                                      «Технологии» и «Графика» (M14a) на листе пока нет: скрипт рисует затычки в том
                                      же виде; когда они появятся в конце верхнего ряда (13 значков), возьмёт их

Скрипт пишет (всё лежит в репозитории, сборке Pillow не нужен):

    editor/res/editor_icon.png.inc, player/res/player_icon.png.inc
        PNG 256×256 байтами через запятую — значок окна (core::Window::setIcon; на Windows значок
        окна SDL берёт из ресурса программы);
    editor/res/build_icon.png.inc
        PNG 128×128 — значок сборщика в окне «Собрать игру…» редактора (на всех ОС);
    packaging/linux/icons/hicolor/<N>x<N>/apps/rccfrg-editor.png, rccfrg-player.png, rccfrg-build.png
        значки для меню приложений Linux (N = 16, 24, 32, 48, 64, 128, 256, 512);
    editor/icons/menu.png
        атлас значков строк меню редактора: строка на каждый размер MENU_ICON_SIZES (сверху вниз), в строке —
        13 значков (10 листа по порядку, затем «Геймплей», «Технологии», «Графика»), у каждого прозрачная рамка
        в 1 пиксель; углы за скруглением рамки прозрачны;
    android/app/src/main/res/mipmap-*/ic_launcher*.png, mipmap-anydpi-v26/ic_launcher*.xml,
    values/ic_launcher_background.xml
        значок APK: обычный (48…192 px), круглый и адаптивный — картинка в безопасной зоне
        (круг 66 dp из 108 dp) на фоне цвета её края.

Замена значка: положить в appicons/ файл с тем же именем и запустить

    python3 tools/make_app_icons.py
"""

import io
import pathlib
import statistics

import math

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCES = ROOT / "appicons"

LINUX_SIZES = [16, 24, 32, 48, 64, 128, 256, 512]
WINDOW_ICON_SIZE = 256
BUILDER_ICON_SIZE = 128  # значок в окне «Собрать игру…»: около 3,5 строки шрифта, с запасом на экраны 2×

# Значки строк меню редактора (editor/src/app/menu_icons.cpp — те же размеры, число и порядок): редактор берёт
# наименьший размер не меньше нужного в пикселях — сторона значка в две строки шрифта при любом масштабе.
MENU_ICON_SIZES = [16, 20, 24, 32, 40, 48, 64, 80, 96, 128]
MENU_ICON_COUNT = 13
MENU_SHEET_COUNT = 10     # значков на листе сейчас; остальные — затычки MENU_STUBS (пока лист их не принёс)
MENU_STUBS = ["gameplay", "technology", "graphics"]  # окна M14a — в конце атласа, как MenuIcon
MENU_ICON_BORDER = 1      # прозрачная рамка вокруг значка в атласе: линейная выборка не берёт соседа
MENU_ICON_RADIUS = 0.11   # радиус скругления рамки значка — доля стороны
BYTES_PER_LINE = 16

# Плотности Android: обычный значок 48 dp, слой адаптивного — 108 dp.
ANDROID_DENSITIES = {"mdpi": 1.0, "hdpi": 1.5, "xhdpi": 2.0, "xxhdpi": 3.0, "xxxhdpi": 4.0}
LEGACY_DP = 48
ADAPTIVE_DP = 108
SAFE_ZONE_DP = 66   # диаметр круга, который не обрезает ни одна маска
VISIBLE_DP = 72     # что видно из слоя 108 dp после маски


def load(name: str) -> Image.Image:
    image = Image.open(SOURCES / name).convert("RGBA")
    # Пустые поля вокруг рисунка не нужны: значок занимает весь квадрат.
    box = image.getchannel("A").point(lambda a: 255 if a > 8 else 0).getbbox()
    if box is None:
        raise SystemExit(f"{name}: картинка пустая")
    left, top, right, bottom = box
    side = max(right - left, bottom - top)
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    square.paste(image.crop(box), ((side - (right - left)) // 2, (side - (bottom - top)) // 2))
    return square


def resized(image: Image.Image, size: int) -> Image.Image:
    return image.resize((size, size), Image.LANCZOS)


def write_png(image: Image.Image, path: pathlib.Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    image.save(path, optimize=True)


def write_inc(image: Image.Image, path: pathlib.Path, source: str) -> None:
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    data = buffer.getvalue()
    lines = [f"// Сгенерировано tools/make_app_icons.py из appicons/{source} (PNG {image.width}x{image.height}). "
             "Не редактировать вручную."]
    for i in range(0, len(data), BYTES_PER_LINE):
        lines.append(", ".join(f"0x{b:02x}" for b in data[i:i + BYTES_PER_LINE]) + ",")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def edge_color(image: Image.Image) -> tuple[int, int, int]:
    """Цвет края рисунка: медиана непрозрачных пикселей, первых от края по строкам и столбцам."""
    pixels = image.load()
    w, h = image.size
    samples = []

    def first_opaque(points):
        for x, y in points:
            if pixels[x, y][3] > 200:
                # Чуть глубже края: сглаженный контур темнее.
                return x, y
        return None

    for y in range(h // 5, h - h // 5, max(1, h // 64)):
        for row in (range(w), range(w - 1, -1, -1)):
            hit = first_opaque((x, y) for x in row)
            if hit:
                x = min(w - 1, max(0, hit[0] + (4 if row.start == 0 else -4)))
                samples.append(pixels[x, y][:3])
    for x in range(w // 5, w - w // 5, max(1, w // 64)):
        for col in (range(h), range(h - 1, -1, -1)):
            hit = first_opaque((x, y) for y in col)
            if hit:
                y = min(h - 1, max(0, hit[1] + (4 if col.start == 0 else -4)))
                samples.append(pixels[x, y][:3])
    return tuple(int(statistics.median(s[i] for s in samples)) for i in range(3))


def safe_zone_scale(image: Image.Image) -> float:
    """Во сколько раз уменьшить рисунок (сторона = 1), чтобы все его непрозрачные пиксели легли в
    круг безопасной зоны."""
    alpha = image.getchannel("A")
    w, h = image.size
    step = max(1, w // 256)
    data = alpha.load()
    cx, cy = (w - 1) / 2.0, (h - 1) / 2.0
    farthest = 0.0
    for y in range(0, h, step):
        for x in range(0, w, step):
            if data[x, y] > 32:
                farthest = max(farthest, ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5)
    # Доля стороны картинки, которую займёт рисунок в слое 108 dp.
    return (SAFE_ZONE_DP / 2.0) / ADAPTIVE_DP * w / farthest


def android_icons(image: Image.Image) -> None:
    res = ROOT / "android" / "app" / "src" / "main" / "res"
    background = edge_color(image)
    fraction = safe_zone_scale(image)
    for density, scale in ANDROID_DENSITIES.items():
        folder = res / f"mipmap-{density}"
        legacy = round(LEGACY_DP * scale)
        write_png(resized(image, legacy), folder / "ic_launcher.png")

        layer = round(ADAPTIVE_DP * scale)
        inner = round(layer * fraction)
        foreground = Image.new("RGBA", (layer, layer), (0, 0, 0, 0))
        offset = (layer - inner) // 2
        foreground.alpha_composite(resized(image, inner), (offset, offset))
        write_png(foreground, folder / "ic_launcher_foreground.png")

        # Круглый обычный значок: видимая часть адаптивного (72 из 108 dp) в круге.
        composite = Image.new("RGBA", (layer, layer), background + (255,))
        composite.alpha_composite(foreground)
        crop = round(layer * (ADAPTIVE_DP - VISIBLE_DP) / 2 / ADAPTIVE_DP)
        visible = composite.crop((crop, crop, layer - crop, layer - crop)).resize((legacy, legacy), Image.LANCZOS)
        big = legacy * 4
        mask = Image.new("L", (big, big), 0)
        ImageDraw.Draw(mask).ellipse((0, 0, big - 1, big - 1), fill=255)
        round_icon = Image.new("RGBA", (legacy, legacy), (0, 0, 0, 0))
        round_icon.paste(visible, (0, 0), mask.resize((legacy, legacy), Image.LANCZOS))
        write_png(round_icon, folder / "ic_launcher_round.png")

    adaptive = (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<!-- Сгенерировано tools/make_app_icons.py: адаптивный значок — рисунок в безопасной зоне на фоне "
        "цвета его края. -->\n"
        '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
        '    <background android:drawable="@color/ic_launcher_background" />\n'
        '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
        "</adaptive-icon>\n"
    )
    anydpi = res / "mipmap-anydpi-v26"
    anydpi.mkdir(parents=True, exist_ok=True)
    (anydpi / "ic_launcher.xml").write_text(adaptive, encoding="utf-8")
    (anydpi / "ic_launcher_round.xml").write_text(adaptive, encoding="utf-8")
    color = "#{:02X}{:02X}{:02X}".format(*background)
    (res / "values" / "ic_launcher_background.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<!-- Сгенерировано tools/make_app_icons.py: цвет края appicons/PlayerIconLinux.png. -->\n"
        "<resources>\n"
        f'    <color name="ic_launcher_background">{color}</color>\n'
        "</resources>\n",
        encoding="utf-8",
    )
    print(f"Android: фон {color}, рисунок — {fraction * 100:.0f} % слоя")


def is_gold(pixel) -> bool:
    r, g, b = pixel[:3]
    return r > 150 and g > 90 and b < 110 and r - b > 70


def runs(flags: list[bool], gap: int) -> list[tuple[int, int]]:
    """Отрезки индексов, где flags истинно; разрывы короче gap не делят отрезок."""
    result = []
    start = last = None
    for i, flag in enumerate(flags):
        if not flag:
            continue
        if start is None or i - last > gap:
            if start is not None:
                result.append((start, last))
            start = i
        last = i
    if start is not None:
        result.append((start, last))
    return result


def menu_icon_frames(sheet: Image.Image) -> list[tuple[int, int, int, int]]:
    """Квадраты значков верхнего ряда листа — по золотым рамкам (самые крупные значки листа)."""
    top = sheet.crop((0, 0, sheet.width, sheet.height * 3 // 10))
    pixels = top.load()
    w, h = top.size
    gold = [[is_gold(pixels[x, y]) for x in range(w)] for y in range(h)]
    columns = [sum(gold[y][x] for y in range(h)) > 2 for x in range(w)]
    frames = []
    for x0, x1 in runs(columns, 4):
        rows = [sum(gold[y][x0:x1 + 1]) > 2 for y in range(h)]
        spans = runs(rows, 4)
        y0, y1 = spans[0][0], spans[-1][1]
        side = max(x1 - x0, y1 - y0) + 1
        cx, cy = (x0 + x1 + 1) / 2.0, (y0 + y1 + 1) / 2.0
        frames.append((round(cx - side / 2.0), round(cy - side / 2.0), side, side))
    if len(frames) not in (MENU_SHEET_COUNT, MENU_ICON_COUNT):
        raise SystemExit(f"EditorMenuIcons.webp: в верхнем ряду найдено значков {len(frames)}, "
                         f"нужно {MENU_SHEET_COUNT} или {MENU_ICON_COUNT}")
    return frames


def rounded_mask(side: int, radius: float) -> Image.Image:
    """Маска скруглённого квадрата со сглаженным краем (рисуется вчетверо крупнее)."""
    big = side * 4
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big - 1, big - 1), radius=radius * big, fill=255)
    return mask.resize((side, side), Image.LANCZOS)


def stub_symbol(draw: ImageDraw.ImageDraw, kind: str, side: int) -> None:
    """Рисунок затычки в квадрате side (рисуется вчетверо крупнее, потом уменьшается)."""
    s = side / 100.0
    steel, steel_dark, gold, gold_dark = (205, 210, 225), (120, 125, 150), (232, 178, 64), (150, 100, 30)
    purple, purple_light = (124, 58, 237), (178, 132, 255)

    def box(x0, y0, x1, y1):
        return [x0 * s, y0 * s, x1 * s, y1 * s]

    def poly(points):
        return [(x * s, y * s) for x, y in points]

    if kind == "gameplay":
        # Меч наискосок за щитом.
        draw.polygon(poly([(22, 18), (28, 14), (76, 62), (70, 68)]), fill=steel, outline=steel_dark, width=round(s))
        draw.polygon(poly([(60, 72), (72, 60), (76, 64), (64, 76)]), fill=gold, outline=gold_dark, width=round(s))
        draw.line(poly([(70, 70), (82, 82)]), fill=(110, 70, 40), width=round(6 * s))
        draw.ellipse(box(79, 79, 87, 87), fill=gold, outline=gold_dark, width=round(s))
        shield = [(30, 34), (58, 26), (86, 34), (84, 58), (72, 76), (58, 86), (44, 76), (32, 58)]
        draw.polygon(poly(shield), fill=steel, outline=steel_dark, width=round(2 * s))
        inner = [(38, 39), (58, 33), (78, 39), (76, 57), (67, 70), (58, 77), (49, 70), (40, 57)]
        draw.polygon(poly(inner), fill=purple, outline=purple_light, width=round(s))
        draw.polygon(poly([(58, 40), (62, 52), (58, 68), (54, 52)]), fill=gold)
    elif kind == "technology":
        # Шестерня с фиолетовой серединой.
        cx, cy, outer, inner, teeth = 50, 50, 36, 27, 9
        points = []
        for i in range(teeth * 4):
            angle = math.pi * 2 * i / (teeth * 4)
            radius = outer if i % 4 in (1, 2) else inner
            points.append((cx + radius * math.cos(angle), cy + radius * math.sin(angle)))
        draw.polygon(poly(points), fill=steel, outline=steel_dark, width=round(2 * s))
        draw.ellipse(box(cx - 20, cy - 20, cx + 20, cy + 20), fill=steel_dark)
        draw.ellipse(box(cx - 15, cy - 15, cx + 15, cy + 15), fill=purple, outline=purple_light, width=round(2 * s))
        draw.ellipse(box(cx - 6, cy - 6, cx + 6, cy + 6), fill=gold, outline=gold_dark, width=round(s))
    else:
        # Палитра с красками и кисть.
        draw.ellipse(box(14, 22, 86, 80), fill=(214, 170, 112), outline=(140, 96, 52), width=round(2 * s))
        draw.ellipse(box(54, 52, 68, 66), fill=(26, 16, 40))
        for x, y, color in ((28, 38, (230, 60, 60)), (44, 30, (250, 200, 60)), (62, 30, (70, 190, 90)),
                            (76, 40, (60, 130, 230)), (30, 56, purple_light)):
            draw.ellipse(box(x - 7, y - 7, x + 7, y + 7), fill=color, outline=(90, 60, 30), width=round(s))
        draw.line(poly([(42, 86), (84, 52)]), fill=(150, 95, 45), width=round(5 * s))
        draw.polygon(poly([(80, 50), (90, 42), (92, 46), (86, 56)]), fill=steel, outline=steel_dark)
        draw.polygon(poly([(88, 44), (96, 34), (94, 46)]), fill=purple)


def stub_icon(kind: str, frame: Image.Image) -> Image.Image:
    """Затычка значка окна (M14a) в виде значков листа: рамка frame (значок листа), середина — тёмная, рисунок."""
    side = frame.width
    big = side * 4
    icon = frame.resize((big, big), Image.LANCZOS).convert("RGBA")
    draw = ImageDraw.Draw(icon)
    # Середину рамки — фоном значков листа: тёмно-фиолетовый, к краям темнее.
    margin = round(big * 0.075)
    background = Image.new("RGBA", (big - 2 * margin, big - 2 * margin), (0, 0, 0, 0))
    bdraw = ImageDraw.Draw(background)
    steps = 24
    for i in range(steps):
        t = i / (steps - 1)
        color = (round(28 + 22 * t), round(16 + 12 * t), round(44 + 30 * t), 255)
        inset = round((1 - t) * 0.0 + t * background.width * 0.32)
        bdraw.rounded_rectangle((inset, inset, background.width - 1 - inset, background.height - 1 - inset),
                                radius=max(1, background.width * 0.08 - inset * 0.2), fill=color)
    icon.alpha_composite(background, (margin, margin))
    layer = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    stub_symbol(ImageDraw.Draw(layer), kind, big)
    icon.alpha_composite(layer)
    del draw
    return icon.resize((side, side), Image.LANCZOS)


def menu_icons() -> None:
    sheet = Image.open(SOURCES / "EditorMenuIcons.webp").convert("RGB")
    icons = []
    frames = menu_icon_frames(sheet)
    for x, y, w, h in frames:
        icon = sheet.crop((x, y, x + w, y + h)).convert("RGBA")
        icon.putalpha(rounded_mask(w, MENU_ICON_RADIUS))
        icons.append(icon)
    # Затычки окон M14a: рамка — от значка «База данных» (самая простая середина), рисунок — свой.
    for kind in MENU_STUBS[len(icons) - MENU_SHEET_COUNT:]:
        stub = stub_icon(kind, icons[5])
        stub.putalpha(rounded_mask(stub.width, MENU_ICON_RADIUS))
        icons.append(stub)
    icons = [icon.convert("RGBa") for icon in icons]  # уменьшать — с умноженной альфой: прозрачные углы не темнят край
    cell = max(MENU_ICON_SIZES) + 2 * MENU_ICON_BORDER
    height = sum(size + 2 * MENU_ICON_BORDER for size in MENU_ICON_SIZES)
    atlas = Image.new("RGBA", (cell * MENU_ICON_COUNT, height), (0, 0, 0, 0))
    top = 0
    for size in MENU_ICON_SIZES:
        for i, icon in enumerate(icons):
            small = icon.resize((size, size), Image.LANCZOS).convert("RGBA")
            atlas.alpha_composite(small, (i * cell + MENU_ICON_BORDER, top + MENU_ICON_BORDER))
        top += size + 2 * MENU_ICON_BORDER
    write_png(atlas, ROOT / "editor" / "icons" / "menu.png")
    print(f"меню редактора: {len(icons)} значков {icons[0].width}×{icons[0].height} → menu.png "
          f"{atlas.width}×{atlas.height}, размеры {MENU_ICON_SIZES}")


def main() -> int:
    menu_icons()
    apps = [
        ("editor", "EditorIconLinux.png", ROOT / "editor" / "res" / "editor_icon.png.inc", WINDOW_ICON_SIZE),
        ("player", "PlayerIconLinux.png", ROOT / "player" / "res" / "player_icon.png.inc", WINDOW_ICON_SIZE),
        ("build", "BuilderIconLinux.png", ROOT / "editor" / "res" / "build_icon.png.inc", BUILDER_ICON_SIZE),
    ]
    for app, source, inc, inc_size in apps:
        image = load(source)
        write_inc(resized(image, inc_size), inc, source)
        for size in LINUX_SIZES:
            write_png(resized(image, size),
                      ROOT / "packaging" / "linux" / "icons" / "hicolor" / f"{size}x{size}" / "apps" / f"rccfrg-{app}.png")
        print(f"{app}: {source} {image.width}x{image.height} → {inc.name} {inc_size}, Linux {LINUX_SIZES}")
        if app == "player":
            android_icons(image)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
