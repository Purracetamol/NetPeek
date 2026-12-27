#include "tray_app.h"

#include <windows.h>
#include <objbase.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const UINT show_flyout_msg = RegisterWindowMessageW(L"NetPeek_ShowFlyout_Msg");

    HANDLE single_mutex = CreateMutexW(nullptr, TRUE, L"Local\\NetPeek_SingleInstance_Mutex");
    if (single_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (show_flyout_msg != 0) {
            PostMessageW(HWND_BROADCAST, show_flyout_msg, 0, 0);
        }
        CloseHandle(single_mutex);
        return 0;
    }

    const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int exit_code = 0;
    {
        netpeek::TrayApp app(instance, show_flyout_msg);
        if (app.Initialize()) {
            exit_code = app.RunMessageLoop();
        } else {
            exit_code = 1;
        }
    }

    if (SUCCEEDED(co_hr)) {
        CoUninitialize();
    }
    if (single_mutex) {
        CloseHandle(single_mutex);
    }
    return exit_code;
}
