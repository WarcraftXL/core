// SPDX-License-Identifier: GPL-3.0-or-later
// The patch folders' listings: a sorted table of name hashes per folder, behind a reader-writer lock.

#include "runtime/archives/FolderIndex.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

namespace wxl::runtime::archives::folderindex
{
    namespace
    {
        constexpr uint32_t kPathMax  = 520;
        constexpr uint32_t kDepthMax = 32; ///< folders inside folders: past it, the folder is not listed at all
        constexpr uint32_t kNotesMax = 64;

        /// A folder named as an archive and what it holds.
        struct Folder
        {
            std::string           root;    ///< lower case, back slashes, no trailing one: "d:\...\data\patch-x.mpq"
            std::vector<uint64_t> names;   ///< sorted hashes of the relative paths of its files and folders
            HANDLE                changed = nullptr; ///< signalled when its tree gains or loses a name
            std::atomic<uint32_t> checkedAt{ 0 };
            bool                  listed = false;    ///< false: not a folder, not watchable, or not read whole: left alone
        };

        SRWLOCK               g_lock = SRWLOCK_INIT;
        std::vector<Folder*>  g_folders; ///< never freed while the game runs: a few dozen
        std::vector<Built>    g_notes;   ///< the listings made since TakeBuilt
        std::atomic<uint32_t> g_builds{ 0 }, g_rebuilds{ 0 }, g_checkMs{ 200 };
        std::atomic<uint64_t> g_buildMicroseconds{ 0 };

        uint64_t Hash(const char* text, size_t length)
        {
            uint64_t hash = 14695981039346656037ull; // FNV-1a
            for (size_t i = 0; i < length; ++i) hash = (hash ^ uint8_t(text[i])) * 1099511628211ull;
            return hash;
        }

        /// A character a listed name is compared by: plain ASCII, lower case, '/' as '\'; 0 for one the listing cannot
        /// speak for (another code page's, a wildcard, a stream's colon, a short name's tilde).
        char Plain(char c)
        {
            if (c == '/') return '\\';
            if (c >= 'A' && c <= 'Z') return char(c + 32);
            if (c < 0x20 || c > 0x7E) return 0;
            switch (c)
            {
            case '*': case '?': case '"': case '<': case '>': case '|': case ':': case '~': return 0;
            default: return c;
            }
        }

        /// `path` split at its first component ending in ".mpq": the folder (lower case, as the file system takes it) and
        /// the plain relative path under it. False when there is no such component, nothing after it, or the relative
        /// path is one the listing cannot speak for.
        bool Split(const char* path, char* root, uint32_t& rootLength, char* relative, uint32_t& relativeLength)
        {
            if (!path) return false;
            // The folder: up to the first ".mpq" followed by a separator. Its bytes are kept (a drive's colon, any code
            // page), only ASCII letters lowered and '/' turned.
            uint32_t i = 0;
            bool found = false;
            for (; path[i] && i < kPathMax - 1; ++i)
            {
                char c = path[i];
                if (c == '/') c = '\\';
                else if (c >= 'A' && c <= 'Z') c = char(c + 32);
                if (c == '\\' && i >= 4 && std::memcmp(root + i - 4, ".mpq", 4) == 0)
                {
                    found = true;
                    break;
                }
                root[i] = c;
            }
            if (!found) return false;
            root[i]    = 0;
            rootLength = i;

            // What follows, component by component.
            uint32_t n = 0, component = 0;
            for (++i; path[i]; ++i)
            {
                const char c = Plain(path[i]);
                if (!c || n >= kPathMax - 1) return false;
                if (c == '\\')
                {
                    if (!component) continue; // a doubled separator
                    const char last = relative[n - 1];
                    if (last == '.' || last == ' ') return false; // the file system drops them: "a.\b" is "a\b", ".." goes up
                    component = 0;
                }
                else
                    ++component;
                relative[n++] = c;
            }
            while (n && relative[n - 1] == '\\') --n; // a folder asked with its separator
            if (!n || relative[n - 1] == '.' || relative[n - 1] == ' ') return false;
            relative[n]    = 0;
            relativeLength = n;
            return true;
        }

