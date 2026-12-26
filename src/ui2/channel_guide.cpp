#include "channel_guide.h"
#include "../app/app.h"
#include "../i18n/i18n.h"
#include "../platform/clock.h"

using namespace c2d;
using i18n::tr;

namespace ui2 {

    namespace L = live;

    namespace {
        epg::Source sourceOf(App &app, const iptv::LiveChannel &c) {
            return epg::sourceFor(app.session().profile.type, c, !app.session().live.guideUrls.empty());
        }

        bool asking = false;        // main thread only
    }

    std::string onAir(App &app, const iptv::LiveChannel &c) {
        if (sourceOf(app, c) == epg::Source::None) {
            return "";
        }
        const epg::Cache::Entry &e = app.session().guide.get(c.id);
        if (e.state != epg::Cache::State::Ready) {
            return "";
        }
        const epg::NowNext nn = epg::nowNext(e.programmes, clockx::unixNow());
        return nn.now >= 0 ? e.programmes[(size_t) nn.now].title : "";
    }

    // as the live player's guide panel asks (screens/player_screen.cpp requestGuide)
    void askGuide(App &app, const iptv::LiveChannel &c) {
        const epg::Source source = sourceOf(app, c);
        epg::Cache &cache = app.session().guide;
        const int64_t now = clockx::unixNow();
        if (asking || source == epg::Source::None || !cache.due(c.id, now)) {
            return;
        }
        const bool offline = app.session().offline;
        if (offline && source != epg::Source::Xmltv) {
            cache.failed(c.id, now);
            return;
        }
        cache.loading(c.id, now);
        asking = true;
        App *a = &app;
        const unsigned serial = app.session().serial;
        const std::string id = c.id;
        app.sources().loadGuide(app.session().profile, app.session().live, c, offline, [a, serial, id](sources::GuideOutcome &o) {
            asking = false;
            if (a->session().serial != serial) {
                return;   // another source meanwhile
            }
            const int64_t t = clockx::unixNow();
            if (o.ok) {
                a->session().guide.store(id, std::move(o.programmes), t);
            } else {
                a->session().guide.failed(id, t);
            }
        });
    }

    ChannelPane::ChannelPane(C2DObject *parent, App &a)
            : RectangleShape(FloatRect(L::STAGE_X, L::Y, L::STAGE_W, L::STAGE_H + 400)), app(a) {
        setFillColor(theme::none());
        const float w = L::STAGE_W, y = L::INFO_Y - L::Y;
        stage = new Identity(this, FloatRect(0, 0, w, L::STAGE_H));
        who = ui::label(this, "", theme::LABEL, 0, y, ui::Weight::Regular, theme::textSecondary());
        who->setMaxWidth(w);
        title = ui::label(this, "", theme::HEADING, 0, y + 34, ui::Weight::SemiBold, theme::textStrong());
        left = ui::label(this, "", theme::LABEL, 0, y + 42, ui::Weight::Regular, theme::textSecondary());
        left->setAlign(ui::Align::Right, w);
        bar = line(this, 0, y + 90, w);
        about = ui::label(this, "", theme::LABEL, 0, y + 112, ui::Weight::Regular, theme::textSecondary());
        about->setMaxWidth(w);
        about->setMaxLines(3);
        for (Next &n: next) {
            n.time = ui::label(this, "", theme::LABEL, 0, 0, ui::Weight::Regular, theme::textMuted());
            n.title = ui::label(this, "", theme::BODY, 96, 0);
            n.title->setMaxWidth(w - 96);
        }
        parent->add(this);
        show(this, false);
    }

    void ChannelPane::set(const iptv::LiveChannel *c, const std::string &g) {
        shown = c != nullptr;
        show(this, shown);
        if (c != nullptr) {
            channel = *c;
            group = g;
            refresh(app.now());
        }
    }

    bool ChannelPane::tick(double now) {
        if (!shown || (now - last < 15 && app.session().guide.get(channel.id).state == state)) {
            return false;
        }
        refresh(now);
        return true;
    }

    void ChannelPane::refresh(double now) {
        last = now;
        if (!shown) {
            return;
        }
        stage->set(channel.name, app.images().get(ImageKind::Logo, channel.icon));
        std::string line = channel.name;
        for (const std::string &part: {group, channel.num > 0 ? std::to_string(channel.num) : std::string()}) {
            line += part.empty() ? "" : "  \xC2\xB7  " + part;
        }
        who->setText(line);
        const bool none = sourceOf(app, channel) == epg::Source::None;
        const epg::Cache::Entry &e = app.session().guide.get(channel.id);
        state = e.state;
        const int64_t t = clockx::unixNow();
        epg::NowNext nn;
        if (!none && e.state == epg::Cache::State::Ready) {
            nn = epg::nowNext(e.programmes, t);
        }
        const bool any = nn.now >= 0 || nn.next >= 0;
        const epg::Programme *p = nn.now >= 0 ? &e.programmes[(size_t) nn.now] : nullptr;
        left->setText(p ? tr("live.minutes_left", {std::to_string(epg::minutesLeft(*p, t))}) : "");
        title->setMaxWidth(p ? L::STAGE_W - left->width() - 30 : L::STAGE_W);
        // waiting for the answer says nothing: it comes within a moment, or the line below says why not
        title->setText(p ? p->title : any || (!none && (e.state == epg::Cache::State::Missing || e.state == epg::Cache::State::Loading)) ? ""
                       : tr(!none && e.state == epg::Cache::State::Failed ? "live.program_failed" : "live.no_program"));
        title->setCharSize(p ? theme::HEADING : theme::BODY);
        title->setColor(p ? theme::textStrong() : theme::textMuted());
        show(bar, p != nullptr);
        if (p) {
            bar->setFraction((float) epg::progress(*p, t));
        }
        about->setText(p ? p->description : "");
        float y = L::INFO_Y - L::Y + (p ? 112 : 34) + (p && !p->description.empty() ? about->height() + 22 : 0);
        for (int i = 0; i < 2; i++) {
            const bool there = nn.next >= 0 && nn.next + i < (int) e.programmes.size();
            show(next[i].time, there);
            show(next[i].title, there);
            if (there) {
                const epg::Programme &q = e.programmes[(size_t) (nn.next + i)];
                next[i].time->setText(clockx::localTimeOf(q.start));
                next[i].time->setPosition(0, y + 4);
                next[i].title->setText(q.title);
                next[i].title->setPosition(96, y);
                y += 42;
            }
        }
    }
}
