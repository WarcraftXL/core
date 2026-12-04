// SPDX-License-Identifier: GPL-3.0-or-later
// The frame seams on the D3D9 device (EndScene, Present, Reset) and on GxScenePresent without one.

#pragma once

#include <cstdint>

struct IDirect3DDevice9;

namespace wxl::client::frame
{
    /// Swaps EndScene, Present and Reset in the device's vtable, once per device: a recreated device
    /// comes with a fresh vtable. A vtable that already carries them is left alone. On the device already
    /// hooked, puts back the detours the runtime wrote over (it writes the table back on BeginStateBlock
    /// and on a failed Reset).
    void EnsureDeviceHooks(IDirect3DDevice9* device);

    /// The device hooks on the live device (deferred to the first world frame without one), the
    /// GxScenePresent seam, and the client's release of its device resources, where they are checked
    /// before each of its Resets.
    void Install();

    /// A disabled extension's last OnDeviceLost (params null), before Disable takes its connections
    /// back: its D3DPOOL_DEFAULT objects would otherwise outlive it, and every Reset after fails with
    /// D3DERR_INVALIDCALL while the client retries at each frame. Answers how many handlers ran (0
    /// without a device).
    uint32_t ReleaseDisabledOwner(uint32_t owner);
}
