// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-hook-link-test.exe: a detour's original leads to the function from its attach on, before EnableAll writes the
// jump, so a wrapper that keeps a copy of it calls the function and not itself once the jump is written.

#include "engine/hook/Hook.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdio>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    using IntFn = int(__cdecl*)(int);

    constexpr int kDetoured = 1000;
    constexpr int kArgument = 5;

    volatile int g_salt = 0;

    __declspec(noinline) int __cdecl Target(int x)
    {
        int r = x * 3 + 7;
        if (g_salt) r += g_salt * 5 + (r >> 2);
        return r;
    }

    int Plain() { return kArgument * 3 + 7; }

    IntFn g_next = nullptr;  ///< the chain keeps it current
    IntFn g_copy = nullptr;  ///< taken once, right after the attach
    int   g_depth = 0;

    int __cdecl Detour(int x)
    {
        // A copy that leads back to the detoured function would come back here.
        if (++g_depth > 1)
        {
            --g_depth;
            return -1;
        }
        const int r = g_copy(x) + kDetoured;
        --g_depth;
        return r;
    }

    IntFn volatile g_call = &Target;
}

int main()
{
    CHECK(wxl::hook::Init());
    CHECK(g_call(kArgument) == Plain());

    CHECK(wxl::hook::Install("link test", reinterpret_cast<void*>(&Target), reinterpret_cast<void*>(&Detour),
                             reinterpret_cast<void**>(&g_next)));
    g_copy = g_next;
    CHECK(g_copy != nullptr);
    if (!g_copy)
    {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    // Before the jump: the function answers as itself, through its name and through the original.
    CHECK(g_call(kArgument) == Plain());
    CHECK(g_copy(kArgument) == Plain());

    CHECK(wxl::hook::EnableAll());
    CHECK(g_call(kArgument) == Plain() + kDetoured);
    CHECK(g_copy == g_next);

    // A target MinHook cannot hook is refused at the attach.
    IntFn none = nullptr;
    CHECK(!wxl::hook::Install("link test, no code", reinterpret_cast<void*>(uintptr_t(0x10)),
                              reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&none)));
    CHECK(none == nullptr);

    if (g_failures) std::printf("%d failure(s)\n", g_failures);
    else std::printf("hook link: ok\n");
    return g_failures ? 1 : 0;
}
