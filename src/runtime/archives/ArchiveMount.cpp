// SPDX-License-Identifier: GPL-3.0-or-later
// The archive mount (OpenArchives): a missing required archive is skipped, then the expansion flag set.

#include "runtime/archives/Archives.hpp"

#include "engine/hook/Hook.hpp"

#include "wxl/offsets/free/O.hpp"
#include "wxl/offsets/free/S.hpp"

#include <cstdint>

namespace
{
    namespace off = wxl::offsets;

    /// s_expansionLevel with the second expansion's content.
    constexpr uint8_t kExpansionLevel = 2;

    off::OpenArchivesFn g_origOpenArchives = nullptr;

    void __cdecl OpenArchivesDetour()
    {
        g_origOpenArchives();
        *reinterpret_cast<uint8_t*>(off::s_expansionLevel) = kExpansionLevel;
    }
}

namespace wxl::runtime::archives
{
    /// The gate's jne to the "Failed to open archive" exit made a jmp over it (both 6 bytes): the client logs the
    /// archive and goes on.
    bool InstallRequiredArchives()
    {
        return Patched("required archives", "required archive gate", off::OpenArchives_requiredArchiveGateJnz,
                       { 0x0F, 0x85, 0x11, 0x01, 0x00, 0x00 }, { 0xE9, 0x12, 0x01, 0x00, 0x00, 0x90 });
    }

    bool InstallExpansionContent()
    {
        return hook::Install("OpenArchives", off::OpenArchives, reinterpret_cast<void*>(&OpenArchivesDetour),
                             reinterpret_cast<void**>(&g_origOpenArchives));
    }
}
