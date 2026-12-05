#!/usr/bin/env python3
"""Значки приложений (решение 2 плана M6): производные размеры из исходников в appicons/.

Исходники — картинки пользователя, имена называют приложение и ОС (appicons/README.md):

    appicons/EditorIconWindows.ico  — значок rccfrg-editor.exe (берётся как есть, ресурсом .rc)
    appicons/PlayerIconWindows.ico  — значок rccfrg-player.exe
    appicons/EditorIconLinux.png    — из него: значок окна редактора и значки Linux 16…512
    appicons/PlayerIconLinux.png    — из него: значок окна плеера, значки Linux и значок APK
    appicons/BuilderIconWindows.ico — значок rccfrg-build.exe (сборщик игры, консольная программа)
    appicons/BuilderIconLinux.png   — из него: значок сборщика в окне «Собрать игру…» редактора и значки Linux

Скрипт пишет (всё лежит в репозитории, сборке Pillow не нужен):

    editor/res/editor_icon.png.inc, player/res/player_icon.png.inc
        PNG 256×256 байтами через запятую — значок окна (core::Window::setIcon; на Windows значок
        окна SDL берёт из ресурса программы);
    editor/res/build_icon.png.inc
        PNG 128×128 — значок сборщика в окне «Собрать игру…» редактора (на всех ОС);
    packaging/linux/icons/hicolor/<N>x<N>/apps/rccfrg-editor.png, rccfrg-player.png, rccfrg-build.png
        значки для меню приложений Linux (N = 16, 24, 32, 48, 64, 128, 256, 512);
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


def main() -> int:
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
