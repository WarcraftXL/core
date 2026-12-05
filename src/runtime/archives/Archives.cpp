// SPDX-License-Identifier: GPL-3.0-or-later
// The archive mount: the client's required archives, the expansion flag, and the custom patches (Patch-<name>.MPQ,
// archives or folders), each behind a WXL_* key. Installed in the Boot phase, from DllMain: before the client opens
// its first archive and before the before-archives extensions load.

#include "runtime/archives/Archives.hpp"

#include "common/Config.hpp"
#include "common/Log.hpp"
#include "engine/hook/Registry.hpp"
#include "engine/patch/Patch.hpp"
#include "runtime/Owners.hpp"

#include "wxl/abi/Plugin.h"

namespace wxl::runtime::archives
{
    bool Patched(const char* what, const char* name, uintptr_t address, std::initializer_list<uint8_t> expected,
                 std::initializer_list<uint8_t> bytes)
    {
        if (expected.size() != bytes.size())
        {
            WLOG_WARN("%s: '%s' not applied (%u bytes expected, %u written)", what, name, unsigned(expected.size()),
                      unsigned(bytes.size()));
            return false;
        }
        const int status = patch::Write(name, address, expected.begin(), bytes.begin(), uint32_t(bytes.size()),
                                        owners::kCore);
        if (status == WXL_OK) return true;
        WLOG_WARN("%s: '%s' not applied (%s)", what, name,
                  status == WXL_E_MISMATCH ? "not the expected bytes, or another owner's" : "not writable");
        return false;
    }
}

namespace
{
    namespace archives = wxl::runtime::archives;

    struct Fix
    {
        const char* name;
        const char* key; ///< the WXL_* key that turns it off
        bool (*install)();
    };

    constexpr Fix kFixes[] = {
        { "required archives", "WXL_REQUIRED_ARCHIVES", &archives::InstallRequiredArchives },
        { "expansion content", "WXL_EXPANSION_CONTENT", &archives::InstallExpansionContent },
        { "patch archives", "WXL_PATCH_ARCHIVES", &archives::InstallPatchArchives },
        { "patch archive limit", "WXL_PATCH_ARCHIVE_LIMIT", &archives::InstallPatchArchiveLimit },
    };

    /// Each fix on unless its key says no; the patch folder index measures the probes when off.
    bool InstallArchives()
    {
        int on = 0, off = 0, failed = 0;
        for (const Fix& fix : kFixes)
        {
            if (!wxl::config::Env(fix.key, true))
            {
                ++off;
                continue;
            }
            if (fix.install())
            {
                ++on;
                continue;
            }
            ++failed;
            WLOG_WARN("%s: not installed", fix.name);
        }
        WLOG_INFO("archives: %d fix(es) on, %d off, %d not installed", on, off, failed);
        archives::InstallPatchFolderIndex(wxl::config::Env("WXL_PATCH_FOLDER_INDEX", true));
        return true;
    }
}

WXL_REGISTER_FEATURE_PHASED("archives", true, InstallArchives, ::wxl::hook::Phase::Boot)
