#include "flyout_window.h"

#include "format_utils.h"
#include "theme.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace netpeek {

namespace {

constexpr wchar_t kFlyoutClassName[] = L"NetPeekFlyoutWindowClass";
constexpr UINT_PTR kCopiedTimerId = 101;
constexpr UINT kCopiedDurationMs = 1200;

// DWM attributes introduced in Windows 11 (22000 / 22621).
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaSystemBackdropType = 38;
constexpr DWORD kDwmcpRound = 2;
constexpr DWORD kDwmsbtTransientWindow = 3; // Win11 Acrylic flyout backdrop

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

bool PointInRect(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

} // namespace

FlyoutWindow::FlyoutWindow() = default;

FlyoutWindow::~FlyoutWindow() {
    Destroy();
    SafeRelease(fmt_title_);
    SafeRelease(fmt_subtitle_);
    SafeRelease(fmt_badge_);
    SafeRelease(fmt_hero_);
    SafeRelease(fmt_label_);
    SafeRelease(fmt_value_);
    SafeRelease(fmt_table_hdr_);
    SafeRelease(fmt_table_val_);
    SafeRelease(fmt_table_bold_);
    SafeRelease(dwrite_factory_);
    SafeRelease(d2d_factory_);
}

bool FlyoutWindow::Create(HINSTANCE instance) {
    instance_ = instance;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcThunk;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kFlyoutClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kFlyoutClassName,
        L"NetPeek",
        WS_POPUP,
        0, 0, 336, 340,
        nullptr,
        nullptr,
        instance,
        this);

    return hwnd_ != nullptr;
}

