#!/usr/bin/env python3
"""Звук демо-проекта, который синтезирует сам скрипт (шаг M15d, решение 11 плана M15): SoundFont по умолчанию
и мелодия музыкальной шкатулки в MIDI. Всё — собственная работа проекта (CC0 по построению): волны считаются
формулами, без чужих сэмплов.

SoundFont «Raccoon GM» (SoundFont 2.01, моно, 22 050 Гц, около 400 КБ): 16 простых инструментов — фортепиано,
шкатулка, маримба, орган, язычковый, гитара, бас, струнные, хор, медь, флейта, два синтезатора, подклад, пиццикато
и набор ударных (банк 128). Все 128 номеров General MIDI заняты: номер без своего инструмента звучит ближайшим
(орган — 16–23, струнные — 40–51 и т. д.). Звучит просто, «по-ретро»; автор ставит свой SoundFont в
«Технологии → Звук → SoundFont».

Мелодия шкатулки (SMF 1, 480 тиков на четверть, 3/4, 100 ударов в минуту): вступление в два такта, затем
восьмитактная мелодия с аккомпанементом; CC111 в начале третьего такта — петля, как у RPG Maker.

    python3 tools/make_demo_assets.py   (пишет и эти файлы)
"""

import math
import random
import struct

SAMPLE_RATE = 22050
NYQUIST = SAMPLE_RATE / 2


# --------------------------------------------------------------------------- волны


def note_hz(key):
    return 440.0 * 2.0 ** ((key - 69) / 12.0)


def cycle(period, harmonics):
    """Один период длиной period отсчётов: гармоники [(номер, громкость, фаза)], без наложения спектра."""
    freq = SAMPLE_RATE / period
    out = []
    for i in range(period):
        t = i / period
        value = 0.0
        for number, amp, phase in harmonics:
            if number * freq < NYQUIST * 0.9:
                value += amp * math.sin(2 * math.pi * (number * t + phase))
        out.append(value)
    return out


def normalize(samples, peak=0.85):
    top = max(abs(s) for s in samples) or 1.0
    return [s * peak / top for s in samples]


def looped(root, harmonics, repeats=3):
    """Петля в один период: период подобран целым числом отсчётов, поправка высоты — в центах."""
    period = max(8, round(SAMPLE_RATE / note_hz(root)))
    wave = normalize(cycle(period, harmonics))
    actual = SAMPLE_RATE / period
    correction = round(-1200 * math.log2(actual / note_hz(root)))
    return {"data": wave * repeats, "loop": (period, 2 * period), "root": root, "correction": correction}


def chorus_loop(root, harmonics, detune_cycles=1, cycles=48):
    """Петля из нескольких периодов: две волны, у второй на detune_cycles периодов больше — мягкое биение."""
    period = max(8, round(SAMPLE_RATE / note_hz(root)))
    length = period * cycles
    out = []
    for i in range(length):
        t = i / length
        value = 0.0
        for number, amp, phase in harmonics:
            for count in (cycles, cycles + detune_cycles):
                if number * count * SAMPLE_RATE / length < NYQUIST * 0.9:
                    value += amp * math.sin(2 * math.pi * (number * count * t + phase))
        out.append(value)
    wave = normalize(out)
    # Слышна средняя высота двух волн.
    actual = SAMPLE_RATE / period * (cycles + detune_cycles / 2) / cycles
    correction = round(-1200 * math.log2(actual / note_hz(root)))
    return {"data": wave + wave + wave[: period * 4], "loop": (length, 2 * length), "root": root,
            "correction": correction}


def saw(count, bright=1.0):
    return [(n, bright ** (n - 1) / n, 0.0) for n in range(1, count + 1)]


def square(count):
    return [(n, 1.0 / n, 0.0) for n in range(1, count + 1, 2)]


