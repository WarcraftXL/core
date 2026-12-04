// SPDX-License-Identifier: GPL-3.0-or-later

#include "client/CGxDevice/FrameHooks.hpp"

#include "client/CGxDevice/RuntimePin.hpp"
#include "client/CGxDevice/VtableHooks.hpp"

#include "common/Config.hpp"
#include "common/Log.hpp"
#include "common/Mem.hpp"
#include "engine/events/Event.hpp"
#include "engine/hook/Hook.hpp"
#include "engine/input/Input.hpp"
#include "runtime/HookPoints.hpp"
#include "runtime/Owners.hpp"
#include "wxl/game/Binding.hpp"
#include "wxl/game/Gx.hpp"
#include "wxl/offsets/CGxDevice.hpp"
#include "wxl/offsets/CGxDeviceD3d.hpp"
#include "wxl/offsets/free/G.hpp"

#include <windows.h>
#include <d3d9.h>

namespace wxl::client::frame
{
    namespace
    {
        namespace off = wxl::offsets;
        namespace ev  = wxl::events;
        namespace gx  = wxl::game::gx;

        using EndSceneFn   = long(__stdcall*)(void*);
        using PresentFn    = long(__stdcall*)(void*, const void*, const void*, void*, const void*);
        using ResetFn      = long(__stdcall*)(void*, D3DPRESENT_PARAMETERS*);
        using DestroyD3dFn = void(__fastcall*)(void* self, void* edx);

        // IDirect3DDevice9 vtable slots.
        constexpr unsigned kReset = 16, kPresent = 17, kEndScene = 42;

        constexpr unsigned kMaxResetLines       = 16;
        constexpr unsigned kMaxResetFailedLines = 8;

        EndSceneFn               g_origEndScene     = nullptr;
        PresentFn                g_origPresent      = nullptr;
        ResetFn                  g_origReset        = nullptr;
        off::GxScenePresentFn    g_origScenePresent = nullptr;
        off::CGxDeviceD3d::IReleaseD3dResourcesFn g_origReleaseResources = nullptr;
        DestroyD3dFn             g_origDestroyD3d   = nullptr;
        IDirect3DDevice9*        g_hookedDevice     = nullptr;
        unsigned                 g_putBack          = 0;     ///< detours put back after the runtime wrote its table back
        bool                     g_foreignLogged    = false;
        bool                     g_sawD3d9          = false; ///< for good: then the vtable hooks raise the frame events
        unsigned                 g_failedInRow      = 0;     ///< Resets failed since the last that succeeded
        unsigned                 g_released         = 0;     ///< disabled extensions given their last OnDeviceLost
        bool                     g_invalidTold      = false;
        bool                     g_pinDone          = false; ///< d3d9.dll pinned, or WXL_PIN_D3D9=0 told
        unsigned                 g_destroys         = 0;     ///< CGxDeviceD3d::IDestroyD3d calls with a device

        /// The first time and every power of two after it.
        bool WorthTelling(unsigned count) { return count && (count & (count - 1)) == 0; }

        /// A Reset the runtime refuses (D3DERR_INVALIDCALL): told once with what the core knows of it.
        void TellInvalidCall(IDirect3DDevice9* device)
        {
            if (g_invalidTold) return;
            g_invalidTold = true;
            const HRESULT level = device ? device->TestCooperativeLevel() : 0;
            WLOG_WARN("render: Reset refused (D3DERR_INVALIDCALL): a D3DPOOL_DEFAULT object outlived OnDeviceLost "
                      "(an extension's, or a state block, a surface or a client texture one holds); "
                      "TestCooperativeLevel 0x%08lX; %u disabled extension(s) given their last OnDeviceLost so far. The "
                      "client retries at each frame: the failures are counted below, the world stays black until one "
                      "succeeds (see each extension's own release lines)",
                      static_cast<unsigned long>(level), g_released);
        }

