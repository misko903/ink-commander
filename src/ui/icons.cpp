// The bitmaps of tools/make_icons.py,
// scaled to the needed size with area averaging and cached.
#include "icons.h"

#include <dlfcn.h>
#include <inkview.h>

#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>

namespace ic {

namespace {

const int SRC = 128;
const unsigned char DATA[][SRC * SRC] = {
#include "icon_data.inc"
};
const int COUNT = sizeof DATA / sizeof DATA[0];

// Bitmap of w x h pixels from srcW x srcH pixels.
ibitmap* scaled(const unsigned char* src, int srcW, int srcH, int w, int h) {
    auto* b = static_cast<ibitmap*>(std::malloc(sizeof(ibitmap) + static_cast<size_t>(w) * h));
    if (!b) return nullptr;
    b->width = static_cast<unsigned short>(w);
    b->height = static_cast<unsigned short>(h);
    b->depth = 8;
    b->scanline = static_cast<unsigned short>(w);
    // every pixel is the average of the area it covers, with the parts of the pixels at its edges
    auto share = [](int i, double from, double to) { return std::min(to, i + 1.0) - std::max(from, static_cast<double>(i)); };
    for (int y = 0; y < h; ++y) {
        const double y0 = static_cast<double>(y) * srcH / h, y1 = static_cast<double>(y + 1) * srcH / h;
        for (int x = 0; x < w; ++x) {
            const double x0 = static_cast<double>(x) * srcW / w, x1 = static_cast<double>(x + 1) * srcW / w;
            double sum = 0, area = 0;
            for (int sy = static_cast<int>(y0); sy < srcH && sy < y1; ++sy)
                for (int sx = static_cast<int>(x0); sx < srcW && sx < x1; ++sx) {
                    const double part = share(sy, y0, y1) * share(sx, x0, x1);
                    sum += part * src[sy * srcW + sx];
                    area += part;
                }
            b->data[y * w + x] = static_cast<unsigned char>(sum / area + 0.5);
        }
    }
    return b;
}

std::map<std::tuple<int, int, int, int>, ibitmap*> cache;

}  // namespace

void drawIcon(Icon icon, int x, int y, int size, int color, int background) {
    int index = static_cast<int>(icon) - 1;
    if (index < 0 || index >= COUNT || size <= 0) return;
    ibitmap*& b = cache[std::make_tuple(index, size, color, background)];
    if (!b) {
        b = scaled(DATA[index], SRC, SRC, size, size);
        const int dark = color & 0xff, light = background & 0xff;
        for (int i = 0; b && i < size * size; ++i) b->data[i] = static_cast<unsigned char>(dark + b->data[i] * (light - dark) / 255);
    }
    if (b) DrawBitmap(x, y, b);
}

bool followDarkMode() {
    auto allow = reinterpret_cast<void (*)(int)>(dlsym(RTLD_DEFAULT, "IvSetAppCapability"));
    if (!allow || !dlsym(RTLD_DEFAULT, "IvGetScreenModeInversion")) return false;
    allow(1 << 0);  // APP_CAPABILITY_SUPPORT_SCREEN_INVERSION
    return true;
}

bool inverted() {
    static const auto get = reinterpret_cast<bool (*)()>(dlsym(RTLD_DEFAULT, "IvGetScreenModeInversion"));
    return get && get();
}

namespace {
void invert(ibitmap* b) {
    const size_t size = static_cast<size_t>(b->scanline) * b->height;
    const bool alpha = (b->depth & 0xff) == 32;  // the fourth byte is not a color
    for (size_t i = 0; i < size; ++i)
        if (!alpha || i % 4 != 3) b->data[i] = static_cast<unsigned char>(~b->data[i]);
}
}  // namespace

// Really an ibitmap of InkView, hidden so that the header does not need it.
Picture* loadPicture(const char* path, bool book, int w, int h) {
    ibitmap* b;
    const size_t len = std::strlen(path);
    if (book) b = GetBookCover(path, w, h);
    else if (len > 4 && (path[len - 3] | 0x20) == 'p' && (path[len - 2] | 0x20) == 'n') b = LoadPNGStretch(path, w, h, 1, 0);
    else b = LoadJPEG(path, w, h, 100, 100, 1);
    if (b && (!b->width || !b->height)) {
        std::free(b);
        b = nullptr;
    }
    return reinterpret_cast<Picture*>(b);
}

void drawPicture(Picture* picture, int x, int y, int w, int h) {
    ibitmap* b = reinterpret_cast<ibitmap*>(picture);
    const bool negative = inverted();
    int pw = b->width, ph = b->height;
    if (pw > w || ph > h) {  // larger than asked for
        if (pw * h > ph * w) {
            ph = std::max(1, ph * w / pw);
            pw = w;
        } else {
            pw = std::max(1, pw * h / ph);
            ph = h;
        }
    }
    x += (w - pw) / 2;
    y += (h - ph) / 2;
    if (negative) invert(b);
    if (pw == b->width && ph == b->height) DrawBitmap(x, y, b);
    else StretchBitmap(x, y, pw, ph, b, 0);
    if (negative) invert(b);
    DrawRect(x, y, pw, ph, DGRAY);
}

void freePicture(Picture* picture) { std::free(picture); }

}  // namespace ic
