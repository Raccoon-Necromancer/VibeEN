#!/usr/bin/env python3
"""Проверка таблиц языка редактора (план M7, шаг M7c).

Таблицы — editor/lang/<язык>.json: раздел "terms" (надписи редактора, tr("ключ")) и у нерусских —
раздел "messages" (сообщения движка, проверки и сборки: core::msg("ключ", "русский текст", …) в коде).
Проверяется:

- у каждой таблицы — те же ключи "terms", что у русской, и в каждом тексте те же подстановки {0}…{9};
- раздел "messages" — ровно ключи core::msg из кода (engine/, editor/, player/ без тестов), с теми же
  подстановками, что у русского текста в коде; один ключ в коде — с одним текстом;
- каждый ключ tr("…"), trf("…"), windowTitle("…") в коде редактора — есть в русской таблице;
- тексты — не пустые, английские — без кириллицы (кроме ключей из ALLOW_CYRILLIC);
- английский шаблон проекта (editor/template-en/data/strings/en.json) — со всеми текстами интерфейса
  игры, у которых в движке русский текст по умолчанию (term("ключ", "текст"), hint(экран, действие, "ключ",
  "текст") и таблица параметров), с
  теми же подстановками {target}, {0}…; без кириллицы; остальные его файлы — те же, что в русском
  шаблоне editor/template/, кроме текстов (полей TEMPLATE_TEXT_FIELDS).

    python3 tools/check_lang.py                 проверить (код выхода 1 — есть ошибки)
    python3 tools/check_lang.py --messages      вывести сообщения из кода: JSON «ключ → русский текст»
    python3 tools/check_lang.py --missing en    вывести термины и сообщения, которых нет в таблице en (JSON)
    python3 tools/check_lang.py --game-terms    вывести тексты интерфейса игры: JSON «ключ → русский текст»
"""

import argparse
import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
LANG_DIR = REPO / "editor" / "lang"
CODE_DIRS = [REPO / "engine", REPO / "editor", REPO / "player"]

# Строковый литерал C++ (без сырых строк: в сообщениях их нет).
LITERAL = r'"(?:[^"\\\n]|\\.)*"'
# core::msg( "ключ" , "текст" "текст"… — литералы текста могут идти в несколько строк.
MSG_CALL = re.compile(r'core::msg\(\s*(' + LITERAL + r')\s*,\s*((?:' + LITERAL + r'\s*)+)')
TERM_CALL = re.compile(r'\b(?:tr|trf|windowTitle)\(\s*(' + LITERAL + r')')
# tr(условие ? "ключ" : "ключ").
TERM_CHOICE = re.compile(r'\b(?:tr|trf)\(\s*[^;"()]*(?:\([^;"()]*\)[^;"()]*)*\?\s*(' + LITERAL + r')\s*:\s*(' + LITERAL + r')')
# Подписи и подсказки полей в описаниях типов редактора (core::label("ключ"), core::hint("ключ"), шаг M12e).
DESC_TERM = re.compile(r'\bcore::(?:label|hint)\(\s*(' + LITERAL + r')')
PLACEHOLDER = re.compile(r'\{(\d)\}')
# Тексты интерфейса игры: term("ключ", "текст"…) и таблица параметров {data::Param::X, "param.x", "текст"}.
GAME_TERM = re.compile(r'\bterm\(\s*(' + LITERAL + r')\s*,\s*((?:' + LITERAL + r'\s*)+)[,)]')
# Подсказки строки внизу экранов (M16e): hint(screen, действие или {действия}, "ключ", "текст").
GAME_HINT = re.compile(r'\bhint\(\s*\w+\s*,\s*(?:\{[^{}]*\}|[\w:]+)\s*,\s*(' + LITERAL + r')\s*,\s*((?:' + LITERAL + r'\s*)+)\)')
GAME_PARAM = re.compile(r'\{\s*data::Param::\w+\s*,\s*(' + LITERAL + r')\s*,\s*(' + LITERAL + r')\s*\}')
GAME_PLACEHOLDER = re.compile(r'\{(\w+)\}')
TEMPLATE_DIR = REPO / "editor" / "template"
TEMPLATE_EN_DIR = REPO / "editor" / "template-en"
TEMPLATE_STRINGS = TEMPLATE_EN_DIR / "data" / "strings" / "en.json"
# Поля, которыми английский шаблон отличается от русского: название, язык, имена, валюта.
TEMPLATE_TEXT_FIELDS = {"title", "language", "name", "currency"}
# Пространства ключей текстов интерфейса игры (editor/src/core/references.cpp: engineTermKey).
GAME_SPACES = ("battle.", "hint.", "menu.", "options.", "save.", "shop.", "term.", "title.", "param.")
CYRILLIC = re.compile('[А-Яа-яЁё]')

# Термины, которым кириллица нужна и в английской таблице: образец шрифта в окне «Ресурсы».
ALLOW_CYRILLIC = set()

ESCAPES = {'n': '\n', 't': '\t', '"': '"', '\\': '\\', "'": "'", '0': '\0'}


