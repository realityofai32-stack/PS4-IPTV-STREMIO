#include <algorithm>
#include <cstdlib>

#include "settings_store.h"
#include "../player/audio_fx.h"

const std::vector<int> &nextCardChoices() {
    static const std::vector<int> choices = {15, 30, 45, 60, 90};
    return choices;
}

int clampNextCardSeconds(int seconds) {
    const std::vector<int> &c = nextCardChoices();
    if (seconds <= 0) {
        return 45;
    }
    int best = c.front();
    for (int v: c) {
        if (std::abs(v - seconds) < std::abs(best - seconds)) {
            best = v;
        }
    }
    return best;
}
#include "../core/json.h"
#include "../i18n/i18n.h"
#include "../platform/fs.h"
#include "../player/enhance/presets.h"
#include "../ui/looks.h"
#include "../ui/palette.h"
#include "../ui/tones.h"

namespace {
    // the interface design the file was written with (1: the V7 design, design-references/)
    constexpr int UI_DESIGN = 2;   // 1: the V7 design (NG16, Coral); 2: V7 White the default (NG16-FIX1)
}

namespace {
    const int FORMAT_VERSION = 2;   // 2: language choice, display mode / zoom, downloads

    // language codes come back from the file: letters only, short
    std::string cleanCode(const std::string &code) {
        std::string out;
        for (char c: code) {
            if (c >= 'a' && c <= 'z') {
                out += c;
            } else if (c >= 'A' && c <= 'Z') {
                out += (char) (c - 'A' + 'a');
            }
        }
        return out.size() <= 8 ? out : "";
    }

    const char *SUB_MODES[] = {"off", "auto", "always"};
    const char *SUB_SIZES[] = {"small", "medium", "large"};
    const char *SUB_POSITIONS[] = {"bottom", "raised"};

    int indexOf(const std::string &value, const char *const *names, int n, int def) {
        for (int i = 0; i < n; i++) {
            if (value == names[i]) {
                return i;
            }
        }
        return def;
    }
}

SettingsStore::SettingsStore(std::string dataDir) : dir(std::move(dataDir)) {}

namespace {
    std::string sortSlot(const std::string &profileId, iptv::ContentType type) {
        return profileId + (type == iptv::ContentType::Series ? "/series" : "/movies");
    }
}

iptv::SortMode SettingsStore::sortMode(const std::string &profileId, iptv::ContentType type) const {
    auto it = settings.sortOrders.find(sortSlot(profileId, type));
    return it == settings.sortOrders.end() ? iptv::SortMode::Provider : iptv::sortModeFromKey(it->second);
}

void SettingsStore::setSortMode(const std::string &profileId, iptv::ContentType type, iptv::SortMode mode) {
    if (mode == iptv::SortMode::Provider) {
        settings.sortOrders.erase(sortSlot(profileId, type));
    } else {
        settings.sortOrders[sortSlot(profileId, type)] = iptv::sortModeKey(mode);
    }
}

const char *SettingsStore::formatName(StreamFormat f) {
    switch (f) {
        case StreamFormat::Ts:
            return "ts";
        case StreamFormat::Hls:
            return "hls";
        default:
            return "auto";
    }
}

const char *SettingsStore::sourcePreferenceKey(quality::Preference p) {
    return p == quality::Preference::Picture ? "picture" : p == quality::Preference::Light ? "light" : "balanced";
}

const char *SettingsStore::stabilityKey(StabilityPreset p) {
    switch (p) {
        case StabilityPreset::Fast:
            return "fast";
        case StabilityPreset::MaxStability:
            return "max";
        default:
            return "balanced";
    }
}

