// Application settings persisted in <dataDir>/settings.json.

#ifndef PS4IPTV_STORAGE_SETTINGS_STORE_H
#define PS4IPTV_STORAGE_SETTINGS_STORE_H

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "../app/crash_guard.h"
#include "../iptv/sorting.h"
#include "../iptv/stream_quality.h"
#include "../network/connection.h"
#include "../player/display.h"
#include "../player/stability.h"
#include "../player/subtitle_style.h"
#include "../player/tracks.h"

// Live stream format (see stability::planFormats)
enum class StreamFormat {
    Auto,   // TS first (or what worked last this session), the other format once
    Ts,     // Prefer TS: TS first, HLS once if TS cannot be opened
    Hls     // Prefer HLS: HLS first, TS once if HLS cannot be opened
};

// the choices of Settings > Playback > Show the Next Episode card (seconds before the end), shortest first
const std::vector<int> &nextCardChoices();

// a stored / chosen value -> one of nextCardChoices() (the nearest; 45 when it is not a number of seconds)
int clampNextCardSeconds(int seconds);

// §9 (NEXT1): what one source sets for itself; what it leaves unset follows Settings (the global defaults). Only the
// preferences that depend on what a provider offers belong here: its audio and subtitle languages, whether subtitles
// show, how its streams are chosen and (live sources) its stream format. The look of subtitles, the picture, the sound
// processing, the audio delay (the TV / receiver's own) and everything about the app stay global.
struct SourceOverrides {
    std::optional<std::string> audioLanguage;                // ISO 639-2, "" = Auto (the file's default track)
    std::optional<tracks::SubtitleMode> subtitleMode;
    std::optional<std::string> subtitleLanguage;             // "" = the same as the audio preference
    std::optional<quality::Preference> sourcePreference;
    std::optional<StreamFormat> streamFormat;                // Live TV sources (Xtream, M3U, Stalker)

    bool empty() const {
        return !audioLanguage && !subtitleMode && !subtitleLanguage && !sourcePreference && !streamFormat;
    }
};

