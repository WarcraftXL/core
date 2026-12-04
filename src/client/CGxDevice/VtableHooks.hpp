// SPDX-License-Identifier: GPL-3.0-or-later
// Detours in a D3D9 device's vtable, kept there: the runtime writes the table back whole on BeginStateBlock.

#pragma once

#include "common/Mem.hpp"

#include <windows.h>

namespace wxl::client::frame
{
    /// One detour in a device's vtable and the function it forwards to.
    struct VtableEntry
    {
        unsigned    index;
        void*       detour;
        void**      original;
        const char* name;
    };

    /// The module holding `address`, or null.
    inline HMODULE ModuleOf(const void* address)
    {
        HMODULE module = nullptr;
        if (!address || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                            static_cast<LPCWSTR>(address), &module))
            return nullptr;
        return module;
    }

    /// What Rearm did to one entry.
    enum class Rearmed
    {
        InPlace, ///< the detour is there
        PutBack, ///< the runtime had written its own function over it: the detour is back, forwarding to that one
        Foreign, ///< another module's function is there (a hook laid over ours): left alone, it may call ours
    };

    /// Puts the detour back when the entry holds a function of the D3D9 runtime (`runtime`) or of the module the
    /// original came from: the device's vtable is a copy of its own, which the runtime writes back whole on
    /// BeginStateBlock, the shims put there at the device's creation included. That function becomes the original. A
    /// function of any other module is a hook laid over ours, which forwards to it: taking it as the original would
    /// make the two call each other.
    inline Rearmed Rearm(void** vtable, const VtableEntry& entry, HMODULE runtime)
    {
        void* const current = vtable[entry.index];
        if (current == entry.detour) return Rearmed::InPlace;
        const HMODULE owner = ModuleOf(current);
        if (!owner || (owner != runtime && owner != ModuleOf(*entry.original))) return Rearmed::Foreign;
        return wxl::mem::SwapPointer(&vtable[entry.index], entry.detour, entry.original) ? Rearmed::PutBack : Rearmed::Foreign;
    }
}
