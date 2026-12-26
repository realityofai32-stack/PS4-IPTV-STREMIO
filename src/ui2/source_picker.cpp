// Where a title can play from, as a page of its own (V7 Final r2):
//
//   Choose a source                                          1 / 24      [the title's picture]
//   [L2] All 24   4K 6   1080p 12   720p and lower 4 [R2]
//   [A]  8   / 4K    WEB-DL [Best 4K]     DD+ 5.1 Atmos       14 GB      Title
//   Atlas            HEVC · 10-bit · HDR10  (audio) TR EN   (v) answered  2024 · Drama
//          ------------------------------------------------------
//   [O] 16     1080p  ...                                                Server    ...
//   Orion                                                                Cache     ...
//
// The rules (owner's decisions of 1.1.0): the account's order of the add-ons and every add-on's own order
// (streamchoice::order; nothing sorted, merged or filtered by language), no "Automatic" row, "Recommended for PS4" /
// "Best 4K" only mark rows. Every stream can be picked, one that states no resolution too (unknown is not unavailable).
// The stream that played last is focused first and the viewer's focus is kept while add-ons answer; the focused row keeps
// its place on screen when rows come in above it. At most 2 x CHECKS small requests one after the other and only while the
// page is open, subtitle add-ons asked once. L1 / R1: the previous / next add-on, L2 / R2: the quality.
//
// The details beside the list name every field with where it comes from (Measured / Checked / Stated / Estimated); a field
// nothing states says "Not stated" (sourceinfo::detailsOf). Nothing is invented; no text claims that subtitles are in sync.
//
// The add-ons answer one by one: with a screens::SourceFeed the page lists every later answer while it is open. Closed
// before the last one it stops listening and the owner's request goes on (the details page keeps the list; the player
// plays from it). Download mode (showDownloadSourceSheet): torrents and direct links to a file only; the viewer picks the very stream the download
// keeps.
//
// Drawing: only the rows on screen exist (one of them is written anew per row scrolled), what a stream says is worked
// out once and kept until something about it changes, and the page covers the one below it completely.

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

#include "geometry.h"
#include "motion.h"
#include "picker_model.h"
#include "shapes.h"
#include "source_line.h"
#include "title_art.h"
#include "ui2.h"
#include "../app/app.h"
#include "../app/source_filter.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../screens/common.h"
#include "../player/tracks.h"
#include "../ui/components.h"
#include "../ui/widgets.h"

using namespace c2d;
using i18n::tr;

namespace {

    namespace P = ui2::picker;
    using sourcefilter::Quality;

    const size_t CHECKS = 6;
    const int SLOTS = P::ROWS + 2;                  // rows that exist: those on screen and the one coming in
    const int QUALITIES = (int) Quality::COUNT;
    const float ENTER = 56;                         // the list comes in from this far
    const char *const DOT = " \xC2\xB7 ";

    Color toneColor(ui2::Tone t) {
        switch (t) {
            case ui2::Tone::Bad:
                return theme::danger();
            case ui2::Tone::Warning:
                return theme::warning();
            case ui2::Tone::Primary:
                return theme::textPrimary();
            case ui2::Tone::Secondary:
                return theme::textSecondary();
            default:
                return theme::textMuted();
        }
    }

    ui::Pict pictOf(ui2::StateIcon i) {
        switch (i) {
            case ui2::StateIcon::Alert:
                return ui::Pict::Alert;
            case ui2::StateIcon::Download:
                return ui::Pict::Download;
            case ui2::StateIcon::Peers:
                return ui::Pict::Peers;
            case ui2::StateIcon::Check:
                return ui::Pict::Check;
            case ui2::StateIcon::Bolt:
                return ui::Pict::Bolt;
            case ui2::StateIcon::Ask:
                return ui::Pict::Ask;
            case ui2::StateIcon::Link:
                return ui::Pict::Link;
            default:
                return ui::Pict::None;
        }
    }

    void show(C2DObject *o, bool on) { o->setVisibility(on ? Visibility::Visible : Visibility::Hidden); }

    // a line of text whose middle is the middle of a box of height h at y
    float lineIn(unsigned size, float y, float h) { return y + ui::Label::centerOffset(size, h); }

    // ------------------------------------------------------------------ one stream
    class Row : public RectangleShape {
    public:
        Row() : RectangleShape(FloatRect(0, 0, P::LIST_W, P::ROW_H)) {
            setFillColor(theme::none());
            const float l1 = lineIn(theme::BODY, P::LINE1_Y, 36), l2 = lineIn(theme::LABEL, P::LINE2_Y, 30);
            const float small = lineIn(theme::CAPTION, P::LINE2_Y, 30);
            divider = ui::box(this, FloatRect(P::SPINE_X - P::LIST_X, -2, P::LIST_W - P::SPINE_X + P::LIST_X, 1),
                              theme::surfaceElevated(), 0);
            resolution = ui::label(this, "", theme::HEADING, P::RES_X, lineIn(theme::HEADING, 0, P::ROW_H), ui::Weight::SemiBold);
            resolution->setMaxWidth(P::RES_W);
            head = ui::label(this, "", theme::BODY, P::REL_X, l1, ui::Weight::SemiBold);
            tag = ui::box(this, FloatRect(0, P::LINE1_Y + 3, 10, 30), theme::surfaceElevated(), 3);
            tagText = ui::label(tag, "", theme::CAPTION, 10, lineIn(theme::CAPTION, 0, 30), ui::Weight::SemiBold);
            second = ui::label(this, "", theme::LABEL, P::REL_X, l2, ui::Weight::Regular, theme::textSecondary());
            audio = ui::label(this, "", theme::LABEL, P::AUDIO_X, lineIn(theme::LABEL, P::LINE1_Y, 36));
            audio->setMaxWidth(P::AUDIO_W);
            for (int k = 0; k < 2; k++) {
                Codes &c = codes[k];
                c.icon = new ui::Pictogram(k == 0 ? ui::Pict::Audio : ui::Pict::Subtitles, 20, theme::textMuted());
                c.icon->setPosition(0, P::LINE2_Y + 5);
                add(c.icon);
                c.own = ui::label(this, "", theme::CAPTION, 0, small, ui::Weight::SemiBold, theme::textStrong());
                c.rest = ui::label(this, "", theme::CAPTION, 0, small, ui::Weight::Regular, theme::textSecondary());
            }
            size = ui::label(this, "", theme::BODY, 0, l1, ui::Weight::SemiBold);
            size->setAlign(ui::Align::Right, P::RIGHT_X + P::RIGHT_W);
            state = ui::label(this, "", theme::CAPTION, 0, small);
        }

