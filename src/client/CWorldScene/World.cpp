// SPDX-License-Identifier: GPL-3.0-or-later
// The world seams: OnWorldLeave before a world preload and when the game is torn down (a logout, a disconnection,
// a refused login, the exit), OnWorldEnter once the active player is in the world, OnUpdate once per frame.

#include "common/Log.hpp"
#include "engine/events/Event.hpp"
#include "engine/hook/Hook.hpp"
#include "engine/hook/Registry.hpp"
#include "runtime/HookPoints.hpp"
#include "wxl/offsets/CGPlayer_C.hpp"
#include "wxl/offsets/FrameTime.hpp"
#include "wxl/offsets/World.hpp"
#include "wxl/offsets/free/C.hpp"
#include "wxl/offsets/free/S.hpp"

#include <cstdint>

namespace
{
    namespace ev  = wxl::events;
    namespace off = wxl::offsets;

    off::World::PreloadFn                     g_origPreload     = nullptr;
    off::CGPlayer_C::PostInitActivePlayerFn   g_origEnterWorld  = nullptr;
    off::FrameTime::UpdateFn                  g_origFrameTime   = nullptr;

    /// ClientDestroyGame (0x00406510): void __cdecl (int toCharSelect, int resumeGlue, int idleState).
    using DestroyGameFn = void(__cdecl*)(int32_t toCharSelect, int32_t resumeGlue, int32_t idleState);
    DestroyGameFn g_origDestroyGame = nullptr;

    /// True from a raised OnWorldLeave to the next frame: a teardown in that span is the same leave, not raised twice.
    bool     g_leftThisFrame = false;
    unsigned g_teardowns     = 0;

    uint32_t CurrentMapId() { return static_cast<uint32_t>(*reinterpret_cast<int32_t*>(off::s_mapId)); }

    void RaiseWorldLeave()
    {
        const ev::WorldLeaveArgs leave{ CurrentMapId() };
        ev::Emit<ev::Event::OnWorldLeave>(leave);
        g_leftThisFrame = true;
    }

    void __cdecl PreloadDetour(const void* position, int32_t showLoading)
    {
        RaiseWorldLeave();
        g_origPreload(position, showLoading);
    }

    /// ClientDestroyGame runs on a logout (ClientConnection::HandleLogoutComplete), a lost connection
    /// (CGlueMgr::NetDisconnectHandler), a refused login (HandleCharacterLoginFailed) and the exit
    /// (DestroyEngineCallback). While s_gameInitialized (0x00B2F9A0, cleared at its end) is set, it frees every
    /// object (ClntObjMgrDestroy), then unloads the map (World::UnloadMap). OnWorldLeave is raised before that, with
    /// the map and its objects still present, once per teardown. World::Preload is not on that path.
    void __cdecl DestroyGameDetour(int32_t toCharSelect, int32_t resumeGlue, int32_t idleState)
    {
        if (*reinterpret_cast<const int32_t*>(off::s_gameInitialized) != 0)
        {
            ++g_teardowns;
            const bool told = g_leftThisFrame;
            if (!told) RaiseWorldLeave();
            if (g_teardowns <= 16 || (g_teardowns & (g_teardowns - 1)) == 0)
                WLOG_INFO("world: the game torn down (ClientDestroyGame, to %s%s, map %u, teardown %u): OnWorldLeave %s",
                          resumeGlue ? (toCharSelect ? "the character selection" : "the login screen") : "no glue screen",
                          resumeGlue ? "" : ": the exit", CurrentMapId(), g_teardowns,
                          told ? "already raised this frame, not raised again"
                               : "raised before the objects and the map go");
        }
        g_origDestroyGame(toCharSelect, resumeGlue, idleState);
    }

    /// The client runs it for the active player at every world entry: the login and each loading screen.
    /// World::Preload is not on that path for a plain login or teleport (cinematics and transports only).
    void __fastcall EnterWorldDetour(void* player, void* edx)
    {
        g_origEnterWorld(player, edx);
        const ev::WorldEnterArgs enter{ CurrentMapId() };
        ev::Emit<ev::Event::OnWorldEnter>(enter);
    }

    /// The frame delta and time are forwarded from the arguments, not read back from the globals.
    void __cdecl FrameTimeDetour(float deltaSeconds, uint32_t frameTimeMs)
    {
        g_leftThisFrame = false;
        g_origFrameTime(deltaSeconds, frameTimeMs);
        const ev::UpdateArgs args{ deltaSeconds, frameTimeMs };
        ev::Emit<ev::Event::OnUpdate>(args);
    }

    bool InstallWorld()
    {
        wxl::runtime::hookpoints::Attach("World::Preload", &PreloadDetour, &g_origPreload);
        wxl::runtime::hookpoints::Attach("CGPlayer_C::PostInitActivePlayer", &EnterWorldDetour, &g_origEnterWorld);
        wxl::runtime::hookpoints::Attach("FrameTime::Update", &FrameTimeDetour, &g_origFrameTime);
        if (!wxl::hook::Install("ClientDestroyGame", off::ClientDestroyGame, reinterpret_cast<void*>(&DestroyGameDetour),
                                reinterpret_cast<void**>(&g_origDestroyGame)))
            WLOG_WARN("world: ClientDestroyGame not hooked: no OnWorldLeave on a logout, a disconnection or the exit");
        return true;
    }
}

WXL_REGISTER_FEATURE("world", true, InstallWorld)