def one_shot(root, seconds, partials, attack=0.002, noise=0.0, seed=1):
    """Затухающий звук без петли: partials — [(множитель частоты, громкость, время затухания, с)]."""
    rng = random.Random(seed)
    f0 = note_hz(root)
    count = int(seconds * SAMPLE_RATE)
    out = []
    for i in range(count):
        t = i / SAMPLE_RATE
        value = 0.0
        for ratio, amp, decay in partials:
            if ratio * f0 < NYQUIST * 0.9:
                value += amp * math.exp(-t / decay) * math.sin(2 * math.pi * ratio * f0 * t)
        if noise:
            value += noise * math.exp(-t / 0.01) * (rng.random() * 2 - 1)
        value *= min(1.0, t / attack) if attack > 0 else 1.0
        out.append(value)
    fade = min(count, int(0.02 * SAMPLE_RATE))
    for i in range(fade):
        out[count - fade + i] *= 1.0 - i / fade
    return {"data": normalize(out), "loop": None, "root": root, "correction": 0}


def pluck(root, seconds, damping=0.996, seed=2):
    """Щипок струны (Карплус — Стронг): шум в линии задержки на период, усреднение соседних отсчётов."""
    rng = random.Random(seed)
    period = max(2, round(SAMPLE_RATE / note_hz(root)))
    line = [rng.random() * 2 - 1 for _ in range(period)]
    out = []
    for i in range(int(seconds * SAMPLE_RATE)):
        value = line[i % period]
        nxt = line[(i + 1) % period]
        line[i % period] = damping * 0.5 * (value + nxt)
        out.append(value)
    fade = int(0.03 * SAMPLE_RATE)
    for i in range(fade):
        out[-fade + i] *= 1.0 - i / fade
    actual = SAMPLE_RATE / (period - 0.5)  # усреднение с ещё не обновлённым соседом — задержка на полотсчёта короче
    correction = round(-1200 * math.log2(actual / note_hz(root)))
    return {"data": normalize(out), "loop": None, "root": root, "correction": correction}


def drum(seconds, tone=None, noise=1.0, noise_decay=0.05, tone_decay=0.1, bright=0.5, seed=3):
    """Удар: шум (bright — доля высоких: 1 — белый, 0 — глухой) и тон с падением высоты tone=(от, до) Гц."""
    rng = random.Random(seed)
    count = int(seconds * SAMPLE_RATE)
    out = []
    low = 0.0
    phase = 0.0
    for i in range(count):
        t = i / SAMPLE_RATE
        white = rng.random() * 2 - 1
        low += (white - low) * (0.05 + 0.95 * bright)
        value = noise * math.exp(-t / noise_decay) * (bright * white + (1 - bright) * low * 2)
        if tone:
            start, end = tone
            freq = end + (start - end) * math.exp(-t / 0.03)
            phase += freq / SAMPLE_RATE
            value += math.exp(-t / tone_decay) * math.sin(2 * math.pi * phase)
        out.append(value)
    fade = min(count, int(0.01 * SAMPLE_RATE))
    for i in range(fade):
        out[count - fade + i] *= 1.0 - i / fade
    return {"data": normalize(out), "loop": None, "root": 60, "correction": 0}


# --------------------------------------------------------------------------- инструменты


def timecents(seconds):
    return max(-12000, round(1200 * math.log2(max(seconds, 0.001))))


def env(attack=0.005, decay=None, sustain_db=0.0, release=0.25, hold=None):
    """Огибающая громкости (генераторы 34–38): sustain — ослабление, дБ."""
    gens = {34: timecents(attack), 38: timecents(release)}
    if hold is not None:
        gens[35] = timecents(hold)
    if decay is not None:
        gens[36] = timecents(decay)
        gens[37] = min(1440, round(sustain_db * 10))
    return gens