std::string SettingsStore::serialize() const {
    json::Value root = json::Value::makeObject();
    root.set("version", json::Value::makeInt(FORMAT_VERSION));
    // NATIVE6: the settings without a row any more are not written (Settings::fixed): retryOnStall, motionSmoothing4k,
    // showTechnicalInfo, truePeakLimiter, smoothScrolling, torrentUploadKiB, torrentCacheGiB, torrentDht,
    // torrentKeepSharing. An older build reading this file takes its own defaults for them, which are the same values
    root.set("streamFormat", json::Value::makeString(formatName(settings.streamFormat)));
    root.set("playbackStability", json::Value::makeString(stabilityKey(settings.stability)));
    root.set("sourcePreference", json::Value::makeString(sourcePreferenceKey(settings.sourcePreference)));
    // NG15: crash guards of this build only (guardBuild); written as before, so an older build reads them too
    root.set("hwDecode", json::Value::makeBool(settings.hwDecode));
    root.set("pictureRestoration", json::Value::makeBool(settings.pictureRestoration != 0));
    root.set("pictureMode", json::Value::makeString(enhance::pictureId(enhance::clampPicture(settings.pictureRestoration))));
    // NG26-FIX2: the target by name; the number of NG15-NG26 for older builds (50 FPS, which they lack, as 60 FPS)
    root.set("motionTarget", json::Value::makeString(enhance::smoothId(enhance::clampSmooth(settings.motionSmoothing))));
    root.set("motionSmoothing", json::Value::makeNumber(enhance::smoothLegacy(enhance::clampSmooth(settings.motionSmoothing))));
    root.set("hwDecodeExtended", json::Value::makeBool(settings.hwDecodeExtended));
    root.set("gpuDrawing", json::Value::makeBool(settings.gpuDrawing));
    root.set("guardBuild", json::Value::makeString(settings.guardBuild));
    {
        json::Value guards = json::Value::makeObject();
        auto put = [&](const char *key, const crashguard::Feature &f) {
            json::Value o = json::Value::makeObject();
            o.set("points", json::Value::makeInt(f.points));
            o.set("quiet", json::Value::makeInt(f.quiet));
            o.set("pausedStarts", json::Value::makeInt(f.pausedStarts));
            o.set("pauses", json::Value::makeInt(f.pauses));
            o.set("off", json::Value::makeBool(f.off));   // NATIVE6: no "retry" (NATIVE5-FIX6's setting is gone)
            guards.set(key, std::move(o));
        };
        put("hwDecode", settings.hwGuard);
        put("hwDecodeExtended", settings.extGuard);
        put("gpuDrawing", settings.gpuGuard);
        put("videoProcessing", settings.fxGuard);
        root.set("guards", std::move(guards));
    }
    root.set("audioLanguage", json::Value::makeString(settings.audioLanguage));
    root.set("subtitleMode", json::Value::makeString(SUB_MODES[(int) settings.subtitleMode]));
    root.set("subtitleLanguage", json::Value::makeString(settings.subtitleLanguage));
    {
        json::Value style = json::Value::makeObject();
        const substyle::Style st = substyle::clamp(settings.subtitleStyle);
        for (int f = 0; f < substyle::FIELDS; f++) {
            style.set(substyle::storageKey((substyle::Field) f),
                      json::Value::makeString(substyle::storageValue((substyle::Field) f, st[(substyle::Field) f])));
        }
        root.set("subtitleStyle", std::move(style));
    }
    root.set("resumeVod", json::Value::makeBool(settings.resumeVod));
    root.set("autoPlayNext", json::Value::makeBool(settings.autoPlayNextEpisode));
    root.set("autoPlayNextEpisode", json::Value::makeBool(settings.autoPlayNextEpisode));   // older builds
    root.set("nextEpisodeCardSeconds", json::Value::makeInt(clampNextCardSeconds(settings.nextCardSeconds)));
    root.set("dialogueEnhancement", json::Value::makeBool(settings.dialogueEnhancement));   // NG21
    root.set("nightMode", json::Value::makeBool(settings.nightMode));
#if V7_NATIVE
#endif
    root.set("audioDelayMs", json::Value::makeInt(audiofx::clampDelay(settings.audioDelayMs)));
#if V7_SMART_AUDIO
    root.set("smartAudioMatching", json::Value::makeBool(settings.smartAudioMatching));
#endif
    root.set("loadImages", json::Value::makeBool(settings.loadImages));
    root.set("connection", json::Value::makeString(connection::key(settings.connection)));
    root.set("videoAspect", json::Value::makeString(display::aspectKey(settings.videoAspect)));
    root.set("videoCrop", json::Value::makeString(display::cropKey(settings.videoCrop)));
    root.set("zoom", json::Value::makeInt(display::clampZoom(settings.zoomPercent)));
    root.set("retryDownloads", json::Value::makeBool(settings.retryDownloads));
    root.set("resumeDownloadsOnStart", json::Value::makeBool(settings.resumeDownloadsOnStart));
    root.set("torrentsAllowed", json::Value::makeBool(settings.torrentsAllowed));
    root.set("language", json::Value::makeString(i18n::code(i18n::fromCode(settings.language))));   // §10: a known code, else "en"
    root.set("keyboardLayout", json::Value::makeString(settings.keyboardLayout == "us" || settings.keyboardLayout == "tr"
                                                       ? settings.keyboardLayout : "auto"));
    int accent = palette::accentIndex(settings.accentColor.c_str());
    root.set("accentColor", json::Value::makeString(palette::ACCENTS[accent < 0 ? palette::DEFAULT_ACCENT : accent].key));
    root.set("uiDesign", json::Value::makeInt(UI_DESIGN));
    const int look = palette::lookIndex(settings.theme.c_str());
    root.set("theme", json::Value::makeString(palette::LOOKS[look < 0 ? palette::DEFAULT_LOOK : look].key));
    root.set("themeAccent", json::Value::makeBool(settings.themeAccent));
    json::Value colours = json::Value::makeObject();
    for (const auto &c: settings.themeColours) {
        const int tone = palette::toneIndex(c.second.tone.c_str()), chosen = palette::accentIndex(c.second.accent.c_str());
        if (palette::lookIndex(c.first.c_str()) < 0 || (tone < 0 && chosen < 0)) {
            continue;
        }
        json::Value one = json::Value::makeObject();
        if (tone >= 0) {
            one.set("colour", json::Value::makeString(palette::TONES[tone].key));
        }
        if (chosen >= 0) {
            one.set("accent", json::Value::makeString(palette::ACCENTS[chosen].key));
        }
        colours.set(c.first, std::move(one));
    }
    root.set("themeColours", std::move(colours));
    json::Value orders = json::Value::makeObject();
    for (const auto &o: settings.sortOrders) {
        orders.set(o.first, json::Value::makeString(o.second));
    }
    root.set("sortOrders", std::move(orders));
    json::Value order = json::Value::makeArray();
    for (const auto &f: settings.playlistOrder) {
        order.push(json::Value::makeString(f));
    }
    root.set("playlistOrder", std::move(order));
    json::Value hidden = json::Value::makeArray();
    for (const auto &f: settings.hiddenPlaylists) {
        hidden.push(json::Value::makeString(f));
    }
    root.set("hiddenPlaylists", std::move(hidden));
    // §9: only what a source sets; a source with nothing set is not written
    json::Value sources = json::Value::makeObject();
    for (const auto &e: settings.sourceOverrides) {
        const SourceOverrides &o = e.second;
        if (o.empty() || e.first.empty()) {
            continue;
        }
        json::Value v = json::Value::makeObject();
        if (o.audioLanguage) v.set("audioLanguage", json::Value::makeString(cleanCode(*o.audioLanguage)));
        if (o.subtitleMode) v.set("subtitleMode", json::Value::makeString(SUB_MODES[(int) *o.subtitleMode]));
        if (o.subtitleLanguage) v.set("subtitleLanguage", json::Value::makeString(cleanCode(*o.subtitleLanguage)));
        if (o.sourcePreference) v.set("sourcePreference", json::Value::makeString(sourcePreferenceKey(*o.sourcePreference)));
        if (o.streamFormat) v.set("streamFormat", json::Value::makeString(formatName(*o.streamFormat)));
        sources.set(e.first, std::move(v));
    }
    root.set("sourceSettings", std::move(sources));
    return json::write(root);
}