def unescape(literal):
    body = literal[1:-1]
    out = []
    i = 0
    while i < len(body):
        c = body[i]
        if c == '\\' and i + 1 < len(body):
            out.append(ESCAPES.get(body[i + 1], body[i + 1]))
            i += 2
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def join_literals(text):
    return ''.join(unescape(m) for m in re.findall(LITERAL, text))


def source_files():
    for root in CODE_DIRS:
        for path in sorted(root.rglob('*')):
            if path.suffix not in ('.cpp', '.hpp') or 'tests' in path.relative_to(REPO).parts:
                continue
            yield path


def code_messages(errors):
    """Ключ → русский текст сообщений core::msg из кода."""
    messages = {}
    places = {}
    for path in source_files():
        text = path.read_text(encoding='utf-8')
        for match in MSG_CALL.finditer(text):
            key = unescape(match.group(1))
            ru = join_literals(match.group(2))
            where = f"{path.relative_to(REPO)}:{text.count(chr(10), 0, match.start()) + 1}"
            if key in messages and messages[key] != ru:
                errors.append(f"{where}: сообщение «{key}» — с другим текстом, чем в {places[key]}")
                continue
            messages[key] = ru
            places.setdefault(key, where)
        if 'core::msg(' in text:
            calls = text.count('core::msg(')
            found = len(MSG_CALL.findall(text))
            if calls != found:
                errors.append(f"{path.relative_to(REPO)}: core::msg без литералов ключа и текста "
                              f"({calls - found} из {calls})")
    return messages


def code_terms():
    """Ключи терминов, которые код редактора берёт литералом: ключ → место."""
    terms = {}
    for path in source_files():
        if 'editor' not in path.relative_to(REPO).parts[:1]:
            continue
        text = path.read_text(encoding='utf-8')
        matches = list(TERM_CALL.finditer(text)) + list(TERM_CHOICE.finditer(text)) + list(DESC_TERM.finditer(text))
        for match in matches:
            for literal in match.groups():
                terms.setdefault(unescape(literal),
                                 f"{path.relative_to(REPO)}:{text.count(chr(10), 0, match.start()) + 1}")
    return terms


def game_terms(errors):
    """Ключ → русский текст по умолчанию текстов интерфейса игры (engine/, player/ без тестов)."""
    terms = {}
    for path in source_files():
        if path.relative_to(REPO).parts[0] == 'editor':
            continue
        text = path.read_text(encoding='utf-8')
        for regex in (GAME_TERM, GAME_HINT, GAME_PARAM):
            for match in regex.finditer(text):
                key = unescape(match.group(1))
                ru = join_literals(match.group(2))
                where = f"{path.relative_to(REPO)}:{text.count(chr(10), 0, match.start()) + 1}"
                if not key.startswith(GAME_SPACES):
                    errors.append(f"{where}: текст игры «{key}» — не в пространстве {', '.join(GAME_SPACES)}")
                if key in terms and terms[key] != ru:
                    errors.append(f"{where}: текст игры «{key}» — с другим русским текстом: {terms[key]!r}, {ru!r}")
                terms.setdefault(key, ru)
    return terms


def game_placeholders(text):
    return sorted(set(GAME_PLACEHOLDER.findall(text)))


def same_except_texts(a, b, path, errors):
    """a и b — одинаковые JSON, кроме строк в полях TEMPLATE_TEXT_FIELDS."""
    if isinstance(a, dict) and isinstance(b, dict):
        if list(a) != list(b):
            errors.append(f"{path}: другие поля, чем в русском шаблоне: {list(a)} и {list(b)}")
            return
        for key in a:
            if key in TEMPLATE_TEXT_FIELDS and isinstance(a[key], str) and isinstance(b[key], str):
                continue
            same_except_texts(a[key], b[key], f"{path}.{key}", errors)
    elif isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            errors.append(f"{path}: в русском шаблоне {len(a)} элементов, в английском {len(b)}")
            return
        for i, (x, y) in enumerate(zip(a, b)):
            same_except_texts(x, y, f"{path}[{i}]", errors)
    elif a != b:
        errors.append(f"{path}: {a!r} в русском шаблоне, {b!r} в английском")


def check_template(errors):
    terms = game_terms(errors)
    for path in sorted(TEMPLATE_EN_DIR.rglob('*')):
        if not path.is_file() or path == TEMPLATE_STRINGS:
            continue
        relative = path.relative_to(TEMPLATE_EN_DIR)
        russian = TEMPLATE_DIR / relative
        if not russian.exists():
            errors.append(f"editor/template-en/{relative}: такого файла нет в русском шаблоне")
            continue
        same_except_texts(json.loads(russian.read_text(encoding='utf-8')), json.loads(path.read_text(encoding='utf-8')),
                          f"editor/template-en/{relative}", errors)
    if not TEMPLATE_STRINGS.exists():
        errors.append(f"нет {TEMPLATE_STRINGS.relative_to(REPO)}")
        return terms
    table = json.loads(TEMPLATE_STRINGS.read_text(encoding='utf-8'))
    strings = table.get('strings', {})
    where = TEMPLATE_STRINGS.relative_to(REPO)
    if table.get('language') != 'en':
        errors.append(f"{where}: \"language\" — \"en\"")
    for key in sorted(set(terms) - set(strings)):
        errors.append(f"{where}: нет текста игры «{key}» ({terms[key]!r})")
    for key, value in strings.items():
        if not isinstance(value, str) or not value.strip():
            errors.append(f"{where}: «{key}» пустой")
            continue
        if CYRILLIC.search(value):
            errors.append(f"{where}: «{key}» — с кириллицей: {value!r}")
        if key in terms and game_placeholders(value) != game_placeholders(terms[key]):
            errors.append(f"{where}: «{key}» — подстановки {game_placeholders(value)}, в движке "
                          f"{game_placeholders(terms[key])}")
    return terms