def filter_env(cutoff_hz, sweep_cents, decay, q_db=0.0):
    """Срез фильтра (генератор 8, абсолютные центы) и спад его от cutoff + sweep за decay (11, 28, 29)."""
    gens = {8: round(1200 * math.log2(cutoff_hz / 8.176)), 11: sweep_cents, 26: timecents(0.001),
            28: timecents(decay), 29: 1000}
    if q_db:
        gens[9] = round(q_db * 10)
    return gens


def instruments():
    """Инструменты: имя → (сэмпл, генераторы зоны). Порядок — номер инструмента в файле."""
    result = []

    def add(name, sample, gens):
        result.append((name, [(sample, (0, 127), gens)]))

    add("Piano", one_shot(60, 1.2, [(1, 1.0, 0.9), (2, 0.55, 0.6), (3, 0.3, 0.4), (4, 0.18, 0.3), (5, 0.1, 0.2),
                                    (6, 0.06, 0.15)], noise=0.15, seed=11),
        {**env(0.002, release=0.35), 48: 0})
    add("Music Box", one_shot(84, 1.2, [(1, 1.0, 0.7), (2.76, 0.35, 0.25), (5.4, 0.18, 0.1), (8.93, 0.08, 0.05)],
                              attack=0.001, seed=12),
        {**env(0.001, release=0.5), 48: 0})
    add("Marimba", one_shot(72, 0.5, [(1, 1.0, 0.25), (3.9, 0.25, 0.05), (9.2, 0.1, 0.02)], attack=0.001, seed=13),
        {**env(0.001, release=0.2), 48: 20})
    add("Organ", looped(60, [(1, 1.0, 0.0), (2, 0.6, 0.0), (3, 0.45, 0.0), (4, 0.25, 0.0), (6, 0.15, 0.0),
                             (8, 0.12, 0.0)]),
        {**env(0.01, release=0.08), 48: 60})
    add("Reed", looped(60, [(1, 1.0, 0.0), (3, 0.5, 0.1), (5, 0.3, 0.2), (7, 0.18, 0.3), (9, 0.1, 0.4)]),
        {**env(0.03, release=0.12), **filter_env(1800, 1200, 0.15), 48: 60})
    add("Guitar", pluck(52, 1.0, damping=0.997, seed=14), {**env(0.001, release=0.25), 48: 0})
    add("Bass", looped(36, saw(24, 0.9)),
        {**env(0.005, decay=1.2, sustain_db=12, release=0.1), **filter_env(400, 2400, 0.25), 48: 0})
    add("Strings", chorus_loop(60, saw(20, 0.95)), {**env(0.18, release=0.4), **filter_env(3500, 0, 0.1), 48: 70})
    add("Choir", chorus_loop(60, [(1, 1.0, 0.0), (2, 0.5, 0.0), (3, 0.6, 0.0), (4, 0.15, 0.0), (5, 0.3, 0.0),
                                  (8, 0.08, 0.0)]),
        {**env(0.25, release=0.5), 48: 70})
    add("Brass", looped(60, saw(22, 0.97)),
        {**env(0.04, decay=0.6, sustain_db=4, release=0.15), **filter_env(900, 2400, 0.12), 48: 50})
    add("Flute", looped(72, [(1, 1.0, 0.0), (2, 0.12, 0.0), (3, 0.05, 0.0)]), {**env(0.06, release=0.15), 48: 40})
    add("Square Lead", looped(72, square(15)), {**env(0.005, release=0.1), **filter_env(4000, 0, 0.1), 48: 90})
    add("Saw Lead", looped(72, saw(15)), {**env(0.005, release=0.1), **filter_env(3000, 1200, 0.3), 48: 90})
    add("Pad", chorus_loop(60, saw(12, 0.85), detune_cycles=1, cycles=64),
        {**env(0.6, release=1.2), **filter_env(1600, 0, 0.1), 48: 80})
    add("Pizzicato", pluck(60, 0.6, damping=0.985, seed=15), {**env(0.001, release=0.1), 48: 20})

    # Ударные (банк 128): своя зона на клавишу; том — один сэмпл, высота по клавише.
    kick = drum(0.35, tone=(150, 48), noise=0.15, noise_decay=0.01, tone_decay=0.15, bright=0.2, seed=21)
    snare = drum(0.3, tone=(240, 180), noise=0.9, noise_decay=0.08, tone_decay=0.05, bright=0.7, seed=22)
    clap = drum(0.25, noise=1.0, noise_decay=0.05, bright=0.6, seed=23)
    hat = drum(0.08, noise=1.0, noise_decay=0.02, bright=1.0, seed=24)
    open_hat = drum(0.35, noise=1.0, noise_decay=0.15, bright=1.0, seed=25)
    crash = drum(0.8, noise=1.0, noise_decay=0.5, bright=0.95, seed=26)
    tom = drum(0.4, tone=(180, 120), noise=0.25, noise_decay=0.02, tone_decay=0.2, bright=0.3, seed=27)
    click = drum(0.05, tone=(1800, 1600), noise=0.3, noise_decay=0.005, tone_decay=0.015, bright=0.8, seed=28)
    bell = one_shot(79, 0.6, [(1, 1.0, 0.25), (2.4, 0.5, 0.1)], attack=0.001, seed=29)
    fixed = {56: 0}  # высота не зависит от клавиши (scaleTuning 0)
    kit = []

    def key(sample, lo, hi=None, gens=None, root=None):
        zone = {**env(0.001, release=0.1), **fixed, **(gens or {})}
        zone[58] = root if root is not None else lo
        kit.append((sample, (lo, hi if hi is not None else lo), zone))

    key(kick, 35, 36)
    key(click, 37, gens={48: 60})
    key(snare, 38)
    key(clap, 39)
    key(snare, 40, gens={51: 2})
    key(tom, 41, 50, gens={56: 100}, root=45)
    key(hat, 42, gens={57: 1, 48: 40})
    key(hat, 44, gens={57: 1, 48: 50, 51: -2})
    key(open_hat, 46, gens={57: 1, 48: 40})
    key(crash, 49, gens={48: 30})
    key(open_hat, 51, gens={48: 70, 51: -5})
    key(crash, 52, gens={48: 40, 51: 3})
    key(bell, 53, gens={48: 50})
    key(hat, 54, gens={48: 50, 51: 4})
    key(crash, 55, gens={48: 50, 51: 5})
    key(bell, 56, gens={48: 40, 51: -12})
    key(crash, 57, gens={48: 30, 51: -2})
    key(open_hat, 59, gens={48: 70, 51: -3})
    key(tom, 60, 68, gens={56: 100, 48: 20}, root=64)
    key(click, 69, 81, gens={48: 50})
    result.append(("Standard Kit", kit))
    return result


