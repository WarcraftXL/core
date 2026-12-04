// SPDX-License-Identifier: GPL-3.0-or-later
// The line that says which device the engine got from a backend's factory: the backend's, or a stock one it gave back.

#pragma once

#include "wxl/offsets/CGxDeviceD3d.hpp"
#include "wxl/offsets/CGxDeviceD3d9Ex.hpp"

#include <cstdint>
#include <cstdio>

namespace wxl::client::device
{
    /// The stock backend whose vtable @p vtable is, or null.
    inline const char* StockBackendOf(const void* vtable)
    {
        const auto at = reinterpret_cast<uintptr_t>(vtable);
        if (at == wxl::offsets::CGxDeviceD3d::vftable) return "Direct3D 9";
        if (at == wxl::offsets::CGxDeviceD3d9Ex::vftable) return "Direct3D 9Ex";
        return nullptr;
    }

    /// After the device's create succeeded: a vtable changed to a stock one means the backend fell back to it.
    inline int EngineDeviceLine(char* out, size_t size, const char* backend, const void* before, const void* after, const void* device)
    {
        const char* stock = after != before ? StockBackendOf(after) : nullptr;
        if (stock)
            return std::snprintf(out, size, "gx-device: %s gave the device back while creating it; the stock %s device is the "
                                            "engine device, at %p", backend, stock, device);
        return std::snprintf(out, size, "gx-device: %s is the engine device, at %p", backend, device);
    }
}
