// SPDX-License-Identifier: GPL-3.0-or-later
// The progress window: its class, its controls, its message pump, and what the owner's calls change in it.

#include "runtime/ui/ProgressDialog.hpp"

#include "wxl/abi/Progress.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <climits>
#include <memory>
#include <mutex>
#include <utility>

namespace wxl::runtime::ui
{
    namespace
    {
        constexpr wchar_t kClassName[]     = L"WXL_ProgressDialog";
        constexpr wchar_t kDefaultTitle[]  = L"World of Warcraft";
        constexpr wchar_t kDefaultCancel[] = L"Cancel";

        constexpr UINT kMsgSync  = WM_APP + 1; ///< new state is waiting in the dialog
        constexpr UINT kMsgClose = WM_APP + 2; ///< destroy the window, which ends the pump

        constexpr int kIdLabel = 1001;
        constexpr int kIdBar   = 1002;

        constexpr int kClientWidth  = 440; ///< in pixels at 96 dpi, like every size below
        constexpr int kClientHeight = 134;
        constexpr int kEdgeMargin   = 24;  ///< from the work area's top-left corner to the window
        constexpr int kPad          = 16;
        constexpr int kButtonWidth  = 92;
        constexpr int kButtonHeight = 24;
        constexpr int kBarHeight    = 22;
        constexpr int kGap          = 12;

        constexpr int      kMarqueeMs  = 30;
        constexpr UINT_PTR kSweepTimer = 1;
        constexpr UINT     kSweepMs    = 40;
        constexpr int      kSweepSteps = 100;
        constexpr int      kSweepStep  = 2;

#ifndef PBS_MARQUEE
        constexpr DWORD PBS_MARQUEE = 0x08;
#endif
#ifndef PBM_SETMARQUEE
        constexpr UINT PBM_SETMARQUEE = WM_USER + 10;
#endif

        std::wstring Utf8ToWide(const char* utf8, const wchar_t* fallback)
        {
            if (!utf8 || !utf8[0]) return fallback;
            const int length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
            if (length <= 1) return fallback;
            std::wstring out(static_cast<size_t>(length - 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), length);
            return out;
        }

        int Scale(int pixels, int dpi) { return MulDiv(pixels, dpi, 96); }

        /// Whether the loaded common controls are version 6 or later, which animate PBS_MARQUEE; the
        /// version 5 bar ignores the style. The client's manifest decides which one loads.
        bool MarqueeIsAnimated()
        {
            struct VersionInfo
            {
                DWORD size, major, minor, build, platform;
            };
            using VersionFn = HRESULT(WINAPI*)(VersionInfo*);

            const HMODULE module = GetModuleHandleW(L"comctl32.dll");
            const FARPROC proc   = module ? GetProcAddress(module, "DllGetVersion") : nullptr;
            if (!proc) return false;
            VersionInfo info = { sizeof info, 0, 0, 0, 0 };
            return reinterpret_cast<VersionFn>(reinterpret_cast<void*>(proc))(&info) == S_OK && info.major >= 6;
        }
    }

    ProgressDialog::~ProgressDialog() { Close(); }

    bool ProgressDialog::Open(uint32_t flags, const char* titleUtf8, const char* messageUtf8, const char* cancelLabelUtf8,
                              uint32_t total)
    {
        Close();
        m_cancelled.store(false, std::memory_order_release);
        m_closing.store(false, std::memory_order_release);
        m_hwnd.store(nullptr, std::memory_order_release);
        {
            std::lock_guard<std::mutex> guard(m_pendingLock);
            m_hasMessage = false;
            m_hasRange   = false;
        }

        m_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!m_ready) return false;

        auto spec           = std::make_unique<Spec>();
        spec->dialog        = this;
        spec->title         = Utf8ToWide(titleUtf8, kDefaultTitle);
        spec->message       = Utf8ToWide(messageUtf8, L"");
        spec->cancelLabel   = Utf8ToWide(cancelLabelUtf8, kDefaultCancel);
        spec->total         = total;
        spec->allowCancel   = (flags & WXL_PROGRESS_ALLOW_CANCEL) != 0;
        spec->indeterminate = (flags & WXL_PROGRESS_INDETERMINATE) != 0 || total == 0;

        m_thread = CreateThread(nullptr, 0, &ThreadEntry, spec.get(), 0, nullptr);
        if (!m_thread)
        {
            Close();
            return false;
        }
        spec.release(); // the thread owns it now

