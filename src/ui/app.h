// The screens drawn with InkView: two panels side by side, the reader lies on its longer side. Copying runs in a background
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
    void pollTask();    // timer
    void cancelTask();  // the Cancel button of the progress window

private:
    struct Panel {
        std::string path;  // "" lists the storages, when there is a memory card
        std::vector<Entry> entries;
        std::set<std::string> marked;
        int page = 0;
        Sort sort = Sort::Name;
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
    void drawPager(int x, int w, int page, int pages);
    void drawHead(int x, int w, Icon icon, const std::string& text, bool black);
    void drawPanelFoot(int index);
    void drawBar();
    void drawTrash();
    void drawFound();
    void drawMenu();
    void refresh(int x, int y, int w, int h);  // a part of the screen, now and then all of it

    int panelX(int index) const { return index ? width_ / 2 + 2 : 0; }
    int panelW(int index) const { return index ? width_ - width_ / 2 - 2 : width_ / 2 - 1; }
    bool hasUp(const Panel& p) const;
    int rowCount(const Panel& p) const { return static_cast<int>(p.entries.size()) + (hasUp(p) ? 1 : 0); }
    int pages(int rows) const { return rows > perPage_ ? (rows + perPage_ - 1) / perPage_ : 1; }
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
    void search();
    void foundMenu(size_t i);
    void foundOpen(size_t i, bool inFolder);
    bool inList() const { return inTrash_ || inSearch_; }  // over the whole screen instead of the panels

    void tap(int x, int y);
    void longTap(int x, int y);
    void key(int code);
    void back();

    std::vector<std::string> marks() const;
    void transfer(bool move);
    void startTransfer(bool move, std::vector<std::string> names, Conflict conflict);
    void removeMarked();
    void askWords(const char* title, const std::string& text, std::function<void(const std::string&)> done);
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
    bool everything_ = false, turned_ = false;
    int firstOrientation_ = 0;
    std::map<std::string, int> counts_;  // of the entries in the shown folders

    bool inTrash_ = false;
    std::vector<Trashed> trash_;
    std::set<std::string> trashMarked_;
    int trashPage_ = 0;

    bool inSearch_ = false, foundMore_ = false;
    std::string words_;
    std::vector<Found> found_;
    int foundPage_ = 0;

    bool menuOpen_ = false;
    std::string menuTitle_;
    std::vector<MenuItem> menu_;
    int menuX_ = 0, menuY_ = 0, menuW_ = 0;

    std::vector<Button> bar_;
    int width_ = 0, height_ = 0, margin_ = 0, headH_ = 0, rowH_ = 0, footH_ = 0, barH_ = 0, perPage_ = 1;
    int updates_ = 0;
    bool held_ = false;  // a long touch was handled, its end is not a tap

    std::unique_ptr<Task> task_;
    std::thread thread_;
    std::string taskText_;
    int percent_ = 0;
    std::function<void(const Result&)> finish_;
};

}  // namespace ic
