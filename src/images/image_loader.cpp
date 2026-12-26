#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "image_loader.h"
#include "image_key.h"
#include "picture_hosts.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../ui2/ui2.h"

namespace {
    const int MAX_UPLOADS_PER_FRAME = 2;         // texture creation is cheap, but never a burst per frame
    const size_t MEMORY_ENTRIES = 320;
    const int64_t MEMORY_BYTES = images::art::MEMORY_BYTES;
    const size_t MAX_IMAGE_BYTES = 3u * 1024 * 1024;

    // A power-of-two RGBA page with the image in its top-left corner, uploaded once. Same texture type
    // and CPU->GPU path (lock, write the CPU copy, unlock = glTexSubImage2D) as the glyph atlas pages.
    // Afterwards the CPU copy is released: these textures are never locked again (GLTexture's destructor
    // only frees `pixels` when it is set).
    // exact (the large kinds): the texture is exactly the image, clamped to its edges - complete for a
    // non-power-of-two size in core GLES2 (images/art_sizes.h).
    std::shared_ptr<c2d::Texture> makeTexture(const images::Image &img, int64_t &bytes, bool exact,
                                              c2d::Vector2i &pageSize) {
        if (!img.valid()) {
            return nullptr;
        }
        images::art::Page page = images::art::page(img.w, img.h, exact);
        int tw = page.w;
        int th = page.h;
        auto *tex = new c2d::C2DTexture(c2d::Vector2f((float) tw, (float) th), c2d::Texture::Format::RGBA8);
        void *pixels = nullptr;
        int pitch = 0;
        if (!tex->available || tex->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr || pitch < tw * 4) {
            delete tex;
            return nullptr;
        }
        auto *dst = (uint8_t *) pixels;
        memset(dst, 0, (size_t) pitch * (size_t) th);
        for (int y = 0; y < img.h; y++) {
            memcpy(dst + (size_t) y * (size_t) pitch, &img.rgba[(size_t) y * (size_t) img.w * 4], (size_t) img.w * 4);
        }
        tex->unlock();
        free(tex->pixels);
        tex->pixels = nullptr;
        if (exact) {
            glBindTexture(GL_TEXTURE_2D, tex->texID);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        bytes += page.bytes;
        pageSize = {tw, th};
        return ui2::texture(tex, page.bytes);   // given back in batches (ui2/deferred_free.h)
    }

    // one request for a picture; took / seconds: what came, and how long it took
    images::FetchResponse fetchPicture(const std::string &u, const CancelToken &token, size_t &took, double &seconds, bool ahead = false) {
        images::FetchResponse f;
        if (images::hosts().down(u, clockx::monotonic())) {
            f.networkError = true;
            f.detail = "its server does not answer (left alone for a while)";
            return f;
        }
        http::Request req;
        req.url = u;
        req.connectTimeoutMs = images::standins().of(u, false).empty() ? 12000 : 5000;     // another address waits
        req.totalTimeoutMs = 45000;
        req.stallTimeoutS = 20;
        req.maxBytes = MAX_IMAGE_BYTES;
        req.cancel = token.shared();
        req.credentials = false;   // artwork: an https -> http redirect carries nothing secret
        req.background = ahead;    // nobody waits for it
        req.retries = 0;           // images have their own back-off (images::loadImage)
        http::Response r = http::get(req);
        if (r.status > 0) {
            images::hosts().answered(u, clockx::monotonic());
        } else if (r.error == http::Error::Dns || r.error == http::Error::Connect || r.error == http::Error::Timeout
                   || r.error == http::Error::Tls || r.error == http::Error::TlsCertificate || r.error == http::Error::Interrupted) {
            if (images::hosts().silent(u, clockx::monotonic())) {
                LOG_W("images", "a picture server does not answer (%s) while others do: left alone for a while", http::describe(r).c_str());
            }
        }
        f.status = r.status;
        f.contentType = r.contentType;
        f.body = std::move(r.body);
        f.detail = http::describe(r);
        if (r.error == http::Error::TooLarge) {
            f.status = 413;                // permanent: never retried
        } else if (r.error == http::Error::HttpsUnsupported || r.error == http::Error::Redirect
                   || r.error == http::Error::TlsCertificate) {
            f.status = 0;                  // permanent: not http(s), refused redirect, untrusted certificate
        } else if (r.error != http::Error::None) {
            f.networkError = true;         // retried after a back-off
        }
        if (r.ok()) {
            took = f.body.size();
            seconds = r.seconds;
        }
        return f;
    }

    char kindChar(ImageKind k) {
        return (char) ('0' + (int) k);
    }
}

// Texture pages are powers of two (makeTexture), so a box is chosen by the page it lands in:
//   Poster       170 x 255 -> 256 x 256 page, 256 KiB (as 140 x 210 was): the grid's 166 x 249 tile and the Home
//                card's 170 x 255 poster are drawn at ~1:1 instead of the 1.19x upscale of v2
//   PosterLarge  400 x 600 -> 512 x 1024, 2 MiB: the 320 x 480 movie poster, and the detail pages' poster-derived
//                backdrop
//   Backdrop (1280 x 720, 3.52 MiB, images/art_sizes.h) and the pages' own kinds: exact-size textures
// Every texture counts against the one byte-bounded LRU (MEMORY_BYTES): bigger images mean fewer cached ones,
// never a higher peak.
std::vector<images::Box> ImageLoader::boxes(ImageKind kind) {
    switch (kind) {
        case ImageKind::Poster:
            return {{170, 255}};
        case ImageKind::PosterLarge:
            return {{400, 600}};
        case ImageKind::Backdrop:
            return {images::art::BACKDROP};
        case ImageKind::PosterGrid:
            return {{214, 321}};
        case ImageKind::Wide:
            return {{308, 174}};
        case ImageKind::Stage:
            return {{768, 432}};
        case ImageKind::PosterCard:
            return {{272, 408}};
        case ImageKind::PosterSmall:
            return {{124, 186}};       // drawn 116 x 174: a poster of another shape still fills it
        default:
            return {{96, 52}, {340, 190}};
    }
}

int ImageLoader::maxSourceDimension(ImageKind kind) {
    if (kind == ImageKind::Wide || kind == ImageKind::Stage) {
        return images::art::BACKDROP_MAX_SOURCE;   // the same pictures as Backdrop
    }
    return kind == ImageKind::Backdrop ? images::art::BACKDROP_MAX_SOURCE : images::MAX_DIMENSION;
}

bool ImageLoader::exactPage(ImageKind kind) {
    return kind >= ImageKind::Backdrop;
}

ImageLoader::ImageLoader(JobSystem &j, const std::string &cacheDir)
        : jobs(j), memory(MEMORY_ENTRIES, MEMORY_BYTES) {
    images::DiskCache::Config cfg;
    cfg.dir = cacheDir;
    cfg.maxBytes = 224ll * 1024 * 1024;    // what was fetched ahead (at most 40 MiB a run) beside what was looked at
    cfg.trimTo = 192ll * 1024 * 1024;
    cfg.maxFileBytes = MAX_IMAGE_BYTES;
    disk = std::make_shared<images::DiskCache>(cfg);
}

ImageLoader::~ImageLoader() {
    *alive = false;
}

void ImageLoader::setEnabled(bool enabled) {
    if (enabled != on) {
        on = enabled;
        if (!on) {
            scheduler.want({}, now);
        }
        gen++;
    }
}

void ImageLoader::setConnection(const connection::Rules &rules) {
    scheduler.setMaxInFlight(rules.pictures);
    ahead.setLimits(rules.first, rules.most);
    if (rules.small != smallPosters) {
        smallPosters = rules.small;
        normalizedUrls.clear();     // the pictures in memory stay: their pages ask again under the address used now
        gen++;
    }
}

const std::string &ImageLoader::normalized(const std::string &raw) {
    auto it = normalizedUrls.find(raw);
    if (it != normalizedUrls.end()) {
        return it->second;
    }
    if (normalizedUrls.size() > 8192) {
        normalizedUrls.clear();
    }
    std::string u = images::normalizeUrl(raw);
    if (smallPosters && !u.empty()) {
        // the larger one is used where it is on the disk already
        std::string small = connection::smallPoster(u);
        if (small != u && disk->has(u, clockx::unixNow()) != 1) {
            u = std::move(small);
        }
    }
    return normalizedUrls.emplace(raw, std::move(u)).first->second;
}

std::string ImageLoader::key(ImageKind kind, const std::string &raw) {
    const std::string &u = normalized(raw);
    return u.empty() ? std::string() : kindChar(kind) + u;
}

void ImageLoader::want(const std::vector<ImageRequest> &requests) {
    std::vector<std::string> list;
    if (on) {
        list.reserve(requests.size());
        for (const auto &r: requests) {
            if (!r.url.empty()) {
                list.push_back(key(r.kind, r.url));
            }
        }
    }
    scheduler.want(list, now);
    wanted = list;
    // NG28: loads of images scrolled away give their place to wanted ones (not at once: a load about to end is kept)
    if (scheduler.queued() > 0 && scheduler.inFlight() > 0) {
        for (const std::string &k: scheduler.unwanted(list)) {
            auto f = flights.find(k);
            if (f != flights.end() && now - f->second.started >= CANCEL_AFTER) {
                f->second.token.cancel();
                scheduler.cancel(k);
                flights.erase(f);
            }
        }
    }
}

int ImageLoader::retryFailed() {
    const int n = scheduler.retryFailed();
    images::hosts().forget();
    if (n > 0) {
        LOG_I("images", "%d failed image(s) will be tried again", n);
    }
    return n;
}

void ImageLoader::want(const std::vector<std::string> &logoUrls) {
    std::vector<ImageRequest> requests;
    requests.reserve(logoUrls.size());
    for (const auto &u: logoUrls) {
        requests.push_back({ImageKind::Logo, u});
    }
    want(requests);
}

bool ImageLoader::failed(ImageKind kind, const std::string &url) {
    if (!on || url.empty()) {
        return false;
    }
    std::string k = key(kind, url);
    return !k.empty() && scheduler.state(k) == images::Scheduler::State::Failed;
}

std::shared_ptr<ImageSet> ImageLoader::get(ImageKind kind, const std::string &url) {
    if (!on || url.empty()) {
        return nullptr;
    }
    std::string k = key(kind, url);
    if (k.empty()) {
        return nullptr;
    }
    std::shared_ptr<ImageSet> *v = memory.get(k);
    return v ? *v : nullptr;
}

bool ImageLoader::update(double t) {
    now = t;
    if (on) {
        for (std::string k = scheduler.next(); !k.empty(); k = scheduler.next()) {
            auto a = aheadFlights.find(k.substr(1));
            if (a != aheadFlights.end()) {
                a->second.token.cancel();      // the page asks for it itself now
                ahead.ended(a->second.item, images::Ahead::End::There, 0, 0, now);
                aheadFlights.erase(a);
            }
            start(k);
        }
    }
    fetchAhead();
    bool changed = false;
    for (int i = 0; i < MAX_UPLOADS_PER_FRAME && !decoded.empty(); i++) {
        std::shared_ptr<Pending> p = decoded.front();
        decoded.pop_front();
        finish(p);
        changed = true;
    }
    return changed;
}

void ImageLoader::start(const std::string &k) {
    auto pending = std::make_shared<Pending>();
    pending->key = k;
    pending->kind = (ImageKind) (k[0] - '0');
    pending->url = k.substr(1);
    std::shared_ptr<images::DiskCache> cache = disk;
    std::weak_ptr<bool> weak = alive;
    std::vector<images::Box> variantBoxes = boxes(pending->kind);
    int maxSource = maxSourceDimension(pending->kind);
    flights[k] = {jobs.submit(JobPriority::Low, "image", [pending, cache, variantBoxes, maxSource](const CancelToken &token) {
        images::Fetcher fetch = [&token, pending](const std::string &u) { return fetchPicture(u, token, pending->took, pending->seconds); };
        const std::string &url = pending->url;
        const bool large = pending->kind == ImageKind::PosterLarge;
        pending->outcome = images::loadImage(url, [&token, &url, large] { return token.canceled() ? std::string() : images::standins().of(url, large); },
                                             [&url] { return images::hosts().good(url); }, *cache, fetch, clockx::unixNow(), variantBoxes, maxSource);
        if (pending->kind == ImageKind::Logo && !pending->outcome.variants.empty()) {
            const images::Image &i = pending->outcome.variants[0];
            long long sum = 0, seen = 0;
            for (size_t p = 0; p + 3 < i.rgba.size(); p += 4) {
                if (i.rgba[p + 3] >= 128) {
                    sum += (i.rgba[p] * 54 + i.rgba[p + 1] * 183 + i.rgba[p + 2] * 19) >> 8;
                    seen++;
                }
            }
            // a logo on its own opaque surface needs none; a dark one on a transparent ground does
            pending->dark = seen > 0 && seen < (long long) (i.rgba.size() / 4) * 95 / 100 && sum / seen < 90;
        } else if (!pending->outcome.variants.empty()) {
            const images::Image &i = pending->outcome.variants[0];
            pending->corners = images::cornersOf(i.rgba.data(), i.w, i.h, i.w * 4);
        }
    }, [this, weak, pending]() {
        if (weak.lock()) {
            decoded.push_back(pending);
        }
    }), now};
}

void ImageLoader::likely(const std::vector<Likely> &pictures) {
    std::vector<images::Ahead::Item> items;
    items.reserve(pictures.size());
    for (const Likely &l: pictures) {
        const std::string &u = normalized(l.url);
        if (!u.empty()) {
            items.push_back({u, l.large});
        }
    }
    ahead.plan(std::move(items));
}

void ImageLoader::setAhead(AheadMode mode) {
    if (mode == AheadMode::Quiet && aheadMode != AheadMode::Quiet) {
        stopAhead(0);
        quietPages();
    }
    ahead.setGentle(mode == AheadMode::Gentle);
    aheadMode = mode;
}

// UI7: a stream opens: pictures of the pages behind it stop as well, at once (they are asked for again after it); what
// the page on top wants goes on
void ImageLoader::quietPages() {
    int stopped = 0;
    for (const std::string &k: scheduler.unwanted(wanted)) {
        auto f = flights.find(k);
        if (f != flights.end()) {
            f->second.token.cancel();
            scheduler.cancel(k);
            flights.erase(f);
            stopped++;
        }
    }
    if (stopped > 0) {
        LOG_I("images", "%d picture(s) of the pages stopped for the stream", stopped);
    }
}

void ImageLoader::stopAhead(double olderThan) {
    for (auto it = aheadFlights.begin(); it != aheadFlights.end();) {
        if (now - it->second.started < olderThan) {
            ++it;
            continue;
        }
        it->second.token.cancel();         // a cancelled job reports nothing (JobSystem)
        ahead.ended(it->second.item, images::Ahead::End::Cancelled, 0, 0, now);
        it = aheadFlights.erase(it);
    }
}

void ImageLoader::fetchAhead() {
    if (!on) {
        return;
    }
    if (scheduler.queued() > 0 && !aheadFlights.empty()) {
        stopAhead(0.7);        // the page waits for pictures: what is nearly here may end, the rest gives way
    }
    if (ahead.speed() != saidSpeed) {
        static const char *const NAMES[] = {"unknown", "slow", "fair", "good", "fast"};   // i18n-exempt: log values
        saidSpeed = ahead.speed();
        LOG_I("images", "pictures ahead: the connection is %s (%zu of %zu asked for, %lld KiB so far)", NAMES[(int) saidSpeed],
              ahead.position(), ahead.size(), (long long) (ahead.fetched() / 1024));
    }
    if ((aheadMode != AheadMode::Free && aheadMode != AheadMode::Gentle) || scheduler.queued() > 0 || scheduler.inFlight() > 1) {
        return;
    }
    images::Ahead::Item item;
    const int64_t wall = clockx::unixNow();
    for (int looked = 0; looked < 24 && ahead.next(now, 3 - scheduler.inFlight() - ahead.inFlight(), item); looked++) {
        if (disk->has(item.url, wall) == 1) {
            ahead.ended(item, images::Ahead::End::There, 0, 0, now);
            continue;
        }
        struct Fetched {
            images::AheadOutcome outcome;
            size_t took = 0;
            double seconds = 0;
        };
        auto result = std::make_shared<Fetched>();
        std::shared_ptr<images::DiskCache> cache = disk;
        std::weak_ptr<bool> weak = alive;
        const std::string url = item.url;
        const CancelToken token = jobs.submit(JobPriority::Low, "image-ahead", [result, cache, url](const CancelToken &t) {
            images::Fetcher fetch = [&t, result](const std::string &u) { return fetchPicture(u, t, result->took, result->seconds, true); };
            result->outcome = images::loadAhead(url, [&t, &url] { return t.canceled() ? std::string() : images::standins().of(url, false); },
                                                *cache, fetch, clockx::unixNow());
            if (result->outcome.network && images::hosts().down(url, clockx::monotonic())) {
                result->outcome.network = false;        // this server only: the next picture's turn
            }
        }, [this, weak, result, url]() {
            if (!weak.lock()) {
                return;
            }
            auto f = aheadFlights.find(url);
            if (f == aheadFlights.end()) {
                return;
            }
            const images::Ahead::Item done = f->second.item;
            aheadFlights.erase(f);
            const images::AheadOutcome &o = result->outcome;
            ahead.took(result->took, result->seconds);
            ahead.ended(done, o.there ? images::Ahead::End::There : o.stored ? images::Ahead::End::Stored
                              : o.network ? images::Ahead::End::Network : images::Ahead::End::Unusable, o.took, result->seconds, now);
            LOG_V("images", "picture ahead %s: %s%s, %zu KiB in %.2f s", images::cacheKey(url).c_str(),
                  o.there ? "there already" : o.stored ? "stored" : "not stored: ", o.detail.c_str(), o.took / 1024, result->seconds);
        });
        aheadFlights[url] = {token, item, now};
    }
}

void ImageLoader::finish(const std::shared_ptr<Pending> &p) {
    flights.erase(p->key);
    ahead.took(p->took, p->seconds);
    const images::LoadOutcome &o = p->outcome;
    std::string hash = images::cacheKey(p->url);   // logged instead of the URL
    if (o.result != images::Scheduler::Result::Ok || o.variants.empty()) {
        scheduler.finished(p->key, o.result == images::Scheduler::Result::Ok ? images::Scheduler::Result::Permanent
                                                                             : o.result, now);
        LOG_I("images", "image %s unavailable (%s): %s", hash.c_str(),
              o.result == images::Scheduler::Result::RetryLater
              ? ("retry " + std::to_string(scheduler.failures(p->key)) + " later").c_str() : "placeholder",
              o.detail.c_str());
        if (p->kind == ImageKind::Backdrop) {
            gen++;   // screens waiting for this backdrop rebind and show their poster fallback
        }
        return;
    }
    auto set = std::make_shared<ImageSet>();
    set->source = {o.sourceW, o.sourceH};
    set->dark = p->dark;
    set->corners = p->corners;
    int64_t bytes = 0;
    const bool exact = exactPage(p->kind);
    for (const auto &v: o.variants) {
        ImageVariant iv;
        iv.texture = makeTexture(v, bytes, exact, iv.page);
        iv.size = {v.w, v.h};
        if (!iv.texture) {
            scheduler.finished(p->key, images::Scheduler::Result::RetryLater, now);
            LOG_W("images", "image %s: texture creation failed", hash.c_str());
            return;
        }
        set->variants.push_back(iv);
    }
    for (const auto &evicted: memory.put(p->key, set, bytes)) {
        scheduler.forget(evicted);
    }
    if (p->kind == ImageKind::Backdrop) {
        // never a pile of 3.5 MiB backdrops: the oldest leaves memory (a screen still showing it keeps it alive)
        backdropKeys.erase(std::remove(backdropKeys.begin(), backdropKeys.end(), p->key), backdropKeys.end());
        backdropKeys.push_back(p->key);
        while ((int) backdropKeys.size() > MAX_BACKDROPS) {
            memory.erase(backdropKeys.front());
            scheduler.forget(backdropKeys.front());
            backdropKeys.pop_front();
        }
    }
    scheduler.finished(p->key, images::Scheduler::Result::Ok, now);
    gen++;
    if (exact) {
        // the large art: what the provider sent and what it became, so a soft picture can be traced to its source
        const ImageVariant &v = set->variants[0];
        LOG_I("images", "large image %s kind %d: source %dx%d -> texture %dx%d (page %dx%d exact, %lld KiB)%s",
              hash.c_str(), (int) p->kind, o.sourceW, o.sourceH, v.size.x, v.size.y, v.page.x, v.page.y,
              (long long) (bytes / 1024), o.fromDisk ? " from disk" : "");
    }
    if (o.standIn && !o.fromDisk) {
        standInsShown++;
        if (standInsShown <= 3 || standInsShown % 50 == 0) {
            LOG_I("images", "cover %s: Stremio's own poster of the title (%d so far): %s", hash.c_str(), standInsShown, o.detail.c_str());
        }
    }
    LOG_V("images", "image %s kind %d ready: %s%s (memory %d images, %lld KiB)", hash.c_str(), (int) p->kind,
          o.detail.c_str(), o.fromDisk ? " from disk" : "", (int) memory.size(), (long long) (memory.bytes() / 1024));
}

void ImageLoader::clearCache(std::function<void(int64_t)> done) {
    memory.clear();     // widgets keep what they show until they rebind
    backdropKeys.clear();
    stopAhead(0);
    ahead.forget();
    scheduler.reset();
    gen++;
    std::shared_ptr<images::DiskCache> cache = disk;
    auto freed = std::make_shared<int64_t>(0);
    std::weak_ptr<bool> weak = alive;
    jobs.submit(JobPriority::High, "clear-images", [cache, freed](const CancelToken &) {
        *freed = cache->clear();
    }, [this, weak, freed, done]() {
        if (weak.lock()) {
            diskUsage = 0;
            LOG_I("images", "image cache cleared: %lld KiB freed", (long long) (*freed / 1024));
            if (done) {
                done(*freed);
            }
        }
    });
}

void ImageLoader::refreshDiskUsage(std::function<void()> done) {
    std::shared_ptr<images::DiskCache> cache = disk;
    auto bytes = std::make_shared<int64_t>(0);
    std::weak_ptr<bool> weak = alive;
    jobs.submit(JobPriority::Low, "image-cache-size", [cache, bytes](const CancelToken &) {
        *bytes = cache->totalBytes();
    }, [this, weak, bytes, done]() {
        if (weak.lock()) {
            diskUsage = *bytes;
            if (done) {
                done();
            }
        }
    });
}
