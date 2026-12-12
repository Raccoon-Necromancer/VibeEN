#!/bin/sh
# Образец программы Windows для тестов правки ресурсов PE (editor/tests/data/tiny.exe, план M6d):
# крошечная программа без библиотеки C, со значком (две картинки), сведениями о версии, манифестом,
# строкой и именованным ресурсом — тест проверяет, что сборщик заменяет значок и версию, а прочее
# переносит как есть. Нужны clang, lld-link и llvm-rc (LLVM) и Pillow; программа лежит в репозитории,
# заново её делать не нужно.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/editor/tests/data"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cd "$WORK"

python3 - <<'PY'
from PIL import Image
image = Image.new("RGBA", (32, 32), (200, 40, 40, 255))
image.save("icon.ico", sizes=[(16, 16), (32, 32)])
PY

cat > tiny.c <<'C'
/* Ничего не делает: нужна только оболочка PE с ресурсами. */
static const char* volatile message = "tiny";
int mainCRTStartup(void) { return message[0] == 't' ? 0 : 1; }
C

cat > manifest.xml <<'XML'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="Raccoon.Tiny" version="1.0.0.0"/>
</assembly>
XML

printf 'raccoon' > data.bin

cat > tiny.rc <<'RC'
1 ICON "icon.ico"
1 24 "manifest.xml"
HELLO RCDATA "data.bin"
STRINGTABLE
BEGIN
  1 "Привет"
END
1 VERSIONINFO
FILEVERSION 0,1,0,0
PRODUCTVERSION 0,1,0,0
FILEOS 0x40004
FILETYPE 0x1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "FileDescription", "Tiny"
      VALUE "FileVersion", "0.1.0.0"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC

clang --target=x86_64-pc-windows-msvc -O1 -ffreestanding -fno-stack-protector -c tiny.c -o tiny.obj
llvm-rc /C 65001 /FO tiny.res tiny.rc
lld-link /nologo /entry:mainCRTStartup /subsystem:console /nodefaultlib /dynamicbase /out:tiny.exe tiny.obj tiny.res
mkdir -p "$OUT"
cp tiny.exe "$OUT/tiny.exe"
echo "$OUT/tiny.exe: $(wc -c < tiny.exe) байт"
