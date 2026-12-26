// progress_path_test.exe WORKDIR: where the reading places are kept
// (main/viewer/progress_path, docs/storage-ja.md 2.3):
// the file name and its folder of 16, the flat files of before told apart,
// and their clean-up (ours only, once, the mark).
//
// The save and the read themselves (comic_reader.cc) are not built here:
// only their paths change, made by PathFor().

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include <direct.h>

#include "progress_path.h"

namespace pp = viewer::progress_path;

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

void Touch(const std::string& path) {
    std::ofstream(path, std::ios::binary) << "x";
}

bool Exists(const std::string& path) {
    return std::ifstream(path).good();
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: progress_path_test WORKDIR\n");
        return 2;
    }
    _mkdir(argv[1]);
    if (_chdir(argv[1]) != 0) return 2;

    // The name: FNV-1a 64 of the path, as before (the same hash, so the same
    // book keeps one name); its folder is the hash's first digit.
    const char* book = "/sdcard/comics/a.cbz";
    Check(pp::PathHash(book) == 0xbcb222032a20af8fULL, "the hash is FNV-1a 64 of the path (as before)");
    char path[96];
    pp::PathFor("data/books", book, path, sizeof(path));
    Check(std::string(path) == "data/books/b/bcb222032a20af8f.bin", std::string("the file: ") + path);
    char folder[96];
    pp::FolderFor("data/books", book, folder, sizeof(folder));
    Check(std::string(folder) == "data/books/b", std::string("its folder: ") + folder);
    int spread[16] = {};
    for (int i = 0; i < 400; ++i) {
        char name[64];
        std::snprintf(name, sizeof(name), "/sdcard/comics/Series/Book %03d.cbz", i);
        pp::PathFor("d", name, path, sizeof(path));
        const char c = path[2];
        ++spread[c >= 'a' ? c - 'a' + 10 : c - '0'];
    }
    int most = 0;
    for (int n : spread) most = n > most ? n : most;
    Check(most < 50, "400 books spread over the 16 folders (at most " + std::to_string(most) + " in one)");

    // The flat files of before.
    Check(pp::IsFlatName("bcb222032a20af8f.bin"), "a place of before");
    Check(pp::IsFlatName("bcb222032a20af8f.bin.tmp"), "its half-written one");
    Check(!pp::IsFlatName("b"), "a folder of 16: not");
    Check(!pp::IsFlatName("split16"), "the mark: not");
    Check(!pp::IsFlatName("bcb222032a20af8.bin"), "15 digits: not");
    Check(!pp::IsFlatName("bcb222032a20af8f.bin.bak"), "another ending: not");
    Check(!pp::IsFlatName("readme.txt"), "a stranger's file: not");

    // The clean-up: the flat ones go, the folders and other files stay; the mark.
    _mkdir("data");
    _mkdir("data/books");
    _mkdir("data/books/b");
    Touch("data/books/bcb222032a20af8f.bin");
    Touch("data/books/0123456789abcdef.bin");
    Touch("data/books/fedcba9876543210.bin.tmp");
    Touch("data/books/readme.txt");
    Touch("data/books/b/bcb222032a20af8f.bin"); // a place in its new folder
    Check(!pp::FlatPruned("data/books"), "not cleaned yet (no mark)");
    int removed = -1;
    int failed = -1;
    Check(pp::PruneFlat("data/books", nullptr, &removed, &failed), "cleaned");
    Check(removed == 3 && failed == 0, "3 flat files removed (" + std::to_string(removed) + ")");
    Check(!Exists("data/books/bcb222032a20af8f.bin") && !Exists("data/books/fedcba9876543210.bin.tmp"),
          "the flat ones and the half-written one gone");
    Check(Exists("data/books/readme.txt") && Exists("data/books/b/bcb222032a20af8f.bin"),
          "a stranger's file and the new folder's place stay");
    Check(pp::FlatPruned("data/books"), "the mark: not looked at again");

    // Stopped: nothing more after it, no mark.
    _mkdir("data2");
    Touch("data2/0123456789abcdef.bin");
    volatile bool cancel = true;
    Check(!pp::PruneFlat("data2", &cancel, &removed, &failed) && removed == 0 && !pp::FlatPruned("data2"),
          "stopped: nothing removed, no mark");
    // No folder at all (a new card): done at once, with the folder and the mark.
    Check(pp::PruneFlat("data3", nullptr, &removed, &failed) && removed == 0 && pp::FlatPruned("data3"),
          "no folder yet: done, the mark written");

    std::printf("%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
