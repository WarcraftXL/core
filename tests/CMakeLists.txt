# SPDX-License-Identifier: GPL-3.0-or-later
# ctest: Windows executables, run under wine from Linux (CMAKE_CROSSCOMPILING_EMULATOR).

# The test extensions never go into the client folder.
set(CLIENT_PATH "")

# Built for the SDK's version by Export, with the manifest wxl_add_extension writes.
wxl_add_extension(wxl-test-current
    SOURCES extensions/Current.cpp
    VERSION 7.0.1
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/current")

# Hand-written WXL_Query: one claiming a newer minor, one of another API version.
wxl_add_extension(wxl-test-newer
    SOURCES extensions/Newer.cpp
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/newer")
wxl_add_extension(wxl-test-old-api
    SOURCES extensions/OldApi.cpp
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/old-api")

add_executable(wxl-loader-test
    LoaderTest.cpp
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Loader.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Json.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Manifest.cpp")
target_include_directories(wxl-loader-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-loader-test PRIVATE wxl_common WarcraftXL::sdk)
target_compile_definitions(wxl-loader-test PRIVATE ${WXL_DEFS})
add_dependencies(wxl-loader-test wxl-test-current wxl-test-newer wxl-test-old-api)

add_test(NAME loader
         COMMAND wxl-loader-test "${CMAKE_CURRENT_BINARY_DIR}/built" "${CMAKE_CURRENT_BINARY_DIR}/scratch")

# --- fault isolation: extensions that fault, throw or decline, through the real bus and chains ---
wxl_add_extension(wxl-test-faulty
    SOURCES extensions/Faulty.cpp
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/wxl-test-faulty")
wxl_add_extension(wxl-test-throws
    SOURCES extensions/Throws.cpp
    LINK WarcraftXL::game
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/wxl-test-throws")
wxl_add_extension(wxl-test-declines
    SOURCES extensions/Declines.cpp
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/wxl-test-declines")
wxl_add_extension(wxl-test-resident
    SOURCES extensions/Resident.cpp
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/built/wxl-test-resident")

add_executable(wxl-guard-test
    GuardTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/events/Event.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/hook/Hook.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Loader.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Json.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Manifest.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp")
target_include_directories(wxl-guard-test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/deps/minhook/include")
target_link_libraries(wxl-guard-test PRIVATE wxl_common WarcraftXL::sdk minhook)
target_compile_definitions(wxl-guard-test PRIVATE ${WXL_DEFS})
add_dependencies(wxl-guard-test wxl-test-faulty wxl-test-throws wxl-test-declines wxl-test-resident)
add_test(NAME guard COMMAND wxl-guard-test "${CMAKE_CURRENT_BINARY_DIR}/built")

# --- the thread freeze: detours enabled one address at a time under calling threads, both ways of finding them ---
add_executable(wxl-hook-freeze-test
    HookFreezeTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/hook/Hook.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp")
target_include_directories(wxl-hook-freeze-test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/deps/minhook/include")
target_link_libraries(wxl-hook-freeze-test PRIVATE wxl_common WarcraftXL::sdk minhook)
target_compile_definitions(wxl-hook-freeze-test PRIVATE ${WXL_DEFS})
add_test(NAME hook-freeze COMMAND wxl-hook-freeze-test)

# --- a detour's original from its attach on, before the jump is written --------------------------
add_executable(wxl-hook-link-test
    HookLinkTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/hook/Hook.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp")
target_include_directories(wxl-hook-link-test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/deps/minhook/include")
target_link_libraries(wxl-hook-link-test PRIVATE wxl_common WarcraftXL::sdk minhook)
target_compile_definitions(wxl-hook-link-test PRIVATE ${WXL_DEFS})
add_test(NAME hook-link COMMAND wxl-hook-link-test)

# --- the objects table over a fake object manager ----------------------------------------------
add_executable(wxl-objects-test ObjectsTest.cpp "${PROJECT_SOURCE_DIR}/src/runtime/objects/Objects.cpp")
target_include_directories(wxl-objects-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-objects-test PRIVATE WarcraftXL::sdk)
target_compile_definitions(wxl-objects-test PRIVATE ${WXL_DEFS})
add_test(NAME objects COMMAND wxl-objects-test)

# --- the net service's opcodes, owners and message framing --------------------------------------
add_executable(wxl-net-test NetTest.cpp "${PROJECT_SOURCE_DIR}/src/runtime/net/Messages.cpp")
target_include_directories(wxl-net-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-net-test PRIVATE WarcraftXL::sdk)
target_compile_definitions(wxl-net-test PRIVATE ${WXL_DEFS})
add_test(NAME net COMMAND wxl-net-test)

# --- the progress window: top-left placement, updates, the cancel latch, Close ------------------
add_executable(wxl-progress-test ProgressTest.cpp "${PROJECT_SOURCE_DIR}/src/runtime/ui/ProgressDialog.cpp")
target_include_directories(wxl-progress-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-progress-test PRIVATE WarcraftXL::sdk comctl32 shell32)
target_compile_definitions(wxl-progress-test PRIVATE ${WXL_DEFS})
add_test(NAME progress COMMAND wxl-progress-test)
set_tests_properties(progress PROPERTIES SKIP_RETURN_CODE 77)

# --- the device line after a backend's create ----------------------------------------------------
add_executable(wxl-engine-device-line-test EngineDeviceLineTest.cpp)
target_include_directories(wxl-engine-device-line-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-engine-device-line-test PRIVATE WarcraftXL::sdk)
target_compile_definitions(wxl-engine-device-line-test PRIVATE ${WXL_DEFS})
add_test(NAME engine-device-line COMMAND wxl-engine-device-line-test)

# --- the event bus ------------------------------------------------------------------------------
add_executable(wxl-bus-test
    BusTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/events/Event.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp")
target_include_directories(wxl-bus-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-bus-test PRIVATE wxl_common WarcraftXL::sdk)
target_compile_definitions(wxl-bus-test PRIVATE ${WXL_DEFS})
add_test(NAME bus COMMAND wxl-bus-test)

# --- patches: checked, refused across owners, given back on disable -------------------------------
add_executable(wxl-patch-test
    PatchTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/patch/Patch.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp")
target_include_directories(wxl-patch-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-patch-test PRIVATE wxl_common WarcraftXL::sdk)
target_compile_definitions(wxl-patch-test PRIVATE ${WXL_DEFS})
add_test(NAME patch COMMAND wxl-patch-test)

# --- device hooks: put back after the runtime writes the device's vtable back (BeginStateBlock); real device -----
add_executable(wxl-device-hooks-test DeviceHooksTest.cpp)
target_include_directories(wxl-device-hooks-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-device-hooks-test PRIVATE d3d9 user32)
add_test(NAME device-hooks COMMAND wxl-device-hooks-test)
set_tests_properties(device-hooks PROPERTIES SKIP_RETURN_CODE 77)

# --- the device's teardown: a live object keeps it, d3d9.dll pinned stays mapped ---------------
add_executable(wxl-device-lifetime-test DeviceLifetimeTest.cpp)
target_include_directories(wxl-device-lifetime-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-device-lifetime-test PRIVATE d3d9 user32)
add_test(NAME device-lifetime COMMAND wxl-device-lifetime-test)
set_tests_properties(device-lifetime PROPERTIES SKIP_RETURN_CODE 77)

# --- the settings store -------------------------------------------------------------------------
add_executable(wxl-settings-test
    SettingsTest.cpp
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Command.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Ini.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Store.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Value.cpp")
target_include_directories(wxl-settings-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-settings-test PRIVATE WarcraftXL::sdk)
target_compile_definitions(wxl-settings-test PRIVATE ${WXL_DEFS})
add_test(NAME settings COMMAND wxl-settings-test)

# --- storage: names, the redirect/provider/transform order, the in-memory file handle ------------
add_executable(wxl-storage-test
    StorageTest.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/storage/ArchiveName.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/storage/Providers.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/storage/SyntheticFile.cpp")
target_include_directories(wxl-storage-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(wxl-storage-test PRIVATE WarcraftXL::sdk)
target_compile_definitions(wxl-storage-test PRIVATE ${WXL_DEFS})
add_test(NAME storage COMMAND wxl-storage-test)

# --- the patch folders' listing on a real tree: names present and absent, changes seen, several threads ---
add_executable(wxl-folder-index-test FolderIndexTest.cpp "${PROJECT_SOURCE_DIR}/src/runtime/archives/FolderIndex.cpp")
target_include_directories(wxl-folder-index-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(wxl-folder-index-test PRIVATE ${WXL_DEFS})
add_test(NAME folder-index COMMAND wxl-folder-index-test)

# --- the patch archive limit: the handle table's cap, the alternate locales, the list cut in the client's order ---
add_executable(wxl-patch-archive-limit-test PatchArchiveLimitTest.cpp)
target_include_directories(wxl-patch-archive-limit-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(wxl-patch-archive-limit-test PRIVATE ${WXL_DEFS})
add_test(NAME patch-archive-limit COMMAND wxl-patch-archive-limit-test)

# --- bench: dispatch through the bus, hook chains, interceptors, signals, the settings walk; no allocation ---
add_executable(wxl-bench
    Bench.cpp
    "${PROJECT_SOURCE_DIR}/src/engine/events/Event.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/hook/Hook.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/patch/Patch.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/HookPoints.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Api.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/extensions/Services.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Ini.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Store.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/settings/Value.cpp")
target_include_directories(wxl-bench PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/deps/minhook/include")
target_link_libraries(wxl-bench PRIVATE wxl_common WarcraftXL::sdk minhook)
target_compile_definitions(wxl-bench PRIVATE ${WXL_DEFS})
add_test(NAME bench COMMAND wxl-bench)

# The hook-point table is generated by the SDK from the atlas; with a working copy of the SDK and an
# atlas checkout (WXL_ATLAS_DIR), it must be what the generator gives.
find_program(WXL_LUAJIT luajit)
set(WXL_ATLAS_DIR "${WXL_SDK_DIR}/../atlas" CACHE PATH "The atlas checkout the SDK generates from")
if(WXL_SDK_DIR AND WXL_LUAJIT AND EXISTS "${WXL_SDK_DIR}/tools/offsets/gen.lua" AND EXISTS "${WXL_ATLAS_DIR}/atlas.lua")
    add_test(NAME hookpoints-generated
             COMMAND ${WXL_LUAJIT} "${WXL_SDK_DIR}/tools/offsets/gen.lua" --atlas "${WXL_ATLAS_DIR}"
                     --core "${PROJECT_SOURCE_DIR}" --check)
endif()

# --- the seams: lifetimes, damage, death, names and chat over fake hook points and object manager ---
add_executable(wxl-seams-test
    seams/Harness.cpp
    seams/LifetimeCheck.cpp
    seams/ThunkCheck.cpp
    seams/DamageCheck.cpp
    seams/UnitAndChatCheck.cpp
    seams/WorldCheck.cpp
    "${PROJECT_SOURCE_DIR}/src/client/CGObject_C/Lifetime.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CGObject_C/LifetimeThunks.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CGUnit_C/Damage.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CGUnit_C/DamageArgs.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CGUnit_C/DeathAndName.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CGChat/Chat.cpp"
    "${PROJECT_SOURCE_DIR}/src/client/CWorldScene/World.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/events/Event.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/Owners.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/objects/Objects.cpp"
    "${PROJECT_SOURCE_DIR}/src/runtime/objects/Lifetime.cpp")
target_include_directories(wxl-seams-test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}")
target_link_libraries(wxl-seams-test PRIVATE wxl_common WarcraftXL::game)
target_compile_definitions(wxl-seams-test PRIVATE ${WXL_DEFS})
# Loaded at the client's image base, unrelocated: its data then covers the client globals the world seam
# reads (seams/WorldCheck.cpp), which nothing else of the process can take.
if(MSVC)
    target_link_options(wxl-seams-test PRIVATE /BASE:0x400000 /FIXED /DYNAMICBASE:NO)
else()
    target_link_options(wxl-seams-test PRIVATE -Wl,--image-base,0x400000 -Wl,--disable-dynamicbase)
endif()
add_test(NAME seams COMMAND wxl-seams-test)
