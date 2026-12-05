// SPDX-License-Identifier: GPL-3.0-or-later
// How many patch archives the client's archive handle table holds, and the patch list cut to that many.

#pragma once

#include <algorithm>
#include <cstdint>

namespace wxl::runtime::archives::patchlimit
{
    /// OpenArchives (0x00405DD0) sizes s_archiveHandles to 64 before it opens anything (`mov ebx, 0x40` at 0x00405E2E;
    /// CalcChunkSize(64) is 64, so ReallocData(64)), then writes one handle a slot and grows the table only at the end,
    /// after every write: a slot past the 64th is written past the block, on the heap.
    inline constexpr uint32_t kHandleSlots = 64;
    /// The base archive table, s_archives (0x00AB6168, 16 bytes an entry, 0x1C0 bytes): its loop at 0x00406040 writes
    /// a slot for each of its 28 entries, opened or not (`mov [edx+edi*4], 0` at 0x00406046, `add edi, 1` on every
    /// path).
    inline constexpr uint32_t kBaseArchives = 28;
    /// Its entries of kind 4, opened again after it in streaming mode only (0x00406206, s_streamingReady), a slot each.
    inline constexpr uint32_t kStreamingArchives = 2;

    /// What else takes a slot besides the patches.
    struct Reserve
    {
        /// s_streamingReady: the kind-4 archives take their slots after the base ones.
        bool streaming = false;
        /// alternate.MPQ, the base table's one kind-3 entry, may open before the base loop (0x00405EE0): a slot.
        bool baseAlternate = false;
        /// Each opened patch may then open its own "alternate" chain (0x00405F30): one more slot a patch. The client tries
        /// it when alternate.MPQ opened or the locale is zhCN, enCN, zhTW or enTW.
        bool alternateChains = false;
    };

    /// The most patches the table holds with `reserve`: patches + alternates + 28 base (+ 2 streaming) <= 64.
    inline uint32_t Cap(const Reserve& reserve)
    {
        uint32_t free = kHandleSlots - kBaseArchives;
        if (reserve.streaming) free -= kStreamingArchives;
        if (reserve.baseAlternate) free -= 1;
        // A chain a patch: each patch counts twice.
        return reserve.alternateChains ? free / 2 : free;
    }

    /// The four locales for which the client tries the alternate chain of each patch without alternate.MPQ (0x009E2844 ..
    /// 0x009E285C), compared without case as SStrCmpI does.
    inline bool AlternateLocale(const char* locale)
    {
        if (!locale) return false;
        static constexpr const char* kLocales[] = { "zhCN", "enCN", "zhTW", "enTW" };
        for (const char* wanted : kLocales)
        {
            int i = 0;
            for (; wanted[i]; ++i)
            {
                char c = locale[i];
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                char w = wanted[i];
                if (w >= 'A' && w <= 'Z') w = static_cast<char>(w - 'A' + 'a');
                if (c != w) break;
            }
            if (!wanted[i] && !locale[i]) return true;
        }
        return false;
    }

    /// The client opens its patch list from the last entry to the first, each at the next slot and one priority higher
    /// (0x00405E90): the entries past `cap` are the first ones of the list, those it opens last, at the highest priorities.
    /// They are moved to the end, in their order, behind the `cap` kept ones (in theirs); returns how many were moved.
    template <typename T>
    uint32_t Truncate(T* files, uint32_t count, uint32_t cap)
    {
        if (!files || count <= cap) return 0;
        const uint32_t dropped = count - cap;
        std::rotate(files, files + dropped, files + count);
        return dropped;
    }
}