        void bind(const ui2::SourceLine &s, bool focused, bool newAddon) {
            const Color main = s.unusable ? theme::textMuted() : focused ? theme::textStrong() : theme::textPrimary();
            show(divider, newAddon);
            show(resolution, !s.bare);
            show(audio, !s.bare);
            // the tag beside the first words; those give way
            const float x = s.bare ? P::RES_X : P::REL_X;
            float room = s.bare ? P::BARE_W : P::REL_W;
            show(tag, s.tag != ui2::Tag::None);
            if (s.tag != ui2::Tag::None) {
                const bool mine = s.tag == ui2::Tag::Playing || s.tag == ui2::Tag::LastUsed;
                tagText->setMaxWidth(0);
                tagText->setText(tr(s.tag == ui2::Tag::Playing ? "player.playing" : s.tag == ui2::Tag::LastUsed ? "ui2.picker.last"
                                    : s.tag == ui2::Tag::Recommended ? "source.recommended" : "ui2.picker.best_4k"));
                tagText->setColor(mine ? theme::textOnLight() : theme::textPrimary());
                tag->setFillColor(mine ? theme::plate() : theme::switchOff());
                head->setMaxWidth(0);
                head->setText(s.bare ? s.name : s.release);
                const float least = head->getText().empty() ? 0 : std::min(head->width(), s.bare ? 300.0f : 130.0f) + 14;
                tagText->setMaxWidth(room - least - 20);
                const float w = std::ceil(tagText->width()) + 20;
                tag->setSize(w, 30);
                room -= w + 14;
            }
            head->setMaxWidth(room);
            head->setPosition(x, head->getPosition().y);
            head->setText(s.bare ? s.name : s.release);
            head->setColor(main);
            tag->setPosition(std::round(x + (head->getText().empty() ? 0 : head->width() + 14)), tag->getPosition().y);
            resolution->setText(s.resolution);
            resolution->setColor(main);
            second->setMaxWidth(s.bare ? P::STATE_X - P::RES_X - 16 : P::REL_W);
            second->setPosition(x, second->getPosition().y);
            second->setText(s.bare ? s.note : s.format);
            second->setColor(s.bare && !focused ? theme::textMuted() : theme::textSecondary());
            audio->setText(s.audio);
            audio->setColor(s.unusable ? theme::textMuted() : focused ? theme::textStrong() : theme::textSecondary());
            float cx = P::AUDIO_X, taken = s.bare ? P::STATE_X - 16 : P::AUDIO_X - 16;
            for (int k = 0; k < 2; k++) {
                const ui2::LanguageLine &l = k == 0 ? s.audioLanguages : s.subtitleLanguages;
                Codes &c = codes[k];
                const bool on = !s.bare && !l.empty();
                show(c.icon, on);
                show(c.own, on);
                show(c.rest, on);
                if (!on) {
                    continue;
                }
                c.icon->setPosition(cx, c.icon->getPosition().y);
                cx += 27;
                c.own->setText(l.own);
                c.rest->setText(l.rest);
                c.own->setPosition(cx, c.own->getPosition().y);
                cx += l.own.empty() ? 0 : std::ceil(c.own->width()) + 6;
                c.rest->setPosition(cx, c.rest->getPosition().y);
                cx += (l.rest.empty() ? 0 : std::ceil(c.rest->width())) + 14;
                taken = cx;
            }
            size->setText(s.size);
            size->setColor(main);
            const Color sc = s.state.tone == ui2::Tone::Muted && focused ? theme::textSecondary() : toneColor(s.state.tone);
            const ui::Pict kind = pictOf(s.state.icon);
            if (stateIcon == nullptr || stateIcon->kind() != kind) {
                if (stateIcon != nullptr) {
                    remove(stateIcon);
                    delete stateIcon;
                }
                stateIcon = new ui::Pictogram(kind, 20, sc);
                add(stateIcon);
            }
            stateIcon->setColor(sc);
            state->setMaxWidth(P::STATE_X + P::STATE_W - 28 - std::min(taken, P::STATE_X));
            state->setText(s.state.text);
            state->setColor(sc);
            const float sx = std::round(P::STATE_X + P::STATE_W - state->width());
            state->setPosition(sx, state->getPosition().y);
            stateIcon->setPosition(sx - 28, P::LINE2_Y + 5);
        }

    private:
        struct Codes {
            ui::Pictogram *icon;
            ui::Label *own, *rest;
        };

        RectangleShape *divider, *tag;
        ui::Label *resolution, *head, *tagText, *second, *audio, *size, *state;
        Codes codes[2];
        ui::Pictogram *stateIcon = nullptr;
    };

    // ------------------------------------------------------------------ an add-on beside its streams
    class AddonMark : public RectangleShape {
    public:
        AddonMark() : RectangleShape(FloatRect(0, 0, P::SPINE_W, P::PITCH)) {
            setFillColor(theme::none());
            tile = ui::box(this, FloatRect(0, 12, P::MARK, P::MARK), theme::surfaceElevated(), theme::corner());
            letter = ui::label(tile, "", theme::LABEL, 0, lineIn(theme::LABEL, 0, P::MARK), ui::Weight::SemiBold);
            letter->setAlign(ui::Align::Center, P::MARK);
            number = ui::label(this, "", theme::CAPTION, 50, lineIn(theme::CAPTION, 12, P::MARK), ui::Weight::Regular,
                               theme::textMuted());
            text = ui::label(this, "", theme::CAPTION, 0, 58, ui::Weight::SemiBold);
        }

        void set(const std::string &name, int count) {
            letter->setText(ui2::addonMark(name));
            number->setText(std::to_string(count));
            text->setText(name);
            looks = -1;
        }

        // current: the focused stream is this add-on's; tall: more than one of its rows is on screen (room for the name
        // under the mark)
        void look(bool current, bool tall) {
            const int now = (current ? 1 : 0) + (tall ? 2 : 0);
            if (now == looks) {
                return;
            }
            looks = now;
            tile->setFillColor(current ? theme::plate() : theme::surfaceElevated());
            letter->setColor(current ? theme::textOnLight() : theme::textSecondary());
            text->setColor(current ? theme::textStrong() : theme::textSecondary());
            show(number, tall);
            text->setMaxLines(tall ? 3 : 2);
            text->setMaxWidth(tall ? P::SPINE_W - 4 : P::SPINE_W - 54);
            text->setPosition(tall ? 0 : 50, tall ? 58 : 6);
        }

