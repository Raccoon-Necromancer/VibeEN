#!/usr/bin/env python3
"""Прокрутка без «дрожания» в «пиксель-арте» (шаг M13c, подсистема 5): серия кадров медленной прокрутки сдвигается
кадр к кадру ровно.

Копия демо (prepare): на «Бескрайнем поле» — автозапуск «Прокрутка карты» вправо со скоростью 1 (64 шага на клетку,
0,75 лп за шаг), без параллакса (слои движутся иначе, чем карта, и мешали бы оценке сдвига). Плеер с --fixed-step
пишет серию снимков (--screenshot-series), check оценивает сдвиг каждой пары соседних кадров по горизонтали с
точностью до долей пикселя (минимум суммы квадратов разности по целым сдвигам, затем парабола по трём соседним).
Ровная прокрутка — сдвиги почти одинаковые; мир, привязанный к пикселям промежуточной текстуры без сведения со
сдвигом, шёл бы ступеньками (на экране 1920×1080 — 0,75 и 1,5 px вперемежку при среднем 1,125).

    python3 tools/check_scroll_jitter.py prepare build/jitter-demo
    rccfrg-player --project build/jitter-demo --start-map endless --start-pos 20,12 --size 1920x1080 \\
        --fixed-step --steps 120 --screenshot-series 24 --screenshot jitter/scroll.png
    python3 tools/check_scroll_jitter.py check jitter/scroll.png 24 --expected 1.125
"""

import argparse
import json
import shutil
import statistics
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageStat

REPO = Path(__file__).resolve().parent.parent
DEMO = REPO / "samples" / "demo"

# Полоса кадра для оценки сдвига (доли высоты): ниже баннера карты, выше нижнего края.
BAND = (0.3, 0.9)
MAX_SHIFT = 6  # px за кадр — больше не ищем


def prepare(out: Path) -> None:
    if out.exists():
        shutil.rmtree(out)
    shutil.copytree(DEMO, out)
    path = out / "data" / "maps" / "endless.json"
    endless = json.loads(path.read_text(encoding="utf-8"))
    endless.pop("parallax", None)
    events = endless["events"]
    events.append({
        "id": max(e["id"] for e in events) + 1,
        "name": "Медленная прокрутка",
        "x": 0,
        "y": 0,
        "pages": [{
            "trigger": "autorun",
            "commands": [
                {"cmd": "scroll-map", "mode": "by", "direction": "right", "distance": 30, "speed": 1, "wait": True},
                {"cmd": "self-switch", "id": "A"},
            ],
        }, {"conditions": {"selfSwitch": "A"}}],
    })
    path.write_text(json.dumps(endless, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Копия демо с медленной прокруткой: {out}")


def band(image: Image.Image) -> Image.Image:
    gray = image.convert("L")
    return gray.crop((0, round(gray.height * BAND[0]), gray.width, round(gray.height * BAND[1])))


def ssd(a: Image.Image, b: Image.Image, shift: int) -> float:
    """Средний квадрат разности: b — это a, сдвинутый влево на shift px (прокрутка вправо)."""
    width = a.width - MAX_SHIFT - 1
    left = a.crop((shift, 0, shift + width, a.height))
    right = b.crop((0, 0, width, b.height))
    stat = ImageStat.Stat(ImageChops.difference(left, right))
    return stat.sum2[0] / (width * a.height)


def estimate_shift(a: Image.Image, b: Image.Image) -> float:
    errors = [ssd(a, b, s) for s in range(MAX_SHIFT + 1)]
    best = min(range(len(errors)), key=errors.__getitem__)
    if 0 < best < MAX_SHIFT:
        e0, e1, e2 = errors[best - 1], errors[best], errors[best + 1]
        curve = e0 - 2 * e1 + e2
        if curve > 0:
            return best + 0.5 * (e0 - e2) / curve
    return float(best)


def series_path(path: Path, index: int) -> Path:
    return path.with_name(f"{path.stem}-{index:03d}{path.suffix}")


def check(path: Path, count: int, expected: float, tolerance: float, max_std: float) -> int:
    frames = [band(Image.open(series_path(path, i))) for i in range(count)]
    shifts = [estimate_shift(frames[i], frames[i + 1]) for i in range(count - 1)]
    mean = statistics.fmean(shifts)
    spread = statistics.pstdev(shifts)
    print("Сдвиги кадр к кадру, px: " + " ".join(f"{s:.3f}" for s in shifts))
    print(f"Средний сдвиг {mean:.3f} px (ожидается {expected:.3f}), разброс {spread:.3f} px (не больше {max_std})")
    failed = False
    if abs(mean - expected) > tolerance:
        print(f"ОШИБКА: средний сдвиг отличается от ожидаемого больше чем на {tolerance} px")
        failed = True
    if spread > max_std:
        print("ОШИБКА: прокрутка неровная — кадры сдвигаются ступеньками («дрожание»)")
        failed = True
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="mode", required=True)
    make = sub.add_parser("prepare", help="копия демо с медленной прокруткой")
    make.add_argument("out", type=Path)
    test = sub.add_parser("check", help="оценить серию снимков")
    test.add_argument("screenshot", type=Path, help="путь --screenshot плеера (снимки — с номерами)")
    test.add_argument("count", type=int, help="число снимков серии")
    test.add_argument("--expected", type=float, required=True, help="ожидаемый сдвиг за кадр, px")
    test.add_argument("--tolerance", type=float, default=0.1, help="допуск среднего сдвига, px")
    test.add_argument("--max-std", type=float, default=0.15, help="допустимый разброс сдвигов, px")
    args = parser.parse_args()
    if args.mode == "prepare":
        prepare(args.out)
        return 0
    return check(args.screenshot, args.count, args.expected, args.tolerance, args.max_std)


if __name__ == "__main__":
    sys.exit(main())
