// SPDX-License-Identifier: GPL-3.0-or-later
// The wxl.progress table over ProgressDialog: one dialog per handle, each tracked by the extension that opened it.

#include "runtime/ui/ProgressService.hpp"

#include "common/Log.hpp"
#include "runtime/Owners.hpp"
#include "runtime/extensions/Services.hpp"
#include "runtime/ui/ProgressDialog.hpp"
#include "wxl/abi/Progress.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace wxl::runtime::ui::progress
{
    namespace
    {
        struct Entry
        {
            owners::Id                      owner = owners::kCore;
            std::shared_ptr<ProgressDialog> dialog;
        };

        using Table = std::unordered_map<uint64_t, Entry>;

        std::mutex g_lock;
        uint64_t   g_next = 1; ///< under g_lock; 0 is no handle

        /// Never destroyed: a dialog joins its thread when it goes, which must not happen while the process exits.
        Table& Dialogs()
        {
            static Table* table = new Table();
            return *table;
        }

        /// The dialog of a handle, or null; the caller works on it outside the lock.
        std::shared_ptr<ProgressDialog> Find(WXL_ProgressHandle handle)
        {
            std::lock_guard<std::mutex> guard(g_lock);
            const auto                  it = Dialogs().find(handle.id);
            return it == Dialogs().end() ? nullptr : it->second.dialog;
        }

        /// Takes the dialog of a handle out of the table, or null.
        std::shared_ptr<ProgressDialog> Take(WXL_ProgressHandle handle)
        {
            std::lock_guard<std::mutex> guard(g_lock);
            const auto                  it = Dialogs().find(handle.id);
            if (it == Dialogs().end()) return nullptr;
            std::shared_ptr<ProgressDialog> dialog = std::move(it->second.dialog);
            Dialogs().erase(it);
            return dialog;
        }

        int __cdecl ApiOpen(const WXL_ProgressDesc* desc, WXL_ProgressHandle* out)
        {
            if (!out) return 0;
            *out = WXL_ProgressHandle{ 0 };
            if (!desc || desc->structSize < sizeof(WXL_ProgressDesc)) return 0;

            const owners::Id owner = owners::Current();
            if (!owners::Running(owner)) return 0;

            auto dialog = std::make_shared<ProgressDialog>();
            if (!dialog->Open(desc->flags, desc->titleUtf8, desc->messageUtf8, desc->cancelLabelUtf8, desc->total))
            {
                WLOG_WARN("progress: %s asked for a dialog and the window could not be made", owners::Name(owner));
                return 0;
            }

            WXL_ProgressHandle handle;
            {
                std::lock_guard<std::mutex> guard(g_lock);
                handle.id = g_next++;
                Dialogs().emplace(handle.id, Entry{ owner, dialog });
            }
            // The owner may have been disabled while the window was made, after its take-back ran.
            if (!owners::Running(owner))
            {
                if (const auto stray = Take(handle)) stray->Close();
                return 0;
            }
            WLOG_DEBUG("progress: dialog %u opened by %s", unsigned(handle.id), owners::Name(owner));
            *out = handle;
            return 1;
        }

        void __cdecl ApiUpdate(WXL_ProgressHandle handle, uint32_t current, uint32_t total, const char* messageUtf8)
        {
            if (const auto dialog = Find(handle)) dialog->Update(current, total, messageUtf8);
        }

        int __cdecl ApiIsCancelled(WXL_ProgressHandle handle)
        {
            const auto dialog = Find(handle);
            return dialog && dialog->IsCancelled() ? 1 : 0;
        }

        void __cdecl ApiClose(WXL_ProgressHandle handle)
        {
            if (const auto dialog = Take(handle)) dialog->Close();
        }

        /// Closes every dialog an owner opened; answers how many.
        uint32_t DropOwner(owners::Id owner)
        {
            std::vector<std::shared_ptr<ProgressDialog>> dropped;
            {
                std::lock_guard<std::mutex> guard(g_lock);
                for (auto it = Dialogs().begin(); it != Dialogs().end();)
                {
                    if (it->second.owner != owner)
                    {
                        ++it;
                        continue;
                    }
                    dropped.push_back(std::move(it->second.dialog));
                    it = Dialogs().erase(it);
                }
            }
            for (const auto& dialog : dropped) dialog->Close();
            return uint32_t(dropped.size());
        }

        const WXL_ProgressApi g_api = { sizeof(WXL_ProgressApi), WXL_PROGRESS_API_VERSION, &ApiOpen, &ApiUpdate,
                                        &ApiIsCancelled, &ApiClose };
    }

    void Publish()
    {
        owners::OnDisable("progress dialogs", &DropOwner);
        extensions::PublishInterface(WXL_PROGRESS_API_NAME, WXL_PROGRESS_API_VERSION, const_cast<WXL_ProgressApi*>(&g_api));
    }
}