    private:
        RectangleShape *tile;
        ui::Label *letter, *number, *text;
        int looks = -1;
    };

    // ------------------------------------------------------------------ the page
    class SourcePicker : public Screen {
    public:
        SourcePicker(App &a, const std::string &title, std::string id, const StremioService::StreamsUpdate &u, double runtimeSeconds,
                     std::function<void(const std::string &, const std::string &)> pick, std::string playingKey, bool downloadMode,
                     std::shared_ptr<screens::SourceFeed> sourceFeed, std::function<void()> cancelled)
                : Screen(a, true), itemId(std::move(id)), titleText(title), runtime(runtimeSeconds), onPick(std::move(pick)),
                  onCancel(std::move(cancelled)), playing(std::move(playingKey)), download(downloadMode),
                  // the servers are asked about the first streams wherever nothing plays yet (not beside a playing one)
                  probe(!downloadMode && (playing.empty() || onCancel != nullptr)), feed(std::move(sourceFeed)) {
            options = usable(u);
            searching = feed != nullptr && !u.done;
            known = context();
            order = streamchoice::order(options, known);
            marks = sourceinfo::badges(options, order, &known);
            LOG_I("sources", "picker: %zu streams%s", options.size(), download ? ", download" : "");   // i18n-exempt
            build();
            const streamchoice::Remembered *picked = app.streamPrefs().item(itemId);
            for (size_t i = 0; i < order.size() && !download; i++) {
                const sources::StreamOption &o = options[order[i]];
                // the stream this title continues from (picked and played here), or the one that plays now
                const bool isCurrent = playing.empty() ? picked != nullptr && o.addonId == picked->addon
                                                         && streamchoice::keyOf(o) == picked->key
                                                       : streamchoice::pickKey(o) == playing;
                if (isCurrent) {
                    currentKey = streamchoice::pickKey(o);
                    break;
                }
            }
            workOutFacts();
            refreshView();
            place(std::max(0, current));
            refreshArt();
            askTitleSubtitles();
            checkNext();
            if (feed) {
                feedId = feed->listen([this](const StremioService::StreamsUpdate &next) { takeUpdate(next); });
            }
            enter.snap(ENTER);
            enter.go(0, app.now(), ui2::PANEL, ui::smoothScrolling());
            placed = true;
            layout();
            moving = !enter.settled(app.now());
        }

        ~SourcePicker() override {
            if (feed) {
                feed->stop(feedId);   // closed while add-ons may still answer: nothing reaches it any more
            }
            token.cancel();
            subtitlesToken.cancel();
        }

        const char *name() const override { return "source-sheet"; }

        bool coversBelow() const override { return true; }

        Arrival arrival() const override { return Arrival::Page; }

        bool animating() const override { return moving; }

        void onEnter() override { refreshArt(); }

        void onResume() override { refreshArt(); }

        void onInputDeviceChanged() override { buildCaps(); layoutChips(); }

        void tick(double now) override {
            const double dt = last < 0 ? 0 : now - last;
            if (app.images().generation() != imageGen) {
                refreshArt();
            }
            if (panelDue && last >= 0) {
                panelDue = false;
                refreshPanel();
                refreshFocusMarks();
                redraw();
            }
            const bool was = moving;
            if (ui::smoothScrolling()) {
                top.step((float) first, dt);
                plateAt.step((float) row, dt, ui2::Follow::FOCUS);
                panelAt.step(panelScroll / P::SCROLL_STEP, dt);
            } else {
                top.snap((float) first);
                plateAt.snap((float) row);
                panelAt.snap(panelScroll / P::SCROLL_STEP);
            }
            last = now;
            moving = !top.settled((float) first) || !plateAt.settled((float) row)
                     || !panelAt.settled(panelScroll / P::SCROLL_STEP) || !enter.settled(now);
            if (moving || was) {
                layout();
                redraw();
            }
            const double t = clockx::monotonic();
            const bool slides = !lineX.settled(t) || !lineW.settled(t);
            if (slides || sliding) {
                placeUnderline(t);
                ui::keepMoving();
                redraw();
            }
            sliding = slides;
        }

        void handleInput(const InputEvent &e) override {
            const int n = (int) shown.size();
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down: {
                    const int d = e.button == PadButton::Up ? -1 : 1;
                    if (inPanel) {
                        const float to = std::max(0.f, std::min(panelScroll + (float) d * P::SCROLL_STEP, overflow()));
                        panelScroll = to;
                        break;
                    }
                    moved = true;
                    focusRow(row + d);
                    break;
                }
                case PadButton::L1:
                case PadButton::R1:
                    // the add-ons (the account's order): never another order of the rows
                    leavePanel();
                    moved = true;
                    focusRow(ui2::addonStep(groups, row, e.button == PadButton::L1 ? -1 : 1), true);
                    break;
                case PadButton::L2:
                case PadButton::R2: {
                    const Quality to = sourcefilter::step(quality, e.button == PadButton::L2 ? -1 : 1);
                    if (to != quality) {
                        leavePanel();
                        moved = true;
                        setQuality(to);
                    }
                    break;
                }
                case PadButton::Right:
                    if (!e.repeat && !inPanel && n > 0 && overflow() > 0) {
                        inPanel = moved = true;   // the row stays highlighted: the panel is its details
                        refreshFocusMarks();
                    }
                    break;
                case PadButton::Left:
                    if (!e.repeat) {
                        leavePanel();
                    }
                    break;
                case PadButton::Cross: {
                    if (e.repeat || n == 0) {
                        return;
                    }
                    const sources::StreamOption &o = optionAt(row);
                    const std::string key = streamchoice::pickKey(o), url = o.url;
                    auto pick = onPick;
                    app.pop();   // first: the callback opens the player
                    pick(key, url);
                    return;
                }
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    if (inPanel) {
                        leavePanel();
                        break;
                    }
                    if (onCancel) {   // the player's first choice: Back leaves the player too
                        auto cancel = onCancel;
                        app.pop();
                        cancel();
                        return;
                    }
                    app.pop();
                    return;
                default:
                    return;
            }
            if (!moving) {
                last = app.now();   // the movement starts now, not when the last one ended
            }
            moving = true;
            redraw();
        }

    private:
        struct FieldView {
            ui::Label *label, *value;
        };

        struct ChipView {
            ui::Label *name, *count;
        };

