// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-device-hooks-test.exe: on a real D3D9 device, BeginStateBlock writes the device's vtable back and takes the
// Reset and Present detours out; Rearm puts them back, and leaves a hook laid over them alone. Skipped (77) without
// a hardware device.

#include "client/CGxDevice/VtableHooks.hpp"

#include <windows.h>
#include <d3d9.h>

#include <cstdio>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    namespace frame = wxl::client::frame;

    using ResetFn   = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
    using PresentFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

    ResetFn   g_reset          = nullptr;
    PresentFn g_present        = nullptr;
    ResetFn   g_foreignNext    = nullptr;
    int       g_resets         = 0;
    int       g_presents       = 0;
    int       g_foreignResets  = 0;

    HRESULT __stdcall ResetDetour(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)
    {
        ++g_resets;
        return g_reset(device, params);
    }

    HRESULT __stdcall PresentDetour(IDirect3DDevice9* device, const RECT* a, const RECT* b, HWND w, const RGNDATA* r)
    {
        ++g_presents;
        return g_present(device, a, b, w, r);
    }

    /// Another party's hook laid over ours (an overlay): it forwards to what it found, our detour.
    HRESULT __stdcall ForeignReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)
    {
        ++g_foreignResets;
        return g_foreignNext(device, params);
    }

    void** Table(IDirect3DDevice9* device) { return *reinterpret_cast<void***>(device); }

    void Frame(IDirect3DDevice9* device)
    {
        device->BeginScene();
        device->EndScene();
        device->Present(nullptr, nullptr, nullptr, nullptr);
    }
}

int main()
{
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d)
    {
        std::printf("skip: no Direct3D 9\n");
        return 77;
    }
    HWND window = CreateWindowExA(0, "STATIC", "device-hooks-test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr,
                                  nullptr, nullptr);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed               = TRUE;
    pp.SwapEffect             = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat       = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth        = 320;
    pp.BackBufferHeight       = 200;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow          = window;
    IDirect3DDevice9* device  = nullptr;
    // As the client makes it: hardware vertex processing, pure device.
    if (!window || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE, &pp, &device)))
    {
        std::printf("skip: no hardware device\n");
        d3d->Release();
        return 77;
    }
    const HMODULE runtime = GetModuleHandleW(L"d3d9.dll");
    CHECK(runtime != nullptr);

    // The client draws and resets before the core hooks the device.
    Frame(device);
    CHECK(SUCCEEDED(device->Reset(&pp)));
    Frame(device);

    const frame::VtableEntry reset{ 16, reinterpret_cast<void*>(&ResetDetour), reinterpret_cast<void**>(&g_reset), "Reset" };
    const frame::VtableEntry present{ 17, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present), "Present" };
    CHECK(wxl::mem::SwapPointer(&Table(device)[16], reset.detour, reset.original));
    CHECK(wxl::mem::SwapPointer(&Table(device)[17], present.detour, present.original));
    std::printf("     Reset was in %p, Present in %p (d3d9.dll at %p)\n", static_cast<void*>(frame::ModuleOf(*reset.original)),
                static_cast<void*>(frame::ModuleOf(*present.original)), static_cast<void*>(runtime));

    Frame(device);
    CHECK(SUCCEEDED(device->Reset(&pp)));
    CHECK(g_presents == 1 && g_resets == 1);
    CHECK(frame::Rearm(Table(device), reset, runtime) == frame::Rearmed::InPlace);

    // A state block recorded: the runtime writes the device's vtable back, the detours go.
    IDirect3DStateBlock9* block = nullptr;
    CHECK(SUCCEEDED(device->BeginStateBlock()));
    device->SetTexture(12, nullptr);
    CHECK(SUCCEEDED(device->EndStateBlock(&block)) && block);
    const bool rewritten = Table(device)[16] != reset.detour && Table(device)[17] != present.detour;
    if (rewritten)
    {
        Frame(device);
        // A state block still alive makes the Reset fail, as any default-pool resource does: what every
        // extension releases on OnDeviceLost, which this Reset would not have raised.
        CHECK(FAILED(device->Reset(&pp)));
    }
    else
    {
        // A runtime that keeps the vtable (wine's): its write is made here, the rest of the test applies.
        std::printf("     the runtime keeps the vtable after a state block: its write is simulated\n");
        CHECK(wxl::mem::SwapPointer(&Table(device)[16], *reset.original, nullptr));
        CHECK(wxl::mem::SwapPointer(&Table(device)[17], *present.original, nullptr));
        Frame(device);
    }
    if (block) block->Release();
    CHECK(SUCCEEDED(device->Reset(&pp)));
    CHECK(g_presents == 1 && g_resets == 1); // neither went through the detours

    // Put back: both detours there again, forwarding to the runtime's functions, and the device still resets.
    CHECK(frame::Rearm(Table(device), reset, runtime) == frame::Rearmed::PutBack);
    CHECK(frame::Rearm(Table(device), present, runtime) == frame::Rearmed::PutBack);
    CHECK(frame::ModuleOf(*reset.original) == runtime && frame::ModuleOf(*present.original) == runtime);
    Frame(device);
    CHECK(SUCCEEDED(device->Reset(&pp)));
    CHECK(g_presents == 2 && g_resets == 2);

    // A hook laid over ours by another module stays, and still reaches ours.
    CHECK(wxl::mem::SwapPointer(&Table(device)[16], reinterpret_cast<void*>(&ForeignReset), reinterpret_cast<void**>(&g_foreignNext)));
    CHECK(g_foreignNext == &ResetDetour);
    CHECK(frame::Rearm(Table(device), reset, runtime) == frame::Rearmed::Foreign);
    CHECK(Table(device)[16] == reinterpret_cast<void*>(&ForeignReset));
    Frame(device);
    const HRESULT last = device->Reset(&pp);
    if (FAILED(last)) std::printf("     Reset 0x%08lX\n", static_cast<unsigned long>(last));
    CHECK(SUCCEEDED(last));
    CHECK(g_foreignResets == 1 && g_resets == 3);

    wxl::mem::SwapPointer(&Table(device)[16], *reset.original, nullptr);
    wxl::mem::SwapPointer(&Table(device)[17], *present.original, nullptr);
    device->Release();
    d3d->Release();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
