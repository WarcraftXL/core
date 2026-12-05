// SPDX-License-Identifier: GPL-3.0-or-later
// The patch folders' file lookups answered from a listing (WXL_PATCH_FOLDER_INDEX).
//
// The client (Wow.exe 3.3.5a 12340): a file is looked for archive by archive, in the order of their priority
// (SFile::ResolveInChain 0x0045FA10 -> ResolveInProvider 0x0045F7D0). An archive that is a folder (a "Patch-<name>.MPQ"
// folder of loose files, opened by System_SFile::OpenDirectPathAsArchive 0x00453E30) has no table of names: it is asked
// by probing the file system, SFile::ResolveCandidatePath (0x00454120) -> Blizzard::File::Exists (cdecl (path) -> 0
// none, 1 a file, 2 a folder), which opens the file to know (System_File::Open 0x00455730 -> CreateFile). With two
// dozen patch folders, each file opened costs that many failed opens before the folder (or the archive under them)
// that has it, on the thread that asks: the main thread, for every texture, model and map object file of the
// streaming, a few milliseconds each.
//
// Here Blizzard::File::Exists of a path under a patch folder first asks the folder's listing (FolderIndex): a name the
// folder has not is answered 0 at once; a name it has, and every path the listing cannot speak for, goes to the
// client's own probe. Off: the probes are counted and timed only.

#include "runtime/archives/Archives.hpp"
#include "runtime/archives/FolderIndex.hpp"

#include "common/Log.hpp"
#include "engine/events/Event.hpp"
#include "engine/hook/Hook.hpp"

#include "wxl/offsets/Blizzard.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace
{
    namespace off         = wxl::offsets;
    namespace folderindex = wxl::runtime::archives::folderindex;

    constexpr uint32_t kLinesMax    = 200;   ///< listing lines in a session
    constexpr uint64_t kLineEveryMs = 60000; ///< the probes' line

    using ExistsFn = uint32_t(__cdecl*)(const char* path);
    ExistsFn g_origExists = nullptr;

    bool g_on = false;
    /// Probes of the patch folders since the last line: answered by a listing, asked of the file system (and found
    /// there), and the time of those asked, in performance counter ticks.
    std::atomic<uint32_t> g_answered{ 0 }, g_asked{ 0 }, g_found{ 0 };
    std::atomic<uint64_t> g_askedTicks{ 0 };
    uint64_t g_lineAt = 0;
    uint32_t g_lines = 0, g_buildsTold = 0;

    uint64_t Ticks()
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return uint64_t(now.QuadPart);
    }

    uint32_t __cdecl ExistsDetour(const char* path)
    {
        if (g_on)
        {
            switch (folderindex::Lookup(path))
            {
            case folderindex::kAbsent:
                g_answered.fetch_add(1, std::memory_order_relaxed);
                return 0;
            case folderindex::kNotCovered:
                if (!folderindex::UnderPatchFolder(path)) return g_origExists(path); // another path: the client's alone
                break;
            default: break;
            }
        }
        else if (!folderindex::UnderPatchFolder(path))
            return g_origExists(path);

        // A probe of a patch folder that the file system answers.
        const uint64_t start  = Ticks();
        const uint32_t result = g_origExists(path);
        g_askedTicks.fetch_add(Ticks() - start, std::memory_order_relaxed);
        g_asked.fetch_add(1, std::memory_order_relaxed);
        if (result) g_found.fetch_add(1, std::memory_order_relaxed);
        return result;
    }

    void TellBuilt()
    {
        for (const folderindex::Built& built : folderindex::TakeBuilt())
        {
            if (g_lines >= kLinesMax) break;
            ++g_lines;
            if (built.listed)
                WLOG_INFO("patch folder index: %s listed%s: %u files and folders in %.1f ms", built.folder.c_str(),
                          built.again ? " again (its tree changed)" : "", built.entries, built.microseconds / 1000.0);
            else
                WLOG_INFO("patch folder index: %s left to the file system (not a folder, not watchable, or a tree "
                          "with a link to another place), looked at in %.1f ms",
                          built.folder.c_str(), built.microseconds / 1000.0);
        }
    }

    /// The listings made, then the minute's probes: on the main thread, outside the lookups.
    void __cdecl TellOnFrame(void*, const void*)
    {
        const uint32_t builds = folderindex::BuildCount();
        if (builds != g_buildsTold)
        {
            g_buildsTold = builds;
            TellBuilt();
        }
        const uint64_t now = GetTickCount64();
        if (now - g_lineAt < kLineEveryMs) return;
        const bool first = g_lineAt == 0;
        g_lineAt = now;
        const uint32_t answered = g_answered.exchange(0), asked = g_asked.exchange(0), found = g_found.exchange(0);
        const uint64_t ticks = g_askedTicks.exchange(0);
        if (first || !(answered + asked)) return;
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        const double askedMs = double(ticks) * 1000.0 / double(frequency.QuadPart);
        const folderindex::Totals totals = folderindex::Counts();
        WLOG_INFO("patch folder index: last minute %u probes of the patch folders (every thread): %u answered by the "
                  "listings (the folder has not the file), %u asked of the file system in %.1f ms, %.1f us each (%u "
                  "found); %u folders listed, %u names, %u listings made (%u again) in %.1f ms in all "
                  "(WXL_PATCH_FOLDER_INDEX %s)",
                  answered + asked, answered, asked, askedMs, asked ? askedMs * 1000.0 / asked : 0.0, found,
                  totals.folders, totals.entries, totals.builds, totals.rebuilds, totals.buildMicroseconds / 1000.0,
                  g_on ? "on" : "off: measured only");
    }
}

namespace wxl::runtime::archives
{
    bool InstallPatchFolderIndex(bool on)
    {
        g_on = on;
        const bool hooked = hook::Install("Blizzard::File::Exists (patch folder index)", off::Blizzard::File::Exists,
                                          reinterpret_cast<void*>(&ExistsDetour),
                                          reinterpret_cast<void**>(&g_origExists));
        if (!hooked) g_on = false;
        WXL_Connection connection{};
        events::Connect(events::Event::OnFrame, WXL_Handle{}, WXL_PRIORITY_LAST, &TellOnFrame, nullptr, nullptr,
                        &connection);
        WLOG_INFO("patch folder index: %s; a file asked of a patch folder (a folder named as an archive, probed on "
                  "disk for every file the client opens) %s; \"patch folder index:\" each minute (WXL_PATCH_FOLDER_INDEX)",
                  hooked ? (on ? "on" : "off") : "not installed (Blizzard::File::Exists not hooked)",
                  on ? "is looked up in the folder's listing first, made at its first use and again when the folder's "
                       "tree changes: a folder that has not the file is not probed"
                     : "is probed as the client does, the probes counted and timed only");
        return hooked;
    }
}