        // ------------------------------------------------------------------ building
        void build() {
            // the labels' column: as wide as the longest word of this language's labels (one width for every stream)
            // (they stay the same as long as the language does: measured once)
            static int measuredIn = -1;
            static float measured = 0;
            if (measuredIn == (int) i18n::language()) {
                labelWidth = measured;
            } else for (const char *key: {"source.f.server", "ui2.f.cache", "source.f.delivery", "source.f.picture", "source.f.audio",
                                   "source.f.languages", "source.f.subtitles", "source.f.size", "source.f.bitrate",
                                   "source.f.console", "source.f.provider", "source.f.release", "ui2.f.name", "ui2.f.description"}) {
                std::istringstream words(tr(key));
                for (std::string word; words >> word;) {
                    labelWidth = std::max(labelWidth, std::ceil(ui::textWidth(word, theme::LABEL)) + 1);
                }
            }
            labelWidth = std::min(labelWidth, 190.0f);
            measured = labelWidth;
            measuredIn = (int) i18n::language();
            ui::background(this);
            art = ui::box(this, FloatRect(P::ART_X, 0, P::ART_W, P::ART_H), theme::untinted(), 0);
            ui::groundFade(art, FloatRect(0, 0, std::round(P::ART_W * 0.4f), P::ART_H), ui::Edge::Left);
            ui::groundFade(art, FloatRect(0, std::round(P::ART_H * 0.4f), P::ART_W, P::ART_H - std::round(P::ART_H * 0.4f)), ui::Edge::Bottom);
            show(art, false);

            auto *heading = ui::label(this, tr(download ? "source.download_choose" : "source.choose"), theme::TITLE,
                                      layout::SAFE_X, lineIn(theme::TITLE, P::TITLE_Y, 56), ui::Weight::SemiBold, theme::textStrong());
            heading->setMaxWidth(download ? 640 : P::COUNT_RIGHT - layout::SAFE_X);
            if (download) {
                const float x = layout::SAFE_X + std::ceil(heading->width()) + 40;
                auto *note = ui::label(this, tr("source.download_note"), theme::CAPTION, x, P::TITLE_Y, ui::Weight::Regular,
                                       theme::textMuted());
                note->setMaxWidth(P::COUNT_RIGHT - x);
                note->setMaxLines(2);
                note->setPosition(x, P::TITLE_Y + std::round((56 - note->height()) / 2));
            }
            for (int q = 0; q < QUALITIES; q++) {
                const float y = P::CHIPS_Y;
                chips[q].name = ui::label(this, tr(sourcefilter::qualityKey((Quality) q)), theme::BODY, 0,
                                          lineIn(theme::BODY, y, P::CHIPS_H), ui::Weight::SemiBold);
                chips[q].count = ui::label(this, "", theme::LABEL, 0, lineIn(theme::LABEL, y + 1, P::CHIPS_H));
            }
            underline = ui::box(this, FloatRect(0, P::CHIPS_Y + P::CHIPS_H, 10, 3), theme::accent(), 0);
            buildCaps();
            position = ui::label(this, "", theme::LABEL, 0, lineIn(theme::LABEL, P::COUNT_Y, 30), ui::Weight::Regular,
                                 theme::textSecondary());
            position->setAlign(ui::Align::Right, P::COUNT_RIGHT);

            // the add-ons and the rows in one clipped area
            body = new RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
            body->setFillColor(theme::none());
            add(body);
            clip = new ui::ClipPanel(FloatRect(P::SPINE_X, P::LIST_Y, P::LIST_X + P::LIST_W - P::SPINE_X, P::LIST_H));
            body->add(clip);
            const float inset = P::LIST_X - P::SPINE_X;
            plate = ui::box(clip, FloatRect(inset, 0, P::LIST_W, P::ROW_H), theme::focus(), theme::corner());
            slash = ui2::slash(plate, P::SLASH_X, (P::ROW_H - ui2::SLASH_H) / 2);
            for (int i = 0; i < SLOTS; i++) {
                rowOf[i] = -1;      // the row itself is made when it is first written (layout())
            }
            track = ui::box(body, FloatRect(P::BAR_X, P::LIST_Y, P::BAR_W, P::LIST_H), theme::scrollTrack(), 0);
            thumb = ui::box(track, FloatRect(0, 0, P::BAR_W, 40), theme::scrollThumb(), 0);
            for (int i = 0; i < 6; i++) {   // while no add-on has answered: where the rows will be
                const float k = 1 - 0.15f * (float) i;
                const Color a = theme::background(), b = theme::surfaceElevated();
                auto mix = [k](uint8_t from, uint8_t to) { return (uint8_t) std::lround(from + (to - from) * k); };
                skeleton[i] = ui::box(body, FloatRect(P::LIST_X, P::LIST_Y + (float) i * P::PITCH, P::LIST_W, 72),
                                      Color(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b)), theme::corner());
            }
            emptyTitle = ui::label(body, "", theme::HEADING, layout::SAFE_X, 320, ui::Weight::SemiBold, theme::textStrong());
            emptyTitle->setMaxWidth(1100);
            emptyText = ui::label(body, "", theme::BODY, layout::SAFE_X, 376, ui::Weight::Regular, theme::textSecondary());
            emptyText->setMaxWidth(980);
            emptyText->setMaxLines(3);

            // the title and the focused stream's details
            titleLabel = ui::label(this, "", theme::TITLE, P::INFO_X, 0, ui::Weight::SemiBold, theme::textStrong());
            titleLabel->setMaxWidth(P::INFO_W);
            titleLabel->setMaxLines(2);
            metaLabel = ui::label(this, "", theme::LABEL, P::INFO_X, P::META_Y, ui::Weight::Regular, theme::textSecondary());
            metaLabel->setMaxWidth(P::INFO_W);
            panel = new ui::ClipPanel(FloatRect(P::INFO_X, P::PANEL_Y, P::INFO_W, P::PANEL_H));
            add(panel);
            details = new RectangleShape(FloatRect(0, 0, P::INFO_W, P::PANEL_H));
            details->setFillColor(theme::none());
            panel->add(details);
            recommendation = ui::label(details, "", theme::LABEL, 0, 0, ui::Weight::SemiBold, theme::accentText());
            recommendation->setMaxWidth(P::INFO_W);
            panelTrack = ui::box(this, FloatRect(P::PANEL_BAR_X, P::PANEL_Y, P::BAR_W, P::PANEL_H), theme::scrollTrack(), 0);
            panelThumb = ui::box(panelTrack, FloatRect(0, 0, P::BAR_W, 40), theme::scrollThumb(), 0);
            panelMark = ui2::slash(this, P::INFO_X - 26, P::PANEL_Y + 2);
            show(panelMark, false);

            hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setPosition(layout::SAFE_X, ui2::hints::Y);
            add(hints);
        }

        // [L2] and [R2] (their keys on a keyboard) around the quality classes
        void buildCaps() {
            const actions::Binding &b = actions::binding(A::Page);
            const bool keys = actions::tracker().active() == actions::Device::Keyboard;
            for (int i = 0; i < 2; i++) {
                if (caps[i] != nullptr) {
                    remove(caps[i]);
                    delete caps[i];
                }
                caps[i] = keys ? (RectangleShape *) new ui::KeyCap(actions::keyLabel(b.keys[i]), 30)
                               : new ui::ButtonGlyph(i == 0 ? ui::Glyph::L2 : ui::Glyph::R2, 30);
                add(caps[i]);
            }
        }

        // ------------------------------------------------------------------ the streams
        streamchoice::Context context() {
            streamchoice::Context c = screens::sourceContext(app, runtime, itemId);
            c.checks = &checks;
            c.titleSubtitles = titleSubsKnown ? &titleSubs : nullptr;
            return c;
        }

        std::vector<sources::StreamOption> usable(const StremioService::StreamsUpdate &u) const {
            std::vector<sources::StreamOption> out;
            for (const auto &o: u.options) {
                if (!download || screens::downloadable(o)) {
                    out.push_back(o);
                }
            }
            return out;
        }

        const sources::StreamOption &optionAt(int at) const { return options[order[shown[(size_t) at]]]; }

        std::string subtitleLanguage() { return tracks::normalizeLanguage(known.subtitleLanguage); }

        void workOutFacts() {
            facts.clear();
            for (size_t p: order) {
                facts.push_back(sourcefilter::factsOf(options[p], known));
            }
            lines.clear();
            lines.resize(options.size());
        }

        const ui2::SourceLine &lineAt(int at) {
            const size_t rank = shown[(size_t) at], i = order[rank];
            if (lines[i] == nullptr) {
                const bool mine = !currentKey.empty() && streamchoice::pickKey(options[i]) == currentKey;
                lines[i].reset(new ui2::SourceLine(ui2::sourceLine(
                        options[i], known, screens::measuredStream(app, itemId, options[i]),
                        rank < marks.size() ? marks[rank] : sourceinfo::Badge::None, mine && !playing.empty(), mine)));
            }
            return *lines[i];
        }

        // another add-on answered while the page is open
        void takeUpdate(const StremioService::StreamsUpdate &u) {
            std::vector<sources::StreamOption> next = usable(u);
            const size_t before = options.size();
            const bool wasSearching = searching;
            searching = !u.done;
            if (next.size() == before && searching == wasSearching) {
                return;   // an add-on that added nothing
            }
            reorder([this, &next]() { options = std::move(next); });
            LOG_I("sources", "picker: %zu streams now (%zu before)%s", options.size(), before,   // i18n-exempt: log text
                  searching ? ", add-ons still answering" : "");
            checkNext();
        }

        // the order worked out again: the focused stream stays focused, and where it is on screen
        void reorder(const std::function<void()> &change = nullptr) {
            std::string key, url;
            const int before = row;
            if (row < (int) shown.size()) {
                key = streamchoice::pickKey(optionAt(row));
                url = optionAt(row).url;
            }
            if (change) {
                change();
            }
            known = context();
            order = streamchoice::order(options, known);
            marks = sourceinfo::badges(options, order, &known);
            workOutFacts();
            refreshView();
            int to = key.empty() ? 0 : -1;
            for (int r = 0; r < (int) shown.size() && to < 0; r++) {
                if (streamchoice::pickKey(optionAt(r)) == key && optionAt(r).url == url) {
                    to = r;
                }
            }
            // nothing moved by hand yet: the top, or the stream marked as chosen
            const int at = moved ? to : std::max(0, current);
            place(std::max(0, at), at >= 0 && at == to ? before : -1);
            redraw();
        }

        // which streams the quality class shows, their add-ons, the counts
        void refreshView() {
            shown = sourcefilter::view(facts, quality);
            current = -1;
            std::vector<std::string> addons;
            for (int r = 0; r < (int) shown.size(); r++) {
                if (current < 0 && !currentKey.empty() && streamchoice::pickKey(optionAt(r)) == currentKey) {
                    current = r;
                }
                const sources::StreamOption &o = optionAt(r);
                addons.push_back(o.addonId.empty() ? o.addon : o.addonId);
            }
            groups = ui2::addonGroups(addons);
            while (spine.size() < groups.size()) {
                spine.push_back(new AddonMark());
                clip->add(spine.back());
            }
            for (size_t g = 0; g < spine.size(); g++) {
                show(spine[g], g < groups.size());
                if (g < groups.size()) {
                    spine[g]->set(optionAt(groups[g].first).addon, groups[g].count);
                }
            }
            const std::vector<size_t> n = sourcefilter::counts(facts);
            for (int q = 0; q < QUALITIES; q++) {
                chips[q].count->setText(std::to_string(n[(size_t) q]));
                const bool on = q == (int) quality;
                chips[q].name->setColor(on ? theme::textStrong() : n[(size_t) q] == 0 ? theme::textMuted() : theme::textSecondary());
                chips[q].count->setColor(on ? theme::textSecondary() : theme::textMuted());
            }
            layoutChips();
            const bool none = shown.empty();
            const bool waiting = order.empty() && searching;
            for (auto *s: skeleton) {
                show(s, waiting);
            }
            show(emptyTitle, none && !waiting);
            show(emptyText, none && !waiting);
            if (none && !order.empty()) {   // a class without a stream (All always lists every one)
                emptyTitle->setText(tr("source.quality_empty", {tr(sourcefilter::qualityKey(quality)), screens::keyName(A::Page)}));
                emptyTitle->setMaxLines(2);
                emptyText->setText("");
            } else if (none) {
                emptyTitle->setText(tr(download ? "ui2.picker.none_download" : "source.none"));
                emptyText->setText(tr(download ? "ui2.picker.none_download_text" : "ui2.picker.none_text"));
            }
            for (int &r: rowOf) {
                r = -1;
            }
        }

        // L2 / R2: the focused stream stays focused when this class has it, else the class's first one
        void setQuality(Quality q) {
            const size_t was = shown.empty() ? order.size() : shown[(size_t) row];
            quality = q;
            LOG_I("sources", "picker: quality %s", sourcefilter::qualityKey(quality));   // i18n-exempt
            refreshView();
            const auto at = std::find(shown.begin(), shown.end(), was);
            place(at == shown.end() ? 0 : (int) (at - shown.begin()));
        }

        // subtitle add-ons, once for the title (not in the player)
        void askTitleSubtitles() {
            if (!playing.empty() || subtitleLanguage().empty() || !app.session().profile.isAddon() || order.empty()) {
                return;
            }
            const bool episode = std::count(itemId.begin(), itemId.end(), ':') >= 2;   // "<show>:<season>:<episode>"
            std::weak_ptr<bool> w = alive;
            subtitlesToken = app.sources().addons().subtitles(app.session().profile, stremio::contentType(episode), itemId,
                                                              stremio::VideoInfo{},
                                                              [this, w](std::vector<StremioService::AddonSubtitles> &found) {
                if (!w.lock()) {
                    return;
                }
                size_t n = 0;
                for (const auto &a: found) {
                    for (const auto &s: a.subtitles) {
                        const std::string l = tracks::normalizeLanguage(s.lang);
                        titleSubs.languages.insert(l);
                        if (!s.release.empty() && titleSubs.releases.size() < 400) {
                            titleSubs.releases.emplace_back(l, s.release);
                        }
                        n++;
                    }
                }
                titleSubsKnown = true;
                LOG_I("sources", "picker: %zu title subtitles from %zu add-ons", n, found.size());   // i18n-exempt
                reorder();
            });
        }

        // the first CHECKS streams of the order as it is now, one after the other, each once, at most 2 x CHECKS in all
        void checkNext() {
            if (!probe || checkRunning || checksStarted >= 2 * CHECKS) {
                return;   // in the player: never a second connection to a provider while a stream of it plays
            }
            size_t rank = order.size();
            for (size_t r = 0; r < std::min(CHECKS, order.size()) && rank == order.size(); r++) {
                if (checked.count(options[order[r]].url) == 0) {
                    rank = r;
                }
            }
            if (rank == order.size()) {
                return;
            }
            const sources::StreamOption o = options[order[rank]];
            checked.insert(o.url);
            checkRunning = true;
            checksStarted++;
            token = app.sources().addons().check(o, [this, url = o.url](const streamfacts::Check &c) {
                checkRunning = false;
                checks[url] = c;
                reorder();   // the answer is in the rows; the focused stream stays focused
                checkNext();
            });
        }

        // ------------------------------------------------------------------ focus
        float overflow() const { return std::max(0.f, content - P::PANEL_H); }

        void leavePanel() {
            if (inPanel) {
                inPanel = false;
                panelScroll = 0;
                refreshFocusMarks();
            }
        }

        // `before` >= 0: the same stream was in that row: it stays where it is on screen. Nothing glides: the list is new
        void place(int to, int before = -1) {
            const int n = (int) shown.size();
            row = std::max(0, std::min(to, n - 1));
            first = before >= 0 ? ui2::keepPlace(first, before, row, P::ROWS, n)
                                : scroll::firstVisible(row, 0, P::ROWS, n, 1);
            top.snap((float) first);
            plateAt.snap((float) row);
            if (before < 0) {
                panelScroll = 0;
                panelAt.snap(0);
                inPanel = false;
            }
            // the page's first picture is the list; the focused stream's details come with the next one (tick())
            panelDue = !placed && ui::smoothScrolling();
            show(panel, !panelDue);
            if (!panelDue) {
                refreshPanel();
            }
            refreshFocusMarks();
            layout();
        }

        void focusRow(int to, bool startOfAddon = false) {
            const int n = (int) shown.size();
            to = std::max(0, std::min(to, n - 1));
            if (to == row || n == 0) {
                return;
            }
            const int before = row;
            row = to;
            first = startOfAddon ? std::max(0, std::min(row, n - P::ROWS)) : scroll::firstVisible(row, first, P::ROWS, n, 1);
            for (int i = 0; i < SLOTS; i++) {   // the two rows whose look changes
                if (rowOf[i] == before || rowOf[i] == row) {
                    rowOf[i] = -1;
                }
            }
            panelScroll = 0;
            panelAt.snap(0);
            refreshPanel();
            refreshFocusMarks();
        }

        // ------------------------------------------------------------------ drawing
        void layoutChips() {
            float x = layout::SAFE_X;
            const float capY = P::CHIPS_Y + (P::CHIPS_H - 30) / 2;
            caps[0]->setPosition(x, capY);
            x += caps[0]->getSize().x + P::CHIP_GAP;
            for (int q = 0; q < QUALITIES; q++) {
                const float from = x;
                chips[q].name->setPosition(x, chips[q].name->getPosition().y);
                x += std::ceil(chips[q].name->width()) + 10;
                chips[q].count->setPosition(x, chips[q].count->getPosition().y);
                x += std::ceil(chips[q].count->width());
                if (q == (int) quality) {
                    const double now = clockx::monotonic();
                    const bool glides = lineW.target() > 0 && ui::smoothScrolling();     // from the class before
                    lineX.go(from, now, ui2::PANEL, glides);
                    lineW.go(x - from, now, ui2::PANEL, glides);
                    placeUnderline(now);
                }
                x += P::CHIP_GAP;
            }
            caps[1]->setPosition(x, capY);
        }

        void placeUnderline(double now) {
            const float x = std::round(lineX.value(now));
            underline->setPosition(x, underline->getPosition().y);
            underline->setSize(std::round(lineX.value(now) + lineW.value(now)) - x, 3);
        }

        // what follows the focus and is no movement: the counter, the marks, the hints
        void refreshFocusMarks() {
            const int n = (int) shown.size();
            position->setText(searching ? tr(order.empty() ? "detail.sources_searching" : "ui2.picker.others")
                              : n > 0 ? std::to_string(row + 1) + " / " + std::to_string(n) : "");
            position->setColor(searching ? theme::textMuted() : theme::textSecondary());
            show(slash, !inPanel);
            show(panelMark, inPanel);
            show(plate, n > 0);
            screens::Hints h;
            const std::string act = tr(download ? "download.download" : n > 0 && lineAt(row).unusable ? "common.retry" : "common.play");
            if (inPanel) {
                h = {{A::Navigate, tr("ui2.picker.scroll")}, {A::Confirm, act}, {A::Back, tr("source.hint_list")}};
            } else {
                if (n > 0) {
                    h.push_back({A::Confirm, act});
                    if (groups.size() > 1) {
                        h.push_back({A::Tabs, tr("ui2.picker.addon")});
                    }
                    if (overflow() > 0) {
                        h.push_back({A::Guide, tr("ui2.picker.more")});
                    }
                }
                h.push_back({A::Back, tr("common.back")});
            }
            hints->setHints(h);
        }

        // positions only; a row's texts are written when it comes on screen
        void layout() {
            const int n = (int) shown.size();
            body->setPosition(std::round(enter.value(app.now())), 0);
            const float inset = P::LIST_X - P::SPINE_X;
            const int from = std::max(0, (int) std::floor(top.pos));
            // while the page comes in, a few rows a picture: the first of its pictures does not have to wait for all
            const bool arriving = ui::smoothScrolling() && (!placed || !enter.settled(app.now()));
            if (app.now() != writtenAt) {
                writtenAt = app.now();
                written = 0;
            }
            for (int k = 0; k < SLOTS; k++) {
                const int i = from + k, slot = i % SLOTS;   // a row keeps its slot while it is on screen
                const float y = std::round(((float) i - top.pos) * P::PITCH);
                const bool on = i < n && y < P::LIST_H && y > -P::PITCH;
                if (rows[slot] != nullptr) {
                    show(rows[slot], on);
                }
                if (!on) {
                    continue;
                }
                if (rowOf[slot] != i) {
                    if (arriving && written >= AT_ONCE) {
                        if (rows[slot] != nullptr) {
                            show(rows[slot], false);
                        }
                        continue;
                    }
                    written++;
                    if (rows[slot] == nullptr) {
                        rows[slot] = new Row();
                        clip->add(rows[slot]);
                    }
                    rowOf[slot] = i;
                    const int g = ui2::groupOf(groups, i);
                    rows[slot]->bind(lineAt(i), i == row, i > 0 && g >= 0 && groups[(size_t) g].first == i);
                }
                rows[slot]->setPosition(inset, y);
            }
            plate->setPosition(inset, std::round((plateAt.pos - top.pos) * P::PITCH));
            const int mine = ui2::groupOf(groups, row);
            for (size_t g = 0; g < groups.size(); g++) {
                const float at = ui2::spineRow(groups[g], top.pos);
                const float y = std::round((at - top.pos) * P::PITCH);
                const bool on = y < P::LIST_H && y > -P::PITCH;
                show(spine[g], on);
                if (on) {
                    spine[g]->setPosition(0, y);
                    spine[g]->look((int) g == mine, (float) (groups[g].first + groups[g].count) - at > 1);
                }
            }
            bar(track, thumb, P::LIST_H, (float) n, P::LIST_H / P::PITCH, top.pos);
            details->setPosition(0, std::round(-panelAt.pos * P::SCROLL_STEP));
            bar(panelTrack, panelThumb, P::PANEL_H, content, P::PANEL_H, panelAt.pos * P::SCROLL_STEP);
        }

        static void bar(RectangleShape *track, RectangleShape *thumb, float h, float total, float visible, float at) {
            const bool on = total > visible + 0.5f;
            show(track, on);
            if (on) {
                const float len = std::max(40.f, std::round(h * visible / total));
                thumb->setSize(P::BAR_W, len);
                thumb->setPosition(0, std::round((h - len) * std::min(1.f, at / (total - visible))));
            }
        }

        // a file name is one long word: broken after . _ - (and wherever nothing else fits), nothing cut
        std::string breakName(const std::string &text, float width) {
            std::string out, line, part;
            auto wide = [&](const std::string &s) {
                return ui::textWidth(s, theme::LABEL) > width;
            };
            auto take = [&]() {
                if (!line.empty() && wide(line + part)) {
                    out += line + "\n";
                    line.clear();
                }
                while (wide(part)) {   // one part wider than the column
                    size_t cut = part.size();
                    std::string head = part;
                    while (head.size() > 1 && wide(head)) {
                        do { cut--; } while (cut > 1 && ((unsigned char) part[cut] & 0xC0) == 0x80);
                        head = part.substr(0, cut);
                    }
                    if (cut >= part.size() || cut == 0) {
                        break;
                    }
                    out += head + "\n";
                    part = part.substr(cut);
                }
                line += part;
                part.clear();
            };
            for (char c: text) {
                part += c;
                if (c == '.' || c == '_' || c == '-' || c == ' ') {
                    take();
                }
            }
            take();
            return out + line;
        }

        void refreshPanel() {
            const bool any = !shown.empty();
            show(panel, any);
            content = 0;
            if (!any) {
                return;
            }
            const sources::StreamOption &o = optionAt(row);
            const std::vector<ui2::SourceFact> all = ui2::sourceFacts(o, known, screens::measuredStream(app, itemId, o));
            const size_t rank = shown[(size_t) row];
            const sourceinfo::Badge badge = lineAt(row).unusable || rank >= marks.size() ? sourceinfo::Badge::None : marks[rank];
            float y = 0;
            recommendation->setText(sourceinfo::badgeText(badge));
            show(recommendation, badge != sourceinfo::Badge::None);
            if (badge != sourceinfo::Badge::None) {
                y += recommendation->lineHeight() + P::FIELD_GAP;
            }
            const float x = labelWidth + P::COLUMN_GAP, w = P::INFO_W - x;
            while (fields.size() < all.size()) {
                FieldView f;
                f.label = ui::label(details, "", theme::LABEL, 0, 0, ui::Weight::Regular, theme::textMuted());
                f.label->setMaxWidth(labelWidth);
                f.label->setMaxLines(2);
                f.value = ui::label(details, "", theme::LABEL, x, 0);
                f.value->setMaxWidth(w);
                f.value->setMaxLines(12);
                fields.push_back(f);
            }
            for (size_t k = 0; k < fields.size(); k++) {
                const bool on = k < all.size();
                show(fields[k].label, on);
                show(fields[k].value, on);
                if (!on) {
                    continue;
                }
                fields[k].label->setText(all[k].label);
                fields[k].value->setText(all[k].longName ? breakName(all[k].value, w) : all[k].value);
                fields[k].value->setColor(toneColor(all[k].tone));
                fields[k].label->setPosition(0, y);
                fields[k].value->setPosition(x, y);
                y += std::max(fields[k].label->height(), fields[k].value->height()) + P::FIELD_GAP;
            }
            content = y - P::FIELD_GAP;
            panelScroll = std::min(panelScroll, overflow());
            inPanel = inPanel && overflow() > 0;
        }

        // the title's own picture and facts, when they are known already: nothing is asked for this page. The picture is
        // loaded only while nothing plays (the details page shows the same one: it is in memory)
        void refreshArt() {
            imageGen = app.images().generation();
            std::string url, title = titleText, meta;
            const size_t b = itemId.rfind(':'), a = b == std::string::npos || b == 0 ? b : itemId.rfind(':', b - 1);
            if (a != std::string::npos && a > 0 && b != std::string::npos && b > a) {
                if (auto info = app.vod().seriesInfo(itemId.substr(0, a))) {
                    title = info->series.title.empty() ? info->series.name : info->series.title;
                    meta = titleText == title ? "" : titleText;
                }
            } else if (auto info = app.vod().movieInfo(itemId)) {
                meta = info->releaseDate.substr(0, 4);
                if (!info->genre.empty()) {
                    meta += (meta.empty() ? "" : DOT) + info->genre;
                }
            }
            url = ui2::artOf(app, a != std::string::npos && a > 0 && b > a ? ui2::ArtBook::series(itemId.substr(0, a)) : ui2::ArtBook::movie(itemId));
            titleLabel->setWeight(ui::titleCovers(title) ? ui::Weight::Title : ui::Weight::SemiBold);
            titleLabel->setText(title);
            titleLabel->setPosition(P::INFO_X, P::TITLE_BOTTOM - titleLabel->height());
            metaLabel->setText(meta);
            std::shared_ptr<ImageSet> set = url.empty() ? nullptr : app.images().get(ImageKind::Backdrop, url);
            if (set == nullptr && !url.empty() && playing.empty()) {
                app.images().want(std::vector<ImageRequest>{{ImageKind::Backdrop, url}});
            }
            const ImageVariant *v = set && !set->variants.empty() ? &set->at(0) : nullptr;
            show(art, v != nullptr);
            if (v != nullptr && v->texture != shownArt) {
                shownArt = v->texture;   // held while it is drawn
                art->setTexture(shownArt.get(), true);
                const float scale = std::max(P::ART_W / (float) v->size.x, P::ART_H / (float) v->size.y);
                const float w = P::ART_W / scale, h = P::ART_H / scale;
                art->setTextureRect(ui::texelRect({((float) v->size.x - w) / 2, ((float) v->size.y - h) / 3, w, h}));
                art->setFillColor(theme::untinted());
            }
            redraw();
        }

        std::string itemId, titleText;
        double runtime;
        std::function<void(const std::string &, const std::string &)> onPick;
        std::function<void()> onCancel;
        std::string playing;
        bool download, probe;
        std::shared_ptr<screens::SourceFeed> feed;
        int feedId = 0;
        std::vector<sources::StreamOption> options;
        std::vector<size_t> order;                  // the account's order (streamchoice::order)
        std::vector<sourceinfo::Badge> marks;       // per position of `order`
        std::vector<sourcefilter::Facts> facts;     // per position of `order`
        std::vector<size_t> shown;                  // positions of `order` in the quality class
        std::vector<std::unique_ptr<ui2::SourceLine>> lines;   // per option, worked out when first shown
        std::vector<ui2::AddonGroup> groups;
        std::map<std::string, streamfacts::Check> checks;      // by address
        streamchoice::Context known;
        std::set<std::string> checked;
        bool checkRunning = false, searching = false, moved = false, inPanel = false, titleSubsKnown = false;
        size_t checksStarted = 0;
        sourcefilter::TitleSubtitles titleSubs;
        CancelToken token, subtitlesToken;
        std::string currentKey;                     // the stream that plays, or that played last for this title
        int current = -1, row = 0, first = 0;
        Quality quality = Quality::All;

        ui2::Follow top, plateAt, panelAt;       // rows, rows, scroll steps
        ui2::Glide enter;
        ui2::Glide lineX, lineW;          // the open class's line
        bool sliding = false;
        double last = -1;
        bool moving = true;
        float panelScroll = 0, content = 0, labelWidth = P::LABEL_W;
        unsigned imageGen = 0;
        std::shared_ptr<Texture> shownArt;

        RectangleShape *art = nullptr, *body = nullptr, *plate = nullptr, *underline = nullptr, *details = nullptr;
        RectangleShape *track = nullptr, *thumb = nullptr, *panelTrack = nullptr, *panelThumb = nullptr;
        RectangleShape *caps[2] = {nullptr, nullptr};
        RectangleShape *skeleton[6] = {};
        ui::ClipPanel *clip = nullptr, *panel = nullptr;
        ConvexShape *slash = nullptr, *panelMark = nullptr;
        Row *rows[SLOTS] = {};
        static constexpr int AT_ONCE = 4;           // rows written in one picture while the page comes in
        double writtenAt = -1;
        int written = 0;
        bool placed = false;                        // built: the page is on its way in
        bool panelDue = false;                      // the details are still to be written
        int rowOf[SLOTS] = {};                      // the row each slot shows (-1: write it again)
        std::vector<AddonMark *> spine;
        ChipView chips[QUALITIES] = {};
        std::vector<FieldView> fields;
        ui::Label *position = nullptr, *emptyTitle = nullptr, *emptyText = nullptr, *titleLabel = nullptr, *metaLabel = nullptr;
        ui::Label *recommendation = nullptr;
        ui::HintBar *hints = nullptr;
        std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    };
}

namespace screens {
    void showSourceSheet(App &app, const std::string &title, const std::string &itemId,
                         const StremioService::StreamsUpdate &u, double runtimeSeconds,
                         std::function<void(const std::string &, const std::string &)> onPick, const std::string &playing,
                         std::shared_ptr<SourceFeed> feed, std::function<void()> onCancel) {
        app.push(new SourcePicker(app, title, itemId, u, runtimeSeconds, std::move(onPick), playing, false, std::move(feed),
                                  std::move(onCancel)));
    }

    void showDownloadSourceSheet(App &app, const std::string &title, const std::string &itemId,
                                 const StremioService::StreamsUpdate &u, double runtimeSeconds,
                                 std::function<void(const sources::StreamOption &)> onPick,
                                 std::shared_ptr<SourceFeed> feed) {
        app.push(new SourcePicker(app, title, itemId, u, runtimeSeconds,
                                  [first = u.options, feed, onPick](const std::string &key, const std::string &url) {
            for (const auto &o: feed ? feed->last().options : first) {
                if (screens::downloadable(o) && streamchoice::pickKey(o) == key && o.url == url) {
                    onPick(o);   // exactly the stream picked: never another one
                    return;
                }
            }
        }, "", true, feed, nullptr));
    }
}