# Номер General MIDI → инструмент файла (по семействам по 8 номеров, внутри — ближайший).
GM_FAMILY = ["Piano"] * 8 + ["Music Box"] * 3 + ["Marimba"] * 4 + ["Music Box"] + \
    ["Organ"] * 5 + ["Reed"] * 3 + ["Guitar"] * 4 + ["Square Lead"] * 3 + ["Guitar"] + \
    ["Bass"] * 8 + ["Strings"] * 5 + ["Pizzicato"] * 2 + ["Marimba"] + \
    ["Strings"] * 4 + ["Choir"] * 3 + ["Brass"] + ["Brass"] * 8 + ["Reed"] * 8 + ["Flute"] * 8 + \
    ["Square Lead", "Saw Lead", "Flute", "Square Lead", "Guitar", "Choir", "Saw Lead", "Bass"] + \
    ["Pad"] * 8 + ["Pad"] * 8 + ["Guitar"] * 4 + ["Music Box", "Reed", "Strings", "Reed"] + \
    ["Music Box", "Marimba", "Marimba", "Marimba", "Marimba", "Marimba", "Marimba", "Pad"] + \
    ["Guitar", "Flute", "Pad", "Pad", "Pad", "Pad", "Pad", "Pad"]
assert len(GM_FAMILY) == 128


