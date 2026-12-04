// SPDX-License-Identifier: GPL-3.0-or-later
// d3d9.dll pinned in the process: the client's FreeLibrary at its device's destruction no longer unmaps it.

#pragma once

#include <windows.h>

namespace wxl::client::frame
{
    /// CGxDeviceD3d::DeviceDestroy (0x006905F0) releases the device in IDestroyD3d (0x006903B0), then the IDirect3D9,
    /// then calls FreeLibrary on the d3d9.dll it loaded. An object still alive on the device (a shader, a declaration,
    /// a query, a texture) keeps the device, and the driver serving it, alive past that Release: the FreeLibrary then
    /// unmaps the runtime under a driver thread that still calls back into it. Pinned, the runtime stays mapped until
    /// the process exits. Answers the runtime's module, null when d3d9.dll is not loaded or could not be pinned.
    inline HMODULE PinD3d9Runtime()
    {
        HMODULE runtime = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"d3d9.dll", &runtime)) return nullptr;
        return runtime;
    }
}
