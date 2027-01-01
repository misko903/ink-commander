#include "app.h"

#include <inkview.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <sstream>

#include "fsutil.h"
#include "i18n.h"

namespace ic {

namespace {

#ifndef IC_STORAGE  // the simulator on a PC uses another folder
#define IC_STORAGE "/mnt/ext1"
#endif
#ifndef IC_CARD
#define IC_CARD "/mnt/ext2"
#endif
const std::string ROOT = IC_STORAGE;
const std::string CONFIG = ROOT + "/system/config/ink-commander";
// Never .txt or another type of a book: the reader looks for books after a restart and after the cable is unplugged.
const std::string STATE = CONFIG + "/state.cfg";
const std::string LOG = CONFIG + "/ink-commander.log";
const char* const TITLE = "Ink Commander";
const std::string LOADING = CONFIG + "/loading-pictures";  // there only while covers are read
const size_t MAX_COVERS = 72;    // in the memory
const long long MAX_PICTURE = 20LL << 20;
const long MAX_LOG = 256 * 1024;
const size_t MAX_FOUND = 500;
const int MAX_FAVORITES = 6;     // so that the menu fits
const int CHOSEN = 2;           // MenuItem::toggle
const int FULL_EVERY = 12;      // partial updates leave shadows on electronic ink

Ui* ui = nullptr;
ifont *headFont = nullptr, *rowFont = nullptr, *subFont = nullptr;
ifont* barFonts[4] = {};        // from the largest one
std::function<void()> laterFn;
std::function<void(int)> dialogDone;
char typed[256];
std::function<void(const std::string&, bool)> typedDone;  // false: cancelled

void laterTrampoline() {
    auto fn = std::move(laterFn);
    laterFn = nullptr;
    if (fn) fn();
}
// Runs fn from the event loop a moment later, outside of the callbacks of dialogs.
void later(std::function<void()> fn) {
    laterFn = std::move(fn);
    SetHardTimer("ic_later", laterTrampoline, 150);
}
void taskTimer() { ui->pollTask(); }
void bookTimer() { ui->pollBooks(); }
void coverTimer() { ui->pollCovers(); }
void progressTrampoline(int) { ui->cancelTask(); }
void dialogTrampoline(int button) {
    auto fn = std::move(dialogDone);
    dialogDone = nullptr;
    if (fn) later([fn, button] { fn(button); });
}
void typedTrampoline(char* text) {  // nullptr: cancelled
    auto fn = std::move(typedDone);
    typedDone = nullptr;
    const std::string words = text ? text : "";
    const bool confirmed = text != nullptr;
    if (fn) later([fn, words, confirmed] { fn(words, confirmed); });
}
void dialog(int icon, const std::string& text, const char* b1, const char* b2, const char* b3, std::function<void(int)> done) {
    dialogDone = std::move(done);
    if (b3) Dialog3(icon, TITLE, text.c_str(), b1, b2, b3, dialogTrampoline);
    else Dialog(icon, TITLE, text.c_str(), b1, b2, dialogTrampoline);
}
void info(int icon, const std::string& text) { dialog(icon, text, T("close"), nullptr, nullptr, [](int) {}); }
void ask(const std::string& text, std::function<void()> yes) {
    dialog(ICON_QUESTION, text, T("yes"), T("no"), nullptr, [yes](int b) { if (b == 1) yes(); });
}

std::string language;

std::string sizeText(long long bytes) {
    const char* unit = "kB";
    double v = static_cast<double>(bytes) / 1024;
    if (v >= 1000) { v /= 1024; unit = "MB"; }
    if (v >= 1000) { v /= 1024; unit = "GB"; }
    char buf[32];
    std::snprintf(buf, sizeof buf, v >= 100 || (bytes < 1000 * 1024 && v >= 10) ? "%.0f %s" : "%.1f %s", v, unit);
    std::string s = buf;
    if (language != "en")
        for (char& c : s)
            if (c == '.') c = ',';
    return s;
}

// Shortened in the middle, so that the type of the file stays visible. For the font that is set now.
std::string shortened(const std::string& text, int w) {
    if (StringWidth(text.c_str()) <= w) return text;
    size_t dot = text.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || text.size() - dot > 6) dot = text.size();
    const std::string end = "…" + text.substr(dot);
    size_t low = 0, high = dot;  // how many bytes of the beginning fit
    auto whole = [&](size_t n) {  // not in the middle of a letter
        while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80) --n;
        return text.substr(0, n);
    };
    while (low < high) {
        const size_t mid = (low + high + 1) / 2;
        if (StringWidth((whole(mid) + end).c_str()) <= w) low = mid;
        else high = mid - 1;
    }
    return whole(low) + end;
}

std::string dateText(std::time_t t) {
    const char* format = language == "en" ? "%Y-%m-%d" : language == "sk" || language == "cs" ? "%-d. %-m. %Y"
                         : language == "de" || language == "pl" ? "%d.%m.%Y" : "%d/%m/%Y";
    char buf[32];
    std::strftime(buf, sizeof buf, format, std::localtime(&t));
    return buf;
}

// Folder of the memory card, "" when there is none: the mount point is then a part of the system.
std::string cardRoot() {
    struct stat card, parent;
    const std::string path = IC_CARD;
    return stat(path.c_str(), &card) == 0 && stat((path + "/..").c_str(), &parent) == 0 && card.st_dev != parent.st_dev ? path : "";
}
std::vector<std::string> storages() {
    std::vector<std::string> out = {ROOT};
    if (!cardRoot().empty()) out.push_back(cardRoot());
    return out;
}

Icon iconOf(const std::string& name, bool dir) {
    if (dir) return Icon::Folder;
    switch (kindOf(name)) {
        case Kind::Book: return Icon::Book;
        case Kind::Pdf: return Icon::Pdf;
        case Kind::Text: return Icon::Text;
        case Kind::Web: return Icon::Web;
        case Kind::Picture: return Icon::Image;
        case Kind::Music: return Icon::Music;
        case Kind::Archive: return Icon::Archive;
        case Kind::Program: return Icon::Program;
        case Kind::Settings: return Icon::Settings;
        case Kind::Font: return Icon::Font;
        default: return Icon::File;
    }
}

void roundFrame(int x, int y, int w, int h, int r, int line, int color) {
    auto part = [](double d) { return std::max(0.0, std::min(1.0, d + 0.5)); };  // of the pixel inside the circle
    FillArea(x + r, y, w - 2 * r, line, color);
    FillArea(x + r, y + h - line, w - 2 * r, line, color);
    FillArea(x, y + r, line, h - 2 * r, color);
    FillArea(x + w - line, y + r, line, h - 2 * r, color);
    for (int i = 0; i < r; ++i)
        for (int j = 0; j < r; ++j) {
            const double dx = r - j - 0.5, dy = r - i - 0.5, d = std::sqrt(dx * dx + dy * dy), ink = part(r - d) - part(r - line - d);
            if (ink <= 0) continue;
            const int gray = static_cast<int>(255 * (1 - ink) + (color & 0xff) * ink) * 0x010101;
            FillArea(x + j, y + i, 1, 1, gray);
            FillArea(x + w - 1 - j, y + i, 1, 1, gray);
            FillArea(x + j, y + h - 1 - i, 1, 1, gray);
            FillArea(x + w - 1 - j, y + h - 1 - i, 1, 1, gray);
        }
}

void frame(int x, int y, int w, int h, int line, int color) {
    FillArea(x, y, w, line, color);
    FillArea(x, y + h - line, w, line, color);
    FillArea(x, y, line, h, color);
    FillArea(x + w - line, y, line, h, color);
}

}  // namespace

void appLog(const char* fmt, ...) {
    static FILE* f = nullptr;
    if (!f) {
        mk::makeDirs(CONFIG);
        struct stat st;
        const bool big = stat(LOG.c_str(), &st) == 0 && st.st_size > MAX_LOG;
        f = std::fopen(LOG.c_str(), big ? "w" : "a");
        if (!f) return;
    }
    const std::time_t t = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
    std::fprintf(f, "[%s] ", stamp);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fputc('\n', f);
    std::fflush(f);
}

Ui::Ui() : files_(storages(), CONFIG + "/unfinished") { ui = this; }

