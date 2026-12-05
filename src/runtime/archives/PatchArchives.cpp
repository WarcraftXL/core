// SPDX-License-Identifier: GPL-3.0-or-later
// Patch archives: the client's patch scan also finds Patch-<name>.MPQ, an archive or a folder; and the patch list is
// cut to what the client's archive handle table holds.

#include "runtime/archives/Archives.hpp"
#include "runtime/archives/PatchArchiveLimit.hpp"

#include "common/Log.hpp"
#include "engine/hook/Hook.hpp"

#include "wxl/game/Mem.hpp"
#include "wxl/offsets/Blizzard.hpp"
#include "wxl/offsets/PatchFiles.hpp"

#include <windows.h>

#include <cstdint>

namespace
{
    namespace off   = wxl::offsets;
    namespace limit = wxl::runtime::archives::patchlimit;

    // The '?' of "patch-%s-?.MPQ" and of "patch-?.MPQ" in .rdata (not in the atlas). They are FindFirstFile
    // patterns, where '?' is one character: made '*', they match any name, and a folder as well as a file.
    constexpr uintptr_t kLocalePatchWildcard = 0x009E2709;
    constexpr uintptr_t kPatchWildcard       = 0x009E2716;

    /// The PatchFiles object as PatchFiles::EnumPatchArchives fills it and PatchFiles::dtor frees it: the folder
    /// being listed, then a TSGrowableArray of SStrDupA'd paths. PatchFiles::ctor (__thiscall, `ret 8`) lists the
    /// patches of Data\ and Data\<locale>\ in the order the client opens them backwards; OpenArchives calls it once
    /// (0x00405E29), before any archive opens.
    struct PatchFiles
    {
        const char* folder;
        uint32_t    alloc;
        uint32_t    count;
        char**      files;
        uint32_t    chunk;
    };
    static_assert(sizeof(PatchFiles) == 0x14);

    using PatchFilesCtorFn = PatchFiles*(__fastcall*)(PatchFiles* self, void* edx, const char* locale, int flags);
    PatchFilesCtorFn g_origPatchFiles = nullptr;

    /// What TryOpenGameArchive (0x00404930) would open for alternate.MPQ outside streaming: the name after each of the
    /// data folders of s_dataDirectories, "Data\" and "..\Data\", relative to the client's folder; a folder of that
    /// name opens as an archive too. The third try needs the streaming install path.
    bool AlternateArchiveExists()
    {
        for (const char* path : { "Data\\alternate.MPQ", "..\\Data\\alternate.MPQ" })
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return true;
        return false;
    }

    limit::Reserve ReserveFor(const char* locale)
    {
        limit::Reserve reserve;
        // What SFile::IsStreamingMode reads.
        reserve.streaming = *reinterpret_cast<const uint8_t*>(off::Blizzard::Streaming::s_streamingReady) != 0;
        // In streaming mode alternate.MPQ may also come from the install path: counted as there.
        reserve.baseAlternate   = reserve.streaming || AlternateArchiveExists();
        reserve.alternateChains = reserve.baseAlternate || limit::AlternateLocale(locale);
        return reserve;
    }

    PatchFiles* __fastcall PatchFilesDetour(PatchFiles* self, void* edx, const char* locale, int flags)
    {
        PatchFiles* result = g_origPatchFiles(self, edx, locale, flags);
        if (!self || !self->files) return result;

        const limit::Reserve reserve   = ReserveFor(locale);
        const uint32_t       cap       = limit::Cap(reserve);
        const uint32_t       found     = self->count;
        const char*          streaming = reserve.streaming ? " - 2 streaming" : "";
        const char*          alternate = reserve.baseAlternate ? " - alternate.MPQ" : "";
        const char*          chains    = reserve.alternateChains ? ", halved for the alternate chains" : "";
        if (found <= cap)
        {
            WLOG_INFO("patch archives: %u found, the client holds %u (64 handles - 28 base archives%s%s%s): all opened",
                      found, cap, streaming, alternate, chains);
            return result;
        }

        const uint32_t dropped = limit::Truncate(self->files, found, cap);
        WLOG_ERROR("patch archives: %u found, the client holds %u (64 handles - 28 base archives%s%s%s): the %u of "
                   "highest priority are ignored (the client would have written their handles past the end of its "
                   "table, on the heap)",
                   found, cap, streaming, alternate, chains, dropped);
        for (uint32_t i = cap; i < found; ++i)
        {
            WLOG_ERROR("patch archives: ignored %s", self->files[i] ? self->files[i] : "(null)");
            // SStrDupA'd by EnumPatchArchives; the destructor frees only the first `count`.
            if (self->files[i]) wxl::game::mem::Free(self->files[i], __FILE__, __LINE__);
            self->files[i] = nullptr;
        }
        self->count = cap;
        return result;
    }
}

namespace wxl::runtime::archives
{
    bool InstallPatchArchives()
    {
        // Both tried: one that does not apply leaves the other.
        const bool locale = Patched("patch archives", "locale patch wildcard", kLocalePatchWildcard, { '?' }, { '*' });
        const bool plain  = Patched("patch archives", "patch wildcard", kPatchWildcard, { '?' }, { '*' });
        return locale && plain;
    }

    bool InstallPatchArchiveLimit()
    {
        return hook::Install("PatchFiles::PatchFiles", off::PatchFiles::ctor,
                             reinterpret_cast<void*>(&PatchFilesDetour), reinterpret_cast<void**>(&g_origPatchFiles));
    }
}