def soundfont_bytes():
    """Файл SoundFont 2.01 целиком."""
    insts = instruments()
    names = [name for name, _ in insts]
    for family in GM_FAMILY:
        assert family in names, family

    # Сэмплы: каждый — один раз, за ним 46 нулей (требование формата).
    samples = []
    sample_index = {}
    smpl = bytearray()
    for _, zones in insts:
        for sample, _, _ in zones:
            if id(sample) in sample_index:
                continue
            start = len(smpl) // 2
            data = sample["data"]
            for value in data:
                smpl += struct.pack("<h", max(-32767, min(32767, round(value * 32767))))
            smpl += b"\0\0" * 46
            loop = sample["loop"]
            sample_index[id(sample)] = len(samples)
            samples.append({
                "name": f"S{len(samples):02d}",
                "start": start,
                "end": start + len(data),
                "loop": (start + loop[0], start + loop[1]) if loop else (start, start + len(data) - 1),
                "root": sample["root"],
                "correction": sample["correction"],
            })

    def name20(text):
        raw = text.encode("ascii")[:19]
        return raw + b"\0" * (20 - len(raw))

    # Инструменты: зоны с генераторами (диапазон клавиш — первым, номер сэмпла — последним).
    inst_chunk = bytearray()
    ibag = bytearray()
    igen = bytearray()
    gen_count = 0
    bag_count = 0
    for name, zones in insts:
        inst_chunk += name20(name) + struct.pack("<H", bag_count)
        for sample, (lo, hi), gens in zones:
            ibag += struct.pack("<HH", gen_count, 0)
            bag_count += 1
            igen += struct.pack("<HBB", 43, lo, hi)
            gen_count += 1
            mode = 1 if sample["loop"] else 0
            for oper, amount in sorted({**gens, 54: mode}.items()):
                igen += struct.pack("<Hh", oper, amount)
                gen_count += 1
            igen += struct.pack("<HH", 53, sample_index[id(sample)])
            gen_count += 1
    inst_chunk += name20("EOI") + struct.pack("<H", bag_count)
    ibag += struct.pack("<HH", gen_count, 0)
    igen += struct.pack("<HH", 0, 0)
    imod = b"\0" * 10

    # Пресеты: 128 номеров банка 0 и набор ударных (банк 128, номер 0).
    presets = [(program, 0, GM_NAMES[program], names.index(GM_FAMILY[program])) for program in range(128)]
    presets.append((0, 128, "Standard Kit", names.index("Standard Kit")))
    phdr = bytearray()
    pbag = bytearray()
    pgen = bytearray()
    for index, (program, bank, title, inst) in enumerate(presets):
        phdr += name20(title) + struct.pack("<HHHIII", program, bank, index, 0, 0, 0)
        pbag += struct.pack("<HH", index, 0)
        pgen += struct.pack("<HH", 41, inst)
    phdr += name20("EOP") + struct.pack("<HHHIII", 0, 0, len(presets), 0, 0, 0)
    pbag += struct.pack("<HH", len(presets), 0)
    pgen += struct.pack("<HH", 0, 0)
    pmod = b"\0" * 10

    shdr = bytearray()
    for info in samples:
        shdr += name20(info["name"]) + struct.pack("<IIIIIBbHH", info["start"], info["end"], info["loop"][0],
                                                   info["loop"][1], SAMPLE_RATE, info["root"], info["correction"],
                                                   0, 1)
    shdr += name20("EOS") + struct.pack("<IIIIIBbHH", 0, 0, 0, 0, 0, 0, 0, 0, 0)

    def chunk(tag, body):
        body = bytes(body)
        pad = b"\0" if len(body) % 2 else b""
        return tag + struct.pack("<I", len(body)) + body + pad

    def zstr(text):
        raw = text.encode("ascii") + b"\0"
        return raw + (b"\0" if len(raw) % 2 else b"")

    def listing(tag, *chunks):
        body = tag + b"".join(chunks)
        return b"LIST" + struct.pack("<I", len(body)) + body

    info = listing(b"INFO", chunk(b"ifil", struct.pack("<HH", 2, 1)), chunk(b"isng", zstr("EMU8000")),
                   chunk(b"INAM", zstr("Raccoon GM")),
                   chunk(b"ICOP", zstr("CC0 1.0 - Raccoon RPG Forge, tools/demo_audio.py")),
                   chunk(b"ISFT", zstr("tools/demo_audio.py")))
    sdta = listing(b"sdta", chunk(b"smpl", smpl))
    pdta = listing(b"pdta", chunk(b"phdr", phdr), chunk(b"pbag", pbag), chunk(b"pmod", pmod), chunk(b"pgen", pgen),
                   chunk(b"inst", inst_chunk), chunk(b"ibag", ibag), chunk(b"imod", imod), chunk(b"igen", igen),
                   chunk(b"shdr", shdr))
    body = b"sfbk" + info + sdta + pdta
    return b"RIFF" + struct.pack("<I", len(body)) + body


