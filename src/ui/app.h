// The screens drawn with InkView: only the active panel, or both side by side or one above the other. Copying runs in a background
// thread while the progress window is shown; the main thread does not touch files_ meanwhile.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "files.h"
#include "icons.h"

namespace ic {

void appLog(const char* fmt, ...);

class Ui {
public:
    Ui();
    int onEvent(int type, int par1, int par2);
    void pollBooks() { bookStep(); }
    void pollCovers() { coverStep(); }
    void pollTask();    // timer
    void cancelTask();  // the Cancel button of the progress window

private:
    enum class Style { List, Details, Pictures };  // stored by number
    struct Panel {
        std::string path;  // "" lists the storages, when there is a memory card
        std::vector<Entry> entries;
        std::set<std::string> marked;
        int page = 0;
        Sort sort = Sort::Name;
        Style style = Style::List;
    };
    enum class View { Above = 1, Single, Beside };  // stored by number, 0 was Beside up to 0.6.0
    struct Grid {
        int columns, lines, w, h;  // of the cells of a panel
        int count() const { return columns * lines; }
    };
    struct Cover {
        Picture* picture = nullptr;  // none: the file has no cover
        int used = 0;
    };
    struct Waiting {
        int index, row;
        std::string name;
    };
    enum class Screen { Panels, Trash, Found, Usage, Names };
    struct Renaming {
        std::string from, to;
        bool on;
    };
    struct Area {
        int x, y, w, h;
    };
    struct RowView {
        Icon icon;
        std::string title, subtitle;
        int check;  // -1: no box
    };
    struct Button {
        Icon icon;
        const char* key;
        std::function<void()> action;  // none: gray
        int x = 0, w = 0;             // set when it is drawn
        Button(Icon i, const char* k, std::function<void()> a) : icon(i), key(k), action(std::move(a)) {}
    };
    struct MenuItem {
        std::string text;
        std::function<void()> action;
        int toggle;  // -1: not a switch, 0 and 1: off and on, CHOSEN: a tick
    };
    struct Task {
        Progress progress;
        std::atomic<bool> done{false};
        Result result;
    };

    void layout();
    void turnScreen();
    void draw(bool full = true);
    void drawPanel(int index);
    void drawRow(int x, int w, int y, const RowView& row);
    void drawPager(int x, int w, int bottom, int page, int pages);  // bottom: end of the foot
    void drawHead(int x, int y, int w, Icon icon, const std::string& text, bool black);
    void drawCell(int index, int row);
    void drawDetails(const Area& a, const Panel& p, int row);
    void drawTile(int index, const Area& a, int row);
    void drawBox(int x, int y, int size, bool on);
    void drawPanelHead(int index);
    void drawPanelFoot(int index);
    void drawBorder();  // between the panels
    void drawBar();
    void drawList(const std::string& name, int count, const std::function<RowView(int)>& row, const char* none,
                  const std::string& foot);
    void drawTrash();
    void drawFound();
    void drawUsage();
    void drawNames();
    void drawMenu();
    void refresh(int x, int y, int w, int h);  // a part of the screen, now and then all of it

    Area area(int index) const;  // the panel with its head and foot; the only one has both heads in one line
    bool visible(int index) const { return view_ != View::Single || index == active_; }
    Area headArea(int index) const;
    Area styleArea(int index) const;  // the button in the head that shows how the files are listed; empty for the storages
    Grid grid(int index) const;
    Area cell(int index, int row) const;
    int rowAt(int index, int x, int y) const;  // -1: none
    int perPage(int index) const { return grid(index).count(); }
    int panelAt(int x, int y) const;
    bool hasUp(const Panel& p) const;
    int rowCount(const Panel& p) const { return static_cast<int>(p.entries.size()) + (hasUp(p) ? 1 : 0); }
    static int pages(int rows, int perPage) { return rows > perPage ? (rows + perPage - 1) / perPage : 1; }
    RowView rowView(const Panel& p, int row);  // row 0 may be ".."
    std::string title(const std::string& path) const;
    std::string fitting(const std::string& text, int w) const;  // without the first folders when it is too long