bool SettingsStore::deserialize(const std::string &text, std::string *error) {
    json::Value root;
    std::string err;
    if (!json::parse(text, root, &err) || !root.isObject()) {
        if (error) {
            *error = "settings.json is corrupt: " + err;
        }
        return false;
    }
    Settings s;  // unknown/missing keys keep defaults
    std::string fmt = root["streamFormat"].asString("auto");
    s.streamFormat = fmt == "ts" ? StreamFormat::Ts : fmt == "hls" ? StreamFormat::Hls : StreamFormat::Auto;
    std::string pref = root["sourcePreference"].asString("balanced");
    s.sourcePreference = pref == "picture" ? quality::Preference::Picture
                         : pref == "light" ? quality::Preference::Light : quality::Preference::Balanced;
    s.stability = StabilityPreset::Balanced;   // NG15: fixed; "playbackStability" of older files is not taken over
    // NG15: what a crash guard of THIS build turned off stays off; everything else is on (older builds' user choices
    // of these technical switches are not taken over)
    // NG16-FIX1: the guards' state (app/crash_guard.h) of this build; hwDecode / gpuDrawing / hwDecodeExtended are
    // decided again at every start from it (App), so a value written by an earlier build never holds a feature off
    if (root["guardBuild"].asString("\x01") == build) {
        s.guardBuild = build;
        // NATIVE6: hardware decoding's own rule (crashguard::judgeHardware): longer holds, never off; an old "retry"
        // (NATIVE5-FIX6's setting) is not read
        auto get = [&](const char *key, crashguard::Feature &f, bool hardware) {
            const json::Value &o = root["guards"][key];
            auto clampInt = [](int64_t v, int hi) { return (int) (v < 0 ? 0 : v > hi ? hi : v); };
            f.points = clampInt(o["points"].asInt(0), hardware ? crashguard::HW_STRIKES : 99);
            f.quiet = clampInt(o["quiet"].asInt(0), 99);
            f.pausedStarts = clampInt(o["pausedStarts"].asInt(0),
                                      hardware ? crashguard::HW_HOLD_MAX - 1 : crashguard::PAUSED_STARTS);
            f.pauses = clampInt(o["pauses"].asInt(0), hardware ? 99 : crashguard::MAX_PAUSES);
            f.off = !hardware && o["off"].asBool(false);
        };
        get("hwDecode", s.hwGuard, true);
        get("hwDecodeExtended", s.extGuard, true);
        get("gpuDrawing", s.gpuGuard, false);
        get("videoProcessing", s.fxGuard, false);
    }
    enhance::Picture mode = enhance::Picture::Original;
    if (root.has("pictureMode") && enhance::pictureFromId(root["pictureMode"].asString(), mode)) {
        s.pictureRestoration = (int) mode;   // NATIVE5
    } else if (root.has("pictureRestoration")) {
        s.pictureRestoration = root["pictureRestoration"].asBool(false) ? 1 : 0;   // NATIVE4's On is Auto now
    } else {
        // NG18 migration: Cinema, TV clean-up, Crisp and Sports were all a wish for a better picture
        const int64_t old = root["videoPicture"].asInt(0);
        s.pictureRestoration = old >= 1 && old <= 4 ? 1 : 0;
    }
    {
        // NG26-FIX2: "motionTarget" when this or a later build wrote it, else NG15-NG26's number (Match Screen -> 60 FPS)
        enhance::Smooth target = enhance::clampSmooth(s.motionSmoothing);
        if (!root.has("motionTarget") || !enhance::smoothFromId(root["motionTarget"].asString(), target)) {
            if (root.has("motionSmoothing")) {
                target = enhance::smoothFromLegacy(root["motionSmoothing"].asInt(-1), target);
            }
        }
        s.motionSmoothing = (int) target;
    }
    s.resumeVod = root["resumeVod"].asBool(s.resumeVod);
    s.audioLanguage = cleanCode(root["audioLanguage"].asString());
    s.subtitleMode = (tracks::SubtitleMode) indexOf(root["subtitleMode"].asString(), SUB_MODES, 3, 1);
    s.subtitleLanguage = cleanCode(root["subtitleLanguage"].asString());
    s.subtitleStyle = substyle::defaults();
    if (root["subtitleStyle"].isObject()) {
        const json::Value &st = root["subtitleStyle"];
        for (int f = 0; f < substyle::FIELDS; f++) {
            const auto field = (substyle::Field) f;
            s.subtitleStyle[field] = substyle::fromStorage(field, st[substyle::storageKey(field)].asString(),
                                                           s.subtitleStyle[field]);
        }
    } else {
        // settings from before NG16-FIX1: small / medium / large, bottom / raised, shadow on / off keep their look
        s.subtitleStyle[substyle::Size] = 1 + indexOf(root["subtitleSize"].asString(), SUB_SIZES, 3, 1);
        s.subtitleStyle[substyle::Position] = indexOf(root["subtitlePosition"].asString(), SUB_POSITIONS, 2, 0) == 1 ? 2 : 0;
        s.subtitleStyle[substyle::Shadow] = root["subtitleShadow"].asBool(false) ? 1 : 0;
    }
    s.autoPlayNextEpisode = root["autoPlayNext"].asBool(true);
    s.nextCardSeconds = clampNextCardSeconds((int) root["nextEpisodeCardSeconds"].asInt(45));
    s.dialogueEnhancement = root["dialogueEnhancement"].asBool(false);
    s.nightMode = root["nightMode"].asBool(false);
#if V7_NATIVE
    // NATIVE5: HDR is automatic (HDR10 when the screen reports it takes it); NATIVE3/4's "hdrOutput" and "hdrOutputMode"
    // are no longer read, and no longer written
#endif
    s.audioDelayMs = audiofx::clampDelay((int) root["audioDelayMs"].asInt(0));
#if V7_SMART_AUDIO
    s.smartAudioMatching = root["smartAudioMatching"].asBool(false);
#endif
    s.loadImages = root["loadImages"].asBool(s.loadImages);
    s.connection = connection::fromKey(root["connection"].asString());
    if (root["videoAspect"].isString() || root["videoCrop"].isString()) {
        s.videoAspect = display::aspectFromKey(root["videoAspect"].asString("source"));
        s.videoCrop = display::cropFromKey(root["videoCrop"].asString("none"));
    } else {
        // written before Aspect Ratio and Crop were separate: the old display mode's meaning
        display::migrateDisplayMode(root["displayMode"].asString("auto"), s.videoAspect, s.videoCrop);
    }
    s.zoomPercent = display::clampZoom((int) root["zoom"].asInt(100));
    s.retryDownloads = root["retryDownloads"].asBool(s.retryDownloads);
    s.resumeDownloadsOnStart = root["resumeDownloadsOnStart"].asBool(s.resumeDownloadsOnStart);
    s.torrentsAllowed = root["torrentsAllowed"].asBool(false);
    // NATIVE6: an older file's retryOnStall, motionSmoothing4k, showTechnicalInfo, truePeakLimiter, smoothScrolling
    // and torrent upload / cache / DHT / keep-sharing values are not read: those rows are gone, and a value saved by
    // an older build must not keep a behaviour the viewer can no longer see or change (Settings: the fixed values)
    // the language is only honoured from files written since the Language setting exists (version 2)
    std::string lang = root["version"].asInt(1) >= 2 ? root["language"].asString("en") : "en";
    s.language = i18n::code(i18n::fromCode(lang));   // §10: the seven UI languages; anything else is English
    std::string layout = root["keyboardLayout"].asString("auto");
    s.keyboardLayout = layout == "us" || layout == "tr" ? layout : "auto";
    // optional (added with V7 IPTV): missing or unknown -> the default accent
    int accent = palette::accentIndex(root["accentColor"].asString("").c_str());
    // the defaults of earlier designs become today's, V7 White, once: V7 Blue of files written before the V7 design (no
    // uiDesign), V7 Coral of NG16's (uiDesign 1, where Coral was the default). A colour the user picked (anything
    // else) stays; Blue or Coral picked after the update stays.
    const int64_t design = root["uiDesign"].asInt(0);
    if ((accent == palette::PREVIOUS_DEFAULT_ACCENT && design < 1) || (accent == palette::CORAL_ACCENT && design < 2)) {
        accent = palette::DEFAULT_ACCENT;
    }
    s.accentColor = palette::ACCENTS[accent < 0 ? palette::DEFAULT_ACCENT : accent].key;
    const int look = palette::lookIndex(root["theme"].asString("").c_str());
    s.theme = palette::LOOKS[look < 0 ? palette::DEFAULT_LOOK : look].key;
    s.themeAccent = root["themeAccent"].asBool(accent < 0 || accent == palette::DEFAULT_ACCENT);
    for (const auto &c: root["themeColours"].members()) {
        const int tone = palette::toneIndex(c.second["colour"].asString("").c_str()), chosen = palette::accentIndex(c.second["accent"].asString("").c_str());
        const int of = palette::lookIndex(c.first.c_str());
        if (of >= 0 && c.first == palette::LOOKS[of].key && (tone >= 0 || chosen >= 0)) {
            s.themeColours[c.first] = {tone < 0 ? "" : palette::TONES[tone].key, chosen < 0 ? "" : palette::ACCENTS[chosen].key};
        }
    }
    for (const auto &o: root["sortOrders"].members()) {
        std::string key = o.second.asString();
        if (o.first.size() <= 80 && iptv::sortModeFromKey(key) != iptv::SortMode::Provider) {
            s.sortOrders[o.first] = key;
        }
    }
    // file names only (a playlist folder entry): never a path
    auto plainName = [](const std::string &f) {
        return !f.empty() && f.size() <= 200 && f.find('/') == std::string::npos && f.find('\\') == std::string::npos
               && f[0] != '.';
    };
    for (const auto &f: root["playlistOrder"].items()) {
        std::string name = f.asString();
        if (plainName(name) && s.playlistOrder.size() < 500
            && std::find(s.playlistOrder.begin(), s.playlistOrder.end(), name) == s.playlistOrder.end()) {
            s.playlistOrder.push_back(name);
        }
    }
    for (const auto &f: root["hiddenPlaylists"].items()) {
        std::string name = f.asString();
        if (plainName(name) && s.hiddenPlaylists.size() < 500) {
            s.hiddenPlaylists.insert(name);
        }
    }
    // §9: a value that cannot be read is left unset (the source follows the global setting), never guessed
    for (const auto &e: root["sourceSettings"].members()) {
        if (e.first.empty() || e.first.size() > 80 || !e.second.isObject() || s.sourceOverrides.size() >= 200) {
            continue;
        }
        const json::Value &v = e.second;
        SourceOverrides o;
        if (v["audioLanguage"].isString()) o.audioLanguage = cleanCode(v["audioLanguage"].asString());
        if (v["subtitleMode"].isString()) {
            const int m = indexOf(v["subtitleMode"].asString(), SUB_MODES, 3, -1);
            if (m >= 0) o.subtitleMode = (tracks::SubtitleMode) m;
        }
        if (v["subtitleLanguage"].isString()) o.subtitleLanguage = cleanCode(v["subtitleLanguage"].asString());
        const std::string pref = v["sourcePreference"].asString();
        if (pref == "picture" || pref == "light" || pref == "balanced") {
            o.sourcePreference = pref == "picture" ? quality::Preference::Picture
                                 : pref == "light" ? quality::Preference::Light : quality::Preference::Balanced;
        }
        const std::string format = v["streamFormat"].asString();
        if (format == "auto" || format == "ts" || format == "hls") {
            o.streamFormat = format == "ts" ? StreamFormat::Ts : format == "hls" ? StreamFormat::Hls : StreamFormat::Auto;
        }
        if (!o.empty()) {
            s.sourceOverrides[e.first] = o;
        }
    }
    settings = s;
    return true;
}

