// Icons of the screens: bitmaps drawn by tools/make_icons.py, independent of the fonts on the device.
#pragma once
namespace ic {
enum class Icon { None, Up, Folder, Book, File, Card, Back, Next, Copy, Move, Rename, Trash, NewFolder, More, Undo, Tick, Search, Star, On, Off };
// Draws the icon into the square (x, y, size, size); color and background are grays.
void drawIcon(Icon icon, int x, int y, int size, int color, int background = 0xffffff);
}  // namespace ic
