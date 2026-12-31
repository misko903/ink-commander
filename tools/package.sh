#!/bin/sh
# Folder with the finished application, to be copied to the storage of the reader:
# tools/package.sh <build for allwinner> <build for rk3566> <target>
set -eu
cd "$(dirname "$0")/.."
own="$3/applications/inkcommander"
mkdir -p "$own"
cp assets/InkCommander.app "$3/applications/InkCommander.app"
cp assets/inkcommander.sh "$own/inkcommander"
cp "$1/inkcommander" "$own/inkcommander-allwinner"
cp "$2/inkcommander" "$own/inkcommander-rk3566"
cp LICENSE assets/icon.bmp assets/icon_f.bmp "$own/"
# The reader lists every file of these types as a book, also from the folder applications.
books=$(find "$3/applications" -type f | grep -iE '\.(txt|epub|pdf|fb2|html?|zip|tar|gz|md|rtf|docx?|mobi|prc|azw3?|djvu?|chm|cb[rz]|tcr|acsm)$' || true)
if [ -n "$books" ]; then
    echo "error: these would be shown among the books: $books" >&2
    exit 1
fi
chmod 755 "$3/applications/InkCommander.app" "$own/inkcommander" "$own/inkcommander-allwinner" "$own/inkcommander-rk3566"
