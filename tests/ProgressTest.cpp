// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-progress-test.exe: the progress window opens at the top-left of the work area, takes the owner's updates, latches
// a cancel without closing, and goes with Close. Skipped (77) when no window can be made.

#include "runtime/ui/ProgressDialog.hpp"

#include "wxl/abi/Progress.h"

#include <windows.h>
#include <commctrl.h>

#include <cstdio>
#include <cwchar>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    using wxl::runtime::ui::ProgressDialog;

    /// Updates reach the window through its message queue: waits up to two seconds for `ready` to hold.
    template <class F>
    bool Eventually(F&& ready)
    {
        for (int i = 0; i < 200; ++i)
        {
            if (ready()) return true;
            Sleep(10);
        }
        return false;
    }

    HWND Child(HWND parent, const wchar_t* className) { return FindWindowExW(parent, nullptr, className, nullptr); }

    /// The button's click as the window gets it.
    void ClickCancel(HWND hwnd)
    {
        const HWND button = Child(hwnd, L"BUTTON");
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), reinterpret_cast<LPARAM>(button));
    }
}

int main()
{
    ProgressDialog dialog;
    if (!dialog.Open(WXL_PROGRESS_ALLOW_CANCEL | WXL_PROGRESS_INDETERMINATE, "Progress test", "Scanning...", "Stop", 0))
    {
        std::printf("skip: no window\n");
        return 77;
    }
    HWND hwnd = dialog.WindowHandle();
    CHECK(hwnd && IsWindow(hwnd));
    if (!hwnd) return 1;

    // The top-left corner of the work area, a margin in; not the middle of it.
    RECT work = {};
    RECT rect = {};
    CHECK(SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0));
    CHECK(GetWindowRect(hwnd, &rect));
    CHECK(rect.left >= work.left && rect.left <= work.left + 128);
    CHECK(rect.top >= work.top && rect.top <= work.top + 128);

    // The texts, the controls and the title (UTF-8 in, wide out).
    wchar_t text[64] = {};
    GetWindowTextW(hwnd, text, 64);
    CHECK(std::wcscmp(text, L"Progress test") == 0);
    const HWND label  = Child(hwnd, L"STATIC");
    const HWND bar    = Child(hwnd, PROGRESS_CLASSW);
    const HWND button = Child(hwnd, L"BUTTON");
    CHECK(label && bar && button);
    GetWindowTextW(button, text, 64);
    CHECK(std::wcscmp(text, L"Stop") == 0);
    CHECK(IsWindowEnabled(button));
    CHECK(!dialog.IsCancelled());

    // An update moves the bar and the label.
    dialog.Update(25, 100, "Compiling 25 / 100");
    CHECK(Eventually([&] { return SendMessageW(bar, PBM_GETPOS, 0, 0) == 25; }));
    CHECK(Eventually([&]
    {
        GetWindowTextW(label, text, 64);
        return std::wcscmp(text, L"Compiling 25 / 100") == 0;
    }));
    dialog.Update(500, 100, nullptr); // past the total: held at it; the label stays
    CHECK(Eventually([&] { return SendMessageW(bar, PBM_GETPOS, 0, 0) == 100; }));
    GetWindowTextW(label, text, 64);
    CHECK(std::wcscmp(text, L"Compiling 25 / 100") == 0);
    dialog.Update(0, 0, nullptr); // a total of 0 goes back to a marquee
    CHECK(!dialog.IsCancelled());

    // The cancel only latches: the window stays, its button goes grey.
    ClickCancel(hwnd);
    CHECK(dialog.IsCancelled());
    CHECK(dialog.WindowHandle() == hwnd && IsWindow(hwnd));
    CHECK(Eventually([&] { return !IsWindowEnabled(button); }));

    // Close takes the window away; the latch stays until the next Open.
    dialog.Close();
    CHECK(dialog.WindowHandle() == nullptr && !IsWindow(hwnd));
    CHECK(dialog.IsCancelled());

    CHECK(dialog.Open(WXL_PROGRESS_ALLOW_CANCEL, nullptr, "", nullptr, 10));
    hwnd = dialog.WindowHandle();
    CHECK(hwnd && !dialog.IsCancelled());
    if (hwnd)
    {
        GetWindowTextW(hwnd, text, 64);
        CHECK(std::wcscmp(text, L"World of Warcraft") == 0);
        GetWindowTextW(Child(hwnd, L"BUTTON"), text, 64);
        CHECK(std::wcscmp(text, L"Cancel") == 0);
        // The title bar's close acts as the cancel, and is not a close.
        SendMessageW(hwnd, WM_CLOSE, 0, 0);
        CHECK(dialog.IsCancelled());
        CHECK(dialog.WindowHandle() == hwnd && IsWindow(hwnd));
    }

    // Without ALLOW_CANCEL the button is off and nothing latches.
    CHECK(dialog.Open(0, "No cancel", "", nullptr, 10));
    hwnd = dialog.WindowHandle();
    CHECK(hwnd && !dialog.IsCancelled());
    if (hwnd)
    {
        CHECK(!IsWindowEnabled(Child(hwnd, L"BUTTON")));
        SendMessageW(hwnd, WM_CLOSE, 0, 0);
        ClickCancel(hwnd);
        CHECK(!dialog.IsCancelled());
    }

    // Close twice, and an update after it, change nothing.
    dialog.Close();
    dialog.Close();
    dialog.Update(1, 2, "late");
    CHECK(dialog.WindowHandle() == nullptr && !dialog.IsCancelled());

    if (g_failures) return 1;
    std::printf("progress: ok\n");
    return 0;
}
