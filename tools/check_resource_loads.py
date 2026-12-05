#!/usr/bin/env python3
"""Проверка реестра ресурсов по логу плеера (план M12, шаг M12c, шаг CI «Ресурсы — в дом и обратно»).

Плеер с --profile раз в секунду пишет сводку "##profile {…}", в ней — реестр ресурсов: по каждому типу число
ресурсов, память и загрузки с запуска ("resources": {"types": [{"name", "loads", …}]}). Герой дважды входит в дом
и выходит на луг. Ресурсы дома и луга после первого круга остаются в реестре без ссылок (в пределах бюджета), так
что второй круг ничего не грузит: загрузки в последней сводке перед вторым входом в дом и в последней сводке лога
(после второго выхода) должны совпасть.

    python3 tools/check_resource_loads.py LOG [--inside house] [--outside meadow]

Код выхода 1 — загрузок прибавилось или в логе нет нужных сводок и переносов.
"""

import argparse
import json
import sys

MARKER = "##profile "


def transfer(source, target):
    return f'Перенос: "{source}" → "{target}"'


def loads(summary):
    types = summary.get("resources", {}).get("types", [])
    return {entry["name"]: entry.get("loads", 0) for entry in types}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log")
    parser.add_argument("--inside", default="house")
    parser.add_argument("--outside", default="meadow")
    args = parser.parse_args()

    enter = transfer(args.outside, args.inside)
    leave = transfer(args.inside, args.outside)
    events = []  # ("enter" | "leave" | сводка)
    with open(args.log, encoding="utf-8", errors="replace") as log:
        for line in log:
            if MARKER in line:
                try:
                    summary = json.loads(line[line.index(MARKER) + len(MARKER):])
                except json.JSONDecodeError:
                    continue
                if "resources" in summary:
                    events.append(summary)
            elif enter in line:
                events.append("enter")
            elif leave in line:
                events.append("leave")

    moves = [i for i, event in enumerate(events) if isinstance(event, str)]
    kinds = [events[i] for i in moves]
    if kinds[:4] != ["enter", "leave", "enter", "leave"]:
        print(f"::error::Нужно дважды войти в «{args.inside}» и выйти, а переносы в логе: {kinds}")
        return 1
    second_enter, second_leave = moves[2], moves[3]
    before = [event for event in events[moves[1]:second_enter] if isinstance(event, dict)]
    after = [event for event in events[second_leave:] if isinstance(event, dict)]
    if not before or not after:
        print("::error::Нет сводки ##profile с ресурсами "
              + ("между первым выходом и вторым входом" if not before else "после второго выхода")
              + " — нужно больше шагов (--steps) или пауза перед переносом")
        return 1
    first, last = loads(before[-1]), loads(after[-1])
    grown = {name: (first.get(name, 0), count) for name, count in last.items() if count > first.get(name, 0)}
    for name in sorted(set(first) | set(last)):
        print(f"{name:10} загрузок перед вторым входом {first.get(name, 0):4}, в конце {last.get(name, 0):4}")
    resources = after[-1]["resources"]
    print(f"Ресурсов {resources.get('count')}, без ссылок {resources.get('unused')}, "
          f"память {resources.get('bytes', 0) / 1048576:.1f} МБ из {resources.get('budget', 0) / 1048576:.0f} МБ")
    if grown:
        details = ", ".join(f"{name} {old} → {new}" for name, (old, new) in sorted(grown.items()))
        print(f"::error::Во второй раз ресурсы загружены заново: {details}")
        return 1
    if first.get("texture", 0) == 0:
        print("::error::В сводке нет загрузок текстур — реестр не заполнен")
        return 1
    print("Второй круг ничего не загрузил")
    return 0


if __name__ == "__main__":
    sys.exit(main())
