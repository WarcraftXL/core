// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-folder-index-test.exe: the patch folders' listing on a real tree. A name the folder has is never answered
// absent, whatever its case and separators; a name it has not is; what the listing cannot speak for goes to the file
// system; a name added or removed afterwards is seen once the change notification tells it; a tree with a link to
// another place is left alone; lookups from several threads while the tree changes hold.

#include "runtime/archives/FolderIndex.hpp"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace folderindex = wxl::runtime::archives::folderindex;
using folderindex::Answer;
using folderindex::kAbsent;
using folderindex::kMayExist;
using folderindex::kNotCovered;

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    std::string g_base;

    void MakeFolder(const std::string& relative) { CreateDirectoryA((g_base + "\\" + relative).c_str(), nullptr); }
    void MakeFile(const std::string& relative)
    {
        const HANDLE file = CreateFileA((g_base + "\\" + relative).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    Answer Ask(const std::string& relative) { return folderindex::Lookup((g_base + "\\" + relative).c_str()); }

    /// Asks until the answer is `wanted` (the change notification comes a moment after the change), two seconds at most.
    bool Becomes(const std::string& relative, Answer wanted)
    {
        for (int i = 0; i < 400; ++i)
        {
            if (Ask(relative) == wanted) return true;
            Sleep(5);
        }
        return false;
    }

    void RemoveTree(const std::string& path)
    {
        WIN32_FIND_DATAA found;
        const HANDLE search = FindFirstFileA((path + "\\*").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                const std::string name = found.cFileName;
                if (name == "." || name == "..") continue;
                const std::string full = path + "\\" + name;
                if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryA(full.c_str());
                else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTree(full);
                else DeleteFileA(full.c_str());
            } while (FindNextFileA(search, &found));
            FindClose(search);
        }
        RemoveDirectoryA(path.c_str());
    }

    std::atomic<bool> g_stop{ false };
    std::atomic<int>  g_wrong{ 0 };

    DWORD WINAPI Reader(void*)
    {
        while (!g_stop)
        {
            if (Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_48.adt") != kMayExist) ++g_wrong;
            if (Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\never.adt") != kAbsent) ++g_wrong;
            if (Ask("Patch-B.MPQ\\Interface\\Icons\\INV_Misc_QuestionMark.blp") != kAbsent) ++g_wrong;
        }
        return 0;
    }

    // ---- with a client's Data folder as argument: the listings against the file system itself, read only ----

    void Collect(const std::string& folder, const std::string& prefix, std::vector<std::string>& into)
    {
        WIN32_FIND_DATAA found;
        const HANDLE search = FindFirstFileA((folder + "\\*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return;
        do
        {
            const std::string name = found.cFileName;
            if (name == "." || name == "..") continue;
            into.push_back(prefix + name);
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) Collect(folder + "\\" + name, prefix + name + "\\", into);
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }

    void PatchFolders(const std::string& data, std::vector<std::string>& into, int depth)
    {
        WIN32_FIND_DATAA found;
        const HANDLE search = FindFirstFileA((data + "\\*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return;
        do
        {
            const std::string name = found.cFileName;
            if (name == "." || name == ".." || !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (name.size() > 4 && _stricmp(name.c_str() + name.size() - 4, ".mpq") == 0) into.push_back(data + "\\" + name);
            else if (depth == 0) PatchFolders(data + "\\" + name, into, 1); // the locale's folder
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }

    double Seconds()
    {
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        return double(now.QuadPart) / double(frequency.QuadPart);
    }

    /// Every name of every patch folder asked of every patch folder (one in `step`): an "absent" must be a name the file
    /// system has not there, and a name it has must never be "absent".
    int Against(const std::string& data, uint32_t step)
    {
        std::vector<std::string> folders;
        PatchFolders(data, folders, 0);
        std::vector<std::string> names;
        for (const std::string& folder : folders) Collect(folder, std::string(), names);
        std::printf("%zu patch folders under %s, %zu files and folders in them\n", folders.size(), data.c_str(), names.size());

        uint32_t asked = 0, absent = 0, may = 0, uncovered = 0, wrongAbsent = 0, present = 0;
        double indexSeconds = 0, systemSeconds = 0;
        for (const std::string& folder : folders)
            for (size_t i = 0; i < names.size(); i += step)
            {
                const std::string path = folder + "\\" + names[i];
                double t = Seconds();
                const Answer answer = folderindex::Lookup(path.c_str());
                indexSeconds += Seconds() - t;
                t = Seconds();
                const bool there = GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
                systemSeconds += Seconds() - t;
                ++asked;
                present += there;
                if (answer == kAbsent) ++absent, wrongAbsent += there;
                else if (answer == kMayExist) ++may;
                else ++uncovered;
            }
        const folderindex::Totals totals = folderindex::Counts();
        std::printf("%u probes: %u present on disk; the listings answered %u absent (%u of them wrongly), %u may exist, %u not covered\n",
                    asked, present, absent, wrongAbsent, may, uncovered);
        std::printf("listings: %u folders, %u names, made in %.1f ms; a lookup %.2f us, the file system's own probe %.2f us\n",
                    totals.folders, totals.entries, totals.buildMicroseconds / 1000.0, indexSeconds * 1e6 / asked, systemSeconds * 1e6 / asked);
        for (const auto& note : folderindex::TakeBuilt())
            std::printf("  %s: %s, %u names, %.1f ms\n", note.folder.c_str(), note.listed ? "listed" : "left to the file system", note.entries,
                        note.microseconds / 1000.0);
        // no name the file system has is answered absent
        CHECK(wrongAbsent == 0);
        // every present name the listings cover may exist
        CHECK(may >= present - uncovered || uncovered >= present);
        std::printf("%d failure(s)\n", g_failures);
        return g_failures ? 1 : 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) return Against(argv[1], argc > 2 ? uint32_t(std::atoi(argv[2])) : 1);
    char temp[MAX_PATH];
    GetTempPathA(MAX_PATH, temp);
    g_base = std::string(temp) + "wxl-folder-index-test-" + std::to_string(GetCurrentProcessId());
    RemoveTree(g_base);
    CreateDirectoryA(g_base.c_str(), nullptr);

    MakeFolder("Patch-A.MPQ");
    MakeFolder("Patch-A.MPQ\\World");
    MakeFolder("Patch-A.MPQ\\World\\Maps");
    MakeFolder("Patch-A.MPQ\\World\\Maps\\Azeroth");
    MakeFile("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_48.adt");
    MakeFolder("Patch-A.MPQ\\Interface");
    MakeFile("Patch-A.MPQ\\Interface\\Icon One.blp");
    MakeFolder("Patch-A.MPQ\\Empty");
    MakeFolder("Patch-B.MPQ");
    MakeFile("Archive.MPQ");

    // Which paths are a patch folder's.
    // a path through a component ending in .mpq is a patch folder's
    CHECK(folderindex::UnderPatchFolder("D:\\Data\\Patch-A.MPQ\\World\\x.adt") && folderindex::UnderPatchFolder("data/patch-a.mpq/x"));
    // the folder itself, a name that only starts so, another path and none are not
    CHECK(!folderindex::UnderPatchFolder("D:\\Data\\Patch-A.MPQ") && !folderindex::UnderPatchFolder("D:\\Data\\Patch-A.MPQ\\")
          && !folderindex::UnderPatchFolder("D:\\Data\\common.MPQ.bak\\x") && !folderindex::UnderPatchFolder("D:\\Interface\\x.blp")
          && !folderindex::UnderPatchFolder(nullptr) && !folderindex::UnderPatchFolder("x.mp"));

    // Present and absent names.
    // a file the folder has may exist
    CHECK(Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_48.adt") == kMayExist);
    // whatever its case and its separators, doubled ones too
    CHECK(Ask("PATCH-A.mpq/world/MAPS\\\\azeroth/AZEROTH_32_48.ADT") == kMayExist);
    // a name with a space
    CHECK(Ask("Patch-A.MPQ\\Interface\\Icon One.blp") == kMayExist);
    // a file it has not is absent, in a folder it has or not
    CHECK(Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_49.adt") == kAbsent && Ask("Patch-A.MPQ\\World\\Maps\\Kalimdor\\x.adt") == kAbsent
          && Ask("Patch-A.MPQ\\x.blp") == kAbsent);
    // a sub-folder it has may exist, with its separator or not; one it has not is absent
    CHECK(Ask("Patch-A.MPQ\\World\\Maps") == kMayExist && Ask("Patch-A.MPQ\\World\\Maps\\") == kMayExist && Ask("Patch-A.MPQ\\Empty") == kMayExist
          && Ask("Patch-A.MPQ\\World\\Nothing") == kAbsent);
    // an empty patch folder has nothing
    CHECK(Ask("Patch-B.MPQ\\World\\x.adt") == kAbsent);

    // What the listing cannot speak for.
    // a path with .., a component ending in a dot or a space, a short name, another code page's letter, a stream, a
    // wildcard: left to the file system
    CHECK(Ask("Patch-A.MPQ\\World\\..\\World\\Maps") == kNotCovered && Ask("Patch-A.MPQ\\World.\\Maps") == kNotCovered
          && Ask("Patch-A.MPQ\\World\\Maps ") == kNotCovered && Ask("Patch-A.MPQ\\World\\MAPS~1") == kNotCovered
          && Ask("Patch-A.MPQ\\World\\\xE9t\xE9.blp") == kNotCovered && Ask("Patch-A.MPQ\\World\\x.blp:stream") == kNotCovered
          && Ask("Patch-A.MPQ\\World\\*.blp") == kNotCovered);
    // a file named as an archive, and a folder that is not there: left to the file system
    CHECK(Ask("Archive.MPQ\\World\\x.adt") == kNotCovered && Ask("Missing.MPQ\\World\\x.adt") == kNotCovered);
    // no path, an empty one, the folder itself: not covered
    CHECK(folderindex::Lookup(nullptr) == kNotCovered && folderindex::Lookup("") == kNotCovered
          && folderindex::Lookup((g_base + "\\Patch-A.MPQ").c_str()) == kNotCovered);

    const folderindex::Totals before = folderindex::Counts();
    std::printf("     %u folders listed, %u names, %u listings in %.2f ms\n", before.folders, before.entries, before.builds,
                before.buildMicroseconds / 1000.0);
    // two folders listed, their seven files and folders, once
    CHECK(before.folders == 2 && before.entries == 7 && before.rebuilds == 0);
    const auto notes = folderindex::TakeBuilt();
    bool noted = notes.size() == 4 && folderindex::TakeBuilt().empty();
    int listed = 0;
    for (const auto& note : notes) listed += note.listed;
    // the listings are told once: two used, two left to the file system
    CHECK(noted && listed == 2);

    // The tree changes.
    folderindex::SetChangeCheckMs(0);
    MakeFile("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_49.adt");
    // a file added afterwards is seen
    CHECK(Becomes("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_49.adt", kMayExist));
    MakeFolder("Patch-B.MPQ\\Interface");
    MakeFile("Patch-B.MPQ\\Interface\\new.blp");
    // a folder and its file added to an empty patch folder are seen
    CHECK(Becomes("Patch-B.MPQ\\Interface\\new.blp", kMayExist));
    DeleteFileA((g_base + "\\Patch-A.MPQ\\Interface\\Icon One.blp").c_str());
    // a file removed is absent
    CHECK(Becomes("Patch-A.MPQ\\Interface\\Icon One.blp", kAbsent));
    // the rest stands, the folders were listed again
    CHECK(Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\Azeroth_32_48.adt") == kMayExist && folderindex::Counts().rebuilds >= 3);

    // Several threads while the tree changes.
    HANDLE readers[4];
    for (HANDLE& reader : readers) reader = CreateThread(nullptr, 0, &Reader, nullptr, 0, nullptr);
    for (int i = 0; i < 60; ++i)
    {
        const std::string name = "Patch-A.MPQ\\World\\churn" + std::to_string(i % 7) + ".blp";
        if (i % 2) DeleteFileA((g_base + "\\" + name).c_str());
        else MakeFile(name);
        Sleep(3);
    }
    g_stop = true;
    WaitForMultipleObjects(4, readers, TRUE, INFINITE);
    for (HANDLE reader : readers) CloseHandle(reader);
    // four threads asking while files come and go: every answer right
    CHECK(g_wrong == 0);

    // A link to another place inside the tree: its changes are not told, so the folder is left to the file system.
    MakeFolder("Elsewhere");
    MakeFile("Elsewhere\\there.blp");
    const std::string link = "cmd /c mklink /J \"" + g_base + "\\Patch-A.MPQ\\Linked\" \"" + g_base + "\\Elsewhere\" >nul 2>nul";
    if (std::system(link.c_str()) == 0)
    {
        // a patch folder holding a link to another place is left to the file system
        CHECK(Becomes("Patch-A.MPQ\\Linked\\there.blp", kNotCovered) && Ask("Patch-A.MPQ\\World\\Maps\\Azeroth\\never.adt") == kNotCovered);
        // the other folders keep their listings
        CHECK(Ask("Patch-B.MPQ\\Interface\\new.blp") == kMayExist && Ask("Patch-B.MPQ\\Interface\\none.blp") == kAbsent);
    }
    else
        std::printf("     no junction could be made here: the linked tree is not checked\n");

    folderindex::Clear();
    // cleared
    CHECK(folderindex::Counts().folders == 0);
    RemoveTree(g_base);

    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