        /// WXL_PIN_D3D9 (default 1): d3d9.dll pinned once it is loaded (see RuntimePin.hpp), told once.
        void PinRuntime()
        {
            if (g_pinDone) return;
            if (!wxl::config::Env("WXL_PIN_D3D9", true))
            {
                g_pinDone = true;
                WLOG_INFO("render: d3d9.dll not pinned (WXL_PIN_D3D9=0): the client's FreeLibrary in "
                          "CGxDeviceD3d::DeviceDestroy 0x006905F0 unmaps it even while objects keep the device alive");
                return;
            }
            if (!GetModuleHandleW(L"d3d9.dll")) return; // not loaded yet: the next device frame tries again
            g_pinDone = true;
            if (const HMODULE runtime = PinD3d9Runtime())
                WLOG_INFO("render: d3d9.dll pinned at %p (WXL_PIN_D3D9=1): the client's FreeLibrary in "
                          "CGxDeviceD3d::DeviceDestroy 0x006905F0 no longer unmaps it, so a driver thread still serving a "
                          "device kept alive calls back into a mapped runtime until the process exits",
                          static_cast<void*>(runtime));
            else
                WLOG_WARN("render: d3d9.dll could not be pinned (error %lu): the client's FreeLibrary at its device's "
                          "destruction unmaps it", GetLastError());
        }

        /// The client's device release in IDestroyD3d (0x006903B0, the device at +0x397C), told: the references the
        /// device held before, and what the client's Release left. A reference of ours spans the call, so the Release
        /// after it answers what the client's one would have (0: the device is destroyed, then by ours, right after).
        /// More than 0: objects still alive keep the device, and the driver serving it, past the client's teardown.
        void __fastcall DestroyD3dDetour(void* self, void* edx)
        {
            PinRuntime();
            auto* device = self ? wxl::game::At<IDirect3DDevice9*>(self, off::CGxDeviceD3d::fields::m_d3dDevice) : nullptr;
            if (!device)
            {
                g_origDestroyD3d(self, edx);
                return;
            }
            const ULONG before = device->AddRef() - 1;
            g_origDestroyD3d(self, edx);
            const ULONG left = device->Release();
            ++g_destroys;
            if (g_destroys > 8 && !WorthTelling(g_destroys)) return;
            if (left == 0)
                WLOG_INFO("render: CGxDeviceD3d::IDestroyD3d (call %u): the device held %lu reference(s) before; the "
                          "client's Release left 0: device destroyed",
                          g_destroys, before);
            else
                WLOG_WARN("render: CGxDeviceD3d::IDestroyD3d (call %u): the device held %lu reference(s) before; the "
                          "client's Release left %lu: objects still alive (shaders, declarations, queries, state blocks, "
                          "textures) keep the device and its driver alive past the client's teardown; d3d9.dll %s",
                          g_destroys, before, left,
                          GetModuleHandleW(L"d3d9.dll") && g_pinDone && wxl::config::Env("WXL_PIN_D3D9", true)
                              ? "is pinned and stays mapped"
                              : "is NOT pinned: the client's FreeLibrary after it unmaps it under the driver");
        }

        long __stdcall EndSceneDetour(void* device)
        {
            const ev::EndSceneArgs args{ device };
            ev::Emit<ev::Event::OnEndScene>(args);
            return g_origEndScene(device);
        }

        /// OnFrame just before the buffers swap.
        long __stdcall PresentDetour(void* device, const void* source, const void* destination, void* window,
                                     const void* dirty)
        {
            const ev::FrameArgs args{ device };
            ev::Emit<ev::Event::OnFrame>(args);
            return g_origPresent(device, source, destination, window, dirty);
        }

