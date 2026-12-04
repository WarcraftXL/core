// SPDX-License-Identifier: GPL-3.0-or-later
// One native progress window on its own message-pump thread: the dialog behind wxl.progress.

#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace wxl::runtime::ui
{
    /// A window with a label, a progress bar and a Cancel button. Its thread owns the window and every
    /// control; the calls below come from any other thread and only post to it. Not copyable.
    class ProgressDialog
    {
    public:
        ProgressDialog() = default;
        ~ProgressDialog();
        ProgressDialog(const ProgressDialog&)            = delete;
        ProgressDialog& operator=(const ProgressDialog&) = delete;

        /// Starts the thread and returns once the window exists; false when it could not be made. The texts
        /// are UTF-8 and may be null (the title then reads like the game's, the cancel label "Cancel").
        /// `total` 0, or WXL_PROGRESS_INDETERMINATE, starts the bar as a marquee. A dialog reopened closes
        /// the window it had.
        bool Open(uint32_t flags, const char* titleUtf8, const char* messageUtf8, const char* cancelLabelUtf8,
                  uint32_t total);

        /// Sets the bar to current of total (total 0: marquee) and, when `messageUtf8` is not null, the label.
        void Update(uint32_t current, uint32_t total, const char* messageUtf8);

        /// Whether the user asked to cancel; latched until the next Open.
        bool IsCancelled() const { return m_cancelled.load(std::memory_order_acquire); }

        /// Destroys the window and joins its thread. Safe to call twice, never from the dialog's own thread.
        void Close();

        /// Null when there is no window.
        HWND WindowHandle() const { return m_hwnd.load(std::memory_order_acquire); }

    private:
        struct Spec
        {
            ProgressDialog* dialog = nullptr;
            std::wstring    title;
            std::wstring    message;
            std::wstring    cancelLabel;
            uint32_t        total         = 0;
            bool            allowCancel   = false;
            bool            indeterminate = false;
        };

        static DWORD WINAPI     ThreadEntry(LPVOID param);
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        static void             EnsureClassRegistered(HINSTANCE instance);

        // On the dialog's thread.
        void Run(const Spec& spec);
        void CreateControls(HWND hwnd, const Spec& spec, int dpi);
        void ApplyPending();
        void SetIndeterminate(bool on);
        void Sweep();
        void LatchCancel();
        void Release();

        // What the owner's calls leave for the thread.
        std::mutex   m_pendingLock;
        std::wstring m_pendingMessage;
        bool         m_hasMessage = false;
        bool         m_hasRange   = false;
        uint32_t     m_current    = 0;
        uint32_t     m_total      = 0;

        std::atomic<bool> m_cancelled{ false };
        std::atomic<bool> m_closing{ false };
        std::atomic<HWND> m_hwnd{ nullptr };
        HANDLE            m_thread = nullptr;
        HANDLE            m_ready  = nullptr; ///< set once the window exists, or could not be made

        // Owned by the dialog's thread.
        bool  m_allowCancel     = false;
        bool  m_indeterminate   = false;
        bool  m_nativeMarquee   = false; ///< the common controls animate PBS_MARQUEE (version 6); else a timer sweeps
        int   m_sweepPos        = 0;
        HWND  m_label           = nullptr;
        HWND  m_bar             = nullptr;
        HWND  m_cancel          = nullptr;
        HFONT m_font            = nullptr;
        bool  m_ownsFont        = false;
        HICON m_iconBig         = nullptr;
        HICON m_iconSmall       = nullptr;
    };
}
