#!/usr/bin/env python3
"""Проверка документов (план M7, шаг M7d, решение 9).

Ссылки (по умолчанию; шаг CI в задаче «Проверки исходников»): во всех *.md репозитория каждая ссылка
[текст](путь), ![картинка](путь) и [метка]: путь на файл или папку репозитория ведёт к тому, что есть, а
якорь #… в ссылке на файл *.md (или на тот же документ) — к заголовку этого файла. Якорь строится, как
у GitHub: текст заголовка без разметки, строчными буквами, без знаков препинания и символов (остаются
буквы, цифры, «_», «-» и пробелы), пробелы — «-»; у повторов — «-1», «-2»… Внешние ссылки (http:,
https:, mailto:) и якоря в ссылках на другие файлы (#L10 у исходника) не проверяются. Ссылки в блоках
кода и в `коде` — не ссылки.

Орфография (--spell, по команде, не в CI): hunspell со словарями ru_RU и en_US и словарём проекта
tools/spelling.dic (слово в строке, «ё» — как «е»; «слово/образец» — слово с окончаниями образца:
«тайл/стол» даёт и «тайла», «тайлов»…). Проверяется текст документов (без кода, адресов ссылок и разметки), тексты таблиц
языка и шаблонов (строки JSON) и комментарии в коде (C++, Python, JavaScript, TypeScript, CMake,
GLSL, Kotlin, Java, shell). Буква «ё» сравнивается как «е»; слова с цифрами, слова из заглавных букв и
слова с заглавной в середине (имена из кода — QuickJS, rccfrg) пропускаются. Вывод — неизвестные
слова по числу повторов с первым местом. В комментариях проверяются только русские слова: латиница
там — почти всегда имена из кода.

    python3 tools/check_docs.py                     проверить ссылки (код выхода 1 — есть ошибки)
    python3 tools/check_docs.py --spell             орфография всех документов, таблиц языка и комментариев
    python3 tools/check_docs.py --spell README.md   орфография указанных файлов или папок
    python3 tools/check_docs.py --spell --all-places   все места каждого слова, а не первое
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import unicodedata
from collections import defaultdict
from pathlib import Path
from urllib.parse import unquote

REPO = Path(__file__).resolve().parent.parent
SPELLING_DIC = REPO / "tools" / "spelling.dic"

# Папки, где *.md не наши: сборки, зависимости, загруженные библиотеки.
SKIP_DIRS = {".git", "build", "out", "node_modules", "_deps", ".gradle", ".cxx", ".trash"}

FENCE = re.compile(r"^ {0,3}(`{3,}|~{3,})")
ATX_HEADING = re.compile(r"^ {0,3}(#{1,6})[ \t]+(.*?)[ \t]*#*[ \t]*$")
# Ссылка и картинка: [текст](адрес "заголовок") — текст может содержать `код` и вложенные [ ].
INLINE_LINK = re.compile(r"!?\[(?:[^\[\]]|\[[^\[\]]*\])*\]\(\s*(<[^>]*>|[^()\s]*(?:\([^()\s]*\)[^()\s]*)*)(?:\s+(?:\"[^\"]*\"|'[^']*'))?\s*\)")
REFERENCE_DEF = re.compile(r"^ {0,3}\[[^\]]+\]:\s*(<[^>]*>|\S+)")
HTML_LINK = re.compile(r"<(?:a|img)\b[^>]*?\b(?:href|src)\s*=\s*\"([^\"]*)\"", re.IGNORECASE)
HTML_ANCHOR = re.compile(r"<a\b[^>]*?\b(?:id|name)\s*=\s*\"([^\"]*)\"", re.IGNORECASE)
INLINE_CODE = re.compile(r"(`+)(.+?)\1")
EXTERNAL = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*:")


def markdown_files(paths=None):
    """Файлы *.md репозитория (под git — отслеживаемые) или указанные."""
    if paths:
        result = []
        for p in paths:
            path = (Path.cwd() / p).resolve()
            if path.is_dir():
                result.extend(sorted(f for f in path.rglob("*.md") if not SKIP_DIRS & set(f.parts)))
            else:
                result.append(path)
        return result
    try:
        out = subprocess.run(["git", "ls-files", "-z", "*.md"], cwd=REPO, capture_output=True, check=True)
        return sorted(REPO / f for f in out.stdout.decode("utf-8").split("\0") if f)
    except (OSError, subprocess.CalledProcessError):
        files = []
        for root, dirs, names in os.walk(REPO):
            dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
            files.extend(Path(root) / n for n in names if n.endswith(".md"))
        return sorted(files)


def text_lines(text):
    """Строки документа вне блоков кода: (номер строки, строка)."""
    fence = None
    for number, line in enumerate(text.split("\n"), 1):
        m = FENCE.match(line)
        if fence:
            if m and m.group(1)[0] == fence[0] and len(m.group(1)) >= len(fence) and not line.strip()[len(m.group(1)):].strip():
                fence = None
            continue
        if m:
            fence = m.group(1)
            continue
        yield number, line


def without_code(line):
    """Строка без `кода` (на его месте — пробелы той же длины)."""
    return INLINE_CODE.sub(lambda m: " " * len(m.group(0)), line)


def heading_text(raw):
    """Текст заголовка, как его показывает GitHub: без разметки ссылок, кода, выделения и тегов."""
    text = INLINE_CODE.sub(lambda m: m.group(2).strip(), raw)
    text = re.sub(r"!\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"<[^>]+>", "", text)
    text = re.sub(r"(\*+|(?<!\w)_+|_+(?!\w))", "", text)
    return text.strip()


def slug(text):
    """Якорь заголовка по правилам GitHub (github-slugger)."""
    out = []
    for ch in text.lower():
        cat = unicodedata.category(ch)
        if ch in " -" or cat[0] in "LMN" or cat == "Pc":
            out.append("-" if ch == " " else ch)
    return "".join(out)


_anchor_cache = {}


def anchors(path):
    """Якоря файла *.md: заголовки (с номерами повторов) и <a id=…>."""
    if path in _anchor_cache:
        return _anchor_cache[path]
    result = set()
    counts = defaultdict(int)
    text = path.read_text(encoding="utf-8")
    for _, line in text_lines(text):
        m = ATX_HEADING.match(line)
        if m:
            base = slug(heading_text(m.group(2)))
            n = counts[base]
            counts[base] += 1
            result.add(base if n == 0 else f"{base}-{n}")
        for a in HTML_ANCHOR.findall(line):
            result.add(a)
    _anchor_cache[path] = result
    return result


def link_targets(line):
    """Адреса ссылок строки (вне `кода`)."""
    plain = without_code(line)
    for m in INLINE_LINK.finditer(plain):
        yield m.group(1)
    m = REFERENCE_DEF.match(plain)
    if m:
        yield m.group(1)
    for target in HTML_LINK.findall(plain):
        yield target


def check_links(files):
    errors = []
    for path in files:
        text = path.read_text(encoding="utf-8")
        rel = path.relative_to(REPO)
        for number, line in text_lines(text):
            for target in link_targets(line):
                target = target.strip()
                if target.startswith("<") and target.endswith(">"):
                    target = target[1:-1]
                if not target or EXTERNAL.match(target):
                    continue
                file_part, _, anchor = target.partition("#")
                file_part = unquote(file_part)
                if file_part:
                    base = REPO if file_part.startswith("/") else path.parent
                    dest = (base / file_part.lstrip("/")).resolve()
                    try:
                        dest.relative_to(REPO)
                    except ValueError:
                        errors.append(f"{rel}:{number}: ссылка «{target}» ведёт за пределы репозитория")
                        continue
                    if not dest.exists():
                        errors.append(f"{rel}:{number}: ссылка «{target}» — нет файла {dest.relative_to(REPO)}")
                        continue
                else:
                    dest = path
                if not anchor or dest.is_dir() or dest.suffix.lower() != ".md":
                    continue
                anchor = unquote(anchor)
                if anchor not in anchors(dest):
                    near = sorted(a for a in anchors(dest) if anchor[:12] and a.startswith(anchor[:12]))
                    hint = f" (похожие: {', '.join('#' + a for a in near[:3])})" if near else ""
                    where = "" if dest == path else f" в {dest.relative_to(REPO)}"
                    errors.append(f"{rel}:{number}: ссылка «{target}» — нет заголовка #{anchor}{where}{hint}")
    return errors


# --- Орфография -------------------------------------------------------------------------------------

WORD = re.compile(r"[A-Za-zА-Яа-яЁё]+(?:['’][A-Za-z]+)?")
CYRILLIC = re.compile(r"[А-Яа-яЁё]")
CODE_COMMENT_EXT = {
    ".cpp": "c", ".hpp": "c", ".h": "c", ".c": "c", ".mm": "c", ".glsl": "c", ".vert": "c", ".frag": "c",
    ".js": "c", ".ts": "c", ".kt": "c", ".java": "c", ".kts": "c",
    ".py": "hash", ".cmake": "hash", ".sh": "hash", ".yml": "hash", ".yaml": "hash", ".supp": "hash",
}
CODE_COMMENT_NAMES = {"CMakeLists.txt": "hash", ".clang-tidy": "hash", ".clang-format": "hash"}


def plain_words(line):
    """Строка без того, что не проверяется по словарю: адресов, путей, имён файлов, окончаний после
    числа («2-му», «3-го»)."""
    line = re.sub(r"https?://\S+|www\.\S+", " ", line)
    line = re.sub(r"\S*[/\\]\S*", " ", line)
    line = re.sub(r"[\w*…-]*\.(?:[a-z][a-z0-9]{1,6})\b(?:\.[a-z0-9]{1,6})*", " ", line)
    line = re.sub(r"\b\d+-[А-Яа-яЁё]{1,3}\b", " ", line)
    return line


def doc_text(text):
    """Текст документа для проверки орфографии: без кода, адресов ссылок, тегов и путей."""
    for number, line in text_lines(text):
        line = without_code(line)
        line = re.sub(r"\]\([^)]*\)", "] ", line)
        line = re.sub(r"^ {0,3}\[[^\]]+\]:\s*\S+", " ", line)
        line = re.sub(r"<[^>]+>", " ", line)
        yield number, plain_words(line)


def json_strings(text):
    """Строки JSON (значения и ключи-тексты) с номерами строк файла."""
    try:
        data = json.loads(text)
    except json.JSONDecodeError:
        return
    values = []

    def walk(node):
        if isinstance(node, dict):
            for v in node.values():
                walk(v)
        elif isinstance(node, list):
            for v in node:
                walk(v)
        elif isinstance(node, str):
            values.append(node)

    walk(data)
    lines = text.split("\n")
    for value in values:
        # Номер строки — первая строка, где встречается начало текста (для вывода места).
        probe = json.dumps(value, ensure_ascii=False)[1:41]
        number = next((i for i, l in enumerate(lines, 1) if probe and probe in l), 0)
        value = re.sub(r"\{[^}]*\}|\[/?[a-z]+[^\]]*\]", " ", value)
        yield number, plain_words(value)


def code_comments(text, kind):
    """Комментарии исходника с номерами строк."""
    if kind == "hash":
        for number, line in enumerate(text.split("\n"), 1):
            # «#» в строковом литерале — редкость в наших файлах; литералы до «#» отбрасываются.
            stripped = re.sub(r"\"(?:[^\"\\]|\\.)*\"|'(?:[^'\\]|\\.)*'", "\"\"", line)
            pos = stripped.find("#")
            if pos >= 0 and not stripped[:pos].rstrip().endswith(("$", "{")):
                yield number, stripped[pos + 1:]
        return
    # C-подобные: // и /* */, литералы "…" и '…' пропускаются.
    number = 1
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "\n":
            number += 1
            i += 1
        elif text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            yield number, text[i + 2:end]
            i = end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end
            body = text[i + 2:end]
            for k, part in enumerate(body.split("\n")):
                yield number + k, part
            number += body.count("\n")
            i = end + 2
        elif ch in "\"'":
            # Сырые строки R"(…)" — до закрывающей последовательности.
            if ch == '"' and i > 0 and text[i - 1] == "R":
                m = re.match(r'"([^()\s]{0,16})\(', text[i:])
                if m:
                    close = ")" + m.group(1) + '"'
                    end = text.find(close, i)
                    end = n if end < 0 else end + len(close)
                    number += text.count("\n", i, end)
                    i = end
                    continue
            j = i + 1
            while j < n and text[j] != ch and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            i = j + 1
        else:
            i += 1


def spell_sources(paths):
    """Файлы для проверки орфографии: (путь, вид)."""
    if paths:
        candidates = []
        for p in paths:
            path = (Path.cwd() / p).resolve()
            candidates.extend(sorted(f for f in path.rglob("*") if f.is_file()) if path.is_dir() else [path])
    else:
        out = subprocess.run(["git", "ls-files", "-z"], cwd=REPO, capture_output=True, check=True)
        candidates = [REPO / f for f in out.stdout.decode("utf-8").split("\0") if f]
    result = []
    for path in candidates:
        if SKIP_DIRS & set(path.parts) or "third_party" in path.parts:
            continue
        if path.suffix == ".md":
            result.append((path, "md"))
        elif path.suffix == ".json" and ("lang" in path.parts or "strings" in path.parts or path.name == "plugin.json"):
            result.append((path, "json"))
        elif path.suffix in CODE_COMMENT_EXT:
            result.append((path, CODE_COMMENT_EXT[path.suffix]))
        elif path.name in CODE_COMMENT_NAMES:
            result.append((path, CODE_COMMENT_NAMES[path.name]))
    return result


def skip_word(word):
    if len(word) < 2:
        return True
    if word.isupper():
        return True
    # Имена из кода: заглавная в середине (QuickJS, setMessageTable).
    if any(c.isupper() for c in word[1:]):
        return True
    return False


def run_hunspell(words):
    """Неизвестные hunspell слова из списка."""
    exe = shutil.which("hunspell")
    if not exe:
        sys.exit("нет hunspell: sudo apt-get install hunspell hunspell-ru hunspell-en-us")
    cmd = [exe, "-d", "ru_RU,en_US", "-i", "utf-8", "-l"]
    if SPELLING_DIC.exists():
        cmd += ["-p", str(SPELLING_DIC)]
    # Словари ru_RU в другой кодировке: hunspell перекодирует их по локали — нужна UTF-8.
    env = dict(os.environ, LC_ALL="C.UTF-8")
    out = subprocess.run(cmd, input="\n".join(words).encode("utf-8"), capture_output=True, check=True, env=env)
    return set(out.stdout.decode("utf-8").split())


def check_spelling(paths, all_places):
    places = defaultdict(list)
    for path, kind in spell_sources(paths):
        try:
            text = path.read_text(encoding="utf-8")
        except (UnicodeDecodeError, OSError):
            continue
        if kind == "md":
            lines = doc_text(text)
        elif kind == "json":
            lines = json_strings(text)
        else:
            lines = code_comments(text, kind)
        rel = path.relative_to(REPO)
        for number, line in lines:
            for word in WORD.findall(line):
                word = word.replace("’", "'")
                # В комментариях латиница — почти всегда имена из кода: проверяются русские слова.
                if skip_word(word) or (kind not in ("md", "json") and not CYRILLIC.search(word)):
                    continue
                places[word.replace("ё", "е").replace("Ё", "Е")].append(f"{rel}:{number}")
    unknown = run_hunspell(sorted(places))
    rows = sorted(((len(places[w]), w) for w in unknown if w in places), reverse=True)
    for count, word in rows:
        where = ", ".join(places[word]) if all_places else places[word][0]
        print(f"{count:5}  {word:24} {where}")
    print(f"неизвестных слов: {len(rows)}", file=sys.stderr)
    return 0


def main():
    parser = argparse.ArgumentParser(description="Проверка ссылок и орфографии документов")
    parser.add_argument("paths", nargs="*", help="файлы или папки (по умолчанию — весь репозиторий)")
    parser.add_argument("--spell", action="store_true", help="орфография (hunspell ru_RU, en_US и tools/spelling.dic)")
    parser.add_argument("--all-places", action="store_true", help="с --spell: все места слова, а не первое")
    args = parser.parse_args()
    if args.spell:
        return check_spelling(args.paths, args.all_places)
    files = markdown_files(args.paths)
    errors = check_links(files)
    for e in errors:
        print(e)
    print(f"документов: {len(files)}, ошибок в ссылках: {len(errors)}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
