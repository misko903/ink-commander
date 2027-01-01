// The files of the reader: listing, copying, moving, the trash. No InkView here, so it can be tested on a PC.
#pragma once
#include <atomic>
#include <ctime>
#include <map>
#include <string>
#include <vector>

namespace ic {

struct Entry {
    std::string name;
    bool dir = false;
    long long size = 0;
    std::time_t mtime = 0;
};

struct Progress {
    std::atomic<bool> cancel{false};
    std::atomic<long long> now{0}, total{0};  // bytes
};

enum class Sort { Name, Newest, Oldest, Largest, Type };  // stored by number, add new ones at the end

enum class Kind { Other, Book, Pdf, Text, Web, Picture, Music, Archive, Program, Settings, Font };

struct Found {
    std::string dir;  // where the entry is
    Entry entry;
};

enum class Conflict { Replace, KeepBoth, Skip };

// err is the key of a text in i18n, "" when all went well; name is the item it happened with.
struct Result {
    std::string err, name;
    int done = 0, skipped = 0;
    bool ok() const { return err.empty(); }
};

struct Trashed {
    std::string id, root;  // where it is
    std::string name, original;  // original: relative to root
    bool dir = false;
    std::time_t when = 0;
};

std::string joinPath(const std::string& dir, const std::string& name);
std::string parentOf(const std::string& path);
std::string baseName(const std::string& path);
bool isInside(const std::string& path, const std::string& dir);  // dir itself counts too
bool exists(const std::string& path);
bool isFolder(const std::string& path);
bool lessName(const std::string& a, const std::string& b);  // "Kniha 2" before "Kniha 10", "Čapek" next to "Capek"
void sortEntries(std::vector<Entry>& entries, Sort by);  // folders first; the same ones by name
bool matches(const std::string& name, const std::string& words);  // all of them, "capek" finds "Čapek"
std::string validName(const std::string& name);  // "" or the key of the reason why the storage cannot take it
std::string safeName(const std::string& text);   // without what the storage cannot take, may be empty
std::string extensionOf(const std::string& name);  // ".epub", ".fb2.zip" or ""
std::string freeName(const std::string& path);   // the path, or "name (2).epub" when it is taken
bool isBook(const std::string& name);
bool isPicture(const std::string& name);  // one that InkView can show
Kind kindOf(const std::string& name);      // by the type of the file, only for its icon
long long freeSpace(const std::string& path);    // -1 when unknown

class Files {
public:
    // roots: the storages, the first one is that of the reader. journal: file with the path of an unfinished copy.
    Files(std::vector<std::string> roots, std::string journal);

    const std::vector<std::string>& roots() const { return roots_; }
    std::string rootOf(const std::string& path) const;  // "" outside of the storages
    // Folders first. everything: also hidden ones and those of the system.
    std::vector<Entry> list(const std::string& dir, bool everything, bool& ok) const;
    int count(const std::string& dir, bool everything) const;

    // Looks through all storages except for the trash. At most limit entries, more: there would be others.
    std::vector<Found> find(const std::string& words, bool everything, size_t limit, bool& more, const Progress& progress) const;

    bool canChange(const std::string& path) const;   // may be moved, renamed or deleted
    bool canWriteTo(const std::string& dir) const;   // may get new files

    std::vector<std::string> conflicts(const std::vector<std::string>& names, const std::string& to) const;
    Result transfer(const std::vector<std::string>& names, const std::string& from, const std::string& to, bool move,
                    Conflict conflict, Progress& progress);
    Result rename(const std::string& dir, const std::string& from, const std::string& to);
    // The names the entries can really get, in the same order: a taken one gets a number, "" is for no change.
    std::vector<std::string> planNames(const std::string& dir, const std::vector<std::string>& names,
                                       const std::vector<std::string>& wanted) const;
    Result makeFolder(const std::string& dir, const std::string& name);
    long long measure(const std::string& path, int& files, const Progress& progress) const;

    // The size of all files in the folder; into sizes also those of all the folders in it.
    long long folderSizes(const std::string& dir, std::map<std::string, long long>& sizes, const Progress& progress) const;

    Result toTrash(const std::vector<std::string>& names, const std::string& dir);
    std::vector<Trashed> trash() const;  // the newest first
    Result restore(const std::vector<Trashed>& items);
    Result erase(const std::vector<Trashed>& items, Progress& progress);  // for good

    void cleanUp();  // removes what a copy interrupted by an empty battery left behind

private:
    void findIn(const std::string& root, const std::string& dir, const std::string& words, bool everything, size_t limit,
                int depth, std::vector<Found>& out, const Progress& progress) const;
    std::string trashOf(const std::string& root) const;
    bool trashOne(const std::string& path, std::string& id);
    bool restoreOne(const std::string& root, const std::string& id, const std::string& to);
    std::string transferOne(const std::string& src, std::string dst, bool move, Conflict conflict, bool& skipped,
                            Progress& progress);

    std::vector<std::string> roots_;
    std::string journal_;
};

}  // namespace ic
