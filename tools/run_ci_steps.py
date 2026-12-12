#!/usr/bin/env python3
"""Шаги Linux-задачи CI (.github/workflows/ci.yml) — локально, с любым пресетом сборки.

Берутся шаги задачи linux, которые запускают собранные программы (в тексте шага есть
build/${{ matrix.preset }}/player/) и сами ничего не собирают (нет cmake и ctest). Шаги идут по порядку
в одной рабочей папке — копии файлов репозитория из git, как в CI: шаг может взять файл,
который записал предыдущий (лог профайлера, собранная игра). Папка build/ — ссылка на build/
репозитория, сборка нужна заранее: cmake --preset <пресет> && cmake --build --preset <пресет>.

    python3 tools/run_ci_steps.py --preset linux-asan
    python3 tools/run_ci_steps.py --only "Бой со слаймами" --only "Магазин"
    python3 tools/run_ci_steps.py --list

Код выхода — 0, если все выбранные шаги прошли. Нужен PyYAML (pip install pyyaml).
"""

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

try:
    import yaml
except ImportError:
    sys.exit("Нужен PyYAML: pip install pyyaml (или пакет python3-yaml)")

REPO = Path(__file__).resolve().parent.parent
PRESET_MARK = "${{ matrix.preset }}"


def ci_steps():
    workflow = yaml.safe_load((REPO / ".github/workflows/ci.yml").read_text(encoding="utf-8"))
    for step in workflow["jobs"]["linux"]["steps"]:
        script = step.get("run", "")
        if f"build/{PRESET_MARK}/player/" not in script:
            continue
        if any(word in script for word in ("cmake ", "cmake\n", "ctest ")):
            continue
        yield step.get("name", "?"), script


def copy_repo(work: Path):
    """Копия файлов репозитория из git (как checkout в CI), build/ — ссылка на сборку репозитория."""
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    files = subprocess.run(["git", "ls-files", "-z"], cwd=REPO, check=True, capture_output=True).stdout
    for name in files.decode("utf-8").split("\0"):
        if not name:
            continue
        source = REPO / name
        if not source.is_file():
            continue  # удалён в рабочей копии
        target = work / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    (work / "build").symlink_to(REPO / "build", target_is_directory=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--preset", default="linux-debug", help="пресет сборки (папка build/<пресет>)")
    parser.add_argument("--work", default=None, help="рабочая папка (по умолчанию build/ci-steps-<пресет>)")
    parser.add_argument("--only", action="append", default=[], help="только шаги, в названии которых есть строка")
    parser.add_argument("--list", action="store_true", help="показать шаги и выйти")
    args = parser.parse_args()

    steps = [(name, script) for name, script in ci_steps() if not args.only or any(s in name for s in args.only)]
    if args.list:
        for name, _ in steps:
            print(name)
        return 0
    if not (REPO / "build" / args.preset).is_dir():
        sys.exit(f"Нет сборки build/{args.preset}: cmake --preset {args.preset} && cmake --build --preset {args.preset}")

    work = Path(args.work) if args.work else REPO / "build" / f"ci-steps-{args.preset}"
    copy_repo(work)
    logs = work / "ci-steps-logs"
    logs.mkdir()
    failed = []
    for index, (name, script) in enumerate(steps, 1):
        log = logs / f"{index:02d}.log"
        started = time.monotonic()
        with open(log, "w", encoding="utf-8") as out:
            # Как shell: bash в GitHub Actions: bash --noprofile --norc -eo pipefail {0}.
            code = subprocess.call(["bash", "--noprofile", "--norc", "-eo", "pipefail", "-c",
                                    script.replace(PRESET_MARK, args.preset)],
                                   cwd=work, stdout=out, stderr=subprocess.STDOUT)
        seconds = time.monotonic() - started
        print(f"{'OK  ' if code == 0 else 'FAIL'} {seconds:6.1f} с  {name}", flush=True)
        if code != 0:
            failed.append(name)
            tail = log.read_text(encoding="utf-8", errors="replace").splitlines()[-15:]
            for line in tail:
                print(f"       {line}")
            print(f"       весь лог: {log}", flush=True)
    print(f"Шагов: {len(steps)}, с ошибкой: {len(failed)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
