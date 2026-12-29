#include "app.h"

#include <inkview.h>
#include <sys/stat.h>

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
const std::string STATE = CONFIG + "/state.txt";
const std::string LOG = CONFIG + "/log.txt";
const char* const TITLE = "Ink Commander";
const long MAX_LOG = 256 * 1024;
const int CIRCLE = 0xbbbbbb;    // behind the icon of a button
const size_t MAX_FOUND = 500;
const int CHOSEN = 2;           // MenuItem::toggle
const int FULL_EVERY = 12;      // partial updates leave shadows on electronic ink

Ui* ui = nullptr;
ifont *headFont = nullptr, *rowFont = nullptr, *subFont = nullptr;
std::function<void()> laterFn;
std::function<void(int)> dialogDone;
char typed[256];
std::function<void(const std::string&)> typedDone;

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
    if (fn) later([fn, words] { fn(words); });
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

void circle(int x, int y, int size, int line, int frame, int inside) {
    auto part = [](double d) { return std::max(0.0, std::min(1.0, d + 0.5)); };  // of the pixel inside the circle
    const double r = size / 2.0;
    for (int i = 0; i < size; ++i) {
        // only the edge needs shades
        const double dy = i + 0.5 - r;
        for (int j = 0; j < size; ++j) {
            const double dx = j + 0.5 - r, d = std::sqrt(dx * dx + dy * dy), outer = part(r - d), inner = part(r - line - d);
            if (outer <= 0) continue;
            if (inner >= 1) {
                const int run = size - 2 * j;
                FillArea(x + j, y + i, run, 1, inside);
                j += run - 1;
                continue;
            }
            const int gray = static_cast<int>(255 * (1 - outer) + (frame & 0xff) * (outer - inner) + (inside & 0xff) * inner);
            FillArea(x + j, y + i, 1, 1, gray * 0x010101);
        }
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
            loadState();
            appLog("start %s, %s, reader %s, firmware %s, orientation %d", IC_VERSION, language.c_str(), GetDeviceModel(),
                   GetSoftwareVersion(), firstOrientation_);
            files_.cleanUp();
            break;
        }
        case EVT_SHOW:
            if (task_) break;
            turnScreen();
            layout();
            loadAll();
            draw();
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
    const int wanted = turned_ ? 2 : 1;  // 90 or 270 degrees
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
    }
    margin_ = side / 60;
    headH_ = side / 19;
    footH_ = side / 25;
    barH_ = side / 11;
    const int room = height_ - headH_ - footH_ - barH_;
    perPage_ = std::max(1, room / (side / 17));
    rowH_ = room / perPage_;
}