void FlyoutWindow::Destroy() {
    ReleaseRenderSurface();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool FlyoutWindow::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

bool FlyoutWindow::WasRecentlyDismissed() const {
    return (GetTickCount64() - last_dismiss_tick_) < 180ULL;
}

bool FlyoutWindow::EnsureFactories() {
    if (!d2d_factory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_))) {
            return false;
        }
    }
    if (!dwrite_factory_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(&dwrite_factory_)))) {
            return false;
        }
    }

    auto make_fmt = [&](IDWriteTextFormat*& out, float size, DWRITE_FONT_WEIGHT weight) -> bool {
        if (out) {
            return true;
        }
        HRESULT hr = dwrite_factory_->CreateTextFormat(
            L"Segoe UI Variable Text",
            nullptr,
            weight,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            size,
            L"zh-CN",
            &out);
        if (FAILED(hr)) {
            hr = dwrite_factory_->CreateTextFormat(
                L"Microsoft YaHei UI",
                nullptr,
                weight,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                size,
                L"zh-CN",
                &out);
        }
        if (SUCCEEDED(hr) && out) {
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        return SUCCEEDED(hr);
    };

    return make_fmt(fmt_title_, 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make_fmt(fmt_subtitle_, 11.5f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make_fmt(fmt_badge_, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make_fmt(fmt_hero_, 21.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make_fmt(fmt_label_, 12.0f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make_fmt(fmt_value_, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make_fmt(fmt_table_hdr_, 11.0f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make_fmt(fmt_table_val_, 12.0f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make_fmt(fmt_table_bold_, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

bool FlyoutWindow::EnsureRenderSurface(int width_px, int height_px) {
    if (width_px <= 0 || height_px <= 0) {
        return false;
    }
    if (!EnsureFactories()) {
        return false;
    }

    if (!dc_target_) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi_),
            static_cast<float>(dpi_),
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (FAILED(d2d_factory_->CreateDCRenderTarget(&props, &dc_target_))) {
            return false;
        }
    } else {
        dc_target_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    }

    if (mem_dc_ && dib_bitmap_ && surface_w_ == width_px && surface_h_ == height_px) {
        return true;
    }

    if (mem_dc_) {
        if (old_bitmap_) {
            SelectObject(mem_dc_, old_bitmap_);
            old_bitmap_ = nullptr;
        }
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    if (dib_bitmap_) {
        DeleteObject(dib_bitmap_);
        dib_bitmap_ = nullptr;
    }
    dib_bits_ = nullptr;
    surface_w_ = 0;
    surface_h_ = 0;

    HDC screen_dc = GetDC(hwnd_);
    mem_dc_ = CreateCompatibleDC(screen_dc);
    ReleaseDC(hwnd_, screen_dc);
    if (!mem_dc_) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width_px;
    bmi.bmiHeader.biHeight = -height_px; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    dib_bitmap_ = CreateDIBSection(mem_dc_, &bmi, DIB_RGB_COLORS, &dib_bits_, nullptr, 0);
    if (!dib_bitmap_ || !dib_bits_) {
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
        return false;
    }
    old_bitmap_ = SelectObject(mem_dc_, dib_bitmap_);
    surface_w_ = width_px;
    surface_h_ = height_px;
    return true;
}

void FlyoutWindow::ReleaseRenderSurface() {
    SafeRelease(dc_target_);
    if (mem_dc_) {
        if (old_bitmap_) {
            SelectObject(mem_dc_, old_bitmap_);
            old_bitmap_ = nullptr;
        }
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    if (dib_bitmap_) {
        DeleteObject(dib_bitmap_);
        dib_bitmap_ = nullptr;
    }
    dib_bits_ = nullptr;
    surface_w_ = 0;
    surface_h_ = 0;
}

void FlyoutWindow::ApplyWin11Chrome(bool dark) {
    if (!hwnd_) {
        return;
    }
    const BOOL dark_flag = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &dark_flag, sizeof(dark_flag));

    const DWORD corner = kDwmcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));

    const DWORD backdrop = kDwmsbtTransientWindow;
    const HRESULT hr = DwmSetWindowAttribute(hwnd_, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));
    backdrop_supported_ = SUCCEEDED(hr);

    if (backdrop_supported_) {
        const MARGINS margins = {-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd_, &margins);
    }
}

void FlyoutWindow::RebuildLayout() {
    copy_items_.clear();
    hovered_index_ = -1;
    copied_index_ = -1;

    constexpr float kPad = 16.0f;
    width_dip_ = 340.0f;

    // Header takes y = 14..56 (title + subtitle)
    float y = 60.0f;

    // Hero card: Link Speed
    const float hero_h = 66.0f;
    const std::wstring speed_text = adapter_.connected
        ? FormatLinkSpeed(adapter_.rx_link_bps, adapter_.tx_link_bps)
        : L"--";
    copy_items_.push_back(CopyItem{
        L"链接速度（接收 / 传输）",
        speed_text,
        D2D1::RectF(kPad, y, width_dip_ - kPad, y + hero_h),
        true,
    });
    y += hero_h + 10.0f;

    // Detail rows (only show populated fields to stay compact)
    auto add_row = [&](const wchar_t* label, const std::wstring& val) {
        if (val.empty()) {
            return;
        }
        constexpr float kRowH = 26.0f;
        copy_items_.push_back(CopyItem{
            label,
            val,
            D2D1::RectF(kPad - 4.0f, y, width_dip_ - kPad + 4.0f, y + kRowH),
            false,
        });
        y += kRowH + 2.0f;
    };

    if (adapter_.connected) {
        add_row(L"IPv4", adapter_.ipv4);
        add_row(L"IPv6", adapter_.ipv6);
        add_row(L"默认网关", adapter_.gateway);
        add_row(L"DNS", adapter_.dns_servers);
    }

    y += 8.0f;
    divider_y_dip_ = y;
    y += 12.0f;
    usage_section_y_dip_ = y;

    // Usage section: title (20) + gap (8) + card with header (24) + 3 rows (3 * 26) + padding (14)
    y += 20.0f + 8.0f + 116.0f + 14.0f;
    height_dip_ = y;
}

void FlyoutWindow::ShowAtAnchor(
    const RECT& anchor_rect,
    bool has_anchor,
    const ActiveAdapterInfo& adapter,
    const UsageSummary& usage) {
    if (!hwnd_) {
        return;
    }

    adapter_ = adapter;
    usage_ = usage;
    dark_mode_ = IsAppDarkMode();
    ApplyWin11Chrome(dark_mode_);
    RebuildLayout();

    // Determine target monitor from anchor or cursor
    POINT ref_pt{};
    if (has_anchor) {
        ref_pt.x = (anchor_rect.left + anchor_rect.right) / 2;
        ref_pt.y = (anchor_rect.top + anchor_rect.bottom) / 2;
    } else {
        GetCursorPos(&ref_pt);
    }

    HMONITOR mon = MonitorFromPoint(ref_pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    // Get monitor DPI for crisp sizing before showing
    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    // Move first to target monitor if multi-monitor DPI differs
    SetWindowPos(hwnd_, nullptr, mi.rcWork.right - 10, mi.rcWork.bottom - 10, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const UINT updated_dpi = GetDpiForWindow(hwnd_);
    if (updated_dpi != 0) {
        dpi_ = updated_dpi;
    }

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const int w_px = static_cast<int>(std::lround(width_dip_ * scale));
    const int h_px = static_cast<int>(std::lround(height_dip_ * scale));
    const int gap_px = static_cast<int>(std::lround(12.0f * scale));

    int x = mi.rcWork.right - w_px - gap_px;
    int y = mi.rcWork.bottom - h_px - gap_px;

    if (has_anchor) {
        x = (anchor_rect.left + anchor_rect.right) / 2 - w_px / 2;
        // Place above taskbar by default; if taskbar is at top, place below.
        if (anchor_rect.top >= mi.rcWork.bottom - 4) {
            y = mi.rcWork.bottom - h_px - gap_px;
        } else if (anchor_rect.bottom <= mi.rcWork.top + 4) {
            y = mi.rcWork.top + gap_px;
        } else {
            y = anchor_rect.top - h_px - gap_px;
        }
    }

    // Clamp cleanly inside monitor work area
    const int min_x = mi.rcWork.left + gap_px;
    const int max_x = mi.rcWork.right - w_px - gap_px;
    const int min_y = mi.rcWork.top + gap_px;
    const int max_y = mi.rcWork.bottom - h_px - gap_px;
    x = std::clamp(x, min_x, (std::max)(min_x, max_x));
    y = std::clamp(y, min_y, (std::max)(min_y, max_y));

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w_px, h_px, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
}

void FlyoutWindow::Hide() {
    if (!hwnd_) {
        return;
    }
    KillTimer(hwnd_, kCopiedTimerId);
    hovered_index_ = -1;
    copied_index_ = -1;
    if (IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
        last_dismiss_tick_ = GetTickCount64();
    }
    // Release Direct2D render target and DIB buffer so idle memory stays minimal.
    ReleaseRenderSurface();
    SetProcessWorkingSetSize(
        GetCurrentProcess(),
        static_cast<SIZE_T>(-1),
        static_cast<SIZE_T>(-1));
}

void FlyoutWindow::DrawTextBlock(
    IDWriteTextFormat* fmt,
    const std::wstring& text,
    const D2D1_RECT_F& rect,
    D2D1_COLOR_F color,
    DWRITE_TEXT_ALIGNMENT align,
    bool trim_ellipsis) {
    if (!dc_target_ || !fmt || text.empty()) {
        return;
    }

    const float max_w = (std::max)(1.0f, rect.right - rect.left);
    const float max_h = (std::max)(1.0f, rect.bottom - rect.top);

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            fmt,
            max_w,
            max_h,
            &layout)) || !layout) {
        return;
    }

    layout->SetTextAlignment(align);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    IDWriteInlineObject* ellipsis = nullptr;
    if (trim_ellipsis) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(fmt, &ellipsis))) {
            layout->SetTrimming(&trimming, ellipsis);
        }
    }

    ID2D1SolidColorBrush* brush = nullptr;
    if (SUCCEEDED(dc_target_->CreateSolidColorBrush(color, &brush)) && brush) {
        dc_target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush);
        brush->Release();
    }

    SafeRelease(ellipsis);
    SafeRelease(layout);
}

void FlyoutWindow::Paint(HDC paint_hdc) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int width_px = rc.right - rc.left;
    const int height_px = rc.bottom - rc.top;
    if (!EnsureRenderSurface(width_px, height_px)) {
        return;
    }

    std::memset(dib_bits_, 0, static_cast<size_t>(width_px) * static_cast<size_t>(height_px) * 4);

    if (FAILED(dc_target_->BindDC(mem_dc_, &rc))) {
        return;
    }

    const ThemePalette pal = GetThemePalette(dark_mode_);

    dc_target_->BeginDraw();
    dc_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (backdrop_supported_) {
        // Transparent clear lets native Win11 Acrylic backdrop shine cleanly through.
        dc_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    } else {
        dc_target_->Clear(pal.opaque_bg);
    }

    ID2D1SolidColorBrush* brush = nullptr;
    dc_target_->CreateSolidColorBrush(pal.text_primary, &brush);
    if (!brush) {
        dc_target_->EndDraw();
        return;
    }

    constexpr float kPad = 16.0f;

    // 1. Header: status dot + connection title + right-side badge + adapter hardware name
    const float dot_cx = kPad + 4.5f;
    const float dot_cy = 24.5f;
    brush->SetColor(adapter_.connected ? pal.status_online : pal.status_offline);
    dc_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dot_cx, dot_cy), 4.2f, 4.2f), brush);

    std::wstring title = L"未连接到网络";
    std::wstring badge;
    if (adapter_.connected) {
        if (adapter_.kind == AdapterKind::WiFi) {
            title = adapter_.wifi_ssid.empty()
                ? (adapter_.friendly_name.empty() ? L"Wi-Fi" : adapter_.friendly_name)
                : adapter_.wifi_ssid;
            badge = adapter_.wifi_standard;
            if (!adapter_.wifi_band.empty()) {
                if (!badge.empty()) {
                    badge += L" · ";
                }
                badge += adapter_.wifi_band;
            }
        } else if (adapter_.kind == AdapterKind::Ethernet) {
            title = adapter_.friendly_name.empty() ? L"以太网" : adapter_.friendly_name;
            badge = L"有线连接";
        } else {
            title = adapter_.friendly_name.empty() ? L"移动网络" : adapter_.friendly_name;
            badge = L"已连接";
        }
    }

    const float badge_w = badge.empty() ? 0.0f : 112.0f;
    DrawTextBlock(
        fmt_title_,
        title,
        D2D1::RectF(kPad + 15.0f, 13.0f, width_dip_ - kPad - badge_w - 4.0f, 36.0f),
        pal.text_primary);

    if (!badge.empty()) {
        DrawTextBlock(
            fmt_badge_,
            badge,
            D2D1::RectF(width_dip_ - kPad - badge_w, 14.0f, width_dip_ - kPad, 35.0f),
            pal.accent,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    const std::wstring subtitle = adapter_.connected
        ? adapter_.description
        : L"未检测到活跃的物理网络连接";
    DrawTextBlock(
        fmt_subtitle_,
        subtitle,
        D2D1::RectF(kPad + 15.0f, 35.0f, width_dip_ - kPad, 52.0f),
        pal.text_muted);

    // 2. Hero Link Speed Card + Detail Rows
    for (size_t i = 0; i < copy_items_.size(); ++i) {
        const auto& item = copy_items_[i];
        const bool is_hovered = (static_cast<int>(i) == hovered_index_);
        const bool is_copied = (static_cast<int>(i) == copied_index_);

        if (item.is_hero) {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(item.hit_rect, 8.0f, 8.0f);
            brush->SetColor(is_hovered ? pal.row_hover : pal.card_bg);
            dc_target_->FillRoundedRectangle(rr, brush);
            brush->SetColor(pal.card_border);
            dc_target_->DrawRoundedRectangle(rr, brush, 1.0f);

            const float left = item.hit_rect.left + 12.0f;
            const float right = item.hit_rect.right - 12.0f;
            const float top = item.hit_rect.top;

            DrawTextBlock(
                fmt_subtitle_,
                item.label,
                D2D1::RectF(left, top + 8.0f, right - 72.0f, top + 26.0f),
                pal.text_secondary);

            if (is_copied) {
                const D2D1_RECT_F pill = D2D1::RectF(right - 48.0f, top + 8.0f, right, top + 26.0f);
                brush->SetColor(pal.copied_bg);
                dc_target_->FillRoundedRectangle(D2D1::RoundedRect(pill, 4.0f, 4.0f), brush);
                DrawTextBlock(fmt_badge_, L"已复制", pill, pal.copied_text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
            } else if (adapter_.connected && adapter_.kind == AdapterKind::WiFi && adapter_.wifi_signal_percent >= 0) {
                const std::wstring sig = L"信号 " + std::to_wstring(adapter_.wifi_signal_percent) + L"%";
                DrawTextBlock(
                    fmt_subtitle_,
                    sig,
                    D2D1::RectF(right - 76.0f, top + 8.0f, right, top + 26.0f),
                    pal.text_secondary,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
            }

            DrawTextBlock(
                fmt_hero_,
                item.value,
                D2D1::RectF(left, top + 27.0f, right, top + 59.0f),
                pal.text_primary);
        } else {
            if (is_hovered) {
                brush->SetColor(pal.row_hover);
                dc_target_->FillRoundedRectangle(D2D1::RoundedRect(item.hit_rect, 5.0f, 5.0f), brush);
            }

            const float left = item.hit_rect.left + 6.0f;
            const float right = item.hit_rect.right - 6.0f;
            const float top = item.hit_rect.top;
            const float bottom = item.hit_rect.bottom;

            DrawTextBlock(
                fmt_label_,
                item.label,
                D2D1::RectF(left, top, left + 68.0f, bottom),
                pal.text_secondary);

            if (is_copied) {
                const D2D1_RECT_F pill = D2D1::RectF(right - 46.0f, top + 4.0f, right, bottom - 4.0f);
                brush->SetColor(pal.copied_bg);
                dc_target_->FillRoundedRectangle(D2D1::RoundedRect(pill, 4.0f, 4.0f), brush);
                DrawTextBlock(fmt_badge_, L"已复制", pill, pal.copied_text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                DrawTextBlock(
                    fmt_value_,
                    item.value,
                    D2D1::RectF(left + 72.0f, top, right - 52.0f, bottom),
                    pal.text_primary,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                DrawTextBlock(
                    fmt_value_,
                    item.value,
                    D2D1::RectF(left + 72.0f, top, right, bottom),
                    pal.text_primary,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
        }
    }

    // 3. Divider
    brush->SetColor(pal.divider);
    dc_target_->DrawLine(
        D2D1::Point2F(kPad, divider_y_dip_),
        D2D1::Point2F(width_dip_ - kPad, divider_y_dip_),
        brush,
        1.0f);

    // 4. Historical Traffic Section (Today / Week / Month)
    float y = usage_section_y_dip_;
    DrawTextBlock(
        fmt_label_,
        L"流量统计",
        D2D1::RectF(kPad, y, width_dip_ * 0.5f, y + 20.0f),
        pal.text_primary);
    DrawTextBlock(
        fmt_subtitle_,
        L"物理网卡汇总",
        D2D1::RectF(width_dip_ * 0.5f, y, width_dip_ - kPad, y + 20.0f),
        pal.text_muted,
        DWRITE_TEXT_ALIGNMENT_TRAILING);
    y += 26.0f;

    const D2D1_RECT_F table_rect = D2D1::RectF(kPad, y, width_dip_ - kPad, y + 112.0f);
    const D2D1_ROUNDED_RECT table_rr = D2D1::RoundedRect(table_rect, 8.0f, 8.0f);
    brush->SetColor(pal.card_bg);
    dc_target_->FillRoundedRectangle(table_rr, brush);
    brush->SetColor(pal.card_border);
    dc_target_->DrawRoundedRectangle(table_rr, brush, 1.0f);

    const float col0_l = table_rect.left + 12.0f;
    const float col0_r = col0_l + 42.0f;
    const float col1_r = col0_r + 80.0f;
    const float col2_r = col1_r + 80.0f;
    const float col3_r = table_rect.right - 12.0f;

    float ty = table_rect.top + 6.0f;
    DrawTextBlock(fmt_table_hdr_, L"周期", D2D1::RectF(col0_l, ty, col0_r, ty + 20.0f), pal.text_muted);
    DrawTextBlock(fmt_table_hdr_, L"↓ 下载", D2D1::RectF(col0_r, ty, col1_r, ty + 20.0f), pal.down_color, DWRITE_TEXT_ALIGNMENT_TRAILING);
    DrawTextBlock(fmt_table_hdr_, L"↑ 上传", D2D1::RectF(col1_r, ty, col2_r, ty + 20.0f), pal.up_color, DWRITE_TEXT_ALIGNMENT_TRAILING);
    DrawTextBlock(fmt_table_hdr_, L"总计", D2D1::RectF(col2_r, ty, col3_r, ty + 20.0f), pal.text_muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    ty += 24.0f;

    brush->SetColor(pal.divider);
    dc_target_->DrawLine(
        D2D1::Point2F(table_rect.left + 10.0f, ty),
        D2D1::Point2F(table_rect.right - 10.0f, ty),
        brush,
        1.0f);
    ty += 4.0f;

    struct UsageRow {
        const wchar_t* label;
        ByteTotals totals;
    };
    const UsageRow rows[3] = {
        {L"今日", usage_.today},
        {L"本周", usage_.week},
        {L"本月", usage_.month},
    };

    for (const auto& r : rows) {
        DrawTextBlock(fmt_table_val_, r.label, D2D1::RectF(col0_l, ty, col0_r, ty + 24.0f), pal.text_secondary);
        DrawTextBlock(fmt_table_val_, FormatBytes(r.totals.rx_bytes), D2D1::RectF(col0_r, ty, col1_r, ty + 24.0f), pal.text_primary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        DrawTextBlock(fmt_table_val_, FormatBytes(r.totals.tx_bytes), D2D1::RectF(col1_r, ty, col2_r, ty + 24.0f), pal.text_primary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        DrawTextBlock(fmt_table_bold_, FormatBytes(r.totals.Total()), D2D1::RectF(col2_r, ty, col3_r, ty + 24.0f), pal.text_primary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        ty += 25.0f;
    }

    brush->Release();

    const HRESULT end_hr = dc_target_->EndDraw();
    if (end_hr == D2DERR_RECREATE_TARGET) {
        ReleaseRenderSurface();
        return;
    }

    BitBlt(paint_hdc, 0, 0, width_px, height_px, mem_dc_, 0, 0, SRCCOPY);
}

void FlyoutWindow::HandleMouseMove(int x_px, int y_px) {
    if (!tracking_mouse_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        TrackMouseEvent(&tme);
        tracking_mouse_ = true;
    }

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float x = static_cast<float>(x_px) / scale;
    const float y = static_cast<float>(y_px) / scale;

    int found = -1;
    for (size_t i = 0; i < copy_items_.size(); ++i) {
        if (PointInRect(x, y, copy_items_[i].hit_rect)) {
            found = static_cast<int>(i);
            break;
        }
    }

    if (found != hovered_index_) {
        hovered_index_ = found;
        SetCursor(LoadCursorW(nullptr, hovered_index_ >= 0 ? IDC_HAND : IDC_ARROW));
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void FlyoutWindow::HandleLeftClick(int x_px, int y_px) {
    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float x = static_cast<float>(x_px) / scale;
    const float y = static_cast<float>(y_px) / scale;

    for (size_t i = 0; i < copy_items_.size(); ++i) {
        if (PointInRect(x, y, copy_items_[i].hit_rect)) {
            if (!copy_items_[i].value.empty() && copy_items_[i].value != L"--") {
                if (CopyToClipboard(copy_items_[i].value)) {
                    copied_index_ = static_cast<int>(i);
                    SetTimer(hwnd_, kCopiedTimerId, kCopiedDurationMs, nullptr);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            break;
        }
    }
}

bool FlyoutWindow::CopyToClipboard(const std::wstring& text) {
    if (!OpenClipboard(hwnd_)) {
        return false;
    }
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(mem);
    if (dst) {
        std::memcpy(dst, text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    } else {
        GlobalFree(mem);
    }
    CloseClipboard();
    return true;
}

LRESULT CALLBACK FlyoutWindow::WndProcThunk(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    FlyoutWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<FlyoutWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<FlyoutWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT FlyoutWindow::HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);
        Paint(hdc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) {
            Hide();
        }
        return 0;

    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            Hide();
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
        HandleMouseMove(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
        return 0;

    case WM_MOUSELEAVE:
        tracking_mouse_ = false;
        if (hovered_index_ != -1) {
            hovered_index_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, hovered_index_ >= 0 ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONUP:
        HandleLeftClick(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
        return 0;

    case WM_TIMER:
        if (wparam == kCopiedTimerId) {
            KillTimer(hwnd_, kCopiedTimerId);
            copied_index_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        break;

    case WM_DPICHANGED:
        dpi_ = HIWORD(wparam);
        if (const auto* suggested = reinterpret_cast<const RECT*>(lparam)) {
            SetWindowPos(
                hwnd_, nullptr,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}

} // namespace netpeek
