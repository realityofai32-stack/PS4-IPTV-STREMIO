// V7 Final r2 (approved 2026-12-22): the measured 1920 x 1080 geometry. Plain
// constants, host-tested (tests/host/test_ui2.cpp): inside the TV-safe area, no overlaps.

#ifndef PS4IPTV_UI2_GEOMETRY_H
#define PS4IPTV_UI2_GEOMETRY_H

#include "../ui/layout.h"

namespace ui2 {

    // one line of text of a size is this high (ui::Label::lineHeight)
    constexpr float SLASH_W = 8, SLASH_H = 30;      // the V7 slash: the focus mark
    constexpr float SLASH_LEAN = 0.6f;              // px to the left per px down (the monogram's angle)

    constexpr float SLASH_OVER = SLASH_LEAN * SLASH_H / 2;                 // 9: it is drawn this far beyond its box on both sides
    constexpr float ROW_TEXT_X = 40;                // a list row's text (or picture)
    constexpr float ROW_SLASH_X = (ROW_TEXT_X - SLASH_W) / 2;               // in a focused list row: in the middle before the text

    namespace hints {
        constexpr float Y = 986;                    // a 40 px bar: its text's middle at 1006
    }

    namespace header {
        constexpr float X = 212;                    // where a page starts: as far from the strip's line as the icons before it (40)
        constexpr float Y = 48, H = 66;             // the title's band
        constexpr float SUBTITLE_Y = 120;
        constexpr float STATUS_Y = Y, STATUS_H = H; // one line: V7's mark, the title, the source and the clock
        constexpr float MIDDLE = Y + H / 2;
        constexpr float MARK_X = layout::SAFE_X, MARK_W = 44;
        constexpr float STATUS_GAP = 34;            // source -> clock
        constexpr float W = layout::SAFE_RIGHT - X; // 1612: a page's width
    }

    // the side menu
    namespace menu {
        constexpr float W = 470, STRIP_W = 172;     // open; closed (the strip every section page has): its line
        constexpr float SOFT = 130;                 // the page fades out this far beside the open menu
        constexpr float ITEMS_Y = 150, ITEM_H = 64, PITCH = 70, GROUP_GAP = 26;
        constexpr float ICON = 28, ICON_X = header::MARK_X + (header::MARK_W - ICON) / 2, TEXT_X = 156;   // under the mark's middle
        constexpr float PLATE_X = 62, PLATE_W = 392;
        constexpr float SLASH_X = (PLATE_X + ICON_X - SLASH_W) / 2, SLASH_Y = 17;   // between the plate's edge and the icon
        constexpr float HINTS_X = 518;

        // item i of `count`: `tabs` pages first, then the tools, the last one (the sources) apart when there is one
        constexpr float itemY(int i, int tabs, int count, bool sourceLast) {
            return ITEMS_Y + (float) i * PITCH + (i >= tabs ? GROUP_GAP : 0) + (sourceLast && i == count - 1 ? GROUP_GAP : 0);
        }
    }

    constexpr float TABS_Y = 134;                   // a page's tabs, under its title

    namespace favorites {
        constexpr float Y = 206, LIST_W = 828 + 22, ROW = 86, ROW_GAP = 4, LIST_H = 8 * (ROW + ROW_GAP) - ROW_GAP;   // ends at 922; beside it the channel (live::STAGE_X)
    }

    namespace search {
        constexpr float X = header::X, FIELD_Y = 140, FIELD_W = 680, FIELD_H = 76;
        constexpr float KEYS_Y = 246, KEY_UNIT = 49, KEY_H = 62, KEY_GAP = 8;       // 12 units: 676 wide
        constexpr float HELP_Y = 620, HELP_W = 640;
        constexpr float TABS_X = 948, TABS_Y = 150, LIST_X = 936, LIST_Y = 226, LIST_W = 888 + 22;
        constexpr float ROW = 116, ROW_GAP = 6, LIST_H = 6 * (ROW + ROW_GAP) - ROW_GAP;                          // ends at 952
    }

    namespace downloads {
        constexpr float Y = 202, W = header::W + 22, ROW = 122, ROW_GAP = 6, H = 6 * (ROW + ROW_GAP) - ROW_GAP;  // ends at 964
    }