        /// Lists `folder` under `prefix` (its path from the root, with its separator) into `names`. False when the tree
        /// is not one the listing can stand for: too deep, not read to its end, or holding a link to another place
        /// (which the root's change notification does not watch).
        bool List(const std::string& folder, const std::string& prefix, std::vector<uint64_t>& names, uint32_t depth)
        {
            if (depth > kDepthMax) return false;
            WIN32_FIND_DATAA found;
            const HANDLE search = FindFirstFileExA((folder + "\\*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch,
                                                   nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (search == INVALID_HANDLE_VALUE) return false;
            bool whole = true;
            for (BOOL more = TRUE; more && whole; more = FindNextFileA(search, &found))
            {
                const char* name = found.cFileName;
                if (!std::strcmp(name, ".") || !std::strcmp(name, "..")) continue;
                const bool directory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (directory && (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    whole = false;
                    break;
                }
                // A name the lookups never ask the listing about (they leave it to the file system) is not kept, nor
                // what is under it.
                std::string plain;
                bool speakable = true;
                for (const char* c = name; *c && speakable; ++c)
                {
                    const char p = Plain(*c);
                    if (!p || p == '\\') speakable = false;
                    else plain += p;
                }
                if (!speakable) continue;
                const std::string relative = prefix + plain;
                names.push_back(Hash(relative.data(), relative.size()));
                if (directory) whole = List(folder + "\\" + name, relative + "\\", names, depth + 1);
            }
            const bool ended = whole && GetLastError() == ERROR_NO_MORE_FILES;
            FindClose(search);
            return ended;
        }

        /// Lists the folder's tree; `listed` false when it is not a folder, cannot be watched or is not one the listing
        /// can stand for. With the lock held for writing.
        void Build(Folder& folder, bool again)
        {
            LARGE_INTEGER start, end, frequency;
            QueryPerformanceCounter(&start);
            folder.names.clear();
            folder.listed = false;
            const DWORD attributes = GetFileAttributesA(folder.root.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                // Watched before it is listed: a name added while listing signals the notification.
                if (!folder.changed || folder.changed == INVALID_HANDLE_VALUE)
                    folder.changed = FindFirstChangeNotificationA(folder.root.c_str(), TRUE,
                                                                  FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
                if (folder.changed && folder.changed != INVALID_HANDLE_VALUE && List(folder.root, std::string(), folder.names, 0))
                {
                    std::sort(folder.names.begin(), folder.names.end());
                    folder.names.erase(std::unique(folder.names.begin(), folder.names.end()), folder.names.end());
                    folder.listed = true;
                }
                else
                    folder.names.clear();
            }
            folder.checkedAt = GetTickCount();
            QueryPerformanceCounter(&end);
            QueryPerformanceFrequency(&frequency);
            const uint32_t microseconds = uint32_t((end.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart);
            g_buildMicroseconds += microseconds;
            ++g_builds;
            if (again) ++g_rebuilds;
            if (g_notes.size() < kNotesMax)
                g_notes.push_back({ folder.root, uint32_t(folder.names.size()), microseconds, again, folder.listed });
        }

        Folder* Find(const char* root, uint32_t length)
        {
            for (Folder* folder : g_folders)
                if (folder->root.size() == length && std::memcmp(folder->root.data(), root, length) == 0) return folder;
            return nullptr;
        }

        /// Whether the folder's tree changed since it was listed (looked at once in g_checkMs).
        bool Changed(Folder& folder)
        {
            if (!folder.listed) return false;
            const uint32_t now = GetTickCount(), every = g_checkMs.load(std::memory_order_relaxed);
            if (every && now - folder.checkedAt.load(std::memory_order_relaxed) < every) return false;
            folder.checkedAt.store(now, std::memory_order_relaxed);
            return WaitForSingleObject(folder.changed, 0) == WAIT_OBJECT_0;
        }

        Answer AnswerOf(const Folder& folder, uint64_t hash)
        {
            if (!folder.listed) return kNotCovered;
            return std::binary_search(folder.names.begin(), folder.names.end(), hash) ? kMayExist : kAbsent;
        }
    }

    bool UnderPatchFolder(const char* path)
    {
        if (!path) return false;
        for (uint32_t i = 0; path[i] && i < kPathMax; ++i)
        {
            if (path[i] != '.') continue;
            if ((path[i + 1] | 0x20) != 'm') continue;
            if ((path[i + 2] | 0x20) != 'p') continue;
            if ((path[i + 3] | 0x20) != 'q') continue;
            if (path[i + 4] != '\\' && path[i + 4] != '/') continue;
            return path[i + 5] != 0;
        }
        return false;
    }

    Answer Lookup(const char* path)
    {
        char root[kPathMax], relative[kPathMax];
        uint32_t rootLength = 0, relativeLength = 0;
        if (!Split(path, root, rootLength, relative, relativeLength)) return kNotCovered;
        const uint64_t hash = Hash(relative, relativeLength);

        AcquireSRWLockShared(&g_lock);
        Folder* folder = Find(root, rootLength);
        if (folder && !Changed(*folder))
        {
            const Answer answer = AnswerOf(*folder, hash);
            ReleaseSRWLockShared(&g_lock);
            return answer;
        }
        ReleaseSRWLockShared(&g_lock);

        // The folder's first use, or its tree changed: listed here, the others waiting.
        AcquireSRWLockExclusive(&g_lock);
        folder = Find(root, rootLength);
        if (!folder)
        {
            folder = new Folder;
            folder->root.assign(root, rootLength);
            g_folders.push_back(folder);
            Build(*folder, false);
        }
        else if (folder->listed && WaitForSingleObject(folder->changed, 0) == WAIT_OBJECT_0)
        {
            // Still signalled: no other thread listed it again meanwhile. Armed again first, so a change during the
            // listing signals it once more.
            FindNextChangeNotification(folder->changed);
            Build(*folder, true);
        }
        const Answer answer = AnswerOf(*folder, hash);
        ReleaseSRWLockExclusive(&g_lock);
        return answer;
    }

    Totals Counts()
    {
        Totals totals{};
        AcquireSRWLockShared(&g_lock);
        for (const Folder* folder : g_folders)
            if (folder->listed) ++totals.folders, totals.entries += uint32_t(folder->names.size());
        ReleaseSRWLockShared(&g_lock);
        totals.builds            = g_builds;
        totals.rebuilds          = g_rebuilds;
        totals.buildMicroseconds = g_buildMicroseconds;
        return totals;
    }

    uint32_t BuildCount() { return g_builds.load(std::memory_order_relaxed); }

    std::vector<Built> TakeBuilt()
    {
        std::vector<Built> taken;
        AcquireSRWLockExclusive(&g_lock);
        taken.swap(g_notes);
        ReleaseSRWLockExclusive(&g_lock);
        return taken;
    }

    void SetChangeCheckMs(uint32_t ms) { g_checkMs = ms; }

    void Clear()
    {
        AcquireSRWLockExclusive(&g_lock);
        for (Folder* folder : g_folders)
        {
            if (folder->changed && folder->changed != INVALID_HANDLE_VALUE) FindCloseChangeNotification(folder->changed);
            delete folder;
        }
        g_folders.clear();
        g_notes.clear();
        ReleaseSRWLockExclusive(&g_lock);
    }
}
