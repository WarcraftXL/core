// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/hook/Hook.hpp"
#include "common/Config.hpp"
#include "common/Log.hpp"
#include "runtime/Owners.hpp"

#include <MinHook.h>
#include <windows.h>

#include <cstring>
#include <deque>
#include <iterator>
#include <vector>

namespace wxl::hook
{
    namespace
    {
        /// One party on an address. `original` is the party's own variable; the chain rewrites it
        /// whenever its shape changes.
        struct Link
        {
            const char* name;
            void*       detour;
            void**      original;
            int         priority;
            uint32_t    owner;
            bool        resident;
        };

        /// What MinHook jumps to: `jmp [target]`, so the head of a live chain changes with one aligned store.
        struct Thunk
        {
            uint8_t        code[8];
            void* volatile target;
            uint32_t       pad;
        };
        static_assert(sizeof(Thunk) == 16, "Thunk");

        constexpr size_t  kPageSize      = 4096;
        constexpr size_t  kThunksPerPage = kPageSize / sizeof(Thunk);
        constexpr uint8_t kJmpIndirect[] = { 0xFF, 0x25 }; ///< jmp dword ptr [abs32]
        constexpr uint8_t kInt3          = 0xCC;

        Thunk* NewThunk()
        {
            static Thunk* page = nullptr;
            static size_t used = 0;
            if (!page || used == kThunksPerPage)
            {
                page = static_cast<Thunk*>(VirtualAlloc(nullptr, kPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
                used = 0;
                if (!page) return nullptr;
            }
            Thunk*         t    = &page[used++];
            const uint32_t slot = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&t->target));
            std::memcpy(&t->code[0], kJmpIndirect, sizeof kJmpIndirect);
            std::memcpy(&t->code[2], &slot, sizeof slot);
            t->code[6] = kInt3;
            t->code[7] = kInt3;
            return t;
        }

        /// Every party on one address, head first. MinHook only ever sees the thunk.
        struct Chain
        {
            void*             target;
            std::vector<Link> links;
            void*             trampoline; ///< valid once patched
            Thunk*            thunk;      ///< made at patch time
            bool              patched;    ///< MinHook holds the hook and its trampoline (Install)
            bool              enabled;    ///< the jump is written in the function (EnableAll)
        };

        /// A deque: a Chain* stays valid while chains are added.
        std::deque<Chain>& Chains()
        {
            static std::deque<Chain> chains;
            return chains;
        }

        Chain* FindChain(void* target)
        {
            for (Chain& chain : Chains())
                if (chain.target == target) return &chain;
            return nullptr;
        }

        Chain& ChainFor(void* target)
        {
            if (Chain* existing = FindChain(target)) return *existing;
            Chains().push_back(Chain{target, {}, nullptr, nullptr, false, false});
            return Chains().back();
        }

        /// Points every party at its successor, the last at the function, the head at the first. One
        /// aligned store each, successors first: a call in flight reads the old link or the new one.
        void Relink(Chain& chain)
        {
            const size_t count = chain.links.size();
            for (size_t i = 0; i + 1 < count; ++i)
                *chain.links[i].original = chain.links[i + 1].detour;

            if (!chain.patched) return;
            if (count) *chain.links[count - 1].original = chain.trampoline;
            chain.thunk->target = count ? chain.links.front().detour : chain.trampoline;
        }

        /// Hands the thunk to MinHook and closes the chain on the returned trampoline. MinHook copies the function's
        /// first instructions into the trampoline and writes nothing in the function: the jump waits for EnableAll.
        bool Patch(Chain& chain, const char* name)
        {
            if (chain.patched) return true;

            if (!chain.thunk) chain.thunk = NewThunk();
            if (!chain.thunk)
            {
                WLOG_ERROR("hook: no memory for the head of '%s' @0x%p", name, chain.target);
                return false;
            }
            const MH_STATUS status = MH_CreateHook(chain.target, chain.thunk, &chain.trampoline);
            if (status != MH_OK)
            {
                WLOG_ERROR("hook: create '%s' @0x%p failed (%s)", name, chain.target, MH_StatusToString(status));
                return false;
            }

            chain.patched = true;
            return true;
        }

        Cost g_cost;

        int64_t Ticks()
        {
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            return now.QuadPart;
        }

        double MsSince(int64_t start)
        {
            static const double perMs = [] {
                LARGE_INTEGER frequency{};
                QueryPerformanceFrequency(&frequency);
                return double(frequency.QuadPart) / 1000.0;
            }();
            return double(Ticks() - start) / perMs;
        }
    }

