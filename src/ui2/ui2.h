// V7's interface (V7 Final r2, approved 2026-12-22; the interface of versions up to 1.1.1 is gone since 2026-12-23): what
// its pages share. The pages that came with it are in src/ui2, the others in src/screens.

#ifndef PS4IPTV_UI2_UI2_H
#define PS4IPTV_UI2_UI2_H

#include <functional>
#include <memory>
#include <string>

#include "cross2d/c2d.h"
#include "art_book.h"
#include "deferred_free.h"
#include "home_list.h"

class App;
class Screen;

namespace screens {
    enum class Section;
}

namespace ui2 {

    class PageHeader;

    // addresses of landscape pictures (art_book.h); saveArt writes them when something was learned
    ArtBook &art();

    // the pictures Home showed last (home_list.h)
    HomeList &homeList();

    // writes both when something changed
    void saveArt();

    // the loading screen: Home's pictures of this source, ready before Home is there
    void wantHome(App &app, const std::string &source);

    // at the start: the landscape pictures' addresses learned before
    void load(const std::string &dataDir);

    // ------------------------------------------------------------------ the page header
    // V7's mark, the page's name, on the right the active source and the clock
    // `title` "" : the section's own name
    PageHeader *pageHeader(c2d::C2DObject *parent, screens::Section section, const std::string &title);

    // the source's name in every header built from now on ("" = none)
    const std::string &sourceName();

    void setSourceName(const std::string &name);

    // every header on screen shows this time
    void setClocks(const std::string &time);

    // a destination's name in the side menu and as the page's title
    std::string sectionName(screens::Section section);

    // ------------------------------------------------------------------ pictures no longer shown (deferred_free.h)
    DeferredFree &pictures();

    void picturesAtOnce();      // the app ends: what waits is given back now, and what comes later at once

    // the image cache's textures (images/image_loader.cpp): they go in batches
    std::shared_ptr<c2d::Texture> texture(c2d::Texture *texture, int64_t bytes);

    // ------------------------------------------------------------------ glyphs
    // The glyphs the new pages use, rasterised a few at a time while the loading screen shows: a page opened for the
    // first time then has its letters ready. At most `seconds` of work per call; true: all are there.
    bool prepareGlyphs(double seconds);

    // drops what prepareGlyphs() has left to do and starts anew (the language changed)
    void restartGlyphs();
}

#endif // PS4IPTV_UI2_UI2_H