GM_NAMES = [
    "Acoustic Grand", "Bright Piano", "Electric Grand", "Honky-tonk", "E.Piano 1", "E.Piano 2", "Harpsichord",
    "Clavinet", "Celesta", "Glockenspiel", "Music Box", "Vibraphone", "Marimba", "Xylophone", "Tubular Bells",
    "Dulcimer", "Drawbar Organ", "Perc. Organ", "Rock Organ", "Church Organ", "Reed Organ", "Accordion",
    "Harmonica", "Tango Accordion", "Nylon Guitar", "Steel Guitar", "Jazz Guitar", "Clean Guitar", "Muted Guitar",
    "Overdrive Guitar", "Distortion Guitar", "Guitar Harmonics", "Acoustic Bass", "Finger Bass", "Pick Bass",
    "Fretless Bass", "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2", "Violin", "Viola", "Cello",
    "Contrabass", "Tremolo Strings", "Pizzicato", "Harp", "Timpani", "Strings", "Slow Strings", "Synth Strings 1",
    "Synth Strings 2", "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit", "Trumpet", "Trombone", "Tuba",
    "Muted Trumpet", "French Horn", "Brass Section", "Synth Brass 1", "Synth Brass 2", "Soprano Sax", "Alto Sax",
    "Tenor Sax", "Baritone Sax", "Oboe", "English Horn", "Bassoon", "Clarinet", "Piccolo", "Flute", "Recorder",
    "Pan Flute", "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina", "Square Lead", "Saw Lead", "Calliope",
    "Chiff Lead", "Charang", "Voice Lead", "Fifths Lead", "Bass Lead", "New Age Pad", "Warm Pad", "Polysynth",
    "Choir Pad", "Bowed Pad", "Metal Pad", "Halo Pad", "Sweep Pad", "Rain", "Soundtrack", "Crystal", "Atmosphere",
    "Brightness", "Goblins", "Echoes", "Sci-fi", "Sitar", "Banjo", "Shamisen", "Koto", "Kalimba", "Bagpipe",
    "Fiddle", "Shanai", "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock", "Taiko Drum", "Melodic Tom",
    "Synth Drum", "Reverse Cymbal", "Fret Noise", "Breath Noise", "Seashore", "Bird Tweet", "Telephone",
    "Helicopter", "Applause", "Gunshot",
]
assert len(GM_NAMES) == 128


# --------------------------------------------------------------------------- MIDI

DIVISION = 480  # тиков на четверть
TEMPO_US = 600000  # 100 ударов в минуту
BAR = DIVISION * 3  # такт 3/4