struct Settings {
    StreamFormat streamFormat = StreamFormat::Auto;
    // NG15: fixed (Balanced): buffering is no longer a choice. Older files' values are not taken over.
    StabilityPreset stability = StabilityPreset::Balanced;
    // NATIVE6: FIXED (no row, never read from or written to the file; see settings_store.cpp): reconnect on a stall
    bool retryOnStall = true;
    // Settings > Playback > Preferred sources: which of an add-on title's streams plays (app/stream_choice.h)
    quality::Preference sourcePreference = quality::Preference::Balanced;
    // NG15: no longer choices. Hardware decoding (where the PS4's decoder takes the stream, else software), its extended
    // mode and drawing on the graphics processor are always used, unless a crash guard turned one off: then it stays
    // off for this build (guardBuild) and comes back with the next build.
    // NG16-FIX1: these three are what THIS start uses (App sets them from the guards below); written for older builds
    bool hwDecode = true;
    bool hwDecodeExtended = true;    // 5 to 8 reference frames, level 5.0 / 5.1 (needs hwDecode)
    bool gpuDrawing = true;
    std::string guardBuild;          // the build the guards belong to ("" = none recorded)
    // NG16-FIX1: the crash guards' state for guardBuild (app/crash_guard.h): hardware decoding, its extended mode,
    // drawing on the graphics processor, video processing. Another build's state is not taken over.
    crashguard::Feature hwGuard, extGuard, gpuGuard, fxGuard;
    // video processing (player/enhance/presets.h): Picture Restoration 0 Off, 1 On (NG18; stored as
    // "pictureRestoration"; NATIVE5: 1 is Auto, 2 Always, stored as "pictureMode" "off" / "auto" / "always" next to the
    // true / false older builds read, where Always is their On); Motion smoothing = enhance::Smooth: 0 Off, 1 50 FPS, 2 60 FPS (NG26-FIX2 default; stored as
    // "motionTarget" "off" / "50" / "60"). Files before NG26-FIX2 have only the number "motionSmoothing" (0 Off, 1 60 FPS,
    // 2 Match Screen): Match Screen becomes 60 FPS; that number is still written for older builds (50 FPS as their
    // 60 FPS). A crash during processing turns both off. Files of NG7-NG17 have "videoPicture" (0 Original, 1-4 Cinema, TV clean-up, Crisp, Sports): any of
    // the four becomes On, Original Off. It is no longer written (older builds then read Original).
    int pictureRestoration = 0;
    int motionSmoothing = 2;
    // NATIVE6: no setting for a source larger than 1080p (NATIVE5-FIX4's "motionSmoothing4k" is neither read nor
    // written): it always plays at its own rate, neither smoothed nor restored
    bool resumeVod = true;
    // Settings > Playback > Auto-play next episode: the Next Episode card's 7 s countdown (app/auto_next.h).
    // Stored as "autoPlayNext"; files without it get ON - including v0.2.0 files, whose "autoPlayNextEpisode"
    // (a different, opt-in feature that defaulted to off) is only written for older builds and never read.
    bool autoPlayNextEpisode = true;
    // Settings > Playback > Show the Next Episode card: seconds before the end of an episode (one of
    // nextCardChoices(), default 45). Stored as "nextEpisodeCardSeconds"; older builds ignore it.
    int nextCardSeconds = 45;
    bool showTechnicalInfo = false;   // NATIVE6: FIXED off (Triangle in the player shows the technical information)
    bool loadImages = true;
    // Settings > Internet speed (network/connection.h). Files without it: Auto, V7 as it was before the choice; an older
    // build ignores it
    connection::Choice connection = connection::Choice::Auto;
    // lists and grids glide to their new position (off: they jump row by row, as before Checkpoint 3.2).
    // NATIVE6: FIXED on (the stable default since Checkpoint 3.2)
    bool smoothScrolling = true;
    // movies / episodes
    std::string audioLanguage;                    // ISO 639-2 code, "" = Auto (the file's default track)
    // NG21: Settings > Audio & subtitles (player/audio_fx.h). Off / 0 = the sound as before (no filter for stereo).
    bool dialogueEnhancement = false;
    bool nightMode = false;
    // NEXT4 §5 EXPERIMENTAL: the true-peak stage at the sound output (player/tp_output.h). NATIVE6: FIXED off
    bool truePeakLimiter = false;
#if V7_NATIVE
#endif
    int audioDelayMs = 0;                         // one of audiofx::delayChoices(); positive = the sound later
#if V7_SMART_AUDIO
    bool smartAudioMatching = false;              // EXPERIMENTAL (player/smart_audio.h), private engineering builds
#endif
    tracks::SubtitleMode subtitleMode = tracks::SubtitleMode::Auto;
    std::string subtitleLanguage;                 // "" = same as the audio preference
    // NG16-FIX1: the text subtitles' look (replaces subtitleSize / subtitlePosition / subtitleShadow, read once)
    substyle::Style subtitleStyle = substyle::defaults();
    // video geometry defaults (the Options panel changes only the current playback). Position is never a
    // default: every playback starts centred.
    display::Aspect videoAspect = display::Aspect::Source;
    display::Crop videoCrop = display::Crop::None;
    int zoomPercent = 100;
    // offline downloads
    bool retryDownloads = true;          // network loss: retry automatically with backoff
    bool resumeDownloadsOnStart = true;  // interrupted downloads continue when the app starts
    // NG27: torrents (torrent/engine.h). Nothing is shared before the viewer has read the notice about peer-to-peer
    // sharing once (torrentsAllowed, still stored). NATIVE6: the other four are FIXED (no rows, not stored): 128 KiB/s
    // upload while a torrent plays, none after it stopped, 8 GiB for played torrents (the oldest removed first, and
    // never past the free space the engine keeps), peers found without trackers too (never for private torrents)
    bool torrentsAllowed = false;
    int torrentUploadKiB = 128;          // while a torrent plays (0 would be no limit)
    int torrentCacheGiB = 8;             // what played torrents may keep
    bool torrentDht = true;              // find peers without trackers (never for private torrents)
    bool torrentKeepSharing = false;     // keep uploading a torrent after it stopped playing (until the app closes)
    // application UI language: "en" (default for every installation) or "tr". Never derived from the account,
    // provider or region. Files written before format version 2 had no language choice: they get English.
    std::string language = "en";
    // the colour of V7's own theme (Settings > Appearance > Theme): a palette::ACCENTS key. Files without it (written before V7 IPTV)
    // and unknown values get the default, V7 White; nothing else in the file changes meaning. The defaults of earlier
    // designs (V7 Blue without "uiDesign", V7 Coral with uiDesign 1) become V7 White once.
    std::string accentColor = "white";
    // Settings > Appearance > Theme: a palette::LOOKS key ("v7": V7's own). Files without it and unknown names get V7's
    // own; a build from before the themes does not read it and keeps showing V7's own with accentColor
    std::string theme = "v7";
    // the accent is the theme's own (V7's own theme: V7 White), not accentColor, which stays as it was chosen. Files
    // without it: true only where accentColor is V7 White, so a colour chosen before the themes stays in use
    bool themeAccent = true;
    // UI7: one choice a theme (ui/looks.h, Look::neutral): the accent counts for V7's own, black and the titles' light, the
    // tone for the others; what an UI6 file has besides stays in it.
    // UI6: each theme's own choice of colours, kept while another theme is in use: the colour of its surfaces and lights (a
    // palette::TONES key) and its accent (a palette::ACCENTS key); "" = the theme's own. Of the theme in use only the
    // colour is read here: its accent is accentColor / themeAccent, which older builds change too. Files without
    // "themeColours", unknown themes and names: the themes' own colours; an older build ignores it
    struct ThemeColours {
        std::string tone, accent;
    };
    std::map<std::string, ThemeColours> themeColours;

