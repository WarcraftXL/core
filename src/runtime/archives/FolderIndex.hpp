// SPDX-License-Identifier: GPL-3.0-or-later
// The listing of the patch folders: which files a folder named as an archive (Data\Patch-<name>.MPQ\...) holds, so a
// file it has not is answered without asking the file system.
//
// A path is covered when it runs through a component ending in ".mpq" that is a folder: the folder is listed once, at
// its first use, files and sub-folders, and again when a change notification says its tree changed. The answer is
// "absent" only when the listing surely has no such name; anything the listing cannot speak for (a character outside
// plain ASCII, a component ending in a dot or a space, a short name, "..", a tree holding a link to another place) is
// left to the file system.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace wxl::runtime::archives::folderindex
{
    enum Answer : uint8_t
    {
        kNotCovered, ///< not under a patch folder, or a path the listing cannot speak for: ask the file system
        kAbsent,     ///< under a listed patch folder that has no such file or folder
        kMayExist,   ///< listed (or its hash is): ask the file system
    };

    /// Whether `path` runs through a component ending in ".mpq" followed by more: a path the patch folders are asked
    /// for. No listing is made or read.
    bool UnderPatchFolder(const char* path);

    /// What the listings know of `path`, the folder listed first when it was not yet (on the calling thread).
    Answer Lookup(const char* path);

    struct Totals
    {
        uint32_t folders;  ///< listed
        uint32_t entries;  ///< files and folders in them
        uint32_t builds;   ///< listings made, the first of each folder in
        uint32_t rebuilds; ///< of them, after a change
        uint64_t buildMicroseconds;
    };
    Totals Counts();
    /// Listings made so far, read without the lock: it moves when TakeBuilt has something to tell.
    uint32_t BuildCount();

    /// One listing made: the folder, its entries, the time it took, whether it was listed again after a change, and
    /// whether the listing is used (false: not a folder, not watchable, or a tree the listing cannot stand for).
    struct Built
    {
        std::string folder;
        uint32_t    entries, microseconds;
        bool        again, listed;
    };
    /// The listings made since the last call (64 kept at most), for the log.
    std::vector<Built> TakeBuilt();

    /// Milliseconds between two looks at a folder's change notification (200 by default; 0: at every lookup).
    void SetChangeCheckMs(uint32_t ms);
    /// Forgets every listing.
    void Clear();
}