    void load(Panel& p);  // the entries again, marks of what is still there stay
    void loadAll();
    void place(int index, const std::string& path, const std::string& show);  // go without the drawing
    void go(int index, const std::string& path, const std::string& show = "");  // show: the entry to turn to
    void goUp(int index);
    void activate(int index);
    void flip(int index, int step);
    void flipList(int step);  // the trash or what was found
    void toggle(int index, int row);
    void openEntry(int index, int row);
    void openMenu(const std::string& title, std::vector<MenuItem> items);
    void entryMenu(int index, int row);
    void moreMenu();
    void openTrash();
    void sortMenu();
    void viewMenu();
    void styleMenu();
    std::string coverKey(const std::string& path, const Entry& e, int w, int h) const;
    void coverStep();  // timer, loads one cover
    void coversPaused();  // nothing is read now, so the end of the program is not the fault of a book
    void search();
    void foundMenu(size_t i);
    void foundOpen(size_t i, bool inFolder);
    void favorites(int index);
    void usage();
    void usageGo(const std::string& path, const std::string& show = "");
    void bulkMenu();
    void bulkBooks(bool authorFirst);
    void bookStep();  // timer, reads the data of some books
    void bulkReplace();
    void showNames(const std::vector<std::string>& names, const std::vector<std::string>& wanted);
    void applyNames();
    void show(Screen screen);  // from its first page, without the drawing
    bool inList() const { return screen_ != Screen::Panels; }  // over the whole screen instead of the panels
    int listCount() const;
    void tapList(size_t i);

    void tap(int x, int y);
    void longTap(int x, int y);
    void key(int code);
    void back();

    std::vector<std::string> marks() const;
    void transfer(bool move);
    void startTransfer(bool move, std::vector<std::string> names, Conflict conflict);
    void removeMarked();
    void askWords(const char* title, const std::string& text, std::function<void(const std::string&)> done, bool mayBeEmpty = false);
    void askName(const std::string& name, std::function<void(const std::string&)> done);
    void rename(const std::string& name);
    void newFolder();
    void properties(const std::string& path, const Entry& entry);
    void trashAction(bool erase, bool all);
    void run(const char* text, std::function<Result(Progress&)> work, std::function<void(const Result&)> finish);
    void report(const Result& r);  // only what went wrong

    void loadState();
    void saveState() const;

    Files files_;
    Panel panels_[2];
    int active_ = 0;
    View view_ = View::Single;
    bool everything_ = false, turned_ = false;
    int firstOrientation_ = 0;
    std::map<std::string, int> counts_;  // of the entries in the shown folders

    Screen screen_ = Screen::Panels;
    int listPageNow_ = 0;
    std::vector<Trashed> trash_;
    std::set<std::string> trashMarked_;

    bool foundMore_ = false;
    std::string words_;
    std::vector<Found> found_;
    std::string usagePath_;
    std::vector<Entry> usage_;  // the folders have their whole size here
    std::map<std::string, long long> sizes_;
    std::vector<Renaming> names_;
    std::string namesDir_;
    int unchanged_ = 0;
    std::vector<std::string> books_, bookNames_;  // to be renamed, and the names from their data so far
    bool authorFirst_ = true;
    std::vector<std::string> favorites_;

    std::map<std::string, Cover> covers_;
    std::vector<Waiting> waiting_;
    int coverClock_ = 0, coversLoaded_ = 0;
    std::set<int> coverPanels_;  // to be refreshed
    std::time_t coverShown_ = 0;
    bool hidden_ = false;

    bool menuOpen_ = false;
    std::string menuTitle_;
    std::vector<MenuItem> menu_;
    int menuX_ = 0, menuY_ = 0, menuW_ = 0;

    std::vector<Button> bar_;
    int width_ = 0, height_ = 0, margin_ = 0, headH_ = 0, rowH_ = 0, footH_ = 0, barH_ = 0;
    int listPage_ = 1;  // rows of a list over the whole screen
    int updates_ = 0;
    bool held_ = false;  // a long touch was handled, its end is not a tap

    std::unique_ptr<Task> task_;
    std::thread thread_;
    std::string taskText_;
    int percent_ = 0;
    std::function<void(const Result&)> finish_;
};

}  // namespace ic