    namespace local {
        constexpr float Y = 184, W = header::W + 22, ROW = 94, ROW_GAP = 6, H = 7 * (ROW + ROW_GAP) - ROW_GAP;   // ends at 878
    }

    namespace settings {
        constexpr float CATS_W = 300 + 22, CAT_ROW = 64, CAT_GAP = 4, Y = 150;
        constexpr float X = 552, W = 772 + 22, ROW = 72, ROW_GAP = 4, H = 10 * (ROW + ROW_GAP) - ROW_GAP;        // ends at 906
        constexpr float INFO_X = 1376, INFO_Y = 158, INFO_W = layout::SAFE_RIGHT - INFO_X;                        // 448
        constexpr float OPTIONS_Y = 330, OPTION_H = 40;
        constexpr int OPTIONS = 10;
    }

    // Settings > Appearance > Theme: a small page in the theme, what it is, all of them below
    namespace themes {
        constexpr float PAGE_X = layout::SAFE_X, PAGE_Y = 146, PAGE_W = 1120, PAGE_H = 630;
        constexpr float STRIP = 88;
        constexpr int PICTURES = 4;
        constexpr float INFO_X = PAGE_X + PAGE_W + 56, INFO_Y = PAGE_Y + 8, INFO_W = layout::SAFE_RIGHT - INFO_X;
        constexpr int COLOURS = 12;                                                                   // most a theme has, its own included
        constexpr float SWATCH = 36, SWATCH_STEP = INFO_W / COLOURS, COLOUR_Y = PAGE_Y + PAGE_H - SWATCH - 6, CAPTION_UP = 44;
        constexpr float CARD_W = 202, CARD_GAP = 16, CARD_H = 106, CARD_Y = 808, NAME_Y = CARD_Y + CARD_H + 14;       // eight in the page's width, the row moves for the others
        constexpr float ROOM = 12;                                                                    // around the cards: the ring
    }

    // a page opened from another: its list and, beside it, what is chosen
    namespace manage {
        constexpr float X = layout::SAFE_X, Y = 184, W = 1130 + 22, INFO_X = 1290, INFO_Y = 200, INFO_W = layout::SAFE_RIGHT - INFO_X;
        constexpr float ROW = 92, ROW_GAP = 4, H = 8 * (ROW + ROW_GAP) - ROW_GAP;        // ends at 948
    }

    namespace form {
        constexpr float X = layout::SAFE_X, Y = 188, W = 1100, PITCH = 122, CAPTION_H = 36, FIELD_H = 68, BUTTON_H = 68;
        constexpr float INFO_X = 1290, INFO_W = layout::SAFE_RIGHT - INFO_X;
    }

    namespace connect {
        constexpr float X = layout::SAFE_X, TITLE_Y = 380, SWEEP_Y = 540, SWEEP_W = 520, STEPS_Y = 584, STEP = 52;
    }

    // the text keyboard
    namespace keys {
        constexpr float X = 310, Y = 200, W = 1300, H = 740, PAD = 70, FIELD_Y = 104, FIELD_H = 72, KEYS_Y = 212, UNIT = 89, GAP = 8, KEY_H = 72;
    }

    // the app starting: the start image's monogram goes to its place, a line runs under it
    namespace boot {
        constexpr float LOGO_W = 220, LOGO_CY = 507, LINE_X = 850, LINE_Y = 640, LINE_W = 220;
        constexpr double MOVE = 0.3;
    }

    // the title face's sizes (V7 Title)
    namespace type {
        constexpr unsigned PAGE = 74, SHELF = 58, CARD = 50;     // a film's own page; Discover; Home's open card
    }

    // a film, episode or channel on its way
    namespace opening {
        constexpr unsigned TITLE = 80;
        constexpr float X = layout::SAFE_X, TITLE_W = 1200, TITLE_BOTTOM = 830, LINE_Y = 846, SWEEP_Y = 926, SWEEP_W = 300, STATUS_Y = 944;
        constexpr float STATUS_W = 860, SOURCE_W = 820, SHADE_Y = 432;
    }