        const HANDLE waits[2] = { m_ready, m_thread };
        WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        return m_hwnd.load(std::memory_order_acquire) != nullptr;
    }

    void ProgressDialog::Update(uint32_t current, uint32_t total, const char* messageUtf8)
    {
        if (m_closing.load(std::memory_order_acquire)) return;
        {
            std::lock_guard<std::mutex> guard(m_pendingLock);
            m_current  = current;
            m_total    = total;
            m_hasRange = true;
            if (messageUtf8)
            {
                m_pendingMessage = Utf8ToWide(messageUtf8, L"");
                m_hasMessage     = true;
            }
        }
        if (const HWND hwnd = m_hwnd.load(std::memory_order_acquire)) PostMessageW(hwnd, kMsgSync, 0, 0);
    }

    void ProgressDialog::Close()
    {
        m_closing.store(true, std::memory_order_release);
        if (const HWND hwnd = m_hwnd.load(std::memory_order_acquire)) PostMessageW(hwnd, kMsgClose, 0, 0);
        if (m_thread)
        {
            WaitForSingleObject(m_thread, INFINITE);
            CloseHandle(m_thread);
            m_thread = nullptr;
        }
        if (m_ready)
        {
            CloseHandle(m_ready);
            m_ready = nullptr;
        }
    }

    DWORD WINAPI ProgressDialog::ThreadEntry(LPVOID param)
    {
        const std::unique_ptr<Spec> spec(static_cast<Spec*>(param));
        spec->dialog->Run(*spec);
        return 0;
    }

    void ProgressDialog::EnsureClassRegistered(HINSTANCE instance)
    {
        static std::once_flag once;
        std::call_once(once, [instance]
        {
            INITCOMMONCONTROLSEX controls = { sizeof controls, ICC_PROGRESS_CLASS };
            InitCommonControlsEx(&controls);

            WNDCLASSEXW wc{};
            wc.cbSize        = sizeof wc;
            wc.style         = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc   = &ProgressDialog::WndProc;
            wc.hInstance     = instance;
            wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
            wc.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_BTNFACE + 1));
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);
        });
    }

    void ProgressDialog::Run(const Spec& spec)
    {
        m_allowCancel = spec.allowCancel;
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        EnsureClassRegistered(instance);
        m_nativeMarquee = MarqueeIsAnimated();

        const HDC screen = GetDC(nullptr);
        const int dpi    = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
        if (screen) ReleaseDC(nullptr, screen);

        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT        frame = { 0, 0, Scale(kClientWidth, dpi), Scale(kClientHeight, dpi) };
        AdjustWindowRectEx(&frame, style, FALSE, 0);

        // The top-left corner of the work area (clear of the taskbar), a margin in.
        RECT work = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int x = work.left + Scale(kEdgeMargin, dpi);
        const int y = work.top + Scale(kEdgeMargin, dpi);

        const HWND hwnd = CreateWindowExW(0, kClassName, spec.title.c_str(), style, x, y, frame.right - frame.left,
                                          frame.bottom - frame.top, nullptr, nullptr, instance, this);
        if (!hwnd)
        {
            SetEvent(m_ready);
            return;
        }

        // The game's own icon, from its executable.
        wchar_t path[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, path, MAX_PATH) > 0 && ExtractIconExW(path, 0, &m_iconBig, &m_iconSmall, 1) > 0)
        {
            if (m_iconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(m_iconBig));
            if (m_iconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(m_iconSmall));
        }

        CreateControls(hwnd, spec, dpi);

        m_hwnd.store(hwnd, std::memory_order_release);
        SetEvent(m_ready);

        if (!m_closing.load(std::memory_order_acquire)) ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        ApplyPending();

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Release();
    }

    void ProgressDialog::CreateControls(HWND hwnd, const Spec& spec, int dpi)
    {
        NONCLIENTMETRICSW metrics = {};
        metrics.cbSize            = sizeof metrics;
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0))
        {
            m_font     = CreateFontIndirectW(&metrics.lfMessageFont);
            m_ownsFont = m_font != nullptr;
        }
        if (!m_font) m_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

        const HINSTANCE instance = GetModuleHandleW(nullptr);
        const int clientW        = Scale(kClientWidth, dpi);
        const int clientH        = Scale(kClientHeight, dpi);
        const int pad            = Scale(kPad, dpi);
        const int buttonW        = Scale(kButtonWidth, dpi);
        const int buttonH        = Scale(kButtonHeight, dpi);
        const int barH           = Scale(kBarHeight, dpi);
        const int rowY           = clientH - pad - buttonH;
        const int barW           = clientW - pad * 2 - buttonW - Scale(kGap, dpi);

        m_label = CreateWindowExW(0, L"STATIC", spec.message.c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, pad, pad,
                                  clientW - pad * 2, rowY - pad - Scale(10, dpi), hwnd,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLabel)), instance, nullptr);
        m_bar   = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH, pad, rowY + (buttonH - barH) / 2,
                                  barW, barH, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBar)), instance, nullptr);
        m_cancel = CreateWindowExW(0, L"BUTTON", spec.cancelLabel.c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | (spec.allowCancel ? 0 : WS_DISABLED),
                                   clientW - pad - buttonW, rowY, buttonW, buttonH, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance, nullptr);

        if (m_label) SendMessageW(m_label, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
        if (m_cancel) SendMessageW(m_cancel, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);

        if (spec.indeterminate) SetIndeterminate(true);
        else if (m_bar)
        {
            SendMessageW(m_bar, PBM_SETRANGE32, 0, static_cast<LPARAM>((std::min)(spec.total, uint32_t(INT_MAX))));
            SendMessageW(m_bar, PBM_SETPOS, 0, 0);
        }
    }

    void ProgressDialog::ApplyPending()
    {
        std::wstring message;
        bool         hasMessage = false;
        bool         hasRange   = false;
        uint32_t     current    = 0;
        uint32_t     total      = 0;
        {
            std::lock_guard<std::mutex> guard(m_pendingLock);
            if (m_hasMessage)
            {
                message      = std::move(m_pendingMessage);
                hasMessage   = true;
                m_hasMessage = false;
            }
            if (m_hasRange)
            {
                current    = m_current;
                total      = m_total;
                hasRange   = true;
                m_hasRange = false;
            }
        }

        if (hasMessage && m_label) SetWindowTextW(m_label, message.c_str());
        if (!hasRange || !m_bar) return;

        if (total == 0)
        {
            SetIndeterminate(true);
            return;
        }
        SetIndeterminate(false);
        total   = (std::min)(total, uint32_t(INT_MAX));
        current = (std::min)(current, total);
        SendMessageW(m_bar, PBM_SETRANGE32, 0, static_cast<LPARAM>(total));
        SendMessageW(m_bar, PBM_SETPOS, static_cast<WPARAM>(current), 0);
    }

    void ProgressDialog::SetIndeterminate(bool on)
    {
        if (!m_bar || m_indeterminate == on) return;
        m_indeterminate = on;

        if (m_nativeMarquee)
        {
            const LONG_PTR style = GetWindowLongPtrW(m_bar, GWL_STYLE);
            if (on)
            {
                SetWindowLongPtrW(m_bar, GWL_STYLE, style | static_cast<LONG_PTR>(PBS_MARQUEE));
                SendMessageW(m_bar, PBM_SETMARQUEE, TRUE, kMarqueeMs);
            }
            else
            {
                SendMessageW(m_bar, PBM_SETMARQUEE, FALSE, 0);
                SetWindowLongPtrW(m_bar, GWL_STYLE, style & ~static_cast<LONG_PTR>(PBS_MARQUEE));
            }
            return;
        }

        // Version 5 common controls: a timer on the parent fills the bar over and over.
        const HWND parent = GetParent(m_bar);
        if (on)
        {
            m_sweepPos = 0;
            SendMessageW(m_bar, PBM_SETRANGE32, 0, kSweepSteps);
            SendMessageW(m_bar, PBM_SETPOS, 0, 0);
            SetTimer(parent, kSweepTimer, kSweepMs, nullptr);
        }
        else KillTimer(parent, kSweepTimer);
    }

    void ProgressDialog::Sweep()
    {
        if (!m_bar || !m_indeterminate || m_nativeMarquee) return;
        m_sweepPos = m_sweepPos >= kSweepSteps ? 0 : m_sweepPos + kSweepStep;
        SendMessageW(m_bar, PBM_SETPOS, static_cast<WPARAM>(m_sweepPos), 0);
    }

    void ProgressDialog::LatchCancel()
    {
        if (!m_allowCancel) return;
        m_cancelled.store(true, std::memory_order_release);
        if (m_cancel) EnableWindow(m_cancel, FALSE);
    }

    void ProgressDialog::Release()
    {
        m_label = m_bar = m_cancel = nullptr;
        if (m_font && m_ownsFont) DeleteObject(m_font);
        m_font     = nullptr;
        m_ownsFont = false;
        if (m_iconBig) DestroyIcon(m_iconBig);
        if (m_iconSmall) DestroyIcon(m_iconSmall);
        m_iconBig = m_iconSmall = nullptr;
    }

    LRESULT CALLBACK ProgressDialog::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wParam, lParam); // sets the title
        }

        auto* self = reinterpret_cast<ProgressDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        switch (msg)
        {
        case WM_COMMAND:
            if (LOWORD(wParam) == IDCANCEL)
            {
                self->LatchCancel();
                return 0;
            }
            break;
        case WM_CLOSE:
            // The title bar's close acts as Cancel; only the owner's Close ends the window.
            self->LatchCancel();
            return 0;
        case WM_TIMER:
            if (wParam == kSweepTimer)
            {
                self->Sweep();
                return 0;
            }
            break;
        case kMsgSync: self->ApplyPending(); return 0;
        case kMsgClose: DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            self->m_hwnd.store(nullptr, std::memory_order_release);
            PostQuitMessage(0);
            return 0;
        default: break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
