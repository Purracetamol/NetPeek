#pragma once

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <shellapi.h>

#include "flyout_window.h"
#include "traffic_store.h"

#include <filesystem>
#include <memory>

namespace netpeek {

class TrayApp {
public:
    explicit TrayApp(HINSTANCE instance, UINT show_flyout_msg);
    ~TrayApp();

    TrayApp(const TrayApp&) = delete;
    TrayApp& operator=(const TrayApp&) = delete;

    bool Initialize();
    int RunMessageLoop();

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static VOID WINAPI IpInterfaceChangeCallback(
        PVOID caller_context,
        struct _MIB_IPINTERFACE_ROW* row,
        int notification_type);

    LRESULT HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam);

    void RegisterTrayIcon();
    void RemoveTrayIcon();
    void UpdateTrayIconTheme();
    HICON CreateStaticTrayIcon(bool taskbar_dark, UINT dpi);

    void ToggleFlyout();
    void ShowContextMenu();
    void OnResetStats();

    bool IsAutoStartEnabled() const;
    void SetAutoStartEnabled(bool enable) const;

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON tray_icon_ = nullptr;
    UINT taskbar_created_msg_ = 0;
    UINT show_flyout_msg_ = 0;
    HANDLE ip_notify_handle_ = nullptr;

    std::filesystem::path exe_path_;
    std::filesystem::path exe_dir_;
    std::unique_ptr<TrafficStore> store_;
    FlyoutWindow flyout_;
};

} // namespace netpeek
