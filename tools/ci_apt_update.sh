#!/bin/sh
# apt-get update в задачах CI на ubuntu-24.04 — вместо голого «sudo apt-get update».
# В образе раннера GitHub подключён репозиторий Microsoft (packages.microsoft.com). Он временами
# отвечает 403, и apt-get update падает, хотя индексы Ubuntu скачались, — задача рушится на установке
# пакетов (так падали «Linux · ASan + UBSan, фаззинг» и «Linux · linux-clang-debug» 11.12.2026).
# Пакеты Microsoft задачам не нужны: списки с этим репозиторием убираются до обновления.
set -eu
for list in /etc/apt/sources.list.d/*; do
    [ -f "$list" ] || continue
    if grep -q 'packages\.microsoft\.com' "$list"; then
        echo "Убираю репозиторий Microsoft из apt: $list"
        sudo rm -f "$list"
    fi
done
sudo apt-get update
