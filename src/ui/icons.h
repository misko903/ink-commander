// Icons of the screens: bitmaps drawn by tools/make_icons.py, independent of the fonts on the device.
#pragma once
namespace ic {
enum class Icon { None, Up, Folder, Book, File, Card, Back, Next, Copy, Move, Rename, Trash, NewFolder, More, Undo, Tick, Search, Star, On, Off, AsList, AsDetails, AsPictures,
                  Pdf, Text, Web, Image, Music, Archive, Program, Settings, Font };
// Draws the icon into the square (x, y, size, size); color and background are grays.
void drawIcon(Icon icon, int x, int y, int size, int color, int background = 0xffffff);
// Since 6.8 the firmware itself inverts the whole screen in its dark mode, for the programs that allow it. This allows it
// and returns false when the firmware does not know it.
bool followDarkMode();
bool inverted();  // now; drawPicture then draws a negative, so that the picture is seen as it is
const int EVT_INVERTED = 268;  // EVT_SCREEN_INVERSION_MODE_CHANGED, not in the SDK used here

// The cover of a book or a picture for the square of w x h; nullptr when there is none. Free it with std::free.
struct Picture;
Picture* loadPicture(const char* path, bool book, int w, int h);
void drawPicture(Picture* picture, int x, int y, int w, int h);  // in the middle, with a thin frame
void freePicture(Picture* picture);
}  // namespace ic