        /// D3D9 fails a Reset while a D3DPOOL_DEFAULT resource lives: OnDeviceLost lets subscribers
        /// release theirs, OnDeviceReset lets them make them again.
        long __stdcall ResetDetour(void* device, D3DPRESENT_PARAMETERS* params)
        {
            static unsigned resetLines = 0;
            const bool      logThis    = resetLines < kMaxResetLines;
            if (logThis)
            {
                ++resetLines;
                WLOG_INFO("render: Reset begin %ux%u windowed=%u", params ? params->BackBufferWidth : 0,
                          params ? params->BackBufferHeight : 0, params ? static_cast<unsigned>(params->Windowed) : 0);
            }

            const ev::DeviceResetArgs args{ device, params };
            ev::Emit<ev::Event::OnDeviceLost>(args);
            const long result = g_origReset(device, params);
            if (SUCCEEDED(result))
            {
                ev::Emit<ev::Event::OnDeviceReset>(args);
                if (g_failedInRow)
                    WLOG_INFO("render: Reset ok after %u failed in a row", g_failedInRow);
                else if (logThis)
                    WLOG_INFO("render: Reset ok");
                g_failedInRow = 0;
                return result;
            }
            ++g_failedInRow;
            static unsigned failedLines = 0;
            if (failedLines < kMaxResetFailedLines)
            {
                ++failedLines;
                WLOG_WARN("render: Reset failed hr=0x%08lX", static_cast<unsigned long>(result));
            }
            else if (WorthTelling(g_failedInRow))
                WLOG_WARN("render: Reset failed %u time(s) in a row (hr=0x%08lX)", g_failedInRow,
                          static_cast<unsigned long>(result));
            if (result == D3DERR_INVALIDCALL) TellInvalidCall(static_cast<IDirect3DDevice9*>(device));
            return result;
        }

        /// A frame without a D3D9 device (a backend that makes none): OnEndScene then OnFrame, with a
        /// null device, before the present. With D3D9 the vtable hooks raise them, never both.
        void RaiseFrameWithoutD3d9(void* graphics)
        {
            WLOG_INFO_ONCE("render: no IDirect3DDevice9 in this process; OnEndScene and OnFrame fire from "
                           "GxScenePresent with a null device (OnDeviceLost/OnDeviceReset do not apply: nothing "
                           "is lost on a resize)");
            wxl::input::FollowWindow(wxl::game::At<HWND>(graphics, off::CGxDeviceD3d::fields::m_hwnd));
            const ev::EndSceneArgs endScene{ nullptr };
            ev::Emit<ev::Event::OnEndScene>(endScene);
            const ev::FrameArgs frame{ nullptr };
            ev::Emit<ev::Event::OnFrame>(frame);
        }

        void __cdecl ScenePresentDetour()
        {
            if (!g_sawD3d9)
            {
                void* graphics = gx::RawGraphicsDevice();
                if (gx::RawDevice()) g_sawD3d9 = true;
                else if (graphics && wxl::game::At<uint32_t>(graphics, off::CGxDevice::fields::m_context))
                    RaiseFrameWithoutD3d9(graphics);
            }
            // Before the Present and the frame's ISceneBegin, which resets a lost device.
            if (g_sawD3d9)
                if (void* device = gx::RawDevice()) EnsureDeviceHooks(static_cast<IDirect3DDevice9*>(device));
            g_origScenePresent();
        }

        /// The client releases its device resources before each of its own Resets (ISceneBegin after a lost
        /// device, DeviceWM on a WM_SIZE) and before destroying the device: the Reset that follows must reach
        /// ResetDetour, so OnDeviceLost comes before it.
        void __fastcall ReleaseResourcesDetour(void* self, void* edx, int32_t freeTextures)
        {
            if (void* device = gx::RawDevice()) EnsureDeviceHooks(static_cast<IDirect3DDevice9*>(device));
            g_origReleaseResources(self, edx, freeTextures);
        }

        template <class Fn>
        void SwapEntry(void** vtable, unsigned index, Fn* detour, Fn** original)
        {
            wxl::mem::SwapPointer(&vtable[index], reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
        }
    }