    // over the playing video; y inside the band at the bottom
    namespace hud {
        constexpr float Y = 780, H = 300, SHADE_UP = 120, SOLID = 200, CLOCK_Y = 56, CLOCK_H = 150;
        constexpr float TITLE_Y = 12, LINE_Y = 58, TIME_Y = 54, TITLE_W = 1160, TIME_W = 460;
        constexpr float BAR_Y = 108, BAR_H = 5, MARK_Y = 92, MARK_W = 11, MARK_H = 37;
        constexpr float CTL_X = 84, CTL_Y = 130, CTL_W = 76, CTL_H = 64, CTL_GAP = 10, CTL_PAD = 22, CTL_TEXT = 260;
        constexpr float SEEK_W = 180, SEEK_H = 62, SEEK_Y = 14;
        // while the band is shown the subtitles stand at most this low (mpv sub-pos, per cent of the height): a text of
        // any length ends just above the title. One the viewer placed higher stays where it is
        constexpr int SUBTITLE_LOWEST = 74;
        // the options, alone in the corner (the band gives way): as far from the right edge as from the lower one
        constexpr float EDGE = 1920 - layout::SAFE_RIGHT, MENU_W = 576, MENU_X = layout::SAFE_RIGHT - MENU_W, MENU_BOTTOM = 1080 - EDGE;
        constexpr float MENU_PAD = 24, MENU_TITLE_H = 56, MENU_ROW = 60, MENU_GAP = 4, MENU_KEYS_H = 60, MENU_MARK = 58;
        constexpr int MENU_ROWS = 9;
        constexpr float ERROR_X = 560, ERROR_Y = 380, ERROR_W = 800, ERROR_PAD = 48;
        constexpr float NEXT_W = 540, NEXT_H = 186, NEXT_X = layout::SAFE_RIGHT - NEXT_W, NEXT_Y = 500, NEXT_TEXT_X = 236;
        constexpr float NEXT_ART_X = 24, NEXT_ART_Y = 20, NEXT_ART_W = 188, NEXT_ART_H = 106;     // its picture, 16:9
        // ... with an upright picture (a cover): the picture whole, as tall as the card, the words beside it
        constexpr float TALL_W = 680, TALL_H = 240, TALL_X = layout::SAFE_RIGHT - TALL_W, TALL_ART_W = 160, TALL_TEXT_X = 188;
        constexpr float NEXT_RISE = 24;             // the next episode's card comes up this far
        constexpr double NEXT_RISE_SECONDS = 0.22;
        constexpr float END_TITLE_Y = 700, END_TEXT_Y = 820, INFO_Y = EDGE;
        // what plays, in the opposite corner: a name and a short value on one line
        constexpr float INFO_W = 576, INFO_PAD = 36, INFO_TITLE_H = 60, INFO_ROW = 44;
        // Live TV: the channel's logo, then name, programme, how far it is
        constexpr float LOGO_Y = 40, LOGO_W = 170, LOGO_H = 98, NAME_X = 294, NAME_Y = 36, SHOW_Y = 84, PROGRESS_Y = 134, PROGRESS_W = 900;
        constexpr float LEFT_X = 1212, LEFT_Y = 118;
    }

    // waiting while the picture stands: the monogram as a glass, in the middle of the picture
    namespace glass {
        constexpr float MARK_W = 200, MARK_H = 108, WAVE = 3.5f, LOW = 0.07f;
        constexpr int EDGE = 6;                     // room for the rim around the mark
        constexpr float W = 900, H = 170, X = (1920 - W) / 2, Y = 540 - MARK_H / 2 - EDGE - 20, TEXT_Y = 132, TEXT_H = 38, TEXT_PAD = 16;
        constexpr double SAYS_AFTER = 4, NOTHING_AFTER = 10;    // s until it says why it takes long; without a byte
    }

    // Live TV's drawers over the picture: channels, groups beside them, the programme guide
    namespace drawer {
        constexpr float W = 700, GROUPS_W = 1060, PAD = 60, TITLE_Y = 56, LIST_Y = 130, LIST_H = 10 * 84 - 4, SLIDE = 44;
        constexpr float X = 40, LIST_W = 620 + 22, ROW = 80, ROW_GAP = 4, LOGO_X = 40, LOGO_W = 96, LOGO_H = 56, NAME_X = 158;
        constexpr float GROUP_LIST_W = 320 + 22, CHANNELS_AT = 350;      // the channels beside the open groups
        constexpr float GUIDE_X = 1280, GUIDE_W = 640, GUIDE_TEXT_W = 510, GUIDE_Y = 280;
    }

