// The 1920 x 1080 frame every page stands in: the TV-safe area, the line of controller hints, the buttons of a page.
// Each page's own measures are in ui2/geometry.h. Plain constants only (host-testable: tests/host/test_layout.cpp).

#ifndef PS4IPTV_UI_LAYOUT_H
#define PS4IPTV_UI_LAYOUT_H

namespace layout {

    constexpr float SCREEN_W = 1920;
    constexpr float SCREEN_H = 1080;
    constexpr float SAFE_X = 96;                    // ~5% horizontal TV-safe margin (left and right)
    constexpr float SAFE_Y = 54;                    // ~5% vertical TV-safe margin (top and bottom)
    constexpr float SAFE_RIGHT = SCREEN_W - SAFE_X;  // 1824
    constexpr float SAFE_BOTTOM = SCREEN_H - SAFE_Y; // 1026
    constexpr float CONTENT_W = SAFE_RIGHT - SAFE_X; // 1728

    // controller hints: one line at the bottom of the safe area
    constexpr float HINTS_H = 40;
    constexpr float HINTS_Y = SAFE_BOTTOM - HINTS_H;   // 986
    constexpr float CONTENT_BOTTOM = HINTS_Y - 26;     // 960: the lowest content edge above the hints
    constexpr float HINTS_RULE_Y = HINTS_Y - 14;       // 972: what scrolls ends here

    // a page's buttons side by side (screens::layoutButtons)
    namespace buttons {
        constexpr float GAP = 18;
        constexpr float MIN_W = 150;
        constexpr float MAX_W = 460;
    }
}

#endif // PS4IPTV_UI_LAYOUT_H
