#include "files.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utime.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "fsutil.h"

namespace ic {

namespace {

const char* const PART = ".ic-part";  // the name of an unfinished copy
const char* const OWN = "/system/ink-commander";
const long long RESERVE = 8LL << 20;  // left free, the firmware needs some space too

// The base letters of U+00C0 to U+017F, for sorting.
const char LATIN[] =
    "aaaaaaaceeeeiiiidnooooo*ouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiijjjjkkklllllll"
    "lllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
static_assert(sizeof LATIN == 193, "one letter for each of the 192 characters");

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

std::string folded(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0xc3 && c <= 0xc5 && i + 1 < s.size()) {
            const int code = ((c & 0x1f) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3f)) - 0xc0;
            if (code >= 0 && code < 192) {
                out += LATIN[code];
                ++i;
                continue;
            }
        }
        if ((c == 0xcc || (c == 0xcd && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) < 0xb0)) && i + 1 < s.size()) {
            ++i;  // an accent written on its own, as a Mac does
            continue;
        }
        out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : static_cast<char>(c);
    }
    return out;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

std::string partAfter(const std::string& path, const std::string& root) {  // the first folder below the root
    if (path.size() <= root.size() + 1) return "";
    const size_t start = root.size() + 1, end = path.find('/', start);
    return lower(path.substr(start, end == std::string::npos ? std::string::npos : end - start));
}

bool hasDots(const std::string& path) {
    const std::string p = path + "/";
    return p.find("/../") != std::string::npos || p.find("/./") != std::string::npos || p.find("//") != std::string::npos;
}

std::string reason() {  // of the last system call
    return errno == ENOSPC ? "err_space" : errno == EACCES || errno == EROFS || errno == EPERM ? "err_readonly" : "err_io";
}

bool removeTree(const std::string& path, const Progress* progress) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0;
    std::vector<std::string> names;
    DIR* d = opendir(path.c_str());
    if (!d) return false;
    while (dirent* e = readdir(d))
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) names.push_back(e->d_name);
    closedir(d);
    for (const std::string& n : names)
        if ((progress && progress->cancel.load()) || !removeTree(path + "/" + n, progress)) return false;
    return rmdir(path.c_str()) == 0;
}

std::string copyFile(const std::string& src, const std::string& dst, const struct stat& st, Progress& progress) {
    const int in = open(src.c_str(), O_RDONLY);
    if (in < 0) return reason();
    const int out = open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        const std::string err = reason();
        close(in);
        return err;
    }
    std::vector<char> buf(256 * 1024);
    std::string err;
    long long copied = 0;
    while (err.empty()) {
        if (progress.cancel.load()) {
            err = "cancelled";
            break;
        }
        const ssize_t n = read(in, buf.data(), buf.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) err = reason();
        if (n <= 0) break;
        for (ssize_t done = 0; done < n && err.empty();) {
            const ssize_t w = write(out, buf.data() + done, static_cast<size_t>(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) err = reason();
            else done += w;
        }
        copied += n;
        progress.now += n;
    }
    if (err.empty() && fsync(out) != 0) err = reason();
    if (close(out) != 0 && err.empty()) err = reason();
    close(in);
    if (err.empty() && copied != static_cast<long long>(st.st_size)) err = "err_io";
    struct utimbuf times = {st.st_mtime, st.st_mtime};
    if (err.empty()) utime(dst.c_str(), &times);  // only for the looks
    return err;
}

std::string copyTree(const std::string& src, const std::string& dst, Progress& progress) {
    struct stat st;
    if (lstat(src.c_str(), &st) != 0) return reason();
    if (S_ISREG(st.st_mode)) return copyFile(src, dst, st, progress);
    if (!S_ISDIR(st.st_mode)) return "err_special";
    if (mkdir(dst.c_str(), 0755) != 0) return reason();
    std::vector<std::string> names;
    DIR* d = opendir(src.c_str());
    if (!d) return reason();
    while (dirent* e = readdir(d))
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) names.push_back(e->d_name);
    closedir(d);
    for (const std::string& n : names) {
        const std::string err = copyTree(src + "/" + n, dst + "/" + n, progress);
        if (!err.empty()) return err;
    }
    return "";
}

