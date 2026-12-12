#!/usr/bin/env python3
"""Копирует Java-обвязку SDL для Android из исходников SDL в android/.

Java-файлы обязаны точно соответствовать версии нативной библиотеки SDL, поэтому
после смены версии SDL в cmake/Dependencies.cmake нужно запустить этот скрипт:

    cmake --preset linux-debug                       # скачает SDL в build/linux-debug/_deps/sdl3-src
    python3 tools/sync_sdl_android.py                # скопирует Java-файлы
    python3 tools/sync_sdl_android.py --check        # проверит, что копия совпадает (так делает CI)

Путь к исходникам SDL можно указать явно: --sdl /путь/к/SDL
"""

import argparse
import filecmp
import pathlib
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / "android" / "app" / "src" / "main" / "java" / "org" / "libsdl" / "app"
JAVA_SUBDIR = pathlib.Path("android-project/app/src/main/java/org/libsdl/app")


def find_sdl() -> pathlib.Path | None:
    for candidate in sorted(ROOT.glob("build/*/_deps/sdl3-src")):
        if (candidate / JAVA_SUBDIR).is_dir():
            return candidate
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdl", type=pathlib.Path, help="путь к исходникам SDL")
    parser.add_argument("--check", action="store_true", help="только проверить совпадение")
    args = parser.parse_args()

    sdl = args.sdl or find_sdl()
    if sdl is None or not (sdl / JAVA_SUBDIR).is_dir():
        print("Не найдены исходники SDL: сначала выполните cmake --preset ... или укажите --sdl", file=sys.stderr)
        return 2

    source_dir = sdl / JAVA_SUBDIR
    sources = sorted(p.name for p in source_dir.glob("*.java"))
    existing = sorted(p.name for p in TARGET.glob("*.java")) if TARGET.is_dir() else []

    if args.check:
        mismatched = [name for name in sources if name not in existing or not filecmp.cmp(source_dir / name, TARGET / name, shallow=False)]
        extra = [name for name in existing if name not in sources]
        if mismatched or extra:
            print("Java-обвязка SDL в android/ не совпадает с версией SDL (запустите tools/sync_sdl_android.py):",
                  file=sys.stderr)
            for name in mismatched + extra:
                print(f"  {name}", file=sys.stderr)
            return 1
        print(f"Java-обвязка SDL совпадает ({len(sources)} файлов)")
        return 0

    TARGET.mkdir(parents=True, exist_ok=True)
    for name in existing:
        if name not in sources:
            (TARGET / name).unlink()
    for name in sources:
        shutil.copyfile(source_dir / name, TARGET / name)
    print(f"Скопировано {len(sources)} файлов из {source_dir} в {TARGET.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