int Ui::onEvent(int type, int par1, int par2) {
    switch (type) {
        case EVT_INIT: {
            const char* code = currentLang();
            language = setLang(code ? code : "en");
            firstOrientation_ = GetOrientation();
            SetPanelType(PANEL_ENABLED);
            const std::string oldState = CONFIG + "/state.txt", oldLog = CONFIG + "/log.txt";  // up to 0.5.0
            if (exists(STATE)) unlink(oldState.c_str());
            else std::rename(oldState.c_str(), STATE.c_str());
            unlink(oldLog.c_str());
            const bool dark = followDarkMode();
            loadState();
            appLog("start %s, %s, dark mode %s, reader %s, firmware %s, orientation %d", IC_VERSION, language.c_str(),
                   !dark ? "unknown" : inverted() ? "on" : "off", GetDeviceModel(),
                   GetSoftwareVersion(), firstOrientation_);
            files_.cleanUp();
            if (exists(LOADING)) {  // a broken book has ended the program: the next start must not try it again
                appLog("the pictures were not finished, back to the list");
                for (Panel& p : panels_)
                    if (p.style == Style::Pictures) p.style = Style::List;
                unlink(LOADING.c_str());
            }
            break;
        }
        case EVT_HIDE:
            hidden_ = true;
            break;
        case EVT_SHOW:
            hidden_ = false;
            if (task_) break;
            turnScreen();
            layout();
            loadAll();
            draw();
            break;
        case EVT_INVERTED:  // switched in the panel of the reader, which inverts the rest itself
            appLog("dark mode %s", inverted() ? "on" : "off");
            if (hidden_ || task_) break;
            if (dialogDone || typedDone) FullUpdate();  // a drawing would cover them
            else draw();
            break;
        case EVT_POINTERDOWN:
            held_ = false;
            break;
        case EVT_POINTERLONG:
            if (task_ || held_) break;
            held_ = true;
            longTap(par1, par2);
            break;
        case EVT_POINTERUP:
            if (!task_ && !held_) tap(par1, par2);
            held_ = false;
            break;
        case EVT_KEYPRESS:
            if (task_) {
                if (par1 == IV_KEY_BACK) cancelTask();
            } else {
                key(par1);
            }
            break;
        case EVT_EXIT:
            if (task_) {  // a copy stops and cleans up after itself
                task_->progress.cancel = true;
                if (thread_.joinable()) thread_.join();
            }
            saveState();
            unlink(LOADING.c_str());
            SetOrientation(firstOrientation_);
            appLog("exit");
            break;
        default:
            break;
    }
    return 0;
}

// --- drawing --------------------------------------------------------------------------------

void Ui::turnScreen() {
    const int wanted = view_ == View::Beside ? (turned_ ? 2 : 1) : turned_ ? 3 : 0;  // 90 or 270 degrees, upright 180 or 0
    if (GetOrientation() != wanted) SetOrientation(wanted);
}

void Ui::layout() {
    width_ = ScreenWidth();
    height_ = ScreenHeight() - PanelHeight();
    const int side = std::max(width_, ScreenHeight());
    if (!headFont) {
        char* bold = iv_get_default_font(FONT_BOLD);
        char* plain = iv_get_default_font(FONT_STD);
        headFont = OpenFont(bold, side / 38, 1);
        rowFont = OpenFont(plain, side / 38, 1);
        subFont = OpenFont(plain, side / 50, 1);
        for (int i = 0; i < 4; ++i) barFonts[i] = OpenFont(plain, side / (50 + 5 * i), 1);
    }
    margin_ = side / 60;
    headH_ = side / 19;
    footH_ = side / 25;
    barH_ = side / 14;
    const int room = area(0).h - headH_ - footH_;
    rowH_ = room / std::max(1, room / (side / 18));
    listPage_ = std::max(1, (height_ - headH_ - footH_ - barH_) / rowH_);
}

Ui::Area Ui::area(int index) const {
    const int h = height_ - barH_;
    if (view_ == View::Single) return {0, 0, width_, h};
    if (view_ == View::Above) return {0, index ? h / 2 + 3 : 0, width_, index ? h - h / 2 - 3 : h / 2};
    return {index ? width_ / 2 + 2 : 0, 0, index ? width_ - width_ / 2 - 2 : width_ / 2 - 1, h};
}

Ui::Area Ui::headArea(int index) const {
    Area a = area(index);
    a.h = headH_;
    if (view_ == View::Single) {
        a.x = index ? width_ / 2 + 2 : 0;
        a.w = index ? width_ - a.x : width_ / 2 - 1;
    }
    return a;
}

Ui::Area Ui::styleArea(int index) const {
    const Area a = headArea(index);
    if (panels_[index].path.empty()) return {a.x + a.w, a.y, 0, 0};
    const int star = headH_ * 11 / 10;  // what is left for the star
    return {a.x + a.w - star - headH_, a.y, headH_, headH_};
}

Ui::Grid Ui::grid(int index) const {
    const Panel& p = panels_[index];
    const Area a = area(index);
    const int room = a.h - headH_ - footH_, side = std::max(width_, height_);
    if (p.path.empty() || p.style == Style::List) return {1, std::max(1, room / rowH_), a.w, rowH_};
    if (p.style == Style::Details) {
        const int lines = std::max(1, room / (side / 26));
        return {1, lines, a.w, room / lines};
    }
    const int columns = std::max(2, (a.w + side / 16) / (side / 8)), lines = std::max(1, (room + side / 11) / (side * 2 / 11));
    return {columns, lines, a.w / columns, room / lines};
}

Ui::Area Ui::cell(int index, int row) const {
    const Area a = area(index);
    const Grid g = grid(index);
    const int i = row - panels_[index].page * g.count();
    return {a.x + i % g.columns * g.w, a.y + headH_ + i / g.columns * g.h, g.w, g.h};
}

int Ui::rowAt(int index, int x, int y) const {
    const Area a = area(index);
    const Grid g = grid(index);
    const int column = (x - a.x) / g.w, line = (y - a.y - headH_) / g.h;
    if (x < a.x || y < a.y + headH_ || column >= g.columns || line >= g.lines) return -1;
    const int row = panels_[index].page * g.count() + line * g.columns + column;
    return row < rowCount(panels_[index]) ? row : -1;
}

int Ui::panelAt(int x, int y) const {
    if (view_ == View::Above) return y > (height_ - barH_) / 2 ? 1 : 0;
    if (view_ == View::Single && y >= headH_) return active_;
    return x > width_ / 2 ? 1 : 0;
}

void Ui::drawBorder() {
    const int h = height_ - barH_;
    if (view_ == View::Above) FillArea(0, h / 2, width_, 3, BLACK);
    else FillArea(width_ / 2 - 1, 0, 3, view_ == View::Single ? headH_ : h, BLACK);
}

void Ui::draw(bool full) {
    ClearScreen();
    if (screen_ == Screen::Trash) drawTrash();
    else if (screen_ == Screen::Found) drawFound();
    else if (screen_ == Screen::Usage) drawUsage();
    else if (screen_ == Screen::Names) drawNames();
    else {
        for (int i : {0, 1}) drawPanel(i);
        drawBorder();
    }
    drawBar();
    if (menuOpen_) drawMenu();
    DrawPanel(nullptr, "", nullptr, -1);
    if (full) {
        updates_ = 0;
        FullUpdate();
    } else {
        refresh(0, 0, width_, height_);
    }
}

void Ui::refresh(int x, int y, int w, int h) {
    if (++updates_ >= FULL_EVERY) {
        updates_ = 0;
        FullUpdate();
    } else {
        PartialUpdate(x, y, w, h);
    }
}

std::string Ui::title(const std::string& path) const {
    if (path.empty()) return T("readers");
    const std::string root = files_.rootOf(path);
    const std::string name = root == ROOT ? T("storage") : T("card");
    if (path.size() <= root.size() + 1) return name;
    std::string out = path.substr(root.size() + 1);
    for (size_t i = 0; (i = out.find('/', i)) != std::string::npos; i += 3) out.replace(i, 1, " / ");
    return root == ROOT ? out : name + " / " + out;
}

std::string Ui::fitting(const std::string& text, int w) const {
    std::string s = text;
    while (StringWidth(s.c_str()) > w) {
        const size_t cut = s.find(" / ", s.compare(0, 3, "…") == 0 ? 6 : 0);
        if (cut == std::string::npos) break;  // the last folder alone: shortened by DOTS
        s = "…" + s.substr(cut);
    }
    return s;
}

