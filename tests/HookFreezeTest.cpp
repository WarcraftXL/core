// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-hook-freeze-test.exe: detours enabled one address at a time, as interceptors attach them, while other threads
// call the functions; the time of each enable is told for both ways of finding the threads to freeze.

#include "engine/hook/Hook.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    constexpr uint32_t kTargets  = 96;
    constexpr uint32_t kPerPhase = 32;   ///< addresses enabled one by one in each phase
    constexpr uint32_t kIdle     = 12;   ///< threads that wait: frozen and resumed at each enable
    constexpr uint32_t kCallers  = 4;    ///< threads that call the functions while they are patched
    constexpr int      kDetoured = 1000; ///< what a detour adds to its function's answer
    constexpr int      kArgument = 5;

    using IntFn = int(__cdecl*)(int);

    // The functions detoured: one address each, not inlined, long enough for a 5-byte jump.
    volatile int g_salt = 0;

    template <uint32_t I>
    __declspec(noinline) int __cdecl Target(int x)
    {
        int r = x * 2 + int(I);
        if (g_salt) r += g_salt * 3 + (r >> 1);
        return r;
    }

    IntFn g_next[kTargets] = {};

    template <uint32_t I>
    int __cdecl Detour(int x)
    {
        return g_next[I](x) + kDetoured;
    }

    template <uint32_t... I>
    constexpr std::array<IntFn, sizeof...(I)> Targets(std::integer_sequence<uint32_t, I...>)
    {
        return { &Target<I>... };
    }
    template <uint32_t... I>
    constexpr std::array<IntFn, sizeof...(I)> Detours(std::integer_sequence<uint32_t, I...>)
    {
        return { &Detour<I>... };
    }
    constexpr auto kTarget = Targets(std::make_integer_sequence<uint32_t, kTargets>{});
    constexpr auto kDetour = Detours(std::make_integer_sequence<uint32_t, kTargets>{});

    /// Called through these, so no call is folded at compile time.
    IntFn volatile g_call[kTargets];

    int Plain(uint32_t i) { return kArgument * 2 + int(i); }

    HANDLE                g_stop = nullptr;
    std::vector<HANDLE>   g_threads;
    std::atomic<uint64_t> g_calls{ 0 };
    std::atomic<uint32_t> g_wrong{ 0 };

    DWORD Handles()
    {
        DWORD count = 0;
        GetProcessHandleCount(GetCurrentProcess(), &count);
        return count;
    }

    DWORD WINAPI Idle(LPVOID)
    {
        WaitForSingleObject(g_stop, INFINITE);
        return 0;
    }

    /// Calls every function in turn: each answers as itself, or as its detour once enabled, and nothing else.
    DWORD WINAPI Caller(LPVOID)
    {
        while (WaitForSingleObject(g_stop, 0) == WAIT_TIMEOUT)
        {
            for (uint32_t i = 0; i < kTargets; ++i)
            {
                const int answer = g_call[i](kArgument);
                if (answer != Plain(i) && answer != Plain(i) + kDetoured) ++g_wrong;
            }
            g_calls += kTargets;
        }
        return 0;
    }

    double NowMs()
    {
        static const double perMs = [] {
            LARGE_INTEGER frequency;
            QueryPerformanceFrequency(&frequency);
            return double(frequency.QuadPart) / 1000.0;
        }();
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return double(now.QuadPart) / perMs;
    }

    /// The threads of the whole system and of this process, as the Toolhelp snapshot lists them.
    void CountThreads(uint32_t& system, uint32_t& process)
    {
        system = process = 0;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        if (Thread32First(snapshot, &entry))
        {
            do
            {
                ++system;
                process += entry.th32OwnerProcessID == GetCurrentProcessId();
                entry.dwSize = sizeof entry;
            } while (Thread32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    /// Attaches kPerPhase addresses from `first`, each enabled at once as ApiInterceptAttach does, and tells what
    /// an enable took.
    void Phase(const char* what, uint32_t first)
    {
        const DWORD           handles = Handles();
        const wxl::hook::Cost before  = wxl::hook::Costs();
        double total = 0, least = 1e9, most = 0;
        for (uint32_t i = first; i < first + kPerPhase; ++i)
        {
            CHECK(g_call[i](kArgument) == Plain(i));
            CHECK(wxl::hook::Install("freeze test", reinterpret_cast<void*>(kTarget[i]),
                                     reinterpret_cast<void*>(kDetour[i]), reinterpret_cast<void**>(&g_next[i])));
            const double start = NowMs();
            CHECK(wxl::hook::EnableAll());
            const double took = NowMs() - start;
            total += took;
            least = std::min(least, took);
            most  = std::max(most, took);
            // Live as the enable returns, for this thread and the others.
            CHECK(g_call[i](kArgument) == Plain(i) + kDetoured);
        }
        const wxl::hook::Cost after = wxl::hook::Costs();
        CHECK(after.attached - before.attached == kPerPhase && after.patched - before.patched == kPerPhase);
        CHECK(after.passes - before.passes == kPerPhase && after.freezes - before.freezes == kPerPhase);
        std::printf("%-44s %3u enables: %8.3f ms each (%.3f to %.3f), %.1f ms in all\n", what, kPerPhase,
                    total / kPerPhase, least, most, total);

        // The others were resumed: they still call, and every answer was one of the two.
        const uint64_t calls = g_calls;
        for (int i = 0; i < 200 && g_calls == calls; ++i) Sleep(5);
        CHECK(g_calls > calls);
        CHECK(g_wrong == 0);
        // Each as often as it was suspended, and no handle of theirs left open.
        for (const HANDLE thread : g_threads)
        {
            CHECK(SuspendThread(thread) == 0);
            ResumeThread(thread);
        }
        CHECK(Handles() == handles);
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    for (uint32_t i = 0; i < kTargets; ++i) g_call[i] = kTarget[i];

    CHECK(wxl::hook::Init());
    g_stop = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    for (uint32_t i = 0; i < kIdle; ++i) g_threads.push_back(CreateThread(nullptr, 0, &Idle, nullptr, 0, nullptr));
    for (uint32_t i = 0; i < kCallers; ++i) g_threads.push_back(CreateThread(nullptr, 0, &Caller, nullptr, 0, nullptr));
    for (const HANDLE thread : g_threads) CHECK(thread != nullptr);

    uint32_t system = 0, process = 0;
    CountThreads(system, process);
    std::printf("%u threads in the system, %u in this process\n", system, process);

    // MinHook's own way: every thread of the system walked at each enable.
    CHECK(!wxl::hook::SetFastFreeze(false));
    Phase("Toolhelp snapshot (WXL_HOOK_FAST_FREEZE=0)", 0);

    // This process's threads only.
    if (wxl::hook::SetFastFreeze(true)) Phase("NtGetNextThread (WXL_HOOK_FAST_FREEZE=1)", kPerPhase);
    else std::printf("NtGetNextThread is not in this system: its phase is skipped\n");

    // Back and forth: the way may change between two enables.
    CHECK(!wxl::hook::SetFastFreeze(false));
    Phase("Toolhelp snapshot again", 2 * kPerPhase);

    // An enable with no address to patch freezes nothing.
    const wxl::hook::Cost before = wxl::hook::Costs();
    const double          start  = NowMs();
    for (uint32_t i = 0; i < kPerPhase; ++i) CHECK(wxl::hook::EnableAll());
    const double took = NowMs() - start;
    CHECK(wxl::hook::Costs().freezes == before.freezes && wxl::hook::Costs().passes == before.passes + kPerPhase);
    std::printf("%-44s %3u enables: %8.3f ms each\n", "no address to patch", kPerPhase, took / kPerPhase);

    // Every function is still detoured once.
    for (uint32_t i = 0; i < kTargets; ++i) CHECK(g_call[i](kArgument) == Plain(i) + kDetoured);

    SetEvent(g_stop);
    WaitForMultipleObjects(DWORD(g_threads.size()), g_threads.data(), TRUE, 10000);
    CHECK(g_wrong == 0);

    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
