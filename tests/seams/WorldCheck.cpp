// SPDX-License-Identifier: GPL-3.0-or-later
// OnWorldEnter after the active player's world-entry initialisation, OnWorldLeave before a world preload and when
// the game is torn down (ClientDestroyGame), once per teardown.

#include "tests/seams/Harness.hpp"

#include "wxl/offsets/CGPlayer_C.hpp"
#include "wxl/offsets/FrameTime.hpp"
#include "wxl/offsets/World.hpp"
#include "wxl/offsets/free/C.hpp"
#include "wxl/offsets/free/S.hpp"

#include <windows.h>

namespace harness
{
    namespace
    {
        namespace off = wxl::offsets;

        int g_entered = 0, g_preloaded = 0;
        int g_eventsWhenEntered = -1;
        Recorder<ev::WorldEnterArgs>* g_enters = nullptr;

        void __fastcall FakePostInitActivePlayer(void*, void*)
        {
            ++g_entered;
            g_eventsWhenEntered = g_enters ? g_enters->count : -1;
        }
        void __cdecl FakePreload(const void*, int32_t) { ++g_preloaded; }

        using DestroyGameFn = void(__cdecl*)(int32_t, int32_t, int32_t);
        int g_destroyed = 0, g_leavesWhenDestroyed = -1;
        Recorder<ev::WorldLeaveArgs>* g_leaves = nullptr;
        void __cdecl FakeDestroyGame(int32_t, int32_t, int32_t)
        {
            ++g_destroyed;
            g_leavesWhenDestroyed = g_leaves ? g_leaves->count : -1;
        }
        void __cdecl FakeFrameTime(float, uint32_t) {}

        /// The client's data range, as Wow.exe holds it: this test is linked at the client's image base
        /// without relocation (tests/CMakeLists.txt), so this array covers the client globals the seams read.
        alignas(4096) char g_clientData[0x00800000];

        bool InClientData(uintptr_t address)
        {
            const auto begin = reinterpret_cast<uintptr_t>(g_clientData);
            return address >= begin && address + sizeof(int32_t) <= begin + sizeof g_clientData;
        }

        const bool g_globalsMade = InClientData(off::s_mapId) && InClientData(off::s_gameInitialized);

        bool SetGlobal(uintptr_t address, int32_t value)
        {
            if (!g_globalsMade) return false;
            *reinterpret_cast<int32_t*>(address) = value;
            return true;
        }

        bool SetMapId(int32_t map) { return SetGlobal(off::s_mapId, map); }
    }

    void CheckWorld()
    {
        if (!g_globalsMade)
        {
            std::printf("FAIL the client globals are outside this test's image (%p): world not checked\n",
                        static_cast<void*>(g_clientData));
            ++harness::g_failures;
            return;
        }
        CHECK(SetMapId(571));
        Recorder<ev::WorldEnterArgs> enters;
        Recorder<ev::WorldLeaveArgs> leaves;
        enters.Connect(ev::Event::OnWorldEnter);
        leaves.Connect(ev::Event::OnWorldLeave);
        g_enters = &enters;

        // The login or a loading screen: raised once the client has set the player in the world.
        auto enterWorld = Detour("CGPlayer_C::PostInitActivePlayer",
                                 static_cast<off::CGPlayer_C::PostInitActivePlayerFn>(&FakePostInitActivePlayer));
        FakeObject player(0x42ull, 0x19);
        enterWorld(&player, nullptr);
        CHECK(g_entered == 1 && g_eventsWhenEntered == 0 && enters.count == 1 && enters.last.mapId == 571);

        // A preload (a cinematic, a transport) raises the leave only: it is not a world entry.
        auto preload = Detour("World::Preload", static_cast<off::World::PreloadFn>(&FakePreload));
        preload(nullptr, 0);
        CHECK(g_preloaded == 1 && leaves.count == 1 && leaves.last.mapId == 571 && enters.count == 1);

        // The game torn down in the same frame as that preload: the same leave, not raised again; the client's own
        // teardown still runs.
        g_leaves = &leaves;
        CHECK(SetGlobal(off::s_gameInitialized, 1));
        auto destroy = Detour("ClientDestroyGame", static_cast<DestroyGameFn>(&FakeDestroyGame));
        destroy(1, 1, 0);
        CHECK(g_destroyed == 1 && leaves.count == 1);

        // A logout frames later: raised once, before the client frees the objects and unloads the map.
        auto frame = Detour("FrameTime::Update", static_cast<off::FrameTime::UpdateFn>(&FakeFrameTime));
        frame(0.016f, 1000);
        CHECK(SetMapId(2706));
        destroy(1, 1, 0);
        CHECK(g_destroyed == 2 && g_leavesWhenDestroyed == 2 && leaves.count == 2 && leaves.last.mapId == 2706);

        // No game (the teardown after a logout, at the exit): nothing raised, the client's function still called.
        frame(0.016f, 1016);
        CHECK(SetGlobal(off::s_gameInitialized, 0));
        destroy(0, 0, 0);
        CHECK(g_destroyed == 3 && leaves.count == 2);
        g_leaves = nullptr;
        g_enters = nullptr;
    }
}
