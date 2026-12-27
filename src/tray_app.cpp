#include "tray_app.h"

#include "net_info.h"
#include "theme.h"

#include <iphlpapi.h>
#include <netioapi.h>
#include <d2d1.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace netpeek {

namespace {

constexpr wchar_t kTrayHostClassName[] = L"NetPeekTrayHostWindowClass";
constexpr UINT kTrayIconId = 1;
constexpr UINT kMsgTrayCallback = WM_APP + 1;
constexpr UINT kMsgNetChange = WM_APP + 2;

constexpr UINT_PTR kTimerSample = 1;
constexpr UINT_PTR kTimerFlush = 2;
constexpr UINT kSampleIntervalMs = 30'000;  // 30s low-frequency counter sampling
constexpr UINT kFlushIntervalMs = 300'000;  // 5min periodic disk flush if dirty

constexpr UINT kCmdAutoStart = 1001;
constexpr UINT kCmdOpenDir = 1002;
constexpr UINT kCmdResetStats = 1003;
constexpr UINT kCmdExit = 1004;

constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"NetPeek";

std::filesystem::path GetCurrentExecutablePath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) {
        return {};
    }
    return std::filesystem::path(buf, buf + len);
}

} // namespace

TrayApp::TrayApp(HINSTANCE instance, UINT show_flyout_msg)
    : instance_(instance), show_flyout_msg_(show_flyout_msg) {}

TrayApp::~TrayApp() {
    if (ip_notify_handle_) {
        CancelMibChangeNotify2(ip_notify_handle_);
        ip_notify_handle_ = nullptr;
    }
    RemoveTrayIcon();
    if (tray_icon_) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
    flyout_.Destroy();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool TrayApp::Initialize() {
    EnableImmersiveDarkMenus();

    exe_path_ = GetCurrentExecutablePath();
    exe_dir_ = exe_path_.parent_path();

    store_ = std::make_unique<TrafficStore>(exe_dir_ / L"netpeek_usage.tsv");
    store_->Load();
    store_->SampleSystemNow(); // Establish initial physical adapter baselines

    taskbar_created_msg_ = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProcThunk;
    wc.hInstance = instance_;
    wc.lpszClassName = kTrayHostClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0,
        kTrayHostClassName,
        L"NetPeekHost",
        WS_OVERLAPPED,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        instance_,
        this);
    if (!hwnd_) {
        return false;
    }

    if (!flyout_.Create(instance_)) {
        return false;
    }

    RegisterTrayIcon();

    SetTimer(hwnd_, kTimerSample, kSampleIntervalMs, nullptr);
    SetTimer(hwnd_, kTimerFlush, kFlushIntervalMs, nullptr);

    // Subscribe to IP interface changes so disconnects/switches capture final bytes immediately.
    NotifyIpInterfaceChange(
        AF_UNSPEC,
        reinterpret_cast<PIPINTERFACE_CHANGE_CALLBACK>(&TrayApp::IpInterfaceChangeCallback),
        hwnd_,
        FALSE,
        &ip_notify_handle_);

    // Trim initial startup working set immediately so idle footprint stays tiny.
    SetProcessWorkingSetSize(
        GetCurrentProcess(),
        static_cast<SIZE_T>(-1),
        static_cast<SIZE_T>(-1));

    return true;
}

int TrayApp::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (store_) {
        store_->SampleSystemNow();
        store_->SaveAtomic();
    }
    return static_cast<int>(msg.wParam);
}