    void EnsureDeviceHooks(IDirect3DDevice9* device)
    {
        if (!device) return;
        PinRuntime();
        void** vtable = *reinterpret_cast<void***>(device);
        if (g_hookedDevice == device)
        {
            // The same device: its vtable is a copy of its own, which the runtime writes back whole on
            // BeginStateBlock (any module may call it) and after a failed Reset, taking these detours out.
            // Then the client's Reset reaches no extension, and a default-pool resource left alive makes
            // it fail at every frame.
            static const HMODULE runtime = GetModuleHandleW(L"d3d9.dll");
            const VtableEntry entries[] = {
                { kReset, reinterpret_cast<void*>(&ResetDetour), reinterpret_cast<void**>(&g_origReset), "Reset" },
                { kPresent, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_origPresent), "Present" },
                { kEndScene, reinterpret_cast<void*>(&EndSceneDetour), reinterpret_cast<void**>(&g_origEndScene), "EndScene" },
            };
            for (const VtableEntry& entry : entries)
            {
                const Rearmed done = Rearm(vtable, entry, runtime);
                if (done == Rearmed::PutBack)
                {
                    ++g_putBack;
                    if (g_putBack <= 4 || (g_putBack & (g_putBack - 1)) == 0)
                        WLOG_INFO("render: device hook %s put back (the runtime wrote its vtable back: on "
                                  "BeginStateBlock, or after a failed Reset); %u time(s) so far", entry.name, g_putBack);
                }
                else if (done == Rearmed::Foreign && !g_foreignLogged)
                {
                    g_foreignLogged = true;
                    WLOG_WARN("render: the device's %s entry holds another module's function (a hook over ours): "
                              "left alone", entry.name);
                }
            }
            return;
        }
        if (vtable[kPresent] != reinterpret_cast<void*>(&PresentDetour))
        {
            SwapEntry(vtable, kEndScene, &EndSceneDetour, &g_origEndScene);
            SwapEntry(vtable, kPresent, &PresentDetour, &g_origPresent);
            SwapEntry(vtable, kReset, &ResetDetour, &g_origReset);
            WLOG_INFO("render: device hooks installed (dev=%p)", static_cast<void*>(device));
        }
        g_hookedDevice = device;
    }

    uint32_t ReleaseDisabledOwner(uint32_t owner)
    {
        void* device = gx::RawDevice();
        if (!device || !ev::Any(ev::Event::OnDeviceLost)) return 0;
        const ev::DeviceResetArgs args{ device, nullptr };
        const uint32_t            ran = ev::EmitToOwner(owner, ev::Event::OnDeviceLost, &args);
        if (ran)
        {
            ++g_released;
            WLOG_INFO("render: '%s' disabled: its OnDeviceLost called once more so its D3DPOOL_DEFAULT objects do "
                      "not outlive it (a Reset fails while one lives)",
                      wxl::runtime::owners::Name(owner));
        }
        return ran;
    }

    void Install()
    {
        if (void* device = gx::RawDevice()) EnsureDeviceHooks(static_cast<IDirect3DDevice9*>(device));
        else WLOG_WARN("render: device not up, vtable hooks deferred to first world finalize");
        wxl::runtime::hookpoints::Attach("GxScenePresent", &ScenePresentDetour, &g_origScenePresent);
        if (!wxl::hook::Install("CGxDeviceD3d::IReleaseD3dResources", off::CGxDeviceD3d::IReleaseD3dResources,
                                reinterpret_cast<void*>(&ReleaseResourcesDetour),
                                reinterpret_cast<void**>(&g_origReleaseResources)))
            WLOG_WARN("render: CGxDeviceD3d::IReleaseD3dResources not hooked: the device hooks are checked once a frame only");
        if (!wxl::hook::Install("CGxDeviceD3d::IDestroyD3d", off::CGxDeviceD3d::IDestroyD3d,
                                reinterpret_cast<void*>(&DestroyD3dDetour), reinterpret_cast<void**>(&g_origDestroyD3d)))
            WLOG_WARN("render: CGxDeviceD3d::IDestroyD3d not hooked: the device's references at its destruction are not told");
    }
}
