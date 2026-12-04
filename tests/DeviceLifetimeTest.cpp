// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-device-lifetime-test.exe: on a real D3D9 device, done as CGxDeviceD3d::DeviceDestroy does it (the device
// released, the IDirect3D9 released, FreeLibrary on d3d9.dll). A shader left alive keeps the device past its owner's
// Release, and the FreeLibrary still unmaps the runtime; once PinD3d9Runtime ran, the runtime stays mapped. Skipped
// (77) without a hardware device.

#include "client/CGxDevice/RuntimePin.hpp"

#include <windows.h>
#include <d3d9.h>

#include <cstdio>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    using CreateFn = IDirect3D9*(WINAPI*)(UINT);

    // vs_2_0: dcl_position v0; mov oPos, v0
    const DWORD kVertexShader[] = { 0xFFFE0200, 0x0200001F, 0x80000000, 0x900F0000,
                                    0x02000001, 0xC00F0000, 0x90E40000, 0x0000FFFF };

    struct Teardown
    {
        bool  made        = false;
        ULONG deviceLeft  = 0;
        bool  mappedAfter = false;
    };

    /// Loads d3d9.dll, makes a device and a shader, keeps the shader or not, then tears down in the client's order.
    Teardown Run(HWND window, bool keepShader, bool pin)
    {
        Teardown out;
        HMODULE runtime = LoadLibraryW(L"d3d9.dll");
        if (!runtime) return out;
        auto        create = reinterpret_cast<CreateFn>(GetProcAddress(runtime, "Direct3DCreate9"));
        IDirect3D9* d3d    = create ? create(D3D_SDK_VERSION) : nullptr;
        D3DPRESENT_PARAMETERS params = {};
        params.Windowed      = TRUE;
        params.SwapEffect    = D3DSWAPEFFECT_DISCARD;
        params.hDeviceWindow = window;
        IDirect3DDevice9* device = nullptr;
        if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                             &params, &device)))
        {
            if (d3d) d3d->Release();
            FreeLibrary(runtime);
            return out;
        }
        out.made = true;
        IDirect3DVertexShader9* shader = nullptr;
        CHECK(SUCCEEDED(device->CreateVertexShader(kVertexShader, &shader)));
        if (pin) CHECK(wxl::client::frame::PinD3d9Runtime() == runtime);
        if (!keepShader && shader) shader->Release();

        out.deviceLeft = device->Release();
        d3d->Release();
        FreeLibrary(runtime);
        out.mappedAfter = GetModuleHandleW(L"d3d9.dll") != nullptr;
        return out;
    }
}

int main()
{
    HWND window = CreateWindowW(L"STATIC", L"wxl-device-lifetime-test", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr,
                                nullptr, nullptr, nullptr);
    if (!window) return 77;

    // Nothing left alive: the device goes with its owner's Release, the runtime with the FreeLibrary.
    const Teardown clean = Run(window, false, false);
    if (!clean.made)
    {
        std::printf("SKIP no hardware D3D9 device\n");
        DestroyWindow(window);
        return 77;
    }
    CHECK(clean.deviceLeft == 0);
    CHECK(!clean.mappedAfter);

    // A shader left alive: the device outlives its owner's Release, and the FreeLibrary unmaps the runtime anyway.
    const Teardown leaked = Run(window, true, false);
    CHECK(leaked.made);
    CHECK(leaked.deviceLeft == 1);
    CHECK(!leaked.mappedAfter);

    // The same, the runtime pinned: it stays mapped under the device kept alive.
    const Teardown pinned = Run(window, true, true);
    CHECK(pinned.made);
    CHECK(pinned.deviceLeft == 1);
    CHECK(pinned.mappedAfter);

    DestroyWindow(window);
    std::printf(g_failures ? "%d failure(s)\n" : "ok\n", g_failures);
    return g_failures ? 1 : 0;
}