    // dialogs and the options menu at the right
    namespace modal {
        constexpr float DIALOG_W = 880, PAD = 56, BUTTON_H = 68, BUTTON_GAP = 12;
        constexpr float MENU_X = 1320, MENU_TEXT_X = 48, MENU_W = 552, MENU_LIST_Y = 168;
    }

    // Discover: the focused title above, shelves of posters below
    namespace discover {
        constexpr float ART_X = 824, ART_W = 1096, ART_H = 616;
        constexpr float TITLE_W = 900, TITLE_BOTTOM = 338, TEXT_Y = 352, PLOT_Y = 394, TEXT_W = 760;
        constexpr float CLIP_X = menu::STRIP_W, CLIP_Y = 500, CLIP_H = 472;
        constexpr float PITCH = 336, HEADING_Y = 10, TILE_Y = 66, TILE_W = 164, TILE_H = 246, TILE_PITCH = 181;
        constexpr int COLUMNS = 9, AHEAD = 4;       // whole posters on screen; the focus rests on the fifth
    }

    // Live TV: groups, channels, the focused channel
    namespace live {
        constexpr float Y = 150, H = 810, GUTTER = 22;      // + a list's scroll bar
        constexpr float GROUPS_W = 264, GROUP_ROW = 62, GROUP_GAP = 4;
        constexpr float LIST_X = 492, LIST_W = 552, ROW = 86, ROW_GAP = 4;
        constexpr float STAGE_X = 1080, STAGE_W = 744, STAGE_H = 418, INFO_Y = 590;
    }

    // a film's and a series' own page
    namespace title {
        constexpr float ART_X = 520, ART_W = 1400, ART_H = 788;
        constexpr float POSTER_X = 1424, POSTER_Y = 130, POSTER_W = 400, POSTER_H = 600;
        constexpr float SERIES_POSTER_W = 340, SERIES_POSTER_H = 510;   // above the episodes
        constexpr float X = layout::SAFE_X, TITLE_W = 1000, TEXT_W = 860, BUTTON_H = 68, BUTTONS_W = layout::SAFE_RIGHT - X;
        constexpr float FILM_BOTTOM = 440, FILM_BOTTOM_PLAIN = 520;     // the title's lower edge: with credits / without
        constexpr float FILM_PROGRESS_Y = 756, FILM_BUTTONS_Y = 798, FILM_LINE_Y = 894, PROGRESS_W = 420;
        constexpr float SERIES_BOTTOM = 278, SERIES_META_Y = 306, SERIES_BUTTONS_Y = 518, SEASONS_Y = 656, SEASONS_W = 1300;
    }

    // a season's episodes in a line
    namespace episodes {
        constexpr float Y = 720, H = 169, SHUT = 300, OPEN = 744, GAP = 12;
        constexpr int VISIBLE = 4;
        constexpr float TALL_H = 198;       // a season whose pictures stand upright (IPTV panels send posters)

        // a season's frame, in the shape of its pictures (width / height; 0: not known): they are shown whole and never
        // enlarged. Until 1.2.0 a poster was cut to the wide frame and drawn at 2.6 times its size
        struct Frame {
            float w = SHUT, h = H;
            int visible = VISIBLE;
            bool tall = false;
        };

        inline Frame frameFor(float aspect) {
            Frame f;
            if (aspect <= 0) {
                return f;
            }
            f.tall = aspect < 0.9f;
            f.h = f.tall ? TALL_H : H;
            const float w = f.h * (aspect < 0.6f ? 0.6f : aspect);
            f.w = (float) (int) ((w > SHUT ? SHUT : w) + 0.5f);
            f.w = f.w >= SHUT - 4 ? SHUT : f.w;         // 16:9
            f.visible = 1 + (int) ((VISIBLE - 1) * (SHUT + GAP) / (f.w + GAP));
            return f;
        }

        // the picture's own place in the frame: all of it, but for a picture of nearly that shape
        struct Spot {
            float x, y, w, h;
        };

