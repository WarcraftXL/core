// SPDX-License-Identifier: GPL-3.0-or-later
// The archive mount's fixes: one installer each, and the byte patch they share (internal to runtime/archives).

#pragma once

#include <cstdint>
#include <initializer_list>

namespace wxl::runtime::archives
{
    bool InstallRequiredArchives();  // ArchiveMount.cpp
    bool InstallExpansionContent();  // ArchiveMount.cpp
    bool InstallPatchArchives();     // PatchArchives.cpp
    bool InstallPatchArchiveLimit(); // PatchArchives.cpp
    /// Hooks the client's file probe; `on`: a patch folder's listing answers for a file it has not (else the probes
    /// are counted and timed only).
    bool InstallPatchFolderIndex(bool on); // PatchFolderIndex.cpp

    /// Writes `bytes` at `address` for the core once the bytes there are `expected` (as many); a write that did not
    /// apply is logged under `what`. True when it did.
    bool Patched(const char* what, const char* name, uintptr_t address, std::initializer_list<uint8_t> expected,
                 std::initializer_list<uint8_t> bytes);
}