bool sameFile(const std::string& a, const std::string& b) {
    struct stat x, y;
    return lstat(a.c_str(), &x) == 0 && lstat(b.c_str(), &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

}  // namespace

std::string joinPath(const std::string& dir, const std::string& name) { return dir + "/" + name; }
std::string parentOf(const std::string& path) { return path.substr(0, path.find_last_of('/')); }
std::string baseName(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

bool isInside(const std::string& path, const std::string& dir) {
    // the storage does not tell small and capital letters apart
    const std::string p = lower(path), d = lower(dir);
    return p == d || p.compare(0, d.size() + 1, d + "/") == 0;
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

bool isFolder(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool lessName(const std::string& a, const std::string& b) {
    const std::string x = folded(a), y = folded(b);
    size_t i = 0, j = 0;
    while (i < x.size() && j < y.size()) {
        if (digit(x[i]) && digit(y[j])) {
            while (i < x.size() && x[i] == '0') ++i;
            while (j < y.size() && y[j] == '0') ++j;
            const size_t i0 = i, j0 = j;
            while (i < x.size() && digit(x[i])) ++i;
            while (j < y.size() && digit(y[j])) ++j;
            if (i - i0 != j - j0) return i - i0 < j - j0;
            const int c = x.compare(i0, i - i0, y, j0, j - j0);
            if (c) return c < 0;
        } else {
            if (x[i] != y[j]) return static_cast<unsigned char>(x[i]) < static_cast<unsigned char>(y[j]);
            ++i;
            ++j;
        }
    }
    if (x.size() - i != y.size() - j) return x.size() - i < y.size() - j;
    return a < b;
}

void sortEntries(std::vector<Entry>& entries, Sort by) {
    auto type = [](const Entry& e) {
        const size_t dot = e.name.find_last_of('.');
        return e.dir || dot == std::string::npos || dot == 0 ? std::string() : lower(e.name.substr(dot));
    };
    std::sort(entries.begin(), entries.end(), [by, type](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        if (by == Sort::Newest && a.mtime != b.mtime) return a.mtime > b.mtime;
        if (by == Sort::Oldest && a.mtime != b.mtime) return a.mtime < b.mtime;
        if (by == Sort::Largest && a.size != b.size) return a.size > b.size;
        if (by == Sort::Type) {
            const int c = type(a).compare(type(b));
            if (c) return c < 0;
        }
        return lessName(a.name, b.name);
    });
}

bool matches(const std::string& name, const std::string& words) {
    const std::string in = folded(name), all = folded(words);
    bool any = false;
    for (size_t i = 0; (i = all.find_first_not_of(' ', i)) != std::string::npos;) {
        const size_t end = std::min(all.find(' ', i), all.size());
        if (in.find(all.substr(i, end - i)) == std::string::npos) return false;
        any = true;
        i = end;
    }
    return any;
}

std::string validName(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return "err_name_empty";
    for (const char c : name)
        if (static_cast<unsigned char>(c) < 32 || std::strchr("\\/:*?\"<>|", c)) return "err_name_chars";
    if (name.back() == '.' || name.back() == ' ' || name.front() == ' ') return "err_name_end";
    if (name.size() > 240) return "err_name_long";
    return "";
}

std::string safeName(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == ':' && i + 1 < text.size() && text[i + 1] == ' ') out += ' ';  // "Dune: Messiah" becomes "Dune - Messiah"
        if (c == ':' || c == '/' || c == '\\' || c == '|') c = '-';
        if (c == '"') c = '\'';
        if (static_cast<unsigned char>(c) < 32) c = ' ';
        if (std::strchr("*?<>", c) || (c == ' ' && (out.empty() || out.back() == ' '))) continue;
        out += c;
    }
    size_t n = std::min<size_t>(out.size(), 180);
    while (n < out.size() && n > 0 && (static_cast<unsigned char>(out[n]) & 0xc0) == 0x80) --n;  // not in the middle of a letter
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) --n;
    return out.substr(0, n);
}

std::string extensionOf(const std::string& name) {
    const std::string n = lower(name);
    if (n.size() > 8 && n.compare(n.size() - 8, 8, ".fb2.zip") == 0) return name.substr(name.size() - 8);
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 || name.size() - dot > 6 || name.find(' ', dot) != std::string::npos ? "" : name.substr(dot);
}

std::string freeName(const std::string& path) {
    if (!exists(path)) return path;
    const std::string dir = parentOf(path), name = baseName(path);
    size_t dot = isFolder(path) ? std::string::npos : name.find_last_of('.');
    if (dot == 0 || dot == std::string::npos) dot = name.size();
    for (int i = 2;; ++i) {
        const std::string p = joinPath(dir, name.substr(0, dot) + " (" + std::to_string(i) + ")" + name.substr(dot));
        if (!exists(p)) return p;
    }
}

bool isBook(const std::string& name) {
    static const char* const TYPES[] = {".epub", ".pdf", ".fb2", ".fb2.zip", ".mobi", ".azw", ".azw3", ".prc", ".djvu", ".djv",
                                        ".txt", ".rtf", ".doc", ".docx", ".htm", ".html", ".chm", ".cbr", ".cbz", ".tcr", ".acsm"};
    const std::string n = lower(name);
    for (const char* t : TYPES) {
        const size_t len = std::strlen(t);
        if (n.size() > len && n.compare(n.size() - len, len, t) == 0) return true;
    }
    return false;
}

bool isPicture(const std::string& name) {
    const std::string end = lower(extensionOf(name));
    return end == ".jpg" || end == ".jpeg" || end == ".png";
}

Kind kindOf(const std::string& name) {
    static const std::map<std::string, Kind> KINDS = {
        {".pdf", Kind::Pdf},
        {".txt", Kind::Text}, {".rtf", Kind::Text}, {".doc", Kind::Text}, {".docx", Kind::Text}, {".odt", Kind::Text},
        {".md", Kind::Text}, {".log", Kind::Text}, {".csv", Kind::Text},
        {".htm", Kind::Web}, {".html", Kind::Web},
        {".jpg", Kind::Picture}, {".jpeg", Kind::Picture}, {".png", Kind::Picture}, {".bmp", Kind::Picture},
        {".gif", Kind::Picture}, {".svg", Kind::Picture}, {".webp", Kind::Picture}, {".tif", Kind::Picture}, {".tiff", Kind::Picture},
        {".mp3", Kind::Music}, {".m4a", Kind::Music}, {".m4b", Kind::Music}, {".ogg", Kind::Music}, {".opus", Kind::Music},
        {".flac", Kind::Music}, {".wav", Kind::Music}, {".aac", Kind::Music}, {".wma", Kind::Music},
        {".zip", Kind::Archive}, {".rar", Kind::Archive}, {".7z", Kind::Archive}, {".tar", Kind::Archive}, {".gz", Kind::Archive},
        {".tgz", Kind::Archive}, {".bz2", Kind::Archive}, {".xz", Kind::Archive},
        {".app", Kind::Program}, {".sh", Kind::Program}, {".lua", Kind::Program}, {".py", Kind::Program},
        {".cfg", Kind::Settings}, {".conf", Kind::Settings}, {".ini", Kind::Settings}, {".json", Kind::Settings}, {".xml", Kind::Settings},
        {".ttf", Kind::Font}, {".otf", Kind::Font}, {".ttc", Kind::Font}};
    const auto it = KINDS.find(lower(extensionOf(name)));
    return it != KINDS.end() ? it->second : isBook(name) ? Kind::Book : Kind::Other;
}

long long freeSpace(const std::string& path) {
    struct statvfs s;
    return statvfs(path.c_str(), &s) == 0 ? static_cast<long long>(s.f_bavail) * static_cast<long long>(s.f_frsize) : -1;
}

Files::Files(std::vector<std::string> roots, std::string journal) : roots_(std::move(roots)), journal_(std::move(journal)) {}

std::string Files::rootOf(const std::string& path) const {
    if (hasDots(path)) return "";
    for (const std::string& r : roots_)
        if (isInside(path, r)) return r;
    return "";
}

namespace {
bool shown(const std::string& root, const std::string& dir, const std::string& name) {
    if (name.empty() || name[0] == '.') return false;
    if (dir != root) return true;
    const std::string n = lower(name);
    return n != "system" && n != "applications" && n != "system volume information" && n != "$recycle.bin" && n != "lost.dir" &&
           n != "lost+found";
}
}  // namespace

std::vector<Entry> Files::list(const std::string& dir, bool everything, bool& ok) const {
    std::vector<Entry> out;
    const std::string root = rootOf(dir);
    DIR* d = root.empty() ? nullptr : opendir(dir.c_str());
    ok = d != nullptr;
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name == "." || name == ".." || name == PART || (!everything && !shown(root, dir, name))) continue;
        struct stat st;
        if (lstat(joinPath(dir, name).c_str(), &st) != 0 || !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))) continue;
        Entry x;
        x.name = name;
        x.dir = S_ISDIR(st.st_mode);
        x.size = x.dir ? 0 : static_cast<long long>(st.st_size);
        x.mtime = st.st_mtime;
        out.push_back(x);
    }
    closedir(d);
    sortEntries(out, Sort::Name);
    return out;
}

