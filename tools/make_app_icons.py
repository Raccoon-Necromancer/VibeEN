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
                                      Строки, Ресурсы, Плагины — строка engineer)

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
        10 значков в порядке листа, у каждого прозрачная рамка в 1 пиксель; углы за скруглением рамки прозрачны;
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

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCES = ROOT / "appicons"

LINUX_SIZES = [16, 24, 32, 48, 64, 128, 256, 512]
WINDOW_ICON_SIZE = 256
BUILDER_ICON_SIZE = 128  # значок в окне «Собрать игру…»: около 3,5 строки шрифта, с запасом на экраны 2×

# Значки строк меню редактора (editor/src/app/menu_icons.cpp — те же размеры, число и порядок): редактор берёт
# наименьший размер не меньше нужного в пикселях — сторона значка в две строки шрифта при любом масштабе.
MENU_ICON_SIZES = [16, 20, 24, 32, 40, 48, 64, 80, 96, 128]
MENU_ICON_COUNT = 10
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
    if len(frames) != MENU_ICON_COUNT:
        raise SystemExit(f"EditorMenuIcons.webp: в верхнем ряду найдено значков {len(frames)}, нужно {MENU_ICON_COUNT}")
    return frames


def rounded_mask(side: int, radius: float) -> Image.Image:
    """Маска скруглённого квадрата со сглаженным краем (рисуется вчетверо крупнее)."""
    big = side * 4
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big - 1, big - 1), radius=radius * big, fill=255)
    return mask.resize((side, side), Image.LANCZOS)


def menu_icons() -> None:
    sheet = Image.open(SOURCES / "EditorMenuIcons.webp").convert("RGB")
    icons = []
    for x, y, w, h in menu_icon_frames(sheet):
        icon = sheet.crop((x, y, x + w, y + h)).convert("RGBA")
        icon.putalpha(rounded_mask(w, MENU_ICON_RADIUS))
        icons.append(icon.convert("RGBa"))  # уменьшать — с умноженной альфой: прозрачные углы не темнят край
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
