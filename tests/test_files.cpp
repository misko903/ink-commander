#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "fsutil.h"
#include "test.h"

using namespace ic;

namespace {
struct Box {  // a storage with some books
    std::string root;
    Files files;
    static std::string make() {
        char t[] = "/tmp/ic-test-XXXXXX";
        return mkdtemp(t);
    }
    Box() : root(make()), files({root}, root + "/journal") {
        put("Knihy/Duna.epub", "duna");
        put("Knihy/Lem/Solaris.epub", "solaris");
        put("Stiahnute/Hobit.epub", "hobit");
        put("system/config/global.cfg", "cfg");
        put("applications/hra.app", "app");
    }
    ~Box() { if (system(("rm -rf " + root).c_str())) {} }
    std::string at(const std::string& p) const { return root + "/" + p; }
    void put(const std::string& p, const std::string& text) const {
        mk::makeDirs(parentOf(at(p)));
        mk::writeFileAtomic(at(p), text);
    }
    std::string get(const std::string& p) const {
        std::string s;
        return mk::readFile(at(p), s) ? s : "-";
    }
};
}  // namespace

TEST(sorting) {
    CHECK(lessName("Kniha 2", "Kniha 10"));
    CHECK(!lessName("Kniha 10", "kniha 2"));
    CHECK(lessName("Čapek", "Dante"));
    CHECK(lessName("asimov", "Čapek"));
    CHECK(lessName("Žltá", "zz"));
    CHECK(lessName("Hobit", "Hobit 2"));
    CHECK(!lessName("Ab", "Ab"));
}

TEST(sorting_by) {
    std::vector<Entry> v(4);
    v[0].name = "b.pdf"; v[0].size = 5; v[0].mtime = 30;
    v[1].name = "a.epub"; v[1].size = 9; v[1].mtime = 10;
    v[2].name = "c.EPUB"; v[2].size = 5; v[2].mtime = 20;
    v[3].name = "z"; v[3].dir = true;
    auto order = [&v](Sort by) {
        sortEntries(v, by);
        std::string s;
        for (const Entry& e : v) s += e.name[0];
        return s;
    };
    CHECK_EQ(order(Sort::Name), "zabc");
    CHECK_EQ(order(Sort::Newest), "zbca");
    CHECK_EQ(order(Sort::Oldest), "zacb");
    CHECK_EQ(order(Sort::Largest), "zabc");
    CHECK_EQ(order(Sort::Type), "zacb");
}

TEST(matching) {
    CHECK(matches("Karel Čapek - Krakatit.epub", "krakatit capek"));
    CHECK(matches("Karel C\xcc\x8c" "apek.epub", "čapek"));  // the accent on its own
    CHECK(!matches("Karel Čapek.epub", "capek matka"));
    CHECK(!matches("Duna.epub", "  "));
    CHECK(!matches("Duna.epub", ""));
}

TEST(finding) {
    Box b;
    bool more = true;
    Progress p;
    std::vector<Found> f = b.files.find("SOL", false, 10, more, p);
    CHECK_EQ(f.size(), size_t(1));
    CHECK_EQ(f[0].dir, b.at("Knihy/Lem"));
    CHECK_EQ(f[0].entry.name, "Solaris.epub");
    CHECK_EQ(f[0].entry.size, 7LL);
    CHECK(!more);
    f = b.files.find("lem", false, 10, more, p);
    CHECK(f.size() == 1 && f[0].entry.dir);
    CHECK(b.files.find("hra", false, 10, more, p).empty());  // the system is hidden
    CHECK_EQ(b.files.find("hra", true, 10, more, p).size(), size_t(1));
    CHECK_EQ(b.files.find("epub", false, 2, more, p).size(), size_t(2));
    CHECK(more);
    CHECK(b.files.toTrash({"Duna.epub"}, b.at("Knihy")).ok());
    CHECK(b.files.find("duna", true, 10, more, p).empty());  // nor in the trash
    p.cancel = true;
    CHECK(b.files.find("hobit", false, 10, more, p).empty());
}

