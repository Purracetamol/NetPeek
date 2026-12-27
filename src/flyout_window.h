#pragma once

#include "net_info.h"
#include "traffic_store.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <cstdint>
#include <string>
#include <vector>

namespace netpeek {

class FlyoutWindow {
public:
    FlyoutWindow();
    ~FlyoutWindow();

    FlyoutWindow(const FlyoutWindow&) = delete;
    FlyoutWindow& operator=(const FlyoutWindow&) = delete;

    bool Create(HINSTANCE instance);
    void Destroy();

    void ShowAtAnchor(
        const RECT& anchor_rect,
        bool has_anchor,
        const ActiveAdapterInfo& adapter,
        const UsageSummary& usage);
    void Hide();

    bool IsVisible() const;
    bool WasRecentlyDismissed() const;

private:
    struct CopyItem {
        std::wstring label;
        std::wstring value;
        D2D1_RECT_F hit_rect{};
        bool is_hero = false;
    };

    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam);

    bool EnsureFactories();
    bool EnsureRenderSurface(int width_px, int height_px);
    void ReleaseRenderSurface();
    void ApplyWin11Chrome(bool dark);

    void RebuildLayout();
    void Paint(HDC paint_hdc);
    void DrawTextBlock(
        IDWriteTextFormat* fmt,
        const std::wstring& text,
        const D2D1_RECT_F& rect,
        D2D1_COLOR_F color,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        bool trim_ellipsis = true);

    void HandleMouseMove(int x_px, int y_px);
    void HandleLeftClick(int x_px, int y_px);
    bool CopyToClipboard(const std::wstring& text);

    HWND hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;
    bool backdrop_supported_ = false;
    bool dark_mode_ = true;
    UINT dpi_ = 96;

    ActiveAdapterInfo adapter_{};
    UsageSummary usage_{};
    std::vector<CopyItem> copy_items_;

    float width_dip_ = 336.0f;
    float height_dip_ = 340.0f;
    float divider_y_dip_ = 200.0f;
    float usage_section_y_dip_ = 212.0f;

    int hovered_index_ = -1;
    int copied_index_ = -1;
    bool tracking_mouse_ = false;
    uint64_t last_dismiss_tick_ = 0;

    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    ID2D1DCRenderTarget* dc_target_ = nullptr;

    IDWriteTextFormat* fmt_title_ = nullptr;
    IDWriteTextFormat* fmt_subtitle_ = nullptr;
    IDWriteTextFormat* fmt_badge_ = nullptr;
    IDWriteTextFormat* fmt_hero_ = nullptr;
    IDWriteTextFormat* fmt_label_ = nullptr;
    IDWriteTextFormat* fmt_value_ = nullptr;
    IDWriteTextFormat* fmt_table_hdr_ = nullptr;
    IDWriteTextFormat* fmt_table_val_ = nullptr;
    IDWriteTextFormat* fmt_table_bold_ = nullptr;

    HDC mem_dc_ = nullptr;
    HBITMAP dib_bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    void* dib_bits_ = nullptr;
    int surface_w_ = 0;
    int surface_h_ = 0;
};

} // namespace netpeek
