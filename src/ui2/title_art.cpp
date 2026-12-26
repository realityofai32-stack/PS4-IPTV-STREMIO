#include <algorithm>

#include "title_art.h"
#include "ui2.h"
#include "../app/app.h"

namespace ui2 {

    namespace {
        // what the title's details say, in memory or learned before. false: nothing is known yet
        bool told(App &app, const std::string &key, std::string &address) {
            const std::string id = key.substr(1);
            if (key[0] == 'm') {
                if (auto info = app.vod().movieInfo(id)) {
                    address = info->backdrop;
                    return true;
                }
            } else if (auto info = app.vod().seriesInfo(id)) {
                address = info->series.backdrop;
                return true;
            }
            return art().find(app.session().profile.id, key, address);
        }

        std::string imdb(App &app, const std::string &key, bool small) {
            return app.session().profile.isAddon() ? imdbPicture(key.substr(1), small) : std::string();
        }

        bool lost(App &app, const std::string &address) {
            for (ImageKind k: {ImageKind::Backdrop, ImageKind::Stage, ImageKind::Wide}) {
                if (app.images().failed(k, address)) {
                    return true;
                }
            }
            return false;
        }
    }

    std::string artOf(App &app, const std::string &key, bool small) {
        if (key.size() < 2) {
            return "";
        }
        small = small || connection::rulesOf(app.settings().get().connection).small;
        // the same address on every page, from the first moment: a title never changes its picture
        const std::string known = imdb(app, key, small);
        if (!known.empty() && !lost(app, known)) {
            return known;
        }
        std::string address;
        told(app, key, address);
        return address.empty() ? address : sizedPicture(address, small);
    }

    void DetailAsker::rest(const std::string &key, double now, double seconds) {
        if (key != waiting || due > 0) {
            waiting = key;
            // where details take long the focus has to stay a little before it costs the connection that much
            due = now + seconds + (app.vod().detailSeconds() > QUICK ? 0.9 : 0);
        }
    }

    void DetailAsker::pictures(const std::vector<std::string> &keys) {
        later.clear();
        for (const std::string &k: keys) {
            std::string address;
            if (k.size() > 1 && imdb(app, k, true).empty() && app.vod().detailError(k).empty() && !told(app, k, address)
                && later.size() < LATER_MOST) {
                later.push_back(k);
            }
        }
    }

    bool DetailAsker::coming(const std::string &key) const {
        std::string address;
        return key.size() > 1 && allowed() && !told(app, key, address)
               && (std::find(later.begin(), later.end(), key) != later.end()
                   || app.vod().asking(key));
    }

    bool DetailAsker::allowed() const { return !app.session().offline && app.settings().get().loadImages; }

    void DetailAsker::ask(const std::string &key) {
        const std::string id = key.substr(1);
        if ((key[0] == 'm' ? app.vod().movieInfo(id) != nullptr : app.vod().seriesInfo(id) != nullptr) || !app.vod().detailError(key).empty()) {
            return;     // known, or it failed: not again by itself
        }
        if (key[0] == 'm') {
            app.vod().requestMovieInfo(app.session().profile, id, true);
        } else {
            app.vod().requestSeriesInfo(app.session().profile, id, false, true);
        }
    }

    void DetailAsker::tick(double now) {
        if (due > 0 && now >= due) {
            due = 0;
            std::string address;
            if (waiting.size() > 1 && allowed()
                && (text || (imdb(app, waiting, false).empty() && !art().find(app.session().profile.id, waiting, address)))) {
                ask(waiting);
            }
        }
        // one after the other, never beside another, and only where a title's details come quickly: ten seconds and half
        // a megabyte for a picture nobody asked for is the viewer's connection taken away
        if (!later.empty() && allowed() && now >= next && !app.vod().glancing() && app.vod().detailSeconds() <= QUICK) {
            const std::string key = later.front();
            later.pop_front();
            next = now + every;
            ask(key);
        }
    }
}
