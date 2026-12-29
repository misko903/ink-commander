// Icons of the screens: bitmaps drawn by tools/make_icons.py, independent of the fonts on the device.
#pragma once
namespace ic {
enum class Icon { None, Up, Folder, Book, File, Card, Back, Next, Copy, Move, Rename, Trash, NewFolder, More, Undo, Tick, Search, Star, On, Off };
// Draws the icon into the square (x, y, size, size); color and background are grays.
void drawIcon(Icon icon, int x, int y, int size, int color, int background = 0xffffff);
// The cover of a book or a picture for the square of w x h; nullptr when there is none. Free it with std::free.
struct Picture;
Picture* loadPicture(const char* path, bool book, int w, int h);
void drawPicture(const Picture* picture, int x, int y, int w, int h);  // in the middle, with a thin frame
void freePicture(Picture* picture);
}  // namespace ic