void Ui::draw(bool full) {
    ClearScreen();
    if (inTrash_) {
        drawTrash();
    } else if (inSearch_) {
        drawFound();
    } else {
        for (int i : {0, 1}) drawPanel(i);
        FillArea(width_ / 2 - 1, 0, 3, height_ - barH_, BLACK);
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

void Ui::drawHead(int x, int w, Icon icon, const std::string& text, bool black) {
    const int s = headH_ * 11 / 20, color = black ? WHITE : BLACK, inside = black ? BLACK : WHITE;
    FillArea(x, 0, w, headH_, inside);
    if (!black) FillArea(x, headH_ - 3, w, 3, BLACK);
    drawIcon(icon, x + margin_, (headH_ - s) / 2, s, color, inside);
    SetFont(headFont, color);
    const int tx = x + margin_ * 2 + s, tw = w - margin_ * 3 - s;
    DrawTextRect(tx, 0, tw, headH_ - 3, shortened(fitting(text, tw), tw).c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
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
    if (row.check >= 0) {
        const int bx = x + w - margin_ - box, by = y + (rowH_ - box) / 2;
        if (row.check) {
            FillArea(bx, by, box, box, BLACK);
            drawIcon(Icon::Tick, bx + box / 8, by + box / 8, box * 3 / 4, WHITE, BLACK);
        } else {
            frame(bx, by, box, box, 3, BLACK);
        }
    }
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
    return {e.dir ? Icon::Folder : isBook(e.name) ? Icon::Book : Icon::File, e.name, sub, p.marked.count(e.name) ? 1 : 0};
}

void Ui::drawPager(int x, int w, int page, int count) {
    if (count < 2) return;
    const int y = height_ - barH_ - footH_, s = footH_ / 2, area = w * 2 / 5, left = x + w - area;
    drawIcon(Icon::Back, left, y + (footH_ - s) / 2, s, page ? BLACK : LGRAY);
    drawIcon(Icon::Next, x + w - margin_ - s, y + (footH_ - s) / 2, s, page + 1 < count ? BLACK : LGRAY);
    SetFont(subFont, BLACK);
    DrawTextRect(left + s, y, area - margin_ - 2 * s, footH_, (std::to_string(page + 1) + " / " + std::to_string(count)).c_str(),
                 ALIGN_CENTER | VALIGN_MIDDLE);
}

void Ui::drawPanelFoot(int index) {
    const Panel& p = panels_[index];
    const int x = panelX(index), w = panelW(index), y = height_ - barH_ - footH_, count = pages(rowCount(p));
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
    drawPager(x, w, p.page, count);
}

void Ui::drawPanel(int index) {
    Panel& p = panels_[index];
    const int x = panelX(index), w = panelW(index), count = rowCount(p);
    p.page = std::max(0, std::min(p.page, pages(count) - 1));
    FillArea(x, 0, w, height_ - barH_, WHITE);
    const Icon icon = p.path.size() && files_.rootOf(p.path) != ROOT ? Icon::Card : Icon::Folder;
    drawHead(x, w, icon, title(p.path), index == active_);
    for (int i = 0; i < perPage_ && p.page * perPage_ + i < count; ++i) drawRow(x, w, headH_ + i * rowH_, rowView(p, p.page * perPage_ + i));
    if (p.entries.empty()) {
        SetFont(rowFont, DGRAY);
        DrawTextRect(x, headH_ + rowH_, w, rowH_, T("empty"), ALIGN_CENTER | VALIGN_MIDDLE);
    }
    drawPanelFoot(index);
}

void Ui::drawBar() {
    bar_.clear();
    if (inTrash_) {
        std::function<void()> some, every;
        auto when = [](bool can, std::function<void()> fn) { return can ? fn : std::function<void()>(); };
        bar_ = {{Icon::Undo, "restore", when(!trashMarked_.empty(), [this] { trashAction(false, false); })},
                {Icon::Trash, "erase", when(!trashMarked_.empty(), [this] { trashAction(true, false); })},
                {Icon::Trash, "empty_trash", when(!trash_.empty(), [this] { trashAction(true, true); })},
                {Icon::Back, "back", [this] { back(); }}};
    } else if (inSearch_) {
        bar_ = {{Icon::Search, "search_new", [this] { search(); }}, {Icon::Back, "back", [this] { back(); }}};
    } else {
        const Panel &p = panels_[active_], &other = panels_[1 - active_];
        const bool some = !p.marked.empty();
        bool can = some;  // change all that is marked
        for (const std::string& n : p.marked) can = can && files_.canChange(joinPath(p.path, n));
        const bool target = files_.canWriteTo(other.path);
        auto when = [](bool ok, std::function<void()> fn) { return ok ? fn : std::function<void()>(); };
        bar_ = {{Icon::Copy, "copy", when(some && target, [this] { transfer(false); })},
                {Icon::Move, "move", when(can && target, [this] { transfer(true); })},
                {Icon::Rename, "rename", when(can && p.marked.size() == 1, [this] { rename(*panels_[active_].marked.begin()); })},
                {Icon::Trash, "delete", when(can, [this] { removeMarked(); })},
                {Icon::NewFolder, "new_folder", when(files_.canWriteTo(p.path), [this] { newFolder(); })},
                {Icon::Search, "search", [this] { search(); }},
                {Icon::More, "more", [this] { moreMenu(); }}};
    }
    const int y = height_ - barH_, n = static_cast<int>(bar_.size());
    FillArea(0, y, width_, barH_, WHITE);
    FillArea(0, y, width_, 3, BLACK);
    const int size = barH_ * 11 / 20, text = barH_ * 3 / 10, top = y + (barH_ - size - text) / 2, icon = size * 5 / 8;
    for (int i = 0; i < n; ++i) {
        const Button& b = bar_[i];
        const int x = width_ * i / n, w = width_ * (i + 1) / n - x, color = b.action ? BLACK : LGRAY, inside = b.action ? CIRCLE : WHITE;
        circle(x + (w - size) / 2, top, size, 3, b.action ? CIRCLE : LGRAY, inside);
        drawIcon(b.icon, x + (w - icon) / 2, top + (size - icon) / 2, icon, color, inside);
        SetFont(subFont, color);
        DrawTextRect(x + 4, top + size, w - 8, text, T(b.key), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
    }
}

void Ui::drawTrash() {
    const int count = static_cast<int>(trash_.size()), n = pages(count);
    trashPage_ = std::max(0, std::min(trashPage_, n - 1));
    drawHead(0, width_, Icon::Back, T("trash"), false);
    for (int i = 0; i < perPage_ && trashPage_ * perPage_ + i < count; ++i) {
        const Trashed& t = trash_[trashPage_ * perPage_ + i];
        drawRow(0, width_, headH_ + i * rowH_,
                {t.dir ? Icon::Folder : isBook(t.name) ? Icon::Book : Icon::File, t.name,
                 dateText(t.when) + " · " + title(parentOf(joinPath(t.root, t.original))), trashMarked_.count(t.root + t.id) ? 1 : 0});
    }
    if (!count) {
        SetFont(rowFont, DGRAY);
        DrawTextRect(0, headH_ + rowH_, width_, rowH_, T("trash_is_empty"), ALIGN_CENTER | VALIGN_MIDDLE);
    }
    const int y = height_ - barH_ - footH_;
    FillArea(0, y, width_, 3, BLACK);
    SetFont(subFont, BLACK);
    DrawTextRect(margin_, y + 3, width_ / 2, footH_ - 3, Tf("marked_n", static_cast<int>(trashMarked_.size())).c_str(), ALIGN_LEFT | VALIGN_MIDDLE);
    drawPager(width_ / 2, width_ - width_ / 2, trashPage_, n);
}

void Ui::drawFound() {
    const int count = static_cast<int>(found_.size()), n = pages(count);
    foundPage_ = std::max(0, std::min(foundPage_, n - 1));
    drawHead(0, width_, Icon::Back, Tf("found", words_.c_str()), false);
    for (int i = 0; i < perPage_ && foundPage_ * perPage_ + i < count; ++i) {
        const Found& f = found_[foundPage_ * perPage_ + i];
        const Entry& e = f.entry;
        drawRow(0, width_, headH_ + i * rowH_, {e.dir ? Icon::Folder : isBook(e.name) ? Icon::Book : Icon::File, e.name,
                                                (e.dir ? "" : sizeText(e.size) + " · ") + title(f.dir), -1});
    }
    if (!count) {
        SetFont(rowFont, DGRAY);
        DrawTextRect(0, headH_ + rowH_, width_, rowH_, T("nothing_found"), ALIGN_CENTER | VALIGN_MIDDLE);
    }
    const int y = height_ - barH_ - footH_;
    FillArea(0, y, width_, 3, BLACK);
    SetFont(subFont, BLACK);
    std::string text = Tf("items", count);
    if (foundMore_) text += "+";
    DrawTextRect(margin_, y + 3, width_ / 2, footH_ - 3, text.c_str(), ALIGN_LEFT | VALIGN_MIDDLE);
    drawPager(width_ / 2, width_ - width_ / 2, foundPage_, n);
}

void Ui::openMenu(const std::string& name, std::vector<MenuItem> items) {
    menuTitle_ = name;
    menu_ = std::move(items);
    menuOpen_ = true;
    draw(false);
}

void Ui::drawMenu() {
    const int rows = static_cast<int>(menu_.size()) + 1, h = rows * rowH_ + 6;
    menuW_ = width_ * 11 / 20;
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
        DrawTextRect(menuX_ + margin_ * 2, y, menuW_ - margin_ * 4 - (menu_[i].toggle >= 0 ? size : 0), rowH_, menu_[i].text.c_str(),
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
    if (inTrash_) trash_ = files_.trash();
    if (inSearch_)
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
        if (p.entries[i].name == show) p.page = (i + (hasUp(p) ? 1 : 0)) / perPage_;
}

void Ui::go(int index, const std::string& path, const std::string& show) {
    const bool switched = active_ != index;
    place(index, path, show);
    drawPanel(index);
    if (switched) drawPanel(1 - index);
    FillArea(width_ / 2 - 1, 0, 3, height_ - barH_, BLACK);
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
    for (int i : {0, 1}) drawHead(panelX(i), panelW(i), panels_[i].path.size() && files_.rootOf(panels_[i].path) != ROOT ? Icon::Card : Icon::Folder,
                                  title(panels_[i].path), i == active_);
    FillArea(width_ / 2 - 1, 0, 3, headH_, BLACK);
    drawBar();
    refresh(0, 0, width_, headH_);
    refresh(0, height_ - barH_, width_, barH_);
}

void Ui::flip(int index, int step) {
    Panel& p = panels_[index];
    const int next = p.page + step;
    if (next < 0 || next >= pages(rowCount(p))) return;
    p.page = next;
    drawPanel(index);
    refresh(panelX(index), headH_, panelW(index), height_ - barH_ - headH_);
}

void Ui::flipList(int step) {
    int& page = inTrash_ ? trashPage_ : foundPage_;
    const int next = page + step;
    if (next < 0 || next >= pages(static_cast<int>(inTrash_ ? trash_.size() : found_.size()))) return;
    page = next;
    draw(false);
}

void Ui::toggle(int index, int row) {
    Panel& p = panels_[index];
    const std::string& name = p.entries[row - (hasUp(p) ? 1 : 0)].name;
    if (!p.marked.erase(name)) p.marked.insert(name);
    const int y = headH_ + (row - p.page * perPage_) * rowH_, x = panelX(index), w = panelW(index);
    FillArea(x, y, w, rowH_, WHITE);
    drawRow(x, w, y, rowView(p, row));
    drawPanelFoot(index);
    drawBar();
    PartialUpdate(x, y, w, rowH_);
    refresh(0, height_ - barH_ - footH_, width_, barH_ + footH_);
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
        const int n = static_cast<int>(bar_.size()), i = std::max(0, std::min(n - 1, x * n / width_));
        const auto action = bar_[i].action;
        if (action) action();
        return;
    }
    const bool foot = y >= height_ - barH_ - footH_;
    const int line = (y - headH_) / rowH_;
    if (inList()) {
        if (y < headH_) {
            if (x < width_ / 3) back();
        } else if (foot) {
            if (x >= width_ * 7 / 10) flipList(x < width_ * 17 / 20 ? -1 : 1);
        } else {
            const size_t i = static_cast<size_t>((inTrash_ ? trashPage_ : foundPage_) * perPage_ + line);
            if (line >= perPage_ || i >= (inTrash_ ? trash_.size() : found_.size())) return;
            if (inSearch_) return foundMenu(i);
            const std::string id = trash_[i].root + trash_[i].id;
            if (!trashMarked_.erase(id)) trashMarked_.insert(id);
            draw(false);
        }
        return;
    }
    const int index = x > width_ / 2 ? 1 : 0;
    const Panel& p = panels_[index];
    const int px = x - panelX(index), pw = panelW(index);
    if (y < headH_) return activate(index);
    if (foot) {
        if (px >= pw * 11 / 20 && pages(rowCount(p)) > 1) flip(index, px < pw * 39 / 50 ? -1 : 1);
        else activate(index);
        return;
    }
    const int row = p.page * perPage_ + line;
    if (line >= perPage_ || row >= rowCount(p)) return activate(index);
    const bool entry = !p.path.empty() && !(hasUp(p) && row == 0);
    if (entry && px >= pw - margin_ * 2 - rowH_ / 2) {  // the box and what is around it
        activate(index);
        return toggle(index, row);
    }
    openEntry(index, row);
}

void Ui::longTap(int x, int y) {
    if (menuOpen_ || inList() || y < headH_ || y >= height_ - barH_ - footH_) return;
    const int index = x > width_ / 2 ? 1 : 0;
    const Panel& p = panels_[index];
    const int line = (y - headH_) / rowH_, row = p.page * perPage_ + line;
    if (line >= perPage_ || row >= rowCount(p) || p.path.empty() || (hasUp(p) && row == 0)) return;
    active_ = index;
    entryMenu(index, row);
}

void Ui::back() {
    if (menuOpen_) menuOpen_ = false;
    else if (inTrash_) {
        inTrash_ = false;
        loadAll();
    } else if (inSearch_) {
        inSearch_ = false;
        found_.clear();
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
    inTrash_ = true;
    trashMarked_.clear();
    trashPage_ = 0;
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
                foundPage_ = 0;
                inSearch_ = true;
            }
            draw();
        });
    });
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
    inSearch_ = false;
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

void Ui::askWords(const char* title, const std::string& name, std::function<void(const std::string&)> done) {
    std::snprintf(typed, sizeof typed, "%s", name.c_str());
    typedDone = [this, done](const std::string& text) {
        held_ = false;
        draw();
        size_t a = text.find_first_not_of(' '), b = text.find_last_not_of(' ');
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
        if (line.compare(0, 2, "o=") == 0)
            for (size_t i = 0; i < 2 && i < value.size(); ++i)
                if (value[i] >= '0' && value[i] <= '0' + static_cast<int>(Sort::Type)) panels_[i].sort = static_cast<Sort>(value[i] - '0');
    }
}

void Ui::saveState() const {
    const std::string text = "0=" + panels_[0].path + "\n1=" + panels_[1].path + "\na=" + std::to_string(active_) + "\nt=" +
                             std::to_string(turned_) + "\ns=" + std::to_string(everything_) + "\no=" + std::to_string(static_cast<int>(panels_[0].sort)) +
                             std::to_string(static_cast<int>(panels_[1].sort)) + "\n";
    std::string old;
    if (mk::readFile(STATE, old) && old == text) return;
    mk::makeDirs(CONFIG);
    mk::writeFileAtomic(STATE, text);
}

}  // namespace ic