TEST(safe_names) {
    CHECK_EQ(safeName("Duna: Mesiáš"), "Duna - Mesiáš");
    CHECK_EQ(safeName("  Kto   je?  \"X\" a/b..."), "Kto je 'X' a-b");
    CHECK_EQ(safeName(" ?. "), "");
    CHECK_EQ(validName(safeName(std::string(120, 'a') + std::string("áááááááááááááááááááááááááááááááááááááááááááááááááááááááááááááááááááá"))), "");
    CHECK_EQ(extensionOf("a.b.EPUB"), ".EPUB");
    CHECK_EQ(extensionOf("a.fb2.zip"), ".fb2.zip");
    CHECK_EQ(extensionOf("Dr. Who"), "");
    CHECK_EQ(extensionOf(".x"), "");
}

TEST(planned_names) {
    Box b;
    b.put("K/a.epub", "1");
    b.put("K/b.epub", "2");
    b.put("K/c.epub", "3");
    b.put("K/X.epub", "4");
    typedef std::vector<std::string> V;
    CHECK(b.files.planNames(b.at("K"), {"a.epub", "b.epub", "c.epub"}, {"X.epub", "X.epub", "c.epub"}) == (V{"X (2).epub", "X (3).epub", ""}));
    CHECK(b.files.planNames(b.at("K"), {"a.epub", "b.epub"}, {"A.epub", ""}) == (V{"A.epub", ""}));
    const V to = b.files.planNames(b.at("K"), {"a.epub", "b.epub"}, {"b.epub", "a.epub"});  // the names are still taken
    CHECK(to == (V{"b (2).epub", "a (2).epub"}));
    CHECK(b.files.rename(b.at("K"), "a.epub", to[0]).ok());
    CHECK_EQ(b.get("K/b (2).epub"), "1");
    CHECK_EQ(b.get("K/b.epub"), "2");
}

TEST(sizes_of_folders) {
    Box b;
    std::map<std::string, long long> s;
    Progress p;
    CHECK_EQ(b.files.folderSizes(b.root, s, p), 4LL + 7 + 5 + 3 + 3);
    CHECK_EQ(s[b.at("Knihy")], 11LL);
    CHECK_EQ(s[b.at("Knihy/Lem")], 7LL);
}

TEST(names) {
    CHECK_EQ(validName("Tichý Don 1.epub"), "");
    CHECK_EQ(validName(""), "err_name_empty");
    CHECK_EQ(validName(".."), "err_name_empty");
    CHECK_EQ(validName("a/b"), "err_name_chars");
    CHECK_EQ(validName("a?"), "err_name_chars");
    CHECK_EQ(validName("a."), "err_name_end");
    CHECK(isBook("X.FB2.ZIP"));
    CHECK(!isBook("X.zip"));
    CHECK(isPicture("a b.JPG"));
    CHECK(!isPicture("jpg"));
    CHECK(kindOf("X.FB2.ZIP") == Kind::Book);
    CHECK(kindOf("X.zip") == Kind::Archive);
    CHECK(kindOf("a b.PDF") == Kind::Pdf);
    CHECK(kindOf("a.txt") == Kind::Text);
    CHECK(kindOf("a.html") == Kind::Web);
    CHECK(kindOf("a.JPG") == Kind::Picture);
    CHECK(kindOf("a.mp3") == Kind::Music);
    CHECK(kindOf("InkCommander.app") == Kind::Program);
    CHECK(kindOf("state.cfg") == Kind::Settings);
    CHECK(kindOf("Roboto.ttf") == Kind::Font);
    CHECK(kindOf("LICENSE") == Kind::Other);
    CHECK(kindOf("zip") == Kind::Other);
    CHECK(kindOf("a.xyz") == Kind::Other);
}

TEST(listing_hides_the_system) {
    Box b;
    bool ok = false;
    auto l = b.files.list(b.root, false, ok);
    CHECK(ok);
    CHECK_EQ(l.size(), 2u);
    CHECK_EQ(l[0].name, "Knihy");
    CHECK_EQ(b.files.list(b.root, true, ok).size(), 4u);
    CHECK_EQ(b.files.count(b.at("Knihy"), false), 2);
    b.files.list("/etc", true, ok);
    CHECK(!ok);
    b.files.list(b.root + "/../", true, ok);
    CHECK(!ok);
}

