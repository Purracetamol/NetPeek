#pragma once

#include <d2d1.h>

namespace netpeek {

struct ThemePalette {
    bool dark = true;
    D2D1_COLOR_F opaque_bg{};
    D2D1_COLOR_F card_bg{};
    D2D1_COLOR_F card_border{};
    D2D1_COLOR_F row_hover{};
    D2D1_COLOR_F text_primary{};
    D2D1_COLOR_F text_secondary{};
    D2D1_COLOR_F text_muted{};
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F status_online{};
    D2D1_COLOR_F status_offline{};
    D2D1_COLOR_F down_color{};
    D2D1_COLOR_F up_color{};
    D2D1_COLOR_F divider{};
    D2D1_COLOR_F copied_bg{};
    D2D1_COLOR_F copied_text{};
};

bool IsAppDarkMode();
bool IsTaskbarDarkMode();
ThemePalette GetThemePalette(bool dark);

// Enables native Windows 11 dark-mode styling for Win32 popup context menus.
void EnableImmersiveDarkMenus();

} // namespace netpeek
