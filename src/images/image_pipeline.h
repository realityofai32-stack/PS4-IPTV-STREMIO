// One image load as run on a worker thread (host-testable; the HTTP fetch is injected):
//   disk cache (fresh) -> decode
//   otherwise download -> content checks -> decode -> store in the disk cache
//   download failed but a stale cached copy exists -> use the stale copy
// A cached file that does not decode is deleted and downloaded again once. Every failure is classified
// for the scheduler: RetryLater (network) or Permanent (HTTP error status, not an image, undecodable).

#ifndef PS4IPTV_IMAGES_IMAGE_PIPELINE_H
#define PS4IPTV_IMAGES_IMAGE_PIPELINE_H

#include <functional>
#include <string>
#include <vector>

#include "disk_cache.h"
#include "image_decode.h"
#include "image_scheduler.h"

namespace images {

    struct FetchResponse {
        bool networkError = false;   // no HTTP response (DNS, connect, TLS, timeout, canceled)
        long status = 0;
        std::string contentType;
        std::string body;
        std::string detail;          // for the log (never the URL)
    };

    using Fetcher = std::function<FetchResponse(const std::string &normalizedUrl)>;

    struct Box {
        int w;
        int h;
    };

    struct LoadOutcome {
        Scheduler::Result result = Scheduler::Result::Permanent;
        std::vector<Image> variants;   // one per requested box, when result == Ok
        int sourceW = 0;               // the decoded source image, before any downscale (for the log)
        int sourceH = 0;
        bool fromDisk = false;
        bool staleUsed = false;
        bool standIn = false;          // it is the second address's picture
        std::string detail;            // failure reason / notes for the log
    };

    // maxDimension: source images larger than this (either side) are refused before decoding (Permanent)
    LoadOutcome loadImage(const std::string &normalizedUrl, DiskCache &disk, const Fetcher &fetch, int64_t now,
                          const std::vector<Box> &boxes, int maxDimension = MAX_DIMENSION);

    // the same with a second address for the picture ("" = none; asked for when it is needed): used where the first gives
    // nothing, and at once where it is on the disk already while the first's server has not proved itself (`good`)
    using Second = std::function<std::string()>;

    LoadOutcome loadImage(const std::string &normalizedUrl, const Second &second, const std::function<bool()> &good,
                          DiskCache &disk, const Fetcher &fetch, int64_t now, const std::vector<Box> &boxes,
                          int maxDimension = MAX_DIMENSION);

    // a picture nobody looks at yet: only onto the disk, not decoded (images/ahead.h). took: bytes that came
    struct AheadOutcome {
        bool there = false, stored = false, network = false;   // on the disk already / now; false: the request failed
        size_t took = 0;
        std::string detail;
    };

    AheadOutcome loadAhead(const std::string &normalizedUrl, DiskCache &disk, const Fetcher &fetch, int64_t now);

    AheadOutcome loadAhead(const std::string &normalizedUrl, const Second &second, DiskCache &disk, const Fetcher &fetch,
                           int64_t now);
}

#endif // PS4IPTV_IMAGES_IMAGE_PIPELINE_H
