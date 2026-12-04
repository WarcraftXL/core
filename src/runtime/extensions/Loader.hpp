// SPDX-License-Identifier: GPL-3.0-or-later
// Opens one extension: its manifest is checked before the DLL is loaded, its WXL_Query after.

#pragma once

#include "wxl/abi/Plugin.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace wxl::runtime::loader
{
    /// A moment of the load, to tell what each extension costs: the time, and the memory committed in the
    /// process (the sum of every committed region).
    struct Mark
    {
        int64_t  ticks     = 0;
        uint64_t committed = 0;

        static Mark Now();
        /// Milliseconds from `earlier` to this one.
        double MsSince(const Mark& earlier) const;
        /// MiB committed between `earlier` and this one (negative when released).
        double MiBSince(const Mark& earlier) const;
    };

    struct Opened
    {
        HMODULE               module = nullptr;
        WXL_LoadFn            load   = nullptr;
        const WXL_PluginInfo* info   = nullptr;
        const char*           name   = nullptr;   ///< info->name, or the folder name
        std::string           version;            ///< extension.version of its manifest, empty when absent
        bool                  lowLevel = false;   ///< its manifest grants permissions.low_level
        Mark                  beforeLibrary;      ///< just before LoadLibrary
        Mark                  afterLibrary;       ///< just after it (the DLL mapped, its static initialisers run)
    };

    /// Reads <dir>\wxl.json, then loads <dir>\<folder>.dll and checks its WXL_Query; WXL_Load is not
    /// called. A missing or unusable manifest refuses it before LoadLibrary; a refusal is logged and
    /// returned in `reason`, and leaves nothing loaded.
    bool Open(const std::string& folder, const std::string& dir, Opened& out, std::string* reason = nullptr);
}
