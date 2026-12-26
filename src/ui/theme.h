// Visual design tokens of the V7 Player 1920x1080 TV layout: the theme in use (ui/looks.h; V7's own is a neutral black
// one) with its accent or one the viewer chose.
//
// Every screen colour comes from here (tests/host/test_theme.cpp rejects colour literals in screens and
// widgets). The values live in ui/palette.h, where the host tests check text contrast on every surface for
// every accent preset.
//
// Hierarchy: background (near-black gradient) < surface (panels, rows) < card (tiles) < surfaceElevated
// (buttons, chips) < cardHover (focused card). Every base step is neutral charcoal and never follows the accent.
// Focus = a raised neutral surface + an accent edge or ring; the accent fills only small things (the primary
// button, selected / focused chips, toggles, markers, progress) and never tints a large surface.
//
// Theme and accent are chosen at run time (Settings > Appearance): every function here reads the active ones. Screens
// read colours when they build shapes or bind rows, so another theme is applied by rebuilding the screens (App::applyTheme).

#ifndef PS4IPTV_UI_THEME_H
#define PS4IPTV_UI_THEME_H

#include "cross2d/c2d.h"
#include "layout.h"
#include "looks.h"
#include "palette.h"
#include "tones.h"

namespace theme {

    // ---------------------------------------------------------------- layout
    // the frame: ui/layout.h; each page's own measures: ui2/geometry.h
    const float SCREEN_W = layout::SCREEN_W;
    const float SCREEN_H = layout::SCREEN_H;
    const float SAFE_X = layout::SAFE_X;    // ~5% TV-safe area: no text, navigation or hints outside it
    const float SAFE_Y = layout::SAFE_Y;
    const float CONTENT_W = layout::CONTENT_W;

    // radii: restrained, one scale everywhere, no pills
    const float RADIUS_LARGE = 20;  // panels, dialogs
    const float RADIUS = 12;        // cards, posters, focused rows
    const float RADIUS_SMALL = 8;   // keys, logo tiles, small surfaces

    // focus
    const float FOCUS_BORDER = 4;   // cards, posters
    const float ROW_FOCUS_BORDER = 3;   // list rows

    // ---------------------------------------------------------------- type scale (px)
    // Display: hero titles. Title: screen and detail titles. Heading: section / rail headings and panel titles.
    // Body: primary text and buttons. Label: metadata, row secondary text. Caption: hints, badges, fine print.
    const unsigned DISPLAY = 72;
    const unsigned TITLE = 48;
    const unsigned HEADING = 34;
    const unsigned BODY = 28;
    const unsigned LABEL = 24;
    const unsigned CAPTION = 22;
    const unsigned BUTTON_TEXT = 24;    // button captions (semibold)

    inline c2d::Color color(palette::Rgba v) { return {v.r, v.g, v.b, v.a}; }

    // ---------------------------------------------------------------- the theme (Settings > Appearance > Theme)
    constexpr int OWN_ACCENT = -1;      // the theme's own accent

    // what is worn: a theme, the colour it is in, its accent; worked out once when one of them changes
    struct Worn {
        int look = palette::DEFAULT_LOOK, tone = palette::OWN_TONE, accent = OWN_ACCENT;
        int stamp = 0;                  // another number after every change: the ground's picture is painted again
        palette::Look is = palette::LOOKS[palette::DEFAULT_LOOK];
        c2d::Color own = color(palette::LOOKS[palette::DEFAULT_LOOK].accent.accent);    // the accent it has without a chosen one
    };

    inline Worn &worn() {
        static Worn w;
        return w;
    }

    // out-of-range values: V7's own theme, the theme's own colour, the theme's own accent
    inline void wear(int look, int tone, int accent) {
        Worn &w = worn();
        w.look = look >= 0 && look < palette::LOOK_COUNT ? look : palette::DEFAULT_LOOK;
        w.tone = tone >= 0 && tone < palette::TONE_COUNT ? tone : palette::OWN_TONE;
        w.accent = accent >= 0 && accent < palette::ACCENT_COUNT ? accent : OWN_ACCENT;
        w.is = palette::dressed(w.look, w.tone, w.accent);
        w.own = color(palette::toned(palette::LOOKS[w.look], w.tone).accent.accent);
        w.stamp++;
    }

    inline int lookIndex() { return worn().look; }

    inline int toneIndex() { return worn().tone; }

    inline const palette::Look &look() { return worn().is; }

    // how round plates, tiles and fields are (px)
    inline float corner() { return look().corner; }

    // ---------------------------------------------------------------- accent (Settings > Appearance)
    inline int accentIndex() { return worn().accent; }

    inline const palette::Accent &accentPreset() { return look().accent; }