HICON TrayApp::CreateStaticTrayIcon(bool taskbar_dark, UINT dpi) {
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    const int icon_px = (size > 0) ? size : 16;

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc) {
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = icon_px;
    bmi.bmiHeader.biHeight = -icon_px;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP color_bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color_bmp || !bits) {
        DeleteDC(mem_dc);
        return LoadIconW(nullptr, IDI_APPLICATION);
    }
    std::memset(bits, 0, static_cast<size_t>(icon_px) * static_cast<size_t>(icon_px) * 4);
    HGDIOBJ old_bmp = SelectObject(mem_dc, color_bmp);

    // Render crisp vector bidirectional link icon using Direct2D software target.
    ID2D1Factory* factory = nullptr;
    if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory)) && factory) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ID2D1DCRenderTarget* rt = nullptr;
        if (SUCCEEDED(factory->CreateDCRenderTarget(&props, &rt)) && rt) {
            const RECT rc{0, 0, icon_px, icon_px};
            if (SUCCEEDED(rt->BindDC(mem_dc, &rc))) {
                const float s = static_cast<float>(icon_px);
                const float stroke = (std::max)(1.4f, s * 0.115f);
                const D2D1_COLOR_F fg = taskbar_dark
                    ? D2D1::ColorF(0.95f, 0.96f, 0.98f, 1.0f)
                    : D2D1::ColorF(0.10f, 0.10f, 0.12f, 1.0f);
                const D2D1_COLOR_F accent = taskbar_dark
                    ? D2D1::ColorF(0.38f, 0.80f, 1.0f, 1.0f)
                    : D2D1::ColorF(0.0f, 0.40f, 0.75f, 1.0f);

                ID2D1StrokeStyle* cap_style = nullptr;
                D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
                factory->CreateStrokeStyle(&sp, nullptr, 0, &cap_style);

                ID2D1SolidColorBrush* br_fg = nullptr;
                ID2D1SolidColorBrush* br_ac = nullptr;
                rt->CreateSolidColorBrush(fg, &br_fg);
                rt->CreateSolidColorBrush(accent, &br_ac);

                rt->BeginDraw();
                rt->Clear(D2D1::ColorF(0, 0, 0, 0));

                if (br_fg && br_ac) {
                    // Left downward arrow (download)
                    const float x_dn = s * 0.31f;
                    rt->DrawLine(D2D1::Point2F(x_dn, s * 0.18f), D2D1::Point2F(x_dn, s * 0.80f), br_ac, stroke, cap_style);
                    rt->DrawLine(D2D1::Point2F(x_dn - s * 0.17f, s * 0.62f), D2D1::Point2F(x_dn, s * 0.80f), br_ac, stroke, cap_style);
                    rt->DrawLine(D2D1::Point2F(x_dn + s * 0.17f, s * 0.62f), D2D1::Point2F(x_dn, s * 0.80f), br_ac, stroke, cap_style);

                    // Right upward arrow (upload)
                    const float x_up = s * 0.69f;
                    rt->DrawLine(D2D1::Point2F(x_up, s * 0.82f), D2D1::Point2F(x_up, s * 0.20f), br_fg, stroke, cap_style);
                    rt->DrawLine(D2D1::Point2F(x_up - s * 0.17f, s * 0.38f), D2D1::Point2F(x_up, s * 0.20f), br_fg, stroke, cap_style);
                    rt->DrawLine(D2D1::Point2F(x_up + s * 0.17f, s * 0.38f), D2D1::Point2F(x_up, s * 0.20f), br_fg, stroke, cap_style);
                }

                rt->EndDraw();

                if (br_fg) br_fg->Release();
                if (br_ac) br_ac->Release();
                if (cap_style) cap_style->Release();
            }
            rt->Release();
        }
        factory->Release();
    }

    SelectObject(mem_dc, old_bmp);
    DeleteDC(mem_dc);

    HBITMAP mask_bmp = CreateBitmap(icon_px, icon_px, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask = mask_bmp;
    HICON hicon = CreateIconIndirect(&ii);

    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    return hicon ? hicon : LoadIconW(nullptr, IDI_APPLICATION);
}