void Files::findIn(const std::string& root, const std::string& dir, const std::string& words, bool everything, size_t limit,
                   int depth, std::vector<Found>& out, const Progress& progress) const {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> folders;  // entered after this one is closed
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (progress.cancel.load() || out.size() > limit) break;
        if (name == "." || name == ".." || name == PART || (!everything && !shown(root, dir, name))) continue;
        const std::string path = joinPath(dir, name);
        const bool hit = matches(name, words);
        struct stat st;
        if (hit || e->d_type == DT_UNKNOWN) {  // the others are not worth the time
            if (lstat(path.c_str(), &st) != 0 || !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))) continue;
        } else {
            st.st_mode = e->d_type == DT_DIR ? S_IFDIR : S_IFREG;
        }
        const bool folder = S_ISDIR(st.st_mode);
        if (folder && lower(path) == lower(trashOf(root))) continue;
        if (folder && depth < 40) folders.push_back(path);
        if (!hit) continue;
        Found f;
        f.dir = dir;
        f.entry.name = name;
        f.entry.dir = folder;
        f.entry.size = folder ? 0 : static_cast<long long>(st.st_size);
        f.entry.mtime = st.st_mtime;
        out.push_back(f);
    }
    closedir(d);
    for (const std::string& f : folders) findIn(root, f, words, everything, limit, depth + 1, out, progress);
}