    inline c2d::Color accent() { return color(accentPreset().accent); }

    inline c2d::Color accentText() { return color(accentPreset().text); }

    inline c2d::Color accentMuted() { return color(accentPreset().muted); }

    // focused list row / cell: raised neutral with a barely visible accent tint (the accent edge marks it)
    inline c2d::Color focus() { return color(accentPreset().focus); }

    // captions on an accent fill (primary button, selected chip when focused)
    inline c2d::Color onAccent() { return color(accentPreset().onAccent); }

    // a preset's swatch (Appearance settings), whatever the active accent is; OWN_ACCENT: the theme's
    inline c2d::Color swatch(int index) { return index == OWN_ACCENT ? worn().own : color(palette::ACCENTS[index].accent); }

    // ---------------------------------------------------------------- surfaces
    inline c2d::Color background() { return color(look().background); }
    inline c2d::Color surface() { return color(look().surface); }
    inline c2d::Color card() { return color(look().card); }
    inline c2d::Color surfaceElevated() { return color(look().surfaceElevated); }
    inline c2d::Color cardHover() { return color(look().cardHover); }
    inline c2d::Color plate() { return color(look().plate); }
    inline c2d::Color keyName() { return color(look().keyName); }
    inline c2d::Color panel() { return color(look().panel); }
    inline c2d::Color divider() { return color(look().divider); }
    // tile behind channel logos: lighter than the rows, so dark and transparent logos stay readable
    inline c2d::Color logoTile() { return color(look().logoTile); }

    // ---------------------------------------------------------------- text
    inline c2d::Color textStrong() { return color(look().textStrong); }
    inline c2d::Color textPrimary() { return color(look().textPrimary); }
    inline c2d::Color textSecondary() { return color(look().textSecondary); }
    inline c2d::Color textMuted() { return color(look().textMuted); }

    inline c2d::Color textOnLight() { return color(look().textOnLight); }

    // ---------------------------------------------------------------- states (never accent-coloured)
    inline c2d::Color success() { return color(palette::SUCCESS); }
    inline c2d::Color warning() { return color(palette::WARNING); }
    inline c2d::Color danger() { return color(palette::DANGER); }
    inline c2d::Color successSurface() { return color(palette::SUCCESS_SURFACE); }
    inline c2d::Color dangerSurface() { return color(palette::DANGER_SURFACE); }

    // ---------------------------------------------------------------- overlays
    inline c2d::Color overlay() { return color(look().overlay); }
    inline c2d::Color scrim() { return color(palette::SCRIM); }
    inline c2d::Color videoBackground() { return color(palette::VIDEO_BACKGROUND); }
    inline c2d::Color previewScene() { return color(palette::PREVIEW_SCENE); }
    inline c2d::Color previewSky() { return color(palette::PREVIEW_SKY); }
    inline c2d::Color previewGround() { return color(palette::PREVIEW_GROUND); }
    inline c2d::Color progressTrack() { return color(palette::PROGRESS_TRACK); }
    inline c2d::Color progressTrackOnImage() { return color(palette::PROGRESS_TRACK_ON_IMAGE); }

    // ---------------------------------------------------------------- controls
    inline c2d::Color scrollTrack() { return color(palette::SCROLL_TRACK); }
    inline c2d::Color scrollThumb() { return color(palette::SCROLL_THUMB); }
    inline c2d::Color scrollThumbIdle() { return color(palette::SCROLL_THUMB_IDLE); }
    inline c2d::Color switchOff() { return color(look().switchOff); }
    inline c2d::Color switchKnobOff() { return color(look().switchKnobOff); }
    inline c2d::Color padCross() { return color(palette::PAD_CROSS); }
    inline c2d::Color padCircle() { return color(palette::PAD_CIRCLE); }
    inline c2d::Color padSquare() { return color(palette::PAD_SQUARE); }
    inline c2d::Color padTriangle() { return color(palette::PAD_TRIANGLE); }
    inline c2d::Color monogram(unsigned i) { return color(look().monogram[i % 8]); }

    // texture modulation colour: images drawn as they are (not a UI colour)
    inline c2d::Color untinted() { return {255, 255, 255, 255}; }

    // NG27-FIX1: the paper under a QR code (cameras read dark modules on white best, whatever the accent)
    inline c2d::Color qrPaper() { return {255, 255, 255, 255}; }

    // fully transparent (layers, unfocused rows)
    inline c2d::Color none() { return {0, 0, 0, 0}; }

    inline c2d::Color withAlpha(c2d::Color c, uint8_t a) {
        c.a = a;
        return c;
    }
}

#endif // PS4IPTV_UI_THEME_H