void Ui::drawHead(int x, int y, int w, Icon icon, const std::string& text, bool black) {
    const int s = headH_ * 11 / 20, color = black ? WHITE : BLACK, inside = black ? BLACK : WHITE;
    FillArea(x, y, w, headH_, inside);
    if (!black) FillArea(x, y + headH_ - 3, w, 3, BLACK);
    drawIcon(icon, x + margin_, y + (headH_ - s) / 2, s, color, inside);
    SetFont(headFont, color);
    const int tx = x + margin_ * 2 + s, tw = w - margin_ * 3 - s;
    DrawTextRect(tx, y, tw, headH_ - 3, shortened(fitting(text, tw), tw).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
}

void Ui::drawBox(int x, int y, int size, bool on) {
    FillArea(x, y, size, size, on ? BLACK : WHITE);
    if (on) drawIcon(Icon::Tick, x + size / 8, y + size / 8, size * 3 / 4, WHITE, BLACK);
    else frame(x, y, size, size, 3, BLACK);
}

void Ui::drawCell(int index, int row) {
    const Panel& p = panels_[index];
    const Area c = cell(index, row);
    FillArea(c.x, c.y, c.w, c.h, WHITE);
    if (p.path.empty() || p.style == Style::List) drawRow(c.x, c.w, c.y, rowView(p, row));
    else if (p.style == Style::Details) drawDetails(c, p, row);
    else drawTile(index, c, row);
}

void Ui::drawDetails(const Area& a, const Panel& p, int row) {
    const bool up = hasUp(p) && row == 0;
    const Entry e = up ? Entry() : p.entries[row - (hasUp(p) ? 1 : 0)];
    const int s = a.h * 3 / 5, box = a.h * 3 / 5, x = a.x + margin_ + s + margin_ / 2;
    drawIcon(up ? Icon::Up : iconOf(e.name, e.dir), a.x + margin_, a.y + (a.h - s) / 2, s, BLACK);
    int right = a.x + a.w - margin_;
    if (!up) {
        right -= box;
        drawBox(right, a.y + (a.h - box) / 2, box, p.marked.count(e.name) > 0);
        right -= margin_ / 2;
        SetFont(barFonts[2], DGRAY);
        const int dateW = StringWidth("28. 12. 2028") + margin_ / 2, sizeW = StringWidth("888 MB") + margin_ / 2;
        DrawTextRect(right - dateW, a.y, dateW, a.h, dateText(e.mtime).c_str(), ALIGN_RIGHT | VALIGN_MIDDLE);
        right -= dateW;
        if (!e.dir) DrawTextRect(right - sizeW, a.y, sizeW, a.h, sizeText(e.size).c_str(), ALIGN_RIGHT | VALIGN_MIDDLE);
        right -= sizeW + margin_ / 3;
    }
    SetFont(subFont, BLACK);
    DrawTextRect(x, a.y, right - x, a.h, shortened(up ? ".." : e.name, right - x).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    FillArea(a.x, a.y + a.h - 1, a.w, 1, LGRAY);
}

std::string Ui::coverKey(const std::string& path, const Entry& e, int w, int h) const {
    return path + "|" + std::to_string(e.mtime) + "|" + std::to_string(w) + "x" + std::to_string(h);
}

void Ui::drawTile(int index, const Area& a, int row) {
    const Panel& p = panels_[index];
    const bool up = hasUp(p) && row == 0;
    const Entry e = up ? Entry() : p.entries[row - (hasUp(p) ? 1 : 0)];
    SetFont(barFonts[2], BLACK);
    const int gap = margin_ / 3, line = rowH_ * 7 / 20, w = a.w - 2 * gap, h = a.h - 2 * line - 2 * gap, y = a.y + a.h - 2 * line - gap / 2;
    Picture* picture = nullptr;
    if (!e.dir && (isBook(e.name) || (isPicture(e.name) && e.size <= MAX_PICTURE))) {
        const auto it = covers_.find(coverKey(joinPath(p.path, e.name), e, w, h));
        if (it == covers_.end()) {
            waiting_.push_back({index, row, e.name});
        } else {
            it->second.used = ++coverClock_;
            picture = it->second.picture;
        }
    }
    if (picture) {
        drawPicture(picture, a.x + gap, a.y + gap, w, h);
    } else {
        const int s = std::min(w, h) * 3 / 5;
        drawIcon(up ? Icon::Up : iconOf(e.name, e.dir), a.x + (a.w - s) / 2, a.y + gap + (h - s) / 2, s, BLACK);
    }
    // two lines, divided between words when it is possible
    std::string first = up ? ".." : e.name, second;
    if (StringWidth(first.c_str()) > w) {
        size_t cut = 0, space = 0;
        for (size_t i = 1; i < first.size(); ++i) {
            if ((static_cast<unsigned char>(first[i]) & 0xc0) == 0x80) continue;
            if (StringWidth(first.substr(0, i).c_str()) > w) break;
            cut = i;
            if (first[i] == ' ') space = i;
        }
        if (space > cut / 2) cut = space;
        second = first.substr(cut);
        first = first.substr(0, cut);
        second.erase(0, second.find_first_not_of(' '));
    }
    SetFont(barFonts[2], BLACK);
    DrawTextRect(a.x + gap, y, w, line, first.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
    if (!second.empty()) DrawTextRect(a.x + gap, y + line, w, line, shortened(second, w).c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
    const int box = rowH_ / 2;
    if (!up) drawBox(a.x + a.w - gap - box, a.y + gap, box, p.marked.count(e.name) > 0);
}

void Ui::coversPaused() {
    coversLoaded_ = 0;
    unlink(LOADING.c_str());
}

// Covers take long, so the page is shown with icons first. One is loaded at a time, a touch can come in between.
void Ui::coverStep() {
    if (waiting_.empty() || task_ || menuOpen_ || inList() || hidden_) return coversPaused();  // all of them end with a new drawing
    if (dialogDone || typedDone) {  // these do not
        coversPaused();
        return SetHardTimer("ic_covers", coverTimer, 500);
    }
    if (!coversLoaded_) {
        mk::writeFileAtomic(LOADING, "");
        coverShown_ = std::time(nullptr);
    }
    const Waiting next = waiting_.front();
    waiting_.erase(waiting_.begin());
    const Panel& p = panels_[next.index];
    const int i = next.row - (hasUp(p) ? 1 : 0);
    const bool here = visible(next.index) && p.style == Style::Pictures && next.row / perPage(next.index) == p.page && i >= 0 &&
                      i < static_cast<int>(p.entries.size()) && p.entries[i].name == next.name;
    if (here) {
        const Entry& e = p.entries[i];
        const Area a = cell(next.index, next.row);
        const int gap = margin_ / 3, w = a.w - 2 * gap, h = a.h - 2 * (rowH_ * 7 / 20) - 2 * gap;  // as in drawTile
        const std::string path = joinPath(p.path, e.name);
        while (covers_.size() >= MAX_COVERS) {
            auto oldest = covers_.begin();
            for (auto it = covers_.begin(); it != covers_.end(); ++it)
                if (it->second.used < oldest->second.used) oldest = it;
            freePicture(oldest->second.picture);
            covers_.erase(oldest);
        }
        Cover& c = covers_[coverKey(path, e, w, h)];
        if (!c.picture) c.picture = loadPicture(path.c_str(), isBook(e.name), w, h);
        c.used = ++coverClock_;
        ++coversLoaded_;
        if (c.picture) {
            drawCell(next.index, next.row);
            coverPanels_.insert(next.index);
        }
    }
    const std::time_t now = std::time(nullptr);
    if (waiting_.empty() || now - coverShown_ >= 2) {  // not after each one, the display is slow
        for (int panel : coverPanels_) refresh(area(panel).x, area(panel).y + headH_, area(panel).w, area(panel).h - headH_ - footH_);
        coverPanels_.clear();
        coverShown_ = now;
    }
    if (waiting_.empty()) {
        appLog("covers: %d", coversLoaded_);
        coversPaused();
    } else {
        SetHardTimer("ic_covers", coverTimer, 20);
    }
}

void Ui::drawRow(int x, int w, int y, const RowView& row) {
    const int s = rowH_ * 3 / 5, box = rowH_ / 2;
    drawIcon(row.icon, x + margin_, y + (rowH_ - s) / 2, s, BLACK);
    const int tx = x + margin_ * 3 / 2 + s;
    const int tw = x + w - tx - margin_ - (row.check >= 0 ? box + margin_ / 2 : 0);
    SetFont(rowFont, BLACK);
    if (row.subtitle.empty()) {
        DrawTextRect(tx, y, tw, rowH_, shortened(row.title, tw).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    } else {
        DrawTextRect(tx, y + rowH_ / 20, tw, rowH_ * 11 / 20, shortened(row.title, tw).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        SetFont(subFont, DGRAY);
        DrawTextRect(tx, y + rowH_ * 11 / 20, tw, rowH_ * 8 / 20, shortened(row.subtitle, tw).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    }
    if (row.check >= 0) drawBox(x + w - margin_ - box, y + (rowH_ - box) / 2, box, row.check);
    FillArea(x, y + rowH_ - 1, w, 1, LGRAY);
}

bool Ui::hasUp(const Panel& p) const {
    if (p.path.empty()) return false;
    return p.path != files_.rootOf(p.path) || files_.roots().size() > 1;
}

Ui::RowView Ui::rowView(const Panel& p, int row) {
    if (hasUp(p) && row-- == 0) return {Icon::Up, "..", "", -1};
    const Entry& e = p.entries[row];
    if (p.path.empty()) return {row ? Icon::Card : Icon::Folder, T(row ? "card" : "storage"), Tf("free", sizeText(freeSpace(e.name)).c_str()), -1};
    std::string sub;
    if (e.dir) {
        const std::string path = joinPath(p.path, e.name);
        auto it = counts_.find(path);
        if (it == counts_.end()) it = counts_.insert({path, files_.count(path, everything_)}).first;
        sub = Tf("items", it->second);
    } else {
        sub = sizeText(e.size) + " · " + dateText(e.mtime);
    }
    return {iconOf(e.name, e.dir), e.name, sub, p.marked.count(e.name) ? 1 : 0};
}

void Ui::drawPager(int x, int w, int bottom, int page, int count) {
    if (count < 2) return;
    const int y = bottom - footH_, s = footH_ / 2, area = w * 2 / 5, left = x + w - area;
    drawIcon(Icon::Back, left, y + (footH_ - s) / 2, s, page ? BLACK : LGRAY);
    drawIcon(Icon::Next, x + w - margin_ - s, y + (footH_ - s) / 2, s, page + 1 < count ? BLACK : LGRAY);
    SetFont(subFont, BLACK);
    DrawTextRect(left + s, y, area - margin_ - 2 * s, footH_, (std::to_string(page + 1) + " / " + std::to_string(count)).c_str(),
                 ALIGN_CENTER | VALIGN_MIDDLE);
}

void Ui::drawPanelFoot(int index) {
    const Panel& p = panels_[index];
    const Area a = area(index);
    const int x = a.x, w = a.w, y = a.y + a.h - footH_, count = pages(rowCount(p), perPage(index));
    FillArea(x, y, w, footH_, WHITE);
    FillArea(x, y, w, 3, BLACK);
    std::string text;
    if (!p.marked.empty()) {
        long long bytes = 0;
        bool folders = false;
        for (const Entry& e : p.entries)
            if (p.marked.count(e.name)) {
                bytes += e.size;
                folders = folders || e.dir;
            }
        // the size of folders is not counted here, it could take long
        text = folders ? Tf("marked_n", static_cast<int>(p.marked.size())) : Tf("marked", static_cast<int>(p.marked.size()), sizeText(bytes).c_str());
    } else if (!p.path.empty()) {
        const long long bytes = freeSpace(p.path);
        if (bytes >= 0) text = Tf("free", sizeText(bytes).c_str());
    }
    SetFont(subFont, BLACK);
    DrawTextRect(x + margin_, y + 3, w * (count > 1 ? 3 : 5) / 5 - 2 * margin_, footH_ - 3, text.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    drawPager(x, w, a.y + a.h, p.page, count);
}

void Ui::drawPanelHead(int index) {
    const Panel& p = panels_[index];
    const Area a = headArea(index);
    const bool black = index == active_;
    const Icon icon = p.path.size() && files_.rootOf(p.path) != ROOT ? Icon::Card : Icon::Folder;
    FillArea(a.x, a.y, a.w, headH_, black ? BLACK : WHITE);
    const Area button = styleArea(index);
    drawHead(a.x, a.y, button.w ? button.x - a.x + margin_ / 2 : a.w - headH_ + margin_ / 2, icon, title(p.path), black);
    if (!black) FillArea(a.x, a.y + headH_ - 3, a.w, 3, BLACK);
    const int star = headH_ * 11 / 20;
    drawIcon(Icon::Star, a.x + a.w - margin_ - star, a.y + (headH_ - star) / 2, star, black ? WHITE : BLACK, black ? BLACK : WHITE);
    if (button.w)
        drawIcon(p.style == Style::List ? Icon::AsList : p.style == Style::Details ? Icon::AsDetails : Icon::AsPictures,
                 button.x + (button.w - star) / 2, a.y + (headH_ - star) / 2, star, black ? WHITE : BLACK, black ? BLACK : WHITE);
}

void Ui::drawPanel(int index) {
    if (!visible(index)) return drawPanelHead(index);
    Panel& p = panels_[index];
    const Area a = area(index);
    const int top = a.y + headH_, count = rowCount(p), n = perPage(index);
    p.page = std::max(0, std::min(p.page, pages(count, n) - 1));
    waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [index](const Waiting& w) { return w.index == index; }), waiting_.end());
    FillArea(a.x, top, a.w, a.h - headH_, WHITE);
    drawPanelHead(index);
    for (int row = p.page * n; row < count && row < (p.page + 1) * n; ++row) drawCell(index, row);
    if (!waiting_.empty()) SetHardTimer("ic_covers", coverTimer, 100);
    if (p.entries.empty()) {
        SetFont(rowFont, DGRAY);
        DrawTextRect(a.x, top + rowH_, a.w, rowH_, T("empty"), ALIGN_CENTER | VALIGN_MIDDLE);
    }
    drawPanelFoot(index);
}

void Ui::drawBar() {
    bar_.clear();
    auto when = [](bool can, std::function<void()> fn) { return can ? fn : std::function<void()>(); };
    if (screen_ == Screen::Trash) {
        bar_ = {{Icon::Undo, "restore", when(!trashMarked_.empty(), [this] { trashAction(false, false); })},
                {Icon::Trash, "erase", when(!trashMarked_.empty(), [this] { trashAction(true, false); })},
                {Icon::Trash, "empty_trash", when(!trash_.empty(), [this] { trashAction(true, true); })},
                {Icon::Back, "back", [this] { back(); }}};
    } else if (screen_ == Screen::Found) {
        bar_ = {{Icon::Search, "search_new", [this] { search(); }}, {Icon::Back, "back", [this] { back(); }}};
    } else if (screen_ == Screen::Usage) {
        bar_ = {{Icon::Folder, "to_panel", [this] {
                     screen_ = Screen::Panels;
                     place(active_, usagePath_, "");
                     draw(false);
                 }},
                {Icon::Back, "close", [this] {
                     screen_ = Screen::Panels;
                     draw(false);
                 }}};
    } else if (screen_ == Screen::Names) {
        bool any = false;
        for (const Renaming& n : names_) any = any || n.on;
        bar_ = {{Icon::Rename, "rename", when(any, [this] { applyNames(); })}, {Icon::Back, "back", [this] { back(); }}};
    } else {
        const Panel &p = panels_[active_], &other = panels_[1 - active_];
        const bool some = !p.marked.empty();
        bool can = some;  // change all that is marked
        for (const std::string& n : p.marked) can = can && files_.canChange(joinPath(p.path, n));
        const bool target = files_.canWriteTo(other.path);
        bar_ = {{Icon::Copy, "copy", when(some && target, [this] { transfer(false); })},
                {Icon::Move, "move", when(can && target, [this] { transfer(true); })},
                {Icon::Rename, "rename", when(can, [this] {
                     if (panels_[active_].marked.size() == 1) rename(*panels_[active_].marked.begin());
                     else bulkMenu();
                 })},
                {Icon::Trash, "delete", when(can, [this] { removeMarked(); })},
                {Icon::NewFolder, "folder_plus", when(files_.canWriteTo(p.path), [this] { newFolder(); })},
                {Icon::Search, "search", [this] { search(); }},
                {Icon::More, "more", [this] { moreMenu(); }}};
    }
    // All of the same size, the icon above the text. The font gets smaller until the longest text fits.
    const int y = height_ - barH_, n = static_cast<int>(bar_.size()), gap = margin_ / 3;
    const int cell = std::min(width_ / n, width_ / 4), first = (width_ - cell * n) / 2, w = cell - gap, h = barH_ - 3 - 2 * gap;
    ifont* barFont = nullptr;
    for (ifont* f : barFonts) {
        SetFont(barFont = f, BLACK);
        int longest = 0;
        for (const Button& b : bar_) longest = std::max(longest, StringWidth(T(b.key)));
        if (longest <= w - 2 * gap) break;
    }
    FillArea(0, y, width_, barH_, WHITE);
    FillArea(0, y, width_, 3, BLACK);
    const int icon = h * 9 / 20, text = h * 8 / 20, top = y + 3 + gap;
    for (int i = 0; i < n; ++i) {
        Button& b = bar_[i];
        const int color = b.action ? BLACK : LGRAY;
        b.x = first + i * cell;
        b.w = cell;
        const int x = b.x + gap / 2;
        roundFrame(x, top, w, h, margin_ / 2, 2, color);
        drawIcon(b.icon, x + (w - icon) / 2, top + h / 15, icon, color);
        SetFont(barFont, color);
        DrawTextRect(x + 3, top + h - text - h / 20, w - 6, text, T(b.key), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
    }
}

void Ui::drawList(const std::string& name, int count, const std::function<RowView(int)>& row, const char* none,
                  const std::string& foot) {
    const int n = pages(count, listPage_);
    listPageNow_ = std::max(0, std::min(listPageNow_, n - 1));
    drawHead(0, 0, width_, Icon::Back, name, false);
    for (int i = 0; i < listPage_ && listPageNow_ * listPage_ + i < count; ++i)
        drawRow(0, width_, headH_ + i * rowH_, row(listPageNow_ * listPage_ + i));
    if (!count) {
        SetFont(rowFont, DGRAY);
        DrawTextRect(0, headH_ + rowH_, width_, rowH_, T(none), ALIGN_CENTER | VALIGN_MIDDLE);
    }
    const int y = height_ - barH_ - footH_;
    FillArea(0, y, width_, 3, BLACK);
    SetFont(subFont, BLACK);
    DrawTextRect(margin_, y + 3, width_ / 2, footH_ - 3, foot.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    drawPager(width_ / 2, width_ - width_ / 2, height_ - barH_, listPageNow_, n);
}

void Ui::drawTrash() {
    drawList(T("trash"), listCount(), [this](int i) -> RowView {
        const Trashed& t = trash_[i];
        return {iconOf(t.name, t.dir), t.name,
                dateText(t.when) + " · " + title(parentOf(joinPath(t.root, t.original))), trashMarked_.count(t.root + t.id) ? 1 : 0};
    }, "trash_is_empty", Tf("marked_n", static_cast<int>(trashMarked_.size())));
}

void Ui::drawFound() {
    drawList(Tf("found", words_.c_str()), listCount(), [this](int i) -> RowView {
        const Entry& e = found_[i].entry;
        return {iconOf(e.name, e.dir), e.name,
                (e.dir ? "" : sizeText(e.size) + " · ") + title(found_[i].dir), -1};
    }, "nothing_found", Tf("items", listCount()) + (foundMore_ ? "+" : ""));
}

void Ui::drawUsage() {
    const long long all = sizes_[usagePath_];
    drawList(title(usagePath_) + " · " + sizeText(all), listCount(), [this, all](int i) -> RowView {
        const Entry& e = usage_[i];
        const long long percent = all > 0 ? e.size * 100 / all : 0;
        return {iconOf(e.name, e.dir), e.name,
                sizeText(e.size) + " · " + (percent ? "" : "< ") + std::to_string(std::max(1LL, percent)) + " %", -1};
    }, "empty", Tf("free", sizeText(freeSpace(usagePath_)).c_str()));
}

void Ui::drawNames() {
    drawList(T("bulk_preview"), listCount(), [this](int i) -> RowView {
        const Renaming& n = names_[i];
        return {Icon::Rename, n.to, n.from, n.on ? 1 : 0};
    }, "empty", Tf("items", listCount()) + (unchanged_ ? " · " + Tf("unchanged", unchanged_) : ""));
}

void Ui::openMenu(const std::string& name, std::vector<MenuItem> items) {
    menuTitle_ = name;
    menu_ = std::move(items);
    menuOpen_ = true;
    draw(false);
}

void Ui::drawMenu() {
    const int rows = static_cast<int>(menu_.size()) + 1, h = rows * rowH_ + 6;
    menuW_ = width_ > height_ ? width_ * 11 / 20 : width_ * 4 / 5;
    menuX_ = (width_ - menuW_) / 2;
    menuY_ = std::max(0, (height_ - h) / 2);
    FillArea(menuX_, menuY_, menuW_, h, WHITE);
    frame(menuX_, menuY_, menuW_, h, 4, BLACK);
    SetFont(headFont, BLACK);
    DrawTextRect(menuX_ + margin_, menuY_ + 4, menuW_ - 2 * margin_, rowH_ - 4, shortened(menuTitle_, menuW_ - 2 * margin_).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    FillArea(menuX_, menuY_ + rowH_, menuW_, 3, BLACK);
    for (size_t i = 0; i < menu_.size(); ++i) {
        const int y = menuY_ + static_cast<int>(i + 1) * rowH_ + 3, size = rowH_ * 6 / 7;
        SetFont(rowFont, BLACK);
        DrawTextRect(menuX_ + margin_ * 2, y, menuW_ - margin_ * 4 - (menu_[i].toggle >= 0 ? size : 0), rowH_, fitting(menu_[i].text, menuW_ - margin_ * 4).c_str(),
                     ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        if (menu_[i].toggle >= 0)
            drawIcon(menu_[i].toggle == CHOSEN ? Icon::Tick : menu_[i].toggle ? Icon::On : Icon::Off, menuX_ + menuW_ - margin_ * 2 - size,
                     y + (rowH_ - size) / 2, size, BLACK);
        if (i + 1 < menu_.size()) FillArea(menuX_ + margin_, y + rowH_ - 1, menuW_ - 2 * margin_, 1, LGRAY);
    }
}

// --- moving around --------------------------------------------------------------------------

void Ui::load(Panel& p) {
    p.entries.clear();
    if (!p.path.empty()) {
        // the folder may have gone, with the card or by a computer
        bool ok = false;
        if (files_.rootOf(p.path).empty()) p.path = ROOT;
        for (;;) {
            p.entries = files_.list(p.path, everything_, ok);
            if (ok || p.path == files_.rootOf(p.path)) break;
            p.path = parentOf(p.path);
        }
        if (p.sort != Sort::Name) sortEntries(p.entries, p.sort);
    } else if (files_.roots().size() > 1) {
        for (const std::string& r : files_.roots()) {
            Entry e;
            e.name = r;
            e.dir = true;
            p.entries.push_back(e);
        }
    } else {
        p.path = ROOT;
        return load(p);
    }
    std::set<std::string> still;
    for (const Entry& e : p.entries)
        if (p.marked.count(e.name)) still.insert(e.name);
    p.marked.swap(still);
}

void Ui::loadAll() {
    counts_.clear();
    for (Panel& p : panels_) load(p);
    if (screen_ == Screen::Trash) trash_ = files_.trash();
    if (screen_ == Screen::Found)
        found_.erase(std::remove_if(found_.begin(), found_.end(), [](const Found& f) { return !exists(joinPath(f.dir, f.entry.name)); }),
                     found_.end());
}

void Ui::place(int index, const std::string& path, const std::string& show) {
    Panel& p = panels_[index];
    active_ = index;
    p.path = path;
    p.marked.clear();
    p.page = 0;
    load(p);
    for (int i = 0; i < static_cast<int>(p.entries.size()); ++i)
        if (p.entries[i].name == show) p.page = (i + (hasUp(p) ? 1 : 0)) / perPage(index);
}

void Ui::go(int index, const std::string& path, const std::string& show) {
    const bool switched = active_ != index;
    place(index, path, show);
    drawPanel(index);
    if (switched) drawPanel(1 - index);
    drawBorder();
    drawBar();
    refresh(0, 0, width_, height_);
}

void Ui::goUp(int index) {
    const std::string path = panels_[index].path;
    if (!hasUp(panels_[index])) return;
    if (path == files_.rootOf(path)) go(index, "", path);
    else go(index, parentOf(path), baseName(path));
}

void Ui::activate(int index) {
    if (active_ == index) return;
    active_ = index;
    if (view_ == View::Single) return draw(false);
    for (int i : {0, 1}) drawPanelHead(i);
    drawBorder();
    drawBar();
    for (int i : {0, 1}) refresh(area(i).x, area(i).y, area(i).w, headH_);
    refresh(0, height_ - barH_, width_, barH_);
}

void Ui::flip(int index, int step) {
    Panel& p = panels_[index];
    const int next = p.page + step;
    if (next < 0 || next >= pages(rowCount(p), perPage(index))) return;
    p.page = next;
    drawPanel(index);
    const Area a = area(index);
    refresh(a.x, a.y + headH_, a.w, a.h - headH_);
}

void Ui::flipList(int step) {
    const int next = listPageNow_ + step;
    if (next < 0 || next >= pages(listCount(), listPage_)) return;
    listPageNow_ = next;
    draw(false);
}

void Ui::toggle(int index, int row) {
    Panel& p = panels_[index];
    const std::string& name = p.entries[row - (hasUp(p) ? 1 : 0)].name;
    if (!p.marked.erase(name)) p.marked.insert(name);
    const Area a = area(index), c = cell(index, row);
    drawCell(index, row);
    drawPanelFoot(index);
    drawBar();
    PartialUpdate(c.x, c.y, c.w, c.h);
    if (view_ == View::Above && !index) {
        PartialUpdate(a.x, a.y + a.h - footH_, a.w, footH_);
        refresh(0, height_ - barH_, width_, barH_);
    } else {
        refresh(0, height_ - barH_ - footH_, width_, barH_ + footH_);
    }
}

void Ui::openEntry(int index, int row) {
    Panel& p = panels_[index];
    if (hasUp(p) && row-- == 0) return goUp(index);
    const Entry e = p.entries[row];
    if (p.path.empty()) return go(index, e.name);
    const std::string path = joinPath(p.path, e.name);
    if (e.dir) return go(index, path);
    activate(index);
    if (!isBook(e.name)) return info(ICON_INFORMATION, T("cannot_open"));
    appLog("open a book");
    saveState();
    OpenBook(path.c_str(), "", 0);
}

void Ui::tap(int x, int y) {
    if (menuOpen_) {
        const int row = (y - menuY_ - 3) / rowH_ - 1;
        const bool inside = x >= menuX_ && x < menuX_ + menuW_ && y >= menuY_ + rowH_ && row < static_cast<int>(menu_.size());
        if (inside) {
            const auto action = menu_[row].action;
            menuOpen_ = false;
            action();
        } else if (x < menuX_ || x >= menuX_ + menuW_ || y < menuY_ || y >= menuY_ + rowH_) {
            menuOpen_ = false;
            draw(false);
        }
        return;
    }
    if (y >= height_ - barH_) {
        for (const Button& b : bar_)
            if (x >= b.x && x < b.x + b.w) {
                const auto action = b.action;  // it may change bar_
                if (action) action();
                return;
            }
        return;
    }
    if (inList()) {
        const int line = (y - headH_) / rowH_;
        if (y < headH_) {
            if (x < width_ / 3) back();
        } else if (y >= height_ - barH_ - footH_) {
            if (x >= width_ * 7 / 10) flipList(x < width_ * 17 / 20 ? -1 : 1);
        } else {
            const int i = listPageNow_ * listPage_ + line;
            if (line < listPage_ && i < listCount()) tapList(static_cast<size_t>(i));
        }
        return;
    }
    const int index = panelAt(x, y);
    const Panel& p = panels_[index];
    const Area a = area(index);
    const int px = x - a.x, pw = a.w;
    if (y < a.y + headH_) {
        const Area h = headArea(index), button = styleArea(index);
        if (x >= button.x && x < button.x + button.w) {
            active_ = index;
            return styleMenu();
        }
        if (index == active_ || x >= h.x + h.w - headH_ * 5 / 4) return favorites(index);  // the star
        return activate(index);
    }
    if (y >= a.y + a.h - footH_) {
        if (px >= pw * 11 / 20 && pages(rowCount(p), perPage(index)) > 1) flip(index, px < pw * 39 / 50 ? -1 : 1);
        else activate(index);
        return;
    }
    const int row = rowAt(index, x, y);
    if (row < 0) return activate(index);
    const bool entry = !p.path.empty() && !(hasUp(p) && row == 0);
    const Area c = cell(index, row);
    const bool corner = p.style != Style::Pictures || y < c.y + rowH_ * 3 / 4;
    if (entry && corner && x >= c.x + c.w - rowH_ / 2 - (p.style == Style::Pictures ? margin_ : 2 * margin_)) {  // the box and what is around it
        activate(index);
        return toggle(index, row);
    }
    openEntry(index, row);
}

void Ui::longTap(int x, int y) {
    if (menuOpen_ || inList()) return;
    const int index = panelAt(x, y);
    const Area a = area(index);
    if (y < a.y + headH_ || y >= a.y + a.h - footH_) return;
    const Panel& p = panels_[index];
    const int row = rowAt(index, x, y);
    if (row < 0 || p.path.empty() || (hasUp(p) && row == 0)) return;
    active_ = index;
    entryMenu(index, row);
}

void Ui::back() {
    if (menuOpen_) menuOpen_ = false;
    else if (screen_ == Screen::Usage && usagePath_ != files_.rootOf(usagePath_)) {
        usageGo(parentOf(usagePath_), baseName(usagePath_));
    } else if (inList()) {
        const bool changed = screen_ == Screen::Trash;
        screen_ = Screen::Panels;
        found_.clear();
        names_.clear();
        if (changed) loadAll();
    } else if (hasUp(panels_[active_])) {
        return goUp(active_);
    } else {
        return CloseApp();
    }
    draw(false);
}

void Ui::key(int code) {
    const bool prev = code == IV_KEY_PREV || code == IV_KEY_PREV2 || code == IV_KEY_LEFT;
    const bool next = code == IV_KEY_NEXT || code == IV_KEY_NEXT2 || code == IV_KEY_RIGHT;
    if (code == IV_KEY_HOME) return CloseApp();
    if (code == IV_KEY_BACK) return back();
    if (menuOpen_) return;
    if (code == IV_KEY_MENU && !inList()) return moreMenu();
    if (prev || next) inList() ? flipList(next ? 1 : -1) : flip(active_, next ? 1 : -1);
}

void Ui::entryMenu(int index, int row) {
    const Panel& p = panels_[index];
    const Entry e = p.entries[row - (hasUp(p) ? 1 : 0)];
    const std::string path = joinPath(p.path, e.name);
    std::vector<MenuItem> items;
    items.push_back({T("open"), [this, index, row] {
        draw(false);
        openEntry(index, row);
    }, -1});
    if (e.dir) items.push_back({T("open_other"), [this, index, path] {
        draw(false);
        go(1 - index, path);
    }, -1});
    items.push_back({T(p.marked.count(e.name) ? "unmark" : "mark"), [this, index, row] {
        draw(false);
        toggle(index, row);
    }, -1});
    if (files_.canChange(path)) items.push_back({T("rename"), [this, e] {
        draw(false);
        rename(e.name);
    }, -1});
    items.push_back({T("properties"), [this, path, e] {
        draw(false);
        properties(path, e);
    }, -1});
    openMenu(e.name, items);
}

void Ui::moreMenu() {
    const bool any = !panels_[active_].marked.empty();
    openMenu(T("more"), {
        {T(any ? "mark_none" : "mark_all"), [this, any] {
            Panel& p = panels_[active_];
            p.marked.clear();
            if (!any && !p.path.empty())
                for (const Entry& e : p.entries) p.marked.insert(e.name);
            draw(false);
        }, -1},
        {T("sort"), [this] { sortMenu(); }, -1},
        {T("style"), [this] { styleMenu(); }, -1},
        {T("view"), [this] { viewMenu(); }, -1},
        {T("usage"), [this] { usage(); }, -1},
        {T("trash"), [this] { openTrash(); }, -1},
        {T("turn"), [this] {
            turned_ = !turned_;
            turnScreen();
            layout();
            saveState();
            draw();
        }, -1},
        {T("system"), [this] {
            everything_ = !everything_;
            saveState();
            loadAll();
            draw(false);
        }, everything_ ? 1 : 0},
        {T("about"), [this] {
            draw(false);
            info(ICON_INFORMATION, Tf("about_text", IC_VERSION));
        }, -1},
        {T("exit"), [] { CloseApp(); }, -1},
    });
}

void Ui::openTrash() {
    show(Screen::Trash);
    trashMarked_.clear();
    trash_ = files_.trash();
    draw(false);
}

void Ui::sortMenu() {
    static const std::pair<const char*, Sort> WAYS[] = {{"sort_name", Sort::Name}, {"sort_newest", Sort::Newest},
        {"sort_oldest", Sort::Oldest}, {"sort_largest", Sort::Largest}, {"sort_type", Sort::Type}};
    std::vector<MenuItem> items;
    for (const auto& way : WAYS) {
        const Sort by = way.second;
        items.push_back({T(way.first), [this, by] {
            Panel& p = panels_[active_];
            p.sort = by;
            p.page = 0;
            load(p);
            saveState();
            draw(false);
        }, panels_[active_].sort == by ? CHOSEN : -1});
    }
    openMenu(T("sort"), items);
}

void Ui::styleMenu() {
    static const std::pair<const char*, Style> STYLES[] = {{"style_list", Style::List}, {"style_details", Style::Details},
        {"style_pictures", Style::Pictures}};
    std::vector<MenuItem> items;
    for (const auto& s : STYLES) {
        const Style wanted = s.second;
        items.push_back({T(s.first), [this, wanted] {
            Panel& p = panels_[active_];
            p.style = wanted;
            p.page = 0;
            saveState();
            draw(false);
        }, panels_[active_].style == wanted ? CHOSEN : -1});
    }
    openMenu(T("style"), items);
}

void Ui::viewMenu() {
    static const std::pair<const char*, View> VIEWS[] = {{"view_beside", View::Beside}, {"view_above", View::Above},
        {"view_single", View::Single}};
    std::vector<MenuItem> items;
    for (const auto& v : VIEWS) {
        const View wanted = v.second;
        items.push_back({T(v.first), [this, wanted] {
            view_ = wanted;
            turnScreen();
            layout();
            saveState();
            draw();
        }, view_ == wanted ? CHOSEN : -1});
    }
    openMenu(T("view"), items);
}

void Ui::search() {
    askWords("search_words", "", [this](const std::string& words) {
        auto found = std::make_shared<std::vector<Found>>();
        auto more = std::make_shared<bool>(false);
        const bool everything = everything_;
        run("searching", [this, words, everything, found, more](Progress& p) {
            *found = files_.find(words, everything, MAX_FOUND, *more, p);
            Result r;
            r.done = static_cast<int>(found->size());
            if (p.cancel.load()) r.err = "cancelled";
            return r;
        }, [this, words, found, more](const Result& r) {
            if (r.ok()) {
                found_ = *found;
                foundMore_ = *more;
                words_ = words;
                show(Screen::Found);
            }
            draw();
        });
    });
}

void Ui::show(Screen screen) {
    screen_ = screen;
    listPageNow_ = 0;
}

int Ui::listCount() const {
    switch (screen_) {
        case Screen::Trash: return static_cast<int>(trash_.size());
        case Screen::Found: return static_cast<int>(found_.size());
        case Screen::Usage: return static_cast<int>(usage_.size());
        case Screen::Names: return static_cast<int>(names_.size());
        default: return 0;
    }
}

void Ui::tapList(size_t i) {
    if (screen_ == Screen::Found) return foundMenu(i);
    if (screen_ == Screen::Usage) {
        if (usage_[i].dir) usageGo(joinPath(usagePath_, usage_[i].name));
        return;
    }
    if (screen_ == Screen::Names) {
        names_[i].on = !names_[i].on;
    } else {
        const std::string id = trash_[i].root + trash_[i].id;
        if (!trashMarked_.erase(id)) trashMarked_.insert(id);
    }
    draw(false);
}

void Ui::favorites(int index) {
    const std::string here = panels_[index].path;
    std::vector<MenuItem> items;
    auto open = [this, index](const std::string& path) {
        return [this, index, path] {
            active_ = index;
            place(index, path, "");
            draw(false);
        };
    };
    for (const std::string& r : files_.roots()) items.push_back({title(r), open(r), here == r ? CHOSEN : -1});
    int count = 0;
    bool known = here.empty() || here == files_.rootOf(here);
    for (const std::string& f : favorites_) {
        if (f == here) known = true;
        if (!isFolder(f)) continue;  // the card may come back
        ++count;
        items.push_back({title(f), open(f), f == here ? CHOSEN : -1});
    }
    const auto it = std::find(favorites_.begin(), favorites_.end(), here);
    if (it != favorites_.end()) {
        items.push_back({T("fav_remove"), [this, here] {
            favorites_.erase(std::remove(favorites_.begin(), favorites_.end(), here), favorites_.end());
            saveState();
            draw(false);
        }, -1});
    } else if (!known) {
        items.push_back({T("fav_add"), [this, here, count] {
            draw(false);
            if (count >= MAX_FAVORITES) return info(ICON_INFORMATION, T("fav_full"));
            // those that are gone; the ones on a card that is not here now stay
            favorites_.erase(std::remove_if(favorites_.begin(), favorites_.end(),
                                            [this](const std::string& f) { return !files_.rootOf(f).empty() && !isFolder(f); }),
                             favorites_.end());
            favorites_.push_back(here);
            std::sort(favorites_.begin(), favorites_.end(), lessName);
            saveState();
        }, -1});
    }
    openMenu(T("fav"), items);
}

void Ui::usage() {
    const std::string path = panels_[active_].path, root = path.empty() ? ROOT : files_.rootOf(path);
    auto sizes = std::make_shared<std::map<std::string, long long>>();
    draw(false);
    run("counting", [this, root, sizes](Progress& p) {
        files_.folderSizes(root, *sizes, p);
        Result r;
        if (p.cancel.load()) r.err = "cancelled";
        return r;
    }, [this, root, sizes](const Result& r) {
        if (!r.ok()) return draw();
        sizes_.swap(*sizes);
        usageGo(root);
    });
}

void Ui::usageGo(const std::string& path, const std::string& shown) {
    bool ok = false;
    usagePath_ = path;
    usage_ = files_.list(path, true, ok);
    for (Entry& e : usage_)
        if (e.dir) e.size = sizes_[joinPath(path, e.name)];
    std::stable_sort(usage_.begin(), usage_.end(), [](const Entry& a, const Entry& b) { return a.size > b.size; });
    show(Screen::Usage);
    for (size_t i = 0; i < usage_.size(); ++i)
        if (usage_[i].name == shown) listPageNow_ = static_cast<int>(i) / listPage_;
    draw(false);
}

void Ui::bulkMenu() {
    openMenu(Tf("bulk", static_cast<int>(panels_[active_].marked.size())), {
        {T("bulk_author"), [this] { bulkBooks(true); }, -1},
        {T("bulk_title"), [this] { bulkBooks(false); }, -1},
        {T("bulk_replace"), [this] { bulkReplace(); }, -1},
    });
}

// The reader knows the author and the title of its books. InkView is not for other threads, so a timer reads them by parts.
void Ui::bulkBooks(bool authorFirst) {
    draw(false);
    books_ = marks();
    bookNames_.clear();
    authorFirst_ = authorFirst;
    task_.reset(new Task());
    taskText_ = T("reading_books");
    percent_ = 0;
    OpenProgressbar(ICON_INFORMATION, TITLE, taskText_.c_str(), 0, progressTrampoline);
    SetHardTimer("ic_books", bookTimer, 100);
}

void Ui::bookStep() {
    if (!task_) return;
    const std::string dir = panels_[active_].path;
    const bool cancelled = task_->progress.cancel.load();
    for (int n = 0; !cancelled && n < 3 && bookNames_.size() < books_.size(); ++n) {
        const std::string& name = books_[bookNames_.size()];
        const std::string path = joinPath(dir, name);
        std::string wanted;
        if (isBook(name) && !isFolder(path)) {
            const bookinfo* b = GetBookInfo(path.c_str());
            const std::string author = safeName(b && b->author ? b->author : ""), text = safeName(b && b->title ? b->title : "");
            if (!author.empty() && !text.empty())
                wanted = safeName(authorFirst_ ? author + " - " + text : text + " - " + author) + extensionOf(name);
        }
        bookNames_.push_back(wanted);
    }
    if (!cancelled && bookNames_.size() < books_.size()) {
        UpdateProgressbar(taskText_.c_str(), static_cast<int>(bookNames_.size() * 100 / books_.size()));
        SetHardTimer("ic_books", bookTimer, 20);
        return;
    }
    CloseProgressbar();
    task_.reset();
    if (cancelled) return draw();
    showNames(books_, bookNames_);
}

void Ui::bulkReplace() {
    draw(false);
    askWords("bulk_what", "", [this](const std::string& what) {
        if (what.empty()) return;
        askWords("bulk_with", "", [this, what](const std::string& with) {
            const std::vector<std::string> names = marks();
            std::vector<std::string> wanted;
            for (const std::string& name : names) {
                const std::string end = isFolder(joinPath(panels_[active_].path, name)) ? "" : extensionOf(name);
                std::string stem = name.substr(0, name.size() - end.size());
                bool any = false;
                for (size_t i = 0; (i = stem.find(what, i)) != std::string::npos; i += with.size()) {
                    stem.replace(i, what.size(), with);
                    any = true;
                }
                stem = safeName(stem);
                wanted.push_back(any && !stem.empty() ? stem + end : "");
            }
            showNames(names, wanted);
        }, true);
    }, true);  // spaces count
}

void Ui::showNames(const std::vector<std::string>& names, const std::vector<std::string>& wanted) {
    namesDir_ = panels_[active_].path;
    const std::vector<std::string> to = files_.planNames(namesDir_, names, wanted);
    names_.clear();
    unchanged_ = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (to[i].empty()) ++unchanged_;
        else names_.push_back({names[i], to[i], true});
    }
    if (!names_.empty()) show(Screen::Names);
    draw();
    if (names_.empty()) info(ICON_INFORMATION, T("bulk_nothing"));
}

void Ui::applyNames() {
    Result r;
    int done = 0;
    for (const Renaming& n : names_) {
        if (!n.on) continue;
        r = files_.rename(namesDir_, n.from, n.to);
        if (!r.ok()) break;
        panels_[active_].marked.erase(n.from);
        ++done;
    }
    appLog("renamed: %d %s", done, r.err.c_str());
    screen_ = Screen::Panels;
    names_.clear();
    loadAll();
    draw();
    report(r);
}

void Ui::foundMenu(size_t i) {
    const Found f = found_[i];
    std::vector<MenuItem> items;
    if (f.entry.dir || isBook(f.entry.name)) items.push_back({T("open"), [this, i] { foundOpen(i, false); }, -1});
    items.push_back({T("show_in_folder"), [this, i] { foundOpen(i, true); }, -1});
    items.push_back({T("properties"), [this, f] {
        draw(false);
        properties(joinPath(f.dir, f.entry.name), f.entry);
    }, -1});
    openMenu(f.entry.name, items);
}

void Ui::foundOpen(size_t i, bool inFolder) {
    const Found f = found_[i];
    const std::string path = joinPath(f.dir, f.entry.name);
    if (!inFolder && !f.entry.dir) {  // the results are here again after the book
        draw(false);
        appLog("open a book");
        saveState();
        OpenBook(path.c_str(), "", 0);
        return;
    }
    screen_ = Screen::Panels;
    found_.clear();
    if (inFolder) {
        place(active_, f.dir, f.entry.name);
        for (const Entry& e : panels_[active_].entries)  // marked, so that it is seen and ready to be copied
            if (e.name == f.entry.name) panels_[active_].marked.insert(e.name);
    } else {
        place(active_, path, "");
    }
    draw(false);
}

// --- the work -------------------------------------------------------------------------------

std::vector<std::string> Ui::marks() const {
    std::vector<std::string> out;
    for (const Entry& e : panels_[active_].entries)
        if (panels_[active_].marked.count(e.name)) out.push_back(e.name);
    return out;
}

void Ui::transfer(bool move) {
    const std::vector<std::string> names = marks();
    const std::string to = panels_[1 - active_].path;
    if (to == panels_[active_].path) return info(ICON_INFORMATION, T("err_same_folder"));
    ask(Tf(move ? "ask_move" : "ask_copy", static_cast<int>(names.size()), title(to).c_str()), [this, move, names, to] {
        const std::vector<std::string> there = files_.conflicts(names, to);
        if (there.empty()) return startTransfer(move, names, Conflict::Skip);
        dialog(ICON_QUESTION, Tf("ask_conflict", static_cast<int>(there.size()), there[0].c_str()), T("replace"), T("keep_both"), T("skip"),
               [this, move, names](int b) {
                   // whatever else closes the dialog must not replace anything
                   startTransfer(move, names, b == 1 ? Conflict::Replace : b == 2 ? Conflict::KeepBoth : Conflict::Skip);
               });
    });
}

void Ui::startTransfer(bool move, std::vector<std::string> names, Conflict conflict) {
    const std::string from = panels_[active_].path, to = panels_[1 - active_].path;
    run(move ? "moving" : "copying",
        [this, names, from, to, move, conflict](Progress& p) { return files_.transfer(names, from, to, move, conflict, p); },
        [this](const Result& r) {
            if (r.ok()) panels_[active_].marked.clear();
            loadAll();
            draw();
            report(r);
        });
}

void Ui::removeMarked() {
    const std::vector<std::string> names = marks();
    ask(Tf("ask_delete", static_cast<int>(names.size())), [this, names] {
        const Result r = files_.toTrash(names, panels_[active_].path);
        appLog("trash: %d %s", r.done, r.err.c_str());
        loadAll();
        draw();
        report(r);
    });
}

void Ui::askWords(const char* title, const std::string& name, std::function<void(const std::string&)> done, bool mayBeEmpty) {
    std::snprintf(typed, sizeof typed, "%s", name.c_str());
    typedDone = [this, done, mayBeEmpty](const std::string& text, bool confirmed) {
        held_ = false;
        draw();
        if (!confirmed) return;
        if (mayBeEmpty) return done(text);
        const size_t a = text.find_first_not_of(' '), b = text.find_last_not_of(' ');
        if (a != std::string::npos) done(text.substr(a, b - a + 1));
    };
    OpenKeyboard(T(title), typed, sizeof typed - 1, KBD_NORMAL, typedTrampoline);
}

void Ui::askName(const std::string& name, std::function<void(const std::string&)> done) { askWords("new_name", name, std::move(done)); }

void Ui::rename(const std::string& name) {
    askName(name, [this, name](const std::string& wanted) {
        Panel& p = panels_[active_];
        const Result r = files_.rename(p.path, name, wanted);
        appLog("rename: %s", r.err.c_str());
        if (r.ok() && p.marked.erase(name)) p.marked.insert(wanted);
        loadAll();
        draw();
        report(r);
    });
}

void Ui::newFolder() {
    askName("", [this](const std::string& name) {
        const Result r = files_.makeFolder(panels_[active_].path, name);
        appLog("new folder: %s", r.err.c_str());
        loadAll();
        if (r.ok()) go(active_, panels_[active_].path, name);
        report(r);
    });
}

void Ui::properties(const std::string& path, const Entry& entry) {
    auto bytes = std::make_shared<long long>(0);
    auto count = std::make_shared<int>(0);
    auto show = [this, path, entry, bytes, count] {
        info(ICON_INFORMATION, Tf("props_text", entry.name.c_str(), title(parentOf(path)).c_str(), *count, sizeText(*bytes).c_str(),
                                  dateText(entry.mtime).c_str()));
    };
    if (!entry.dir) {
        *bytes = entry.size;
        *count = 1;
        return show();
    }
    run("counting", [this, path, bytes, count](Progress& p) {
        *bytes = files_.measure(path, *count, p);
        Result r;
        if (p.cancel.load()) r.err = "cancelled";
        return r;
    }, [this, show](const Result& r) {
        draw();
        if (r.ok()) show();
    });
}

void Ui::trashAction(bool erase, bool all) {
    std::vector<Trashed> chosen;
    for (const Trashed& t : trash_)
        if (all || trashMarked_.count(t.root + t.id)) chosen.push_back(t);
    auto finish = [this](const Result& r) {
        trashMarked_.clear();
        loadAll();
        draw();
        report(r);
    };
    if (!erase) return finish(files_.restore(chosen));
    ask(Tf("ask_erase", static_cast<int>(chosen.size())), [this, chosen, finish] {
        run("deleting", [this, chosen](Progress& p) { return files_.erase(chosen, p); }, finish);
    });
}

void Ui::report(const Result& r) {
    if (r.ok()) return;
    if (r.err == "cancelled") return info(ICON_INFORMATION, Tf("cancelled", r.done));
    info(ICON_ERROR, (r.name.empty() ? "" : r.name + "\n\n") + T(r.err.c_str()));
}

void Ui::run(const char* text, std::function<Result(Progress&)> work, std::function<void(const Result&)> finish) {
    task_.reset(new Task());
    finish_ = std::move(finish);
    taskText_ = T(text);
    percent_ = 0;
    appLog("task: %s", text);
    OpenProgressbar(ICON_INFORMATION, TITLE, taskText_.c_str(), 0, progressTrampoline);
    Task* t = task_.get();
    thread_ = std::thread([t, work] {
        t->result = work(t->progress);
        t->done = true;
    });
    SetHardTimer("ic_task", taskTimer, 300);
}

void Ui::cancelTask() {
    if (task_) task_->progress.cancel = true;
}

void Ui::pollTask() {
    if (!task_) return;
    if (!task_->done.load()) {
        const long long total = task_->progress.total.load();
        const int percent = total > 0 ? static_cast<int>(std::min(100LL, task_->progress.now.load() * 100 / total)) : 0;
        const std::string text = task_->progress.cancel.load() ? T("cancelling") : taskText_;
        if (percent != percent_ || text != taskText_) {
            percent_ = percent;
            taskText_ = text;
            UpdateProgressbar(text.c_str(), percent);
        }
        SetHardTimer("ic_task", taskTimer, 300);
        return;
    }
    thread_.join();
    CloseProgressbar();
    const Result r = task_->result;
    task_.reset();
    const auto finish = std::move(finish_);
    finish_ = nullptr;
    appLog("task done: %d done, %d skipped %s", r.done, r.skipped, r.err.c_str());
    if (finish) finish(r);
}

// --- what stays for the next time -----------------------------------------------------------

void Ui::loadState() {
    std::string text;
    mk::readFile(STATE, text);
    std::istringstream lines(text);
    std::string line;
    for (Panel& p : panels_) p.path = ROOT;
    while (std::getline(lines, line)) {
        const std::string value = line.size() > 2 ? line.substr(2) : "";
        if (line.compare(0, 2, "0=") == 0) panels_[0].path = value;
        if (line.compare(0, 2, "1=") == 0) panels_[1].path = value;
        if (line == "a=1") active_ = 1;
        if (line == "t=1") turned_ = true;
        if (line == "s=1") everything_ = true;
        if (line.compare(0, 2, "f=") == 0 && !value.empty()) favorites_.push_back(value);
        if (line.compare(0, 2, "l=") == 0)
            for (size_t i = 0; i < 2 && i < value.size(); ++i)
                if (value[i] >= '0' && value[i] <= '2') panels_[i].style = static_cast<Style>(value[i] - '0');
        if (line == "v=0") turned_ = false;  // up to 0.6.0 side by side was there without being chosen: now one panel, upright
        if (line == "v=1") view_ = View::Above;
        if (line == "v=3") view_ = View::Beside;
        if (line.compare(0, 2, "o=") == 0)
            for (size_t i = 0; i < 2 && i < value.size(); ++i)
                if (value[i] >= '0' && value[i] <= '0' + static_cast<int>(Sort::Type)) panels_[i].sort = static_cast<Sort>(value[i] - '0');
    }
}

void Ui::saveState() const {
    std::string text = "0=" + panels_[0].path + "\n1=" + panels_[1].path + "\na=" + std::to_string(active_) + "\nt=" +
                             std::to_string(turned_) + "\ns=" + std::to_string(everything_) + "\no=" + std::to_string(static_cast<int>(panels_[0].sort)) +
                             std::to_string(static_cast<int>(panels_[1].sort)) + "\nv=" + std::to_string(static_cast<int>(view_)) + "\nl=" +
                             std::to_string(static_cast<int>(panels_[0].style)) + std::to_string(static_cast<int>(panels_[1].style)) + "\n";
    for (const std::string& f : favorites_) text += "f=" + f + "\n";
    std::string old;
    if (mk::readFile(STATE, old) && old == text) return;
    mk::makeDirs(CONFIG);
    mk::writeFileAtomic(STATE, text);
}

}  // namespace ic