    std::string themeTone(const std::string &name) const {
        const auto it = themeColours.find(name);
        return it == themeColours.end() ? "" : it->second.tone;
    }
    // Settings > Language > Keyboard layout of a physical USB / Bluetooth keyboard: "auto" (Turkish Q when the UI
    // is Turkish, else US), "us" or "tr". Files without it get "auto".
    std::string keyboardLayout = "auto";
    // Movies / Series grid order, per profile: "<profileId>/movies" -> sort key ("az", "added_desc"...)
    std::map<std::string, std::string> sortOrders;
    // My Playlists (media/user_playlists.h): their order (file names; the Live TV groups follow it) and the ones not
    // shown as Live TV groups. Files not listed come after the listed ones and are shown.
    std::vector<std::string> playlistOrder;
    std::set<std::string> hiddenPlaylists;
    // §9: per source (profile id), only the sources that set something. Files without it (every build before NEXT1):
    // none, so every source follows the global settings as before (nothing to set again). An older build reading a
    // file with it ignores it and drops it when it saves.
    std::map<std::string, SourceOverrides> sourceOverrides;

    // these settings as one source plays with them: its overrides over the global values ("" = the global settings)
    Settings forSource(const std::string &profileId) const {
        Settings s = *this;
        auto it = sourceOverrides.find(profileId);
        if (profileId.empty() || it == sourceOverrides.end()) {
            return s;
        }
        const SourceOverrides &o = it->second;
        if (o.audioLanguage) s.audioLanguage = *o.audioLanguage;
        if (o.subtitleMode) s.subtitleMode = *o.subtitleMode;
        if (o.subtitleLanguage) s.subtitleLanguage = *o.subtitleLanguage;
        if (o.sourcePreference) s.sourcePreference = *o.sourcePreference;
        if (o.streamFormat) s.streamFormat = *o.streamFormat;
        return s;
    }

    // the source's overrides (nullptr = it follows the global settings in everything)
    const SourceOverrides *overridesOf(const std::string &profileId) const {
        auto it = sourceOverrides.find(profileId);
        return it == sourceOverrides.end() || it->second.empty() ? nullptr : &it->second;
    }

    // the geometry every playback starts with (centred)
    display::Geometry defaultGeometry() const {
        display::Geometry g;
        g.aspect = videoAspect;
        g.crop = videoCrop;
        g.zoom = display::clampZoom(zoomPercent);
        return g;
    }
};

class SettingsStore {

public:

    explicit SettingsStore(std::string dataDir);

    // NG15: the running build (BUILD_CHECKPOINT_ID): crash guards of another build do not count. Before load().
    void setBuild(std::string id) { build = std::move(id); }

    const std::string &currentBuild() const { return build; }

    bool load(std::string *warning = nullptr);

    bool save(std::string *error = nullptr);

    Settings &get() { return settings; }

    const Settings &get() const { return settings; }

    std::string serialize() const;

    bool deserialize(const std::string &text, std::string *error);

    // grid order of Movies (ContentType::Movie) or Series for a profile (Provider order when never chosen)
    iptv::SortMode sortMode(const std::string &profileId, iptv::ContentType type) const;

    void setSortMode(const std::string &profileId, iptv::ContentType type, iptv::SortMode mode);

    static const char *formatName(StreamFormat f);

    static const char *stabilityKey(StabilityPreset p);

    static const char *sourcePreferenceKey(quality::Preference p);   // "balanced", "picture", "light"

private:

    std::string dir;
    std::string build;
    Settings settings;
};

#endif // PS4IPTV_STORAGE_SETTINGS_STORE_H