std::vector<Found> Files::find(const std::string& words, bool everything, size_t limit, bool& more, const Progress& progress) const {
    std::vector<Found> out;
    for (const std::string& r : roots_) findIn(r, r, words, everything, limit, 0, out, progress);
    more = out.size() > limit;
    if (more) out.resize(limit);
    std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) {
        if (a.entry.dir != b.entry.dir) return a.entry.dir;
        return a.entry.name != b.entry.name ? lessName(a.entry.name, b.entry.name) : a.dir < b.dir;
    });
    return out;
}

int Files::count(const std::string& dir, bool everything) const {
    int n = 0;
    const std::string root = rootOf(dir);
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..") && (everything || shown(root, dir, e->d_name))) ++n;
        closedir(d);
    }
    return n;
}

bool Files::canChange(const std::string& path) const {
    const std::string root = rootOf(path);
    if (root.empty() || path.size() <= root.size() + 1) return false;
    if (partAfter(path, root) == "system" || isInside(root + "/applications", path)) return false;
    // not the program that is running now
    return !isInside(path, root + "/applications/inkcommander") && !isInside(path, root + "/applications/InkCommander.app");
}

bool Files::canWriteTo(const std::string& dir) const {
    const std::string root = rootOf(dir);
    return !root.empty() && partAfter(dir, root) != "system" && !isInside(dir, root + "/applications/inkcommander");
}

