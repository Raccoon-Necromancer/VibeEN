#!/usr/bin/env python3
"""Компиляция встроенных шейдеров движка из GLSL в SPIR-V.

Результат — файлы .spv.inc со словами SPIR-V через запятую. Они лежат в репозитории,
чтобы движок собирался без компилятора шейдеров на любой платформе (в том числе под Android).
После правки шейдера запустите скрипт и закоммитьте изменённые .inc. CI проверяет,
что .inc совпадают с исходниками (режим --check).

Нужен glslangValidator (пакет glslang-tools в Ubuntu или Vulkan SDK).

    python3 tools/compile_shaders.py           # пересобрать
    python3 tools/compile_shaders.py --check   # проверить, что всё актуально
"""

import argparse
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SHADER_DIR = ROOT / "engine" / "render" / "shaders"
OUTPUT_DIR = ROOT / "engine" / "render" / "src" / "generated"
SOURCES = ["sprite.vert", "sprite.frag", "fullscreen.vert", "color.frag", "blur.frag", "wave.frag", "text_sdf.frag"]
WORDS_PER_LINE = 8


def compile_shader(compiler: str, source: pathlib.Path) -> str:
    with tempfile.TemporaryDirectory() as tmp:
        spv = pathlib.Path(tmp) / "out.spv"
        subprocess.run(
            [compiler, "-V", "--target-env", "vulkan1.1", "-Os", "-o", str(spv), str(source)],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        data = spv.read_bytes()
    if len(data) % 4 != 0:
        raise RuntimeError(f"{source.name}: размер SPIR-V не кратен 4")
    words = struct.unpack(f"<{len(data) // 4}I", data)
    lines = [f"// Сгенерировано tools/compile_shaders.py из shaders/{source.name}. Не редактировать вручную."]
    for i in range(0, len(words), WORDS_PER_LINE):
        lines.append(", ".join(f"0x{w:08x}" for w in words[i : i + WORDS_PER_LINE]) + ",")
    return "\n".join(lines) + "\n"


def words_without_generator(text: str) -> list[int]:
    """Слова SPIR-V без слова 2 (идентификатор и версия компилятора), чтобы проверка
    не падала из-за другой сборки glslang с тем же результатом."""
    words = [int(token, 16) for line in text.splitlines() if not line.startswith("//")
             for token in line.split(",") if token.strip()]
    return words[:2] + words[3:]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="только проверить, что .inc актуальны")
    args = parser.parse_args()

    compiler = shutil.which("glslangValidator")
    if compiler is None:
        print("Не найден glslangValidator (установите glslang-tools или Vulkan SDK)", file=sys.stderr)
        return 2

    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
    stale = []
    for name in SOURCES:
        text = compile_shader(compiler, SHADER_DIR / name)
        target = OUTPUT_DIR / f"{name}.spv.inc"
        if args.check:
            if not target.exists() or words_without_generator(target.read_text(encoding="utf-8")) != words_without_generator(text):
                stale.append(target.relative_to(ROOT))
        else:
            target.write_text(text, encoding="utf-8")
            print(f"{target.relative_to(ROOT)}")

    if stale:
        print("Устарели сгенерированные шейдеры (запустите tools/compile_shaders.py):", file=sys.stderr)
        for path in stale:
            print(f"  {path}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