TEST(protection) {
    Box b;
    CHECK(!b.files.canChange(b.root));
    CHECK(!b.files.canChange(b.at("system")));
    CHECK(!b.files.canChange(b.at("System/config")));
    CHECK(!b.files.canChange(b.at("applications")));
    CHECK(!b.files.canChange(b.at("applications/inkcommander/inkcommander")));
    CHECK(!b.files.canChange(b.at("Knihy/../system")));
    CHECK(!b.files.canChange("/etc/passwd"));
    CHECK(b.files.canChange(b.at("applications/hra.app")));
    CHECK(b.files.canChange(b.at("Knihy")));
    CHECK(!b.files.canWriteTo(b.at("system")));
    Progress p;
    CHECK_EQ(b.files.toTrash({"system"}, b.root).err, "err_protected");
    CHECK_EQ(b.files.transfer({"Duna.epub"}, b.at("Knihy"), b.at("system"), false, Conflict::Skip, p).err, "err_protected");
    CHECK_EQ(b.files.rename(b.root, "Knihy", "system2").err, "");
    CHECK_EQ(b.files.rename(b.root, "applications", "x").err, "err_protected");
    CHECK_EQ(b.get("system/config/global.cfg"), "cfg");
}

TEST(copy_and_move) {
    Box b;
    Progress p;
    Result r = b.files.transfer({"Duna.epub", "Lem"}, b.at("Knihy"), b.at("Stiahnute"), false, Conflict::Skip, p);
    CHECK_EQ(r.err, "");
    CHECK_EQ(r.done, 2);
    CHECK_EQ(p.now.load(), 11);
    CHECK_EQ(p.total.load(), 11);
    CHECK_EQ(b.get("Stiahnute/Lem/Solaris.epub"), "solaris");
    CHECK_EQ(b.get("Knihy/Duna.epub"), "duna");
    CHECK(!exists(b.at("journal")));
    r = b.files.transfer({"Hobit.epub"}, b.at("Stiahnute"), b.at("Knihy"), true, Conflict::Skip, p);
    CHECK_EQ(r.err, "");
    CHECK_EQ(b.get("Knihy/Hobit.epub"), "hobit");
    CHECK(!exists(b.at("Stiahnute/Hobit.epub")));
}

TEST(conflicts) {
    Box b;
    Progress p;
    b.put("Stiahnute/Duna.epub", "stara");
    const std::string k = b.at("Knihy"), s = b.at("Stiahnute");
    CHECK_EQ(b.files.conflicts({"Duna.epub", "Lem"}, s).size(), 1u);
    CHECK_EQ(b.files.transfer({"Duna.epub"}, k, s, true, Conflict::Skip, p).skipped, 1);
    CHECK_EQ(b.get("Knihy/Duna.epub"), "duna");
    CHECK_EQ(b.files.transfer({"Duna.epub"}, k, s, false, Conflict::KeepBoth, p).err, "");
    CHECK_EQ(b.get("Stiahnute/Duna (2).epub"), "duna");
    CHECK_EQ(b.get("Stiahnute/Duna.epub"), "stara");
    CHECK_EQ(b.files.transfer({"Duna.epub"}, k, s, true, Conflict::Replace, p).err, "");
    CHECK_EQ(b.get("Stiahnute/Duna.epub"), "duna");
    // the replaced one can be brought back
    auto t = b.files.trash();
    CHECK_EQ(t.size(), 1u);
    CHECK_EQ(b.files.restore(t).err, "");
    CHECK_EQ(b.get("Stiahnute/Duna (3).epub"), "stara");
}

TEST(never_into_itself) {
    Box b;
    Progress p;
    CHECK_EQ(b.files.transfer({"Knihy"}, b.root, b.at("Knihy/Lem"), true, Conflict::Skip, p).err, "err_into_itself");
    CHECK_EQ(b.files.transfer({"Knihy"}, b.root, b.at("Knihy"), false, Conflict::Skip, p).err, "err_into_itself");
    CHECK_EQ(b.files.transfer({"Duna.epub"}, b.at("Knihy"), b.at("Knihy"), true, Conflict::Replace, p).err, "err_same_folder");
    // replacing a folder by one that lies in it
    b.put("Knihy/Lem/Knihy/x.epub", "x");
    CHECK_EQ(b.files.transfer({"Knihy"}, b.at("Knihy/Lem"), b.root, true, Conflict::Replace, p).err, "err_into_itself");
    CHECK_EQ(b.get("Knihy/Lem/Knihy/x.epub"), "x");
    CHECK_EQ(b.get("Knihy/Duna.epub"), "duna");
}

