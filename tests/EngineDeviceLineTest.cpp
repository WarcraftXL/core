// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-engine-device-line-test.exe: the device line after a backend's create, its own device or a stock one it gave back.

#include "client/CGxDevice/EngineDeviceLine.hpp"

#include <cstdio>
#include <cstring>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    namespace off = wxl::offsets;
    using wxl::client::device::EngineDeviceLine;

    const void* At(uintptr_t address) { return reinterpret_cast<const void*>(address); }
}

int main()
{
    char       line[256];
    const int  device = 0;
    const void* own   = &device;

    // The backend's device kept its vtable: it is the engine device.
    EngineDeviceLine(line, sizeof line, "gx-backend", own, own, &device);
    CHECK(std::strstr(line, "gx-device: gx-backend is the engine device, at ") == line);

    // Its create put the stock D3D9 vtable back: the stock device came back, and the line says so.
    EngineDeviceLine(line, sizeof line, "gx-backend", own, At(off::CGxDeviceD3d::vftable), &device);
    CHECK(std::strstr(line, "gx-device: gx-backend gave the device back while creating it; the stock Direct3D 9 device is the engine device"));
    EngineDeviceLine(line, sizeof line, "gx-backend", own, At(off::CGxDeviceD3d9Ex::vftable), &device);
    CHECK(std::strstr(line, "the stock Direct3D 9Ex device is the engine device"));

    // A backend that started from a stock vtable and kept it, or moved to one of its own, is its own device.
    EngineDeviceLine(line, sizeof line, "x", At(off::CGxDeviceD3d::vftable), At(off::CGxDeviceD3d::vftable), &device);
    CHECK(std::strstr(line, "x is the engine device") == line + std::strlen("gx-device: "));
    const int other = 0;
    EngineDeviceLine(line, sizeof line, "x", own, &other, &device);
    CHECK(std::strstr(line, "x is the engine device"));

    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