def varlen(value):
    out = [value & 0x7F]
    value >>= 7
    while value:
        out.append(0x80 | (value & 0x7F))
        value >>= 7
    return bytes(reversed(out))


def track_bytes(events):
    """События [(тик, байты)] → тело дорожки с дельтами; в конце — конец дорожки через end_tick."""
    events = sorted(events, key=lambda e: (e[0], e[2] if len(e) > 2 else 0))
    out = bytearray()
    now = 0
    for event in events:
        tick, data = event[0], event[1]
        out += varlen(tick - now) + data
        now = tick
    return out


def music_box_midi():
    """Мелодия шкатулки: собственная, CC0. Ля минор → до мажор, вальс."""
    # Такты мелодии (ноты: (доля такта в восьмых от начала, длительность в восьмых, клавиша)).
    melody = [
        [(0, 2, 76), (2, 1, 77), (3, 1, 76), (4, 2, 72)],
        [(0, 3, 74), (3, 1, 72), (4, 2, 71)],
        [(0, 2, 72), (2, 2, 76), (4, 2, 81)],
        [(0, 4, 79), (4, 2, 76)],
        [(0, 2, 77), (2, 1, 76), (3, 1, 74), (4, 2, 72)],
        [(0, 2, 71), (2, 2, 74), (4, 2, 79)],
        [(0, 3, 76), (3, 1, 74), (4, 2, 71)],
        [(0, 6, 72)],
    ]
    # Аккомпанемент: бас на первую долю и аккорд на вторую и третью (как у вальса), по тактам.
    chords = [(57, (64, 69, 72)), (55, (62, 67, 71)), (53, (65, 69, 72)), (48, (64, 67, 72)),
              (50, (65, 69, 74)), (55, (62, 67, 71)), (52, (64, 68, 71)), (45, (64, 69, 72))]
    eighth = DIVISION // 2
    notes = []  # (тик начала, тик конца, клавиша, сила)
    # Вступление — два такта: перебор аккорда ля минор снизу вверх.
    for i, key in enumerate((57, 64, 69, 72, 76, 81)):
        notes.append((i * eighth, BAR, key, 70))
    for i, key in enumerate((83, 81, 76, 72, 69, 64)):
        notes.append((BAR + i * eighth, 2 * BAR, key, 60))
    start = 2 * BAR
    for bar in range(8):
        base = start + bar * BAR
        for at, length, key in melody[bar]:
            notes.append((base + at * eighth, base + (at + length) * eighth - 10, key, 96))
        bass, chord = chords[bar]
        notes.append((base, base + DIVISION - 10, bass, 72))
        for beat in (1, 2):
            for key in chord:
                notes.append((base + beat * DIVISION, base + (beat + 1) * DIVISION - 20, key, 54))
    end = start + 8 * BAR

    tempo = [(0, b"\xff\x51\x03" + TEMPO_US.to_bytes(3, "big")),
             (0, b"\xff\x58\x04\x03\x02\x18\x08"),
             (0, b"\xff\x03\x09Music Box")]
    music = [(0, bytes([0xC0, 10])), (0, bytes([0xB0, 7, 110])), (0, bytes([0xB0, 10, 64])),
             (start, bytes([0xB0, 111, 0]))]
    for on, off, key, velocity in notes:
        music.append((on, bytes([0x90, key, velocity]), 1))
        music.append((off, bytes([0x80, key, 0]), 0))  # в один тик: сначала отпускания, потом нажатия
    tracks = []
    for events in (tempo, music):
        body = track_bytes([(e[0], e[1], e[2] if len(e) > 2 else 0) for e in events])
        body += varlen(end - max(e[0] for e in events)) + b"\xff\x2f\x00"
        tracks.append(b"MTrk" + struct.pack(">I", len(body)) + body)
    header = b"MThd" + struct.pack(">IHHH", 6, 1, len(tracks), DIVISION)
    return header + b"".join(tracks)