bool SettingsStore::load(std::string *warning) {
    std::string path = fs::join(dir, "settings.json");
    if (!fs::exists(path) && !fs::exists(path + ".bak")) {
        return true;
    }
    std::string text, err;
    if (fs::readFile(path, text, 256 * 1024, &err) && deserialize(text, &err)) {
        return true;
    }
    std::string first = err;
    // the file that could not be read is kept as it is before any save replaces it (fs::keepDamagedCopy)
    std::string kept = fs::keepDamagedCopy(path);
    std::string note = kept.empty() ? "" : "; kept as " + kept.substr(kept.find_last_of("/\\") + 1);
    if (fs::readFile(path + ".bak", text, 256 * 1024, &err) && deserialize(text, &err)) {
        if (warning) {
            *warning = "settings.json unreadable (" + first + "), restored the previous copy" + note;
        }
        return true;
    }
    std::string keptBak = fs::keepDamagedCopy(path + ".bak");
    if (!keptBak.empty()) {
        note += "; previous copy kept as " + keptBak.substr(keptBak.find_last_of("/\\") + 1);
    }
    if (warning) {
        *warning = "settings reset to defaults: " + first + note;
    }
    settings = Settings();
    return false;
}

bool SettingsStore::save(std::string *error) {
    if (!fs::ensureDir(dir, error)) {
        return false;
    }
    return fs::writeFileAtomic(fs::join(dir, "settings.json"), serialize(), error);
}