std::vector<std::string> Files::conflicts(const std::vector<std::string>& names, const std::string& to) const {
    std::vector<std::string> out;
    for (const std::string& n : names)
        if (exists(joinPath(to, n))) out.push_back(n);
    return out;
}

long long Files::measure(const std::string& path, int& files, const Progress& progress) const {
    struct stat st;
    if (progress.cancel.load() || lstat(path.c_str(), &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) {
        ++files;
        return static_cast<long long>(st.st_size);
    }
    long long sum = 0;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d))
            if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) sum += measure(joinPath(path, e->d_name), files, progress);
        closedir(d);
    }
    return sum;
}

long long Files::folderSizes(const std::string& dir, std::map<std::string, long long>& sizes, const Progress& progress) const {
    long long sum = 0;
    std::vector<std::string> folders;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            struct stat st;
            const std::string path = joinPath(dir, e->d_name);
            if (progress.cancel.load()) break;
            if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..") || lstat(path.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) folders.push_back(path);
            else if (S_ISREG(st.st_mode)) sum += static_cast<long long>(st.st_size);
        }
        closedir(d);
    }
    for (const std::string& f : folders) sum += folderSizes(f, sizes, progress);
    sizes[dir] = sum;
    return sum;
}

std::string Files::transferOne(const std::string& src, std::string dst, bool move, Conflict conflict, bool& skipped,
                               Progress& progress) {
    const std::string dir = parentOf(dst);
    struct stat from, to;
    if (lstat(src.c_str(), &from) != 0) return "err_gone";
    if (stat(dir.c_str(), &to) != 0) return "err_gone";
    if (move && !canChange(src)) return "err_protected";
    if (isInside(dir, src)) return "err_into_itself";
    bool replace = false;
    if (exists(dst)) {
        if (conflict == Conflict::Skip) {
            skipped = true;
            return "";
        }
        if (conflict == Conflict::KeepBoth) {
            dst = freeName(dst);
        } else {
            // the folder that would be replaced must not hold the source
            if (isInside(src, dst) || sameFile(src, dst)) return "err_into_itself";
            if (!canChange(dst)) return "err_protected";
            replace = true;
        }
    }
    const std::string root = rootOf(dst);
    std::string id;
    if (move && from.st_dev == to.st_dev) {
        if (replace && !trashOne(dst, id)) return "err_trash";
        if (::rename(src.c_str(), dst.c_str()) == 0) return "";
        const int e = errno;
        if (replace) restoreOne(root, id, dst);
        errno = e;
        if (e != EXDEV) return reason();
        id.clear();
    }
    // The copy has another name until it is whole: neither Cancel nor an empty battery leaves half a book.
    const std::string part = joinPath(dir, PART);
    if (!removeTree(part, nullptr)) return "err_io";
    if (!mk::writeFileAtomic(journal_, part)) return "err_io";
    std::string err = copyTree(src, part, progress);
    if (err.empty() && replace && !trashOne(dst, id)) err = "err_trash";
    if (err.empty() && ::rename(part.c_str(), dst.c_str()) != 0) {
        err = reason();
        if (replace) restoreOne(root, id, dst);
    }
    if (!err.empty()) removeTree(part, nullptr);
    unlink(journal_.c_str());
    if (err.empty() && move) {
        sync();  // the copy must be on the storage before its source goes
        if (!removeTree(src, nullptr)) err = "err_source_left";
    }
    return err;
}