void TrayApp::RegisterTrayIcon() {
    if (!hwnd_) {
        return;
    }
    const UINT dpi = GetDpiForSystem();
    if (tray_icon_) {
        DestroyIcon(tray_icon_);
    }
    tray_icon_ = CreateStaticTrayIcon(IsTaskbarDarkMode(), dpi);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kMsgTrayCallback;
    nid.hIcon = tray_icon_;
    wcsncpy_s(nid.szTip, L"NetPeek", _TRUNCATE);

    Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

void TrayApp::RemoveTrayIcon() {
    if (!hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void TrayApp::UpdateTrayIconTheme() {
    if (!hwnd_) {
        return;
    }
    const UINT dpi = GetDpiForSystem();
    HICON new_icon = CreateStaticTrayIcon(IsTaskbarDarkMode(), dpi);
    if (tray_icon_) {
        DestroyIcon(tray_icon_);
    }
    tray_icon_ = new_icon;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON;
    nid.hIcon = tray_icon_;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayApp::ToggleFlyout() {
    if (flyout_.IsVisible()) {
        flyout_.Hide();
        return;
    }
    if (flyout_.WasRecentlyDismissed()) {
        return;
    }

    store_->SampleSystemNow();
    const ActiveAdapterInfo adapter = QueryActivePhysicalAdapter();
    const UsageSummary usage = store_->GetSummary(GetTodayLocalDate());

    NOTIFYICONIDENTIFIER nii{};
    nii.cbSize = sizeof(nii);
    nii.hWnd = hwnd_;
    nii.uID = kTrayIconId;
    RECT icon_rect{};
    const bool has_anchor =
        SUCCEEDED(Shell_NotifyIconGetRect(&nii, &icon_rect)) &&
        icon_rect.right > icon_rect.left &&
        icon_rect.bottom > icon_rect.top;

    flyout_.ShowAtAnchor(icon_rect, has_anchor, adapter, usage);
}

void TrayApp::ShowContextMenu() {
    if (flyout_.IsVisible()) {
        flyout_.Hide();
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    const UINT auto_flags = MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(menu, auto_flags, kCmdAutoStart, L"开机自启");
    AppendMenuW(menu, MF_STRING, kCmdOpenDir, L"打开程序目录");
    AppendMenuW(menu, MF_STRING, kCmdResetStats, L"重置历史统计...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        pt.x, pt.y,
        0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
    case kCmdAutoStart:
        SetAutoStartEnabled(!IsAutoStartEnabled());
        break;
    case kCmdOpenDir:
        ShellExecuteW(nullptr, L"open", exe_dir_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case kCmdResetStats:
        OnResetStats();
        break;
    case kCmdExit:
        DestroyWindow(hwnd_);
        break;
    default:
        break;
    }
}

void TrayApp::OnResetStats() {
    const int answer = MessageBoxW(
        hwnd_,
        L"确定要清空所有历史流量统计记录吗？\n此操作会重置今日、本周与本月数据，且无法撤销。",
        L"NetPeek - 重置历史统计",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (answer == IDYES && store_) {
        store_->ResetAllData();
    }
}

bool TrayApp::IsAutoStartEnabled() const {
    wchar_t value[MAX_PATH * 2]{};
    DWORD size = sizeof(value);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        kRunRegPath,
        kRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        value,
        &size);
    if (st != ERROR_SUCCESS) {
        return false;
    }
    const std::wstring expected = L"\"" + exe_path_.wstring() + L"\"";
    return _wcsicmp(value, expected.c_str()) == 0 ||
           _wcsicmp(value, exe_path_.c_str()) == 0;
}

void TrayApp::SetAutoStartEnabled(bool enable) const {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        const std::wstring cmd = L"\"" + exe_path_.wstring() + L"\"";
        RegSetValueExW(
            key,
            kRunValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValueName);
    }
    RegCloseKey(key);
}

VOID WINAPI TrayApp::IpInterfaceChangeCallback(
    PVOID caller_context,
    struct _MIB_IPINTERFACE_ROW*,
    int) {
    HWND host = static_cast<HWND>(caller_context);
    if (host && IsWindow(host)) {
        PostMessageW(host, kMsgNetChange, 0, 0);
    }
}

LRESULT CALLBACK TrayApp::WndProcThunk(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT TrayApp::HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == taskbar_created_msg_ && taskbar_created_msg_ != 0) {
        RegisterTrayIcon();
        return 0;
    }
    if (msg == show_flyout_msg_ && show_flyout_msg_ != 0) {
        ToggleFlyout();
        return 0;
    }

    switch (msg) {
    case kMsgTrayCallback: {
        // Under NOTIFYICON_VERSION_4, a single left-click emits WM_LBUTTONUP followed by NIN_SELECT,
        // and a single right-click emits WM_RBUTTONUP followed by WM_CONTEXTMENU.
        // Handle only the semantic v4 events so a single click never toggles open-then-closed.
        const UINT event = LOWORD(lparam);
        if (event == NIN_SELECT || event == NIN_KEYSELECT) {
            ToggleFlyout();
            return 0;
        }
        if (event == WM_CONTEXTMENU) {
            ShowContextMenu();
            return 0;
        }
        break;
    }

    case kMsgNetChange:
        if (store_) {
            store_->SampleSystemNow();
        }
        return 0;

    case WM_TIMER:
        if (wparam == kTimerSample && store_) {
            store_->SampleSystemNow();
        } else if (wparam == kTimerFlush && store_ && store_->IsDirty()) {
            store_->SaveAtomic();
        }
        return 0;

    case WM_SETTINGCHANGE:
        if (lparam && _wcsicmp(reinterpret_cast<const wchar_t*>(lparam), L"ImmersiveColorSet") == 0) {
            EnableImmersiveDarkMenus();
            UpdateTrayIconTheme();
        }
        return 0;

    case WM_POWERBROADCAST:
        if (store_) {
            if (wparam == PBT_APMSUSPEND) {
                store_->SampleSystemNow();
                store_->SaveAtomic();
            } else if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
                store_->SampleSystemNow();
            }
        }
        return TRUE;

    case WM_QUERYENDSESSION:
        if (store_) {
            store_->SampleSystemNow();
            store_->SaveAtomic();
        }
        return TRUE;

    case WM_ENDSESSION:
        if (wparam && store_) {
            store_->SampleSystemNow();
            store_->SaveAtomic();
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd_, kTimerSample);
        KillTimer(hwnd_, kTimerFlush);
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}

} // namespace netpeek