        inline Spot placeIn(const Frame &f, float aspect) {
            const float own = f.w / f.h;
            if (aspect <= 0 || (aspect < own * 1.2f && own < aspect * 1.2f)) {
                return {0, 0, f.w, f.h};
            }
            const float w = aspect < own ? f.h * aspect : f.w, h = aspect < own ? f.h : f.w / aspect;
            return {(float) (int) ((f.w - w) / 2), (float) (int) ((f.h - h) / 2), (float) (int) (w + 0.5f), (float) (int) (h + 0.5f)};
        }
    }

    // the film and series grids, with the categories' drawer
    namespace catalog {
        constexpr int COLUMNS = 7, ROWS = 2;
        constexpr float POSTER_W = 214, POSTER_H = 321, PITCH_X = 233, PITCH_Y = 384, CELL_H = 364;
        constexpr float GRID_Y = 184, GRID_W = 6 * PITCH_X + POSTER_W + 22;   // + the scrollbar's gutter: 1634
        constexpr float GRID_H = PITCH_Y + CELL_H;                            // 748: ends at 932
        // the categories open where the first two columns stand; the posters move two whole columns to the right
        constexpr float DRAWER_SHIFT = 2 * PITCH_X, DRAWER_W = DRAWER_SHIFT - 40, DRAWER_ROW = 58, DRAWER_GAP = 4;
        constexpr int DRAWER_ROWS = 12;
        constexpr float DRAWER_LIST_H = DRAWER_ROWS * (DRAWER_ROW + DRAWER_GAP) - DRAWER_GAP;   // 740: ends at 924, as the posters do
    }

    // the order of a list, under the line that names it
    namespace sorting {
        constexpr float W = 620, X = layout::SAFE_RIGHT - W, Y = catalog::GRID_Y - 10, PAD = 20, TITLE_H = 56, ROW = 60, GAP = 4, CHECK = 58;
        constexpr int MOST = 8;         // rows
    }

    namespace home {
        constexpr float ACC_Y = 152, ACC_H = 408, ACC_OPEN = 754, ACC_SHUT = 272, ACC_GAP = 14;
        constexpr int ACC_VISIBLE = 4;              // whole cards; the fifth looks in at the right
        constexpr float ROWS_Y = 660, ROW_PITCH = 314;
        constexpr int ROW_VISIBLE = 5;
    }

    // the source picker
    namespace picker {
        constexpr float TITLE_Y = 54;
        constexpr float CHIPS_Y = 122, CHIPS_H = 44, CHIP_GAP = 30;
        constexpr float COUNT_RIGHT = 1218, COUNT_Y = 130;
        constexpr float LIST_X = 252, LIST_Y = 196, LIST_W = 990, LIST_H = 764;
        constexpr float PITCH = 84, ROW_H = 80;
        constexpr int ROWS = 9;                     // whole rows on screen
        constexpr float BAR_X = LIST_X + LIST_W + 10, BAR_W = 3;
        // inside a row
        constexpr float SLASH_X = ROW_SLASH_X, RES_X = ROW_TEXT_X, RES_W = 128;
        constexpr float REL_X = 184, REL_W = 336;
        constexpr float AUDIO_X = 536, AUDIO_W = 232;
        constexpr float RIGHT_X = 776, RIGHT_W = 192;
        constexpr float STATE_X = 748, STATE_W = 220;
        constexpr float LINE1_Y = 9, LINE2_Y = 46;
        constexpr float BARE_W = 716;
        // the add-ons beside the list
        constexpr float SPINE_X = layout::SAFE_X, SPINE_W = 146, MARK = 40;
        // the picture and the focused source's details
        constexpr float ART_X = 1270, ART_W = 650, ART_H = 366;
        constexpr float INFO_X = 1310, INFO_W = layout::SAFE_RIGHT - INFO_X;   // 514
        constexpr float TITLE_BOTTOM = 370, META_Y = 376;
        constexpr float PANEL_Y = 424, PANEL_H = 540;
        constexpr float LABEL_W = 132, COLUMN_GAP = 16, FIELD_GAP = 12;
        constexpr float SCROLL_STEP = 60;
        constexpr float PANEL_BAR_X = 1834;
    }
}

#endif // PS4IPTV_UI2_GEOMETRY_H
