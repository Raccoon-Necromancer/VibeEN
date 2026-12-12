#!/bin/sh
# Добавить редактор и плеер Raccoon RPG Forge в меню приложений текущего пользователя (решение 2
# плана M6): значки — в ~/.local/share/icons/hicolor, ярлыки — в ~/.local/share/applications. Ярлыки
# ведут на программы в этой папке: если папку перенести, запустите скрипт снова. Сборщик rccfrg-build —
# консольная программа без ярлыка; его значок (rccfrg-build) ставится в ту же тему значков — для своих ярлыков.
#
#     ./install.sh               установить
#     ./install.sh --uninstall   убрать из меню
#
# Имя ярлыка — идентификатор программы (dev.raccoonforge.editor, dev.raccoonforge.player): по нему
# GNOME на Wayland находит значок окна.
set -eu

DIR=$(cd "$(dirname "$0")" && pwd)
DATA=${XDG_DATA_HOME:-$HOME/.local/share}
APPS="$DATA/applications"
ICONS="$DATA/icons/hicolor"

refresh() {
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$APPS" >/dev/null 2>&1 || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -q -t "$ICONS" >/dev/null 2>&1 || true
    fi
}

if [ "${1:-}" = "--uninstall" ]; then
    for app in editor player; do
        rm -f "$APPS/dev.raccoonforge.$app.desktop"
        rm -f "$ICONS"/*/apps/rccfrg-$app.png
    done
    rm -f "$ICONS"/*/apps/rccfrg-build.png
    refresh
    echo "Raccoon RPG Forge убран из меню приложений."
    exit 0
fi

# Путь папки — в строку замены sed (символы \ & | экранируются).
ESCAPED=$(printf '%s' "$DIR" | sed 's/[\\&|]/\\&/g')
mkdir -p "$APPS"
for app in editor player; do
    if [ ! -x "$DIR/rccfrg-$app" ]; then
        echo "Нет $DIR/rccfrg-$app — скрипт запускается из распакованного архива rccfrg-linux." >&2
        exit 1
    fi
    for icon in "$DIR"/icons/hicolor/*/apps/rccfrg-$app.png; do
        size=$(basename "$(dirname "$(dirname "$icon")")")
        mkdir -p "$ICONS/$size/apps"
        cp "$icon" "$ICONS/$size/apps/rccfrg-$app.png"
    done
    sed "s|@DIR@|$ESCAPED|g" "$DIR/rccfrg-$app.desktop" > "$APPS/dev.raccoonforge.$app.desktop"
    chmod 644 "$APPS/dev.raccoonforge.$app.desktop"
done
for icon in "$DIR"/icons/hicolor/*/apps/rccfrg-build.png; do
    [ -f "$icon" ] || continue
    size=$(basename "$(dirname "$(dirname "$icon")")")
    mkdir -p "$ICONS/$size/apps"
    cp "$icon" "$ICONS/$size/apps/rccfrg-build.png"
done
refresh
echo "Редактор и плеер добавлены в меню приложений (ярлыки — в $APPS)."
