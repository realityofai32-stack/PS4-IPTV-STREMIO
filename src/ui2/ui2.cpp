#include <algorithm>
#include <set>
#include <vector>

#include "ui2.h"
#include "../images/picture_hosts.h"
#include "geometry.h"
#include "parts.h"
#include "../app/app.h"
#include "../core/utf8.h"
#include "../i18n/i18n.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../screens/common.h"
#include "../ui/components.h"
#include "../ui/widgets.h"

using namespace c2d;

namespace ui2 {

    namespace {
        std::string &nameOfSource() {
            static std::string name;
            return name;
        }

        bool batches = true;

        const char *const PICTURES = "ui2-art.txt", *const HOME = "ui2-home.txt";   // i18n-exempt: file names

        std::string &folder() {
            static std::string dir;
            return dir;
        }
    }

    void load(const std::string &dataDir) {
        folder() = dataDir;
        std::string known;
        if (fs::readFile(fs::join(dataDir, PICTURES), known, 512 * 1024, nullptr)) {
            art().read(known);
        }
        if (fs::readFile(fs::join(dataDir, HOME), known, 512 * 1024, nullptr)) {
            homeList().read(known);
        }
    }

    ArtBook &art() {
        static ArtBook book;
        return book;
    }

    HomeList &homeList() {
        static HomeList list;
        return list;
    }

    void saveArt() {
        if (art().dirty() && !folder().empty()) {
            art().saved();   // tried once per change: a full disk is not asked again and again
            fs::writeFileAtomic(fs::join(folder(), PICTURES), art().text());
        }
        if (homeList().dirty() && !folder().empty()) {
            homeList().saved();
            fs::writeFileAtomic(fs::join(folder(), HOME), homeList().text());
        }
    }

    void wantHome(App &app, const std::string &source) {
        for (const HistoryEntry &h: app.library().history()) {      // no list is read yet
            if (h.type != iptv::ContentType::Live) {
                images::standins().note(h.icon, h.type == iptv::ContentType::Series ? h.seriesId : h.id);
            }
        }
        std::vector<ImageRequest> req;
        if (app.settings().get().loadImages) {
            for (const HomeList::Picture &p: homeList().of(source)) {
                const ImageKind kind = p.first == HomeList::Kind::Stage ? ImageKind::Stage : p.first == HomeList::Kind::Card ? ImageKind::PosterCard
                                       : p.first == HomeList::Kind::Wide ? ImageKind::Wide : p.first == HomeList::Kind::Small ? ImageKind::PosterSmall
                                       : ImageKind::Logo;
                req.push_back({kind, p.second});
            }
        }
        app.images().want(req);
    }

    const std::string &sourceName() { return nameOfSource(); }

    void setSourceName(const std::string &name) { nameOfSource() = name; }

    void setClocks(const std::string &time) {
        for (PageHeader *h: PageHeader::all()) {
            h->setClock(time);
        }
    }

    std::string sectionName(screens::Section s) {
        using screens::Section;
        switch (s) {
            case Section::Search:
                return i18n::tr("home.search");
            case Section::Favorites:
                return i18n::tr("home.favorites");
            case Section::Downloads:
                return i18n::tr("home.downloads");
            case Section::Settings:
                return i18n::tr("home.settings");
            case Section::Source:
                return i18n::tr("connect.profiles");
            default:
                return screens::sectionEntry(s).text;
        }
    }

    PageHeader *pageHeader(C2DObject *parent, screens::Section section, const std::string &title) {
        return new PageHeader(parent, title.empty() ? sectionName(section) : title, section);
    }

    DeferredFree &pictures() {
        static DeferredFree d;
        return d;
    }

    void picturesAtOnce() {
        batches = false;
        pictures().flush();
    }

    std::shared_ptr<Texture> texture(Texture *t, int64_t bytes) {
        return std::shared_ptr<Texture>(t, [bytes](Texture *gone) {
            if (batches) {
                pictures().add(bytes, [gone] { delete gone; });
            } else {
                delete gone;
            }
        });
    }

    namespace {
        std::vector<char32_t> letters;
        size_t nextGlyph = 0;
        bool started = false;
        i18n::Language lettersOf = i18n::Language::English;

        struct Face {
            ui::Weight weight;
            unsigned size;
        };

        const Face FACES[] = {{ui::Weight::SemiBold, theme::BODY}, {ui::Weight::Regular, theme::LABEL},
                              {ui::Weight::Regular, theme::CAPTION}, {ui::Weight::SemiBold, theme::CAPTION},
                              {ui::Weight::SemiBold, theme::HEADING}, {ui::Weight::SemiBold, theme::TITLE},
                              {ui::Weight::Title, theme::TITLE}};
        const size_t FACE_COUNT = sizeof(FACES) / sizeof(FACES[0]);
    }

    void restartGlyphs() {
        std::set<char32_t> all;
        for (char32_t c = 32; c < 127; c++) {
            all.insert(c);
        }
        // the menu language's own letters: those of its texts (Cyrillic, umlauts, Turkish...), not whole alphabets
        for (const i18n::Entry &e: i18n::table(i18n::language())) {
            for (char32_t c: utf8::decode(e.text)) {
                if (c >= 32) {
                    all.insert(c);
                }
            }
        }
        for (char32_t c: utf8::decode("\xC2\xB7\xE2\x80\xA6\xE2\x89\x88\xC3\x97")) {   // · … ≈ ×
            all.insert(c);
        }
        letters.assign(all.begin(), all.end());
        nextGlyph = 0;
        started = true;
        lettersOf = i18n::language();
    }

    bool prepareGlyphs(double seconds) {
        if (ui::font(ui::Weight::Regular) == nullptr) {
            return false;   // the splash's first pictures come before the fonts
        }
        if (!started || lettersOf != i18n::language()) {
            restartGlyphs();
        }
        const double until = clockx::monotonic() + seconds;
        while (nextGlyph < letters.size() * FACE_COUNT) {
            const Face &f = FACES[nextGlyph / letters.size()];
            ui::prepareGlyph(f.weight, f.size, letters[nextGlyph % letters.size()]);
            nextGlyph++;
            if (clockx::monotonic() >= until) {
                break;
            }
        }
        return nextGlyph >= letters.size() * FACE_COUNT;
    }
}