TEST(cancel_leaves_nothing) {
    Box b;
    Progress p;
    p.cancel = true;
    CHECK_EQ(b.files.transfer({"Duna.epub"}, b.at("Knihy"), b.at("Stiahnute"), false, Conflict::Skip, p).err, "cancelled");
    CHECK_EQ(b.files.count(b.at("Stiahnute"), true), 1);
}

TEST(trash) {
    Box b;
    CHECK_EQ(b.files.toTrash({"Duna.epub", "Lem"}, b.at("Knihy")).done, 2);
    CHECK_EQ(b.files.count(b.at("Knihy"), true), 0);
    auto t = b.files.trash();
    CHECK_EQ(t.size(), 2u);
    rmdir(b.at("Knihy").c_str());  // restoring makes the folder again
    CHECK_EQ(b.files.restore(t).done, 2);
    CHECK_EQ(b.get("Knihy/Lem/Solaris.epub"), "solaris");
    CHECK_EQ(b.files.trash().size(), 0u);
    b.files.toTrash({"Knihy"}, b.root);
    Progress p;
    CHECK_EQ(b.files.erase(b.files.trash(), p).err, "");
    CHECK_EQ(b.files.trash().size(), 0u);
    CHECK_EQ(b.get("Stiahnute/Hobit.epub"), "hobit");
    Trashed bad;
    bad.root = b.root;
    bad.id = "../../../Stiahnute";
    CHECK_EQ(b.files.erase({bad}, p).err, "err_io");
    CHECK_EQ(b.get("Stiahnute/Hobit.epub"), "hobit");
}

TEST(renaming) {
    Box b;
    CHECK_EQ(b.files.rename(b.at("Knihy"), "Duna.epub", "Duna 1.epub").err, "");
    CHECK_EQ(b.get("Knihy/Duna 1.epub"), "duna");
    CHECK_EQ(b.files.rename(b.at("Knihy"), "Duna 1.epub", "Lem").err, "err_exists");
    CHECK_EQ(b.files.rename(b.at("Knihy"), "Duna 1.epub", "../x").err, "err_name_chars");
    CHECK_EQ(b.files.makeFolder(b.root, "Nový").err, "");
    CHECK_EQ(b.files.makeFolder(b.root, "Nový").err, "err_exists");
    CHECK_EQ(b.files.makeFolder(b.root, "system").err, "err_protected");
}

TEST(interrupted_copy) {
    Box b;
    b.put("Stiahnute/.ic-part", "half");
    b.put("journal", b.at("Stiahnute/.ic-part"));
    b.files.cleanUp();
    CHECK(!exists(b.at("Stiahnute/.ic-part")));
    b.put("journal", b.at("Knihy"));  // a broken note must not delete books
    b.files.cleanUp();
    CHECK_EQ(b.get("Knihy/Duna.epub"), "duna");
}

// Two storages, so that a move has to copy. /dev/shm is another file system than /tmp.
TEST(move_to_the_card) {
    char c[] = "/dev/shm/ic-card-XXXXXX";
    if (!mkdtemp(c)) return;
    Box b;
    Files f({b.root, c}, b.root + "/journal");
    Progress p;
    CHECK_EQ(f.transfer({"Knihy"}, b.root, c, true, Conflict::Skip, p).err, "");
    CHECK(exists(std::string(c) + "/Knihy/Lem/Solaris.epub"));
    CHECK(!exists(b.at("Knihy")));
    CHECK_EQ(f.toTrash({"Knihy"}, c).err, "");
    CHECK_EQ(f.trash().size(), 1u);
    CHECK_EQ(f.restore(f.trash()).err, "");
    CHECK(exists(std::string(c) + "/Knihy/Duna.epub"));
    if (system((std::string("rm -rf ") + c).c_str())) {}
}