def placeholders(text):
    return sorted(set(PLACEHOLDER.findall(text)))


def load(name):
    with open(LANG_DIR / f"{name}.json", encoding='utf-8') as file:
        return json.load(file)


def check():
    errors = []
    russian = load('ru')
    ru_terms = russian['terms']
    messages = code_messages(errors)
    for key, place in sorted(code_terms().items()):
        if key not in ru_terms:
            errors.append(f"{place}: термина «{key}» нет в editor/lang/ru.json")
    for key, text in ru_terms.items():
        if not text.strip():
            errors.append(f"ru.json: термин «{key}» пустой")
    if 'messages' in russian:
        errors.append("ru.json: раздела \"messages\" у русской таблицы нет — русский текст сообщений в коде")
    for path in sorted(LANG_DIR.glob('*.json')):
        name = path.stem
        if name == 'ru':
            continue
        table = load(name)
        if table.get('format') != russian.get('format') or table.get('language') != name:
            errors.append(f"{name}.json: \"format\" — как у ru.json, \"language\" — \"{name}\"")
        terms = table.get('terms', {})
        for key in sorted(set(ru_terms) - set(terms)):
            errors.append(f"{name}.json: нет термина «{key}»")
        for key in sorted(set(terms) - set(ru_terms)):
            errors.append(f"{name}.json: лишний термин «{key}» (его нет в ru.json)")
        for key in sorted(set(terms) & set(ru_terms)):
            if placeholders(terms[key]) != placeholders(ru_terms[key]):
                errors.append(f"{name}.json: термин «{key}» — подстановки {placeholders(terms[key])}, "
                              f"в ru.json {placeholders(ru_terms[key])}")
        table_messages = table.get('messages', {})
        for key in sorted(set(messages) - set(table_messages)):
            errors.append(f"{name}.json: нет сообщения «{key}» ({messages[key]!r})")
        for key in sorted(set(table_messages) - set(messages)):
            errors.append(f"{name}.json: лишнее сообщение «{key}» (его нет в коде)")
        for key in sorted(set(table_messages) & set(messages)):
            if placeholders(table_messages[key]) != placeholders(messages[key]):
                errors.append(f"{name}.json: сообщение «{key}» — подстановки {placeholders(table_messages[key])}, "
                              f"в коде {placeholders(messages[key])}")
        for section, values in (('terms', terms), ('messages', table_messages)):
            for key, text in values.items():
                if not isinstance(text, str) or not text.strip():
                    errors.append(f"{name}.json: {section} «{key}» пустой")
                elif name == 'en' and CYRILLIC.search(text) and key not in ALLOW_CYRILLIC:
                    errors.append(f"{name}.json: {section} «{key}» — с кириллицей: {text!r}")
    return errors, messages


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--messages', action='store_true', help='вывести сообщения из кода (JSON)')
    parser.add_argument('--missing', metavar='LANG', help='вывести непереведённые термины и сообщения (JSON)')
    parser.add_argument('--game-terms', action='store_true', help='вывести тексты интерфейса игры (JSON)')
    args = parser.parse_args()
    if args.messages:
        errors = []
        json.dump(code_messages(errors), sys.stdout, ensure_ascii=False, indent=2, sort_keys=True)
        print()
        return 0
    if getattr(args, 'game_terms', False):
        json.dump(game_terms([]), sys.stdout, ensure_ascii=False, indent=2, sort_keys=True)
        print()
        return 0
    if args.missing:
        errors = []
        messages = code_messages(errors)
        russian = load('ru')['terms']
        path = LANG_DIR / f"{args.missing}.json"
        table = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}
        missing = {
            'terms': {k: v for k, v in sorted(russian.items()) if k not in table.get('terms', {})},
            'messages': {k: v for k, v in sorted(messages.items()) if k not in table.get('messages', {})},
        }
        json.dump(missing, sys.stdout, ensure_ascii=False, indent=2)
        print()
        return 0
    errors, messages = check()
    game = check_template(errors)
    for error in errors:
        print(error, file=sys.stderr)
    tables = sorted(p.stem for p in LANG_DIR.glob('*.json'))
    print(f"Таблицы языка {', '.join(tables)}: терминов {len(load('ru')['terms'])}, сообщений в коде "
          f"{len(messages)}, текстов игры {len(game)}, ошибок {len(errors)}")
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
