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
chmod 755 "$3/applications/InkCommander.app" "$own/inkcommander" "$own/inkcommander-allwinner" "$own/inkcommander-rk3566"
