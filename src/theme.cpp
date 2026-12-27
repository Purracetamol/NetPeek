#include "theme.h"

#include <windows.h>

#include <cstdint>

namespace netpeek {

namespace {

bool ReadPersonalizeLightFlag(const wchar_t* value_name, bool default_light) {
    DWORD val = default_light ? 1 : 0;
    DWORD size = sizeof(val);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        value_name,
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &size);
    if (st != ERROR_SUCCESS) {
        return default_light;
    }
    return val != 0;
}

D2D1_COLOR_F Rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

} // namespace

bool IsAppDarkMode() {
    return !ReadPersonalizeLightFlag(L"AppsUseLightTheme", false);
}

bool IsTaskbarDarkMode() {
    return !ReadPersonalizeLightFlag(L"SystemUsesLightTheme", false);
}

ThemePalette GetThemePalette(bool dark) {
    ThemePalette p{};
    p.dark = dark;
    if (dark) {
        p.opaque_bg      = Rgba(32, 32, 34, 1.0f);
        p.card_bg        = Rgba(255, 255, 255, 0.065f);
        p.card_border    = Rgba(255, 255, 255, 0.09f);
        p.row_hover      = Rgba(255, 255, 255, 0.08f);
        p.text_primary   = Rgba(255, 255, 255, 0.96f);
        p.text_secondary = Rgba(255, 255, 255, 0.72f);
        p.text_muted     = Rgba(255, 255, 255, 0.52f);
        p.accent         = Rgba(96, 205, 255, 1.0f);
        p.status_online  = Rgba(108, 203, 95, 1.0f);
        p.status_offline = Rgba(158, 158, 164, 1.0f);
        p.down_color     = Rgba(96, 205, 255, 0.95f);
        p.up_color       = Rgba(108, 203, 95, 0.95f);
        p.divider        = Rgba(255, 255, 255, 0.09f);
        p.copied_bg      = Rgba(96, 205, 255, 0.18f);
        p.copied_text    = Rgba(130, 218, 255, 1.0f);
    } else {
        p.opaque_bg      = Rgba(243, 243, 245, 1.0f);
        p.card_bg        = Rgba(255, 255, 255, 0.62f);
        p.card_border    = Rgba(0, 0, 0, 0.08f);
        p.row_hover      = Rgba(0, 0, 0, 0.055f);
        p.text_primary   = Rgba(24, 24, 27, 0.96f);
        p.text_secondary = Rgba(24, 24, 27, 0.68f);
        p.text_muted     = Rgba(24, 24, 27, 0.50f);
        p.accent         = Rgba(0, 103, 192, 1.0f);
        p.status_online  = Rgba(15, 123, 15, 1.0f);
        p.status_offline = Rgba(120, 120, 126, 1.0f);
        p.down_color     = Rgba(0, 103, 192, 0.95f);
        p.up_color       = Rgba(15, 123, 15, 0.95f);
        p.divider        = Rgba(0, 0, 0, 0.08f);
        p.copied_bg      = Rgba(0, 103, 192, 0.12f);
        p.copied_text    = Rgba(0, 90, 170, 1.0f);
    }
    return p;
}

void EnableImmersiveDarkMenus() {
    HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
    if (!uxtheme) {
        uxtheme = LoadLibraryW(L"uxtheme.dll");
    }
    if (!uxtheme) {
        return;
    }

    // Undocumented Win10 1903+ / Win11 uxtheme ordinals for dark native popup menus.
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();

    const auto set_mode = reinterpret_cast<SetPreferredAppModeFn>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    const auto flush_menus = reinterpret_cast<FlushMenuThemesFn>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));

    if (set_mode) {
        constexpr int kAllowDark = 1;
        set_mode(kAllowDark);
    }
    if (flush_menus) {
        flush_menus();
    }
}

} // namespace netpeek