    bool Init()
    {
        MH_STATUS status = MH_Initialize();
        if (status != MH_OK)
        {
            WLOG_ERROR("hook: MH_Initialize failed (%s)", MH_StatusToString(status));
            return false;
        }

        // MinHook freezes the other threads at each enable that has an address to patch. Its own way finds them in a
        // Toolhelp snapshot of every thread of the system: a time that follows the system's thread count, paid again
        // by each interceptor attached (ApiInterceptAttach enables at once).
        const bool asked = config::Env("WXL_HOOK_FAST_FREEZE", true);
        if (SetFastFreeze(asked))
            WLOG_INFO("hook: the threads frozen while a detour is written are found with NtGetNextThread, this "
                      "process's only (WXL_HOOK_FAST_FREEZE=1; 0: a Toolhelp snapshot of every thread of the system, "
                      "walked at each enable)");
        else if (asked)
            WLOG_WARN("hook: NtGetNextThread is not in this system: the threads frozen while a detour is written are "
                      "found in a Toolhelp snapshot of every thread of the system, walked at each enable");
        else
            WLOG_INFO("hook: the threads frozen while a detour is written are found in a Toolhelp snapshot of every "
                      "thread of the system, walked at each enable (WXL_HOOK_FAST_FREEZE=0; 1: this process's only, "
                      "with NtGetNextThread)");
        return true;
    }

    bool SetFastFreeze(bool fast)
    {
        if (!fast)
        {
            MH_SetThreadFreezeMethod(MH_FREEZE_METHOD_ORIGINAL);
            return false;
        }
        return MH_SetThreadFreezeMethod(MH_FREEZE_METHOD_FAST_UNDOCUMENTED) == MH_OK;
    }

    bool Install(const char* name, void* target, void* detour, void** original, int priority, bool resident)
    {
        // A resident detour outlives its owner: the module holding it may never be unloaded.
        HMODULE module = nullptr;
        if (resident && !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                            static_cast<LPCSTR>(detour), &module))
        {
            WLOG_ERROR("hook: '%s' @0x%p: no module holds its detour, so it cannot be resident", name, target);
            return false;
        }
        Chain& chain = ChainFor(target);
        // The trampoline is made now: a detour's original leads to the function from its attach on, before the
        // jump is written. Until EnableAll, a call through it runs the function's own code.
        if (!Patch(chain, name)) return false;

        auto at = chain.links.end();
        while (at != chain.links.begin() && std::prev(at)->priority > priority) --at;

        chain.links.insert(at, Link{name, detour, original, priority, runtime::owners::Current(), resident});
        Relink(chain);
        ++g_cost.attached;

        WLOG_DEBUG("hook: installed '%s' @0x%p (%zu on this address)", name, target,
                   chain.links.size());
        return true;
    }

    uint32_t DropOwner(uint32_t owner)
    {
        uint32_t dropped = 0;
        for (Chain& chain : Chains())
        {
            const size_t before = chain.links.size();
            // A dropped link keeps its own original: a call in flight through it goes on.
            for (auto it = chain.links.begin(); it != chain.links.end();)
                it = it->owner == owner && !it->resident ? chain.links.erase(it) : std::next(it);
            if (chain.links.size() == before) continue;
            dropped += uint32_t(before - chain.links.size());
            Relink(chain);
        }
        return dropped;
    }

    uint32_t Resident(uint32_t owner)
    {
        uint32_t kept = 0;
        for (const Chain& chain : Chains())
            for (const Link& link : chain.links) kept += link.owner == owner && link.resident;
        return kept;
    }

    bool EnableAll()
    {
        const int64_t start      = Ticks();
        uint32_t      patchedNow = 0;
        for (const Chain& chain : Chains())
            if (!chain.links.empty() && chain.patched && !chain.enabled) ++patchedNow;

        // MinHook freezes the threads only when a hook is not enabled yet: one made since the last pass.
        MH_STATUS status = MH_EnableHook(MH_ALL_HOOKS);
        ++g_cost.passes;
        g_cost.patched += patchedNow;
        g_cost.freezes += patchedNow ? 1 : 0;
        g_cost.ms += MsSince(start);
        if (patchedNow)
            WLOG_DEBUG("hook: %u address(es) patched and enabled in %.2f ms", patchedNow, MsSince(start));
        if (status != MH_OK)
        {
            WLOG_ERROR("hook: enable all failed (%s)", MH_StatusToString(status));
            return false;
        }
        for (Chain& chain : Chains())
            if (chain.patched) chain.enabled = true;
        return true;
    }

    Cost Costs() { return g_cost; }
}