Result Files::transfer(const std::vector<std::string>& names, const std::string& from, const std::string& to, bool move,
                       Conflict conflict, Progress& progress) {
    Result r;
    if (rootOf(from).empty() || !canWriteTo(to)) {
        r.err = "err_protected";
        r.name = baseName(to);
        return r;
    }
    if (isInside(from, to) && isInside(to, from)) {
        r.err = "err_same_folder";
        return r;
    }
    struct stat a, b;
    const bool copying = !move || stat(from.c_str(), &a) != 0 || stat(to.c_str(), &b) != 0 || a.st_dev != b.st_dev;
    if (copying) {
        int files = 0;
        long long total = 0;
        for (const std::string& n : names)
            if (conflict != Conflict::Skip || !exists(joinPath(to, n))) total += measure(joinPath(from, n), files, progress);
        progress.total = total;
        const long long free = freeSpace(to);
        if (free >= 0 && free < total + RESERVE) {
            r.err = "err_space";
            return r;
        }
    }
    for (const std::string& n : names) {
        bool skipped = false;
        r.err = progress.cancel.load() ? "cancelled" : transferOne(joinPath(from, n), joinPath(to, n), move, conflict, skipped, progress);
        if (!r.err.empty()) {
            r.name = n;
            break;
        }
        ++(skipped ? r.skipped : r.done);
    }
    sync();
    return r;
}

Result Files::rename(const std::string& dir, const std::string& from, const std::string& to) {
    Result r;
    r.name = from;
    const std::string src = joinPath(dir, from), dst = joinPath(dir, to);
    r.err = validName(to);
    if (!r.err.empty() || from == to) return r;
    if (!canChange(src) || !canWriteTo(dir) || !canChange(dst)) {
        r.err = "err_protected";
    } else if (!exists(src)) {
        r.err = "err_gone";
    } else if (exists(dst) && !sameFile(src, dst)) {
        r.err = "err_exists";
        r.name = to;
    } else if (exists(dst)) {  // only small and capital letters differ: FAT needs a name in between
        const std::string between = freeName(joinPath(dir, to + "~"));
        if (::rename(src.c_str(), between.c_str()) != 0) r.err = reason();
        else if (::rename(between.c_str(), dst.c_str()) != 0) {
            r.err = reason();
            ::rename(between.c_str(), src.c_str());
        }
    } else if (::rename(src.c_str(), dst.c_str()) != 0) {
        r.err = reason();
    }
    if (r.ok()) r.done = 1;
    sync();
    return r;
}

std::vector<std::string> Files::planNames(const std::string& dir, const std::vector<std::string>& names,
                                          const std::vector<std::string>& wanted) const {
    std::vector<std::string> out;
    std::set<std::string> used;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string to = wanted[i];
        if (to == names[i] || !validName(to).empty()) to = "";
        const std::string end = extensionOf(to), stem = to.substr(0, to.size() - end.size());
        for (int n = 2; !to.empty(); ++n) {
            const std::string path = joinPath(dir, to);
            if (!used.count(lower(to)) && (!exists(path) || sameFile(path, joinPath(dir, names[i])))) break;
            to = stem + " (" + std::to_string(n) + ")" + end;
            if (to == names[i]) to = "";  // it has got its number before
        }
        if (!to.empty()) used.insert(lower(to));
        out.push_back(to);
    }
    return out;
}

Result Files::makeFolder(const std::string& dir, const std::string& name) {
    Result r;
    r.name = name;
    const std::string path = joinPath(dir, name);
    r.err = validName(name);
    if (!r.err.empty()) return r;
    if (!canWriteTo(dir) || !canChange(path)) r.err = "err_protected";
    else if (exists(path)) r.err = "err_exists";
    else if (mkdir(path.c_str(), 0755) != 0) r.err = reason();
    else r.done = 1;
    return r;
}

// --- the trash: <root>/system/ink-commander/trash/<id>/info and <id>/item/<name> ---

std::string Files::trashOf(const std::string& root) const { return root + OWN + "/trash"; }

bool Files::trashOne(const std::string& path, std::string& id) {
    const std::string root = rootOf(path);
    if (root.empty() || !canChange(path) || !exists(path)) return false;
    char stamp[32];
    static int counter = 0;
    std::string box;
    do {
        std::snprintf(stamp, sizeof stamp, "%010lld-%04d", static_cast<long long>(std::time(nullptr)), counter++ % 10000);
        box = joinPath(trashOf(root), stamp);
    } while (exists(box));
    id = stamp;
    if (mk::makeDirs(box + "/item") && mk::writeFileAtomic(box + "/info", path.substr(root.size() + 1)) &&
        ::rename(path.c_str(), joinPath(box + "/item", baseName(path)).c_str()) == 0)
        return true;
    // only what was made here, never a tree
    unlink((box + "/info").c_str());
    rmdir((box + "/item").c_str());
    rmdir(box.c_str());
    return false;
}

