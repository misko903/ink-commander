#!/bin/bash
# The application on a PC, with the folder STORAGE in the place of the storage of the reader.
#   PBSDK=~/sdk/SDK-B288 STORAGE=/tmp/reader tools/simulator/build.sh
#   NACHBAU_FONTS=<folder with Roboto-Regular.ttf, Roboto-Bold.ttf> NACHBAU_LANG=sk NACHBAU_SKRIPT=<script> build/sim
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build
INC=(-isystem "$PBSDK/usr/arm-obreey-linux-gnueabi/sysroot/usr/local/include" $(pkg-config --cflags freetype2))
gcc -w -O1 -g "${INC[@]}" -c tools/simulator/inkview_nachbau.c -o build/nachbau.o
g++ -std=c++14 -O1 -g -Wall -Wextra "${INC[@]}" -Isrc/core -DIC_VERSION='"sim"' -DIC_STORAGE="\"$STORAGE\"" -DIC_CARD="\"${CARD:-$STORAGE-card}\"" \
    src/ui/*.cpp src/core/*.cpp tools/simulator/extras.cpp build/nachbau.o \
    -o build/sim $(pkg-config --libs freetype2) -rdynamic -ldl -lpthread -lm
