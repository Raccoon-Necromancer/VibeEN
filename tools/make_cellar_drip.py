#!/usr/bin/env python3
"""Фон погреба демо-проекта (шаг M15e): WAV IMA ADPCM с петлёй в блоке smpl.

Источник — «Dripping water loop» (Independent.nu, CC0 1.0, https://opengameart.org/content/dripping-water-loop,
файл atmosbasement.mp3_.flac). Скачать его и передать путь:

    python3 tools/make_cellar_drip.py atmosbasement.mp3_.flac

Нужны ffmpeg (декодер FLAC и кодер IMA ADPCM) и numpy. Что делает:

- моно (среднее каналов), 22 050 Гц, громче на 2 дБ (пик около −2 дБ);
- длина — ровно 210 блоков IMA ADPCM по 2041 отсчёту (428 610 отсчётов, 19,44 с): последний блок не дополняется
  тишиной, иначе декодер отдал бы её в конце звука;
- первые 0,5 с (11 025 отсчётов) — вступление, дальше петля до конца файла; последние 0,5 с петли сведены
  (равной мощностью) со вступлением: после стыка звук продолжается так же, как после вступления — без щелчка;
- петля — в блоке smpl после данных (начало 11 025, конец 428 609 включительно): редактор при импорте кладёт её в
  метаданные звука (drip.meta.json), их тоже пишет этот скрипт — так, как их записал бы редактор.

Результат — samples/demo/assets/audio/ambience/drip.wav и drip.meta.json.
"""

import argparse
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

REPO = Path(__file__).resolve().parent.parent
OUT_DIR = REPO / "samples" / "demo" / "assets" / "audio" / "ambience"
RATE = 22050
BLOCK_FRAMES = 2041  # IMA ADPCM, моно, блок 1024 байта: 1 + (1024 − 4) · 2 отсчёта
BLOCKS = 210
INTRO = RATE // 2  # 0,5 с вступления — и столько же сведения в конце петли
GAIN_DB = 2.0


def decode(source: Path) -> np.ndarray:
    raw = subprocess.run(
        ["ffmpeg", "-v", "error", "-nostdin", "-i", str(source), "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"],
        check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype="<f4").astype(np.float64)


def smpl_chunk(start: int, end: int) -> bytes:
    """Блок smpl с одной петлёй вперёд [start, end] (конец включительно)."""
    period = round(1e9 / RATE)  # наносекунд на отсчёт
    header = struct.pack("<9I", 0, 0, period, 60, 0, 0, 0, 1, 0)  # производитель … число петель, данных сэмплера нет
    loop = struct.pack("<6I", 0, 0, start, end, 0, 0)  # ID, вперёд, начало, конец, доля, бесконечно
    body = header + loop
    return b"smpl" + struct.pack("<I", len(body)) + body


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("source", type=Path, help="atmosbasement.mp3_.flac с OpenGameArt")
    args = parser.parse_args()

    x = decode(args.source) * 10 ** (GAIN_DB / 20)
    frames = BLOCK_FRAMES * BLOCKS
    if len(x) < frames:
        print(f"Источник короче {frames} отсчётов ({len(x)})", file=sys.stderr)
        return 1
    out = x[:frames].copy()
    # Хвост петли [frames − INTRO, frames) сводится со вступлением [0, INTRO): равная мощность (cos и sin).
    t = (np.arange(INTRO) + 0.5) / INTRO
    fade_out = np.cos(t * np.pi / 2)
    fade_in = np.sin(t * np.pi / 2)
    out[frames - INTRO:] = out[frames - INTRO:] * fade_out + x[:INTRO] * fade_in
    peak = float(np.max(np.abs(out)))
    pcm = np.clip(np.round(out * 32767), -32768, 32767).astype("<i2")

    with tempfile.TemporaryDirectory() as tmp:
        pcm_path = Path(tmp) / "drip.raw"
        adpcm_path = Path(tmp) / "drip.wav"
        pcm_path.write_bytes(pcm.tobytes())
        subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", "1",
                        "-i", str(pcm_path), "-c:a", "adpcm_ima_wav", "-map_metadata", "-1", "-fflags", "+bitexact",
                        "-flags:a", "+bitexact", str(adpcm_path)], check=True)
        wav = bytearray(adpcm_path.read_bytes())

    # Блок fmt: IMA ADPCM, моно, блок 1024 байта; данные — ровно BLOCKS блоков.
    tag, channels, rate = struct.unpack_from("<HHI", wav, 20)
    block_align = struct.unpack_from("<H", wav, 32)[0]
    if (tag, channels, rate, block_align) != (0x11, 1, RATE, 1024):
        print(f"ffmpeg записал не тот вид: {tag:#x}, {channels} кан., {rate} Гц, блок {block_align}", file=sys.stderr)
        return 1
    data = wav.find(b"data")
    data_size = struct.unpack_from("<I", wav, data + 4)[0]
    if data_size != BLOCKS * 1024:
        print(f"Данных {data_size} байт вместо {BLOCKS * 1024}", file=sys.stderr)
        return 1
    loop_start, loop_end = INTRO, frames - 1
    wav += smpl_chunk(loop_start, loop_end)
    struct.pack_into("<I", wav, 4, len(wav) - 8)

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    (OUT_DIR / "drip.wav").write_bytes(wav)
    meta = {"format": "rccfrg.sound", "version": 1, "loop": {"start": loop_start, "length": loop_end - loop_start + 1}}
    (OUT_DIR / "drip.meta.json").write_text(
        '{ "format": "rccfrg.sound", "version": 1, "loop": { "start": %d, "length": %d } }\n'
        % (meta["loop"]["start"], meta["loop"]["length"]), encoding="utf-8")
    print(f"drip.wav: {len(wav)} байт, {frames} отсчётов ({frames / RATE:.2f} с), пик {20 * np.log10(peak):.1f} дБ, "
          f"петля {loop_start}–{loop_end}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