bool Files::restoreOne(const std::string& root, const std::string& id, const std::string& to) {
    const std::string box = joinPath(trashOf(root), id);
    DIR* d = opendir((box + "/item").c_str());
    if (!d) return false;
    std::string name;
    while (dirent* e = readdir(d))
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) name = e->d_name;
    closedir(d);
    if (name.empty() || ::rename(joinPath(box + "/item", name).c_str(), to.c_str()) != 0) return false;
    unlink((box + "/info").c_str());
    rmdir((box + "/item").c_str());
    rmdir(box.c_str());
    return true;
}

Result Files::toTrash(const std::vector<std::string>& names, const std::string& dir) {
    Result r;
    for (const std::string& n : names) {
        const std::string path = joinPath(dir, n);
        std::string id;
        if (!canChange(path)) r.err = "err_protected";
        else if (!exists(path)) r.err = "err_gone";
        else if (!trashOne(path, id)) r.err = "err_trash";
        if (!r.err.empty()) {
            r.name = n;
            break;
        }
        ++r.done;
    }
    sync();
    return r;
}

std::vector<Trashed> Files::trash() const {
    std::vector<Trashed> out;
    for (const std::string& root : roots_)
        for (const std::string& id : mk::listSubdirs(trashOf(root))) {
            const std::string box = joinPath(trashOf(root), id);
            Trashed t;
            t.id = id;
            t.root = root;
            t.when = static_cast<std::time_t>(std::atoll(id.c_str()));
            if (DIR* d = opendir((box + "/item").c_str())) {
                while (dirent* e = readdir(d))
                    if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) t.name = e->d_name;
                closedir(d);
            }
            if (t.name.empty()) continue;
            if (!mk::readFile(box + "/info", t.original) || t.original.empty()) t.original = t.name;
            t.dir = isFolder(joinPath(box + "/item", t.name));
            out.push_back(t);
        }
    std::sort(out.begin(), out.end(), [](const Trashed& a, const Trashed& b) { return a.id > b.id; });
    return out;
}

Result Files::restore(const std::vector<Trashed>& items) {
    Result r;
    for (const Trashed& t : items) {
        std::string to = joinPath(t.root, t.original);
        if (!canChange(to) || !canWriteTo(parentOf(to))) to = joinPath(t.root, t.name);
        if (!canChange(to)) r.err = "err_protected";
        else if (!mk::makeDirs(parentOf(to))) r.err = "err_io";
        else if (!restoreOne(t.root, t.id, freeName(to))) r.err = "err_io";
        if (!r.err.empty()) {
            r.name = t.name;
            break;
        }
        ++r.done;
    }
    sync();
    return r;
}

Result Files::erase(const std::vector<Trashed>& items, Progress& progress) {
    Result r;
    progress.total = static_cast<long long>(items.size());
    for (const Trashed& t : items) {
        const bool known = t.id.find_first_not_of("0123456789-") == std::string::npos && !t.id.empty() &&
                           std::find(roots_.begin(), roots_.end(), t.root) != roots_.end();
        // the item goes before its note, so that an interrupted one can still be listed
        const std::string box = joinPath(trashOf(t.root), t.id);
        if (progress.cancel.load()) r.err = "cancelled";
        else if (!known || !removeTree(box + "/item", &progress) || !removeTree(box, nullptr))
            r.err = progress.cancel.load() ? "cancelled" : "err_io";
        if (!r.err.empty()) {
            r.name = t.name;
            break;
        }
        ++r.done;
        ++progress.now;
    }
    sync();
    return r;
}

void Files::cleanUp() {
    std::string part;
    if (!mk::readFile(journal_, part)) return;
    if (!rootOf(part).empty() && baseName(part) == PART) removeTree(part, nullptr);
    unlink(journal_.c_str());
}

}  // namespace ic
