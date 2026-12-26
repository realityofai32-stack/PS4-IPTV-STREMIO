#include "film_bridge.h"

#include <algorithm>
#include <map>
#include <mutex>

#include <mpv/client.h>
#include <mpv/stream_cb.h>

#include "../platform/log.h"

namespace filmstream {
    namespace bridge {

        namespace {
            constexpr size_t REMEMBERED = 4;

            std::mutex g_mutex;
            std::map<int, std::weak_ptr<Film>> g_films;
            int g_next = 1;

            struct Cookie {
                std::shared_ptr<Film> film;
                int64_t pos = 0;
                std::atomic<bool> cancel{false};
            };

            int64_t readFn(void *cookie, char *buf, uint64_t nbytes) {
                auto *c = static_cast<Cookie *>(cookie);
                const int64_t n = c->film->read(c->pos, buf, (int64_t) std::min<uint64_t>(nbytes, 1u << 20), &c->cancel);
                if (n > 0) {
                    c->pos += n;
                }
                return n;   // 0: the end; -1: failed, closed or canceled
            }

            int64_t seekFn(void *cookie, int64_t offset) {
                auto *c = static_cast<Cookie *>(cookie);
                if (offset < 0) {
                    return MPV_ERROR_GENERIC;
                }
                c->pos = offset;
                c->film->seek(offset);
                return offset;
            }

            int64_t sizeFn(void *cookie) {
                auto *c = static_cast<Cookie *>(cookie);
                const int64_t size = c->film->size(&c->cancel);
                return size >= 0 ? size : (int64_t) MPV_ERROR_UNSUPPORTED;
            }

            void closeFn(void *cookie) {
                auto *c = static_cast<Cookie *>(cookie);
                c->film->close();
                delete c;
            }

            void cancelFn(void *cookie) {
                static_cast<Cookie *>(cookie)->cancel = true;
            }

            int openFn(void *, char *uri, mpv_stream_cb_info *info) {
                const int id = idOf(uri != nullptr ? uri : "");
                std::shared_ptr<Film> film;
                {
                    std::lock_guard<std::mutex> l(g_mutex);
                    auto it = g_films.find(id);
                    if (it != g_films.end()) {
                        film = it->second.lock();
                    }
                }
                if (!film) {
                    LOG_W("net", "film: %d is not open", id);
                    return MPV_ERROR_LOADING_FAILED;
                }
                auto *c = new Cookie();
                c->film = std::move(film);
                info->cookie = c;
                info->read_fn = readFn;
                info->seek_fn = seekFn;
                info->size_fn = sizeFn;
                info->close_fn = closeFn;
                info->cancel_fn = cancelFn;
                return 0;
            }
        }

        bool install(mpv_handle *handle) {
            return handle != nullptr && mpv_stream_cb_add_ro(handle, SCHEME, nullptr, openFn) >= 0;
        }

        std::string address(const std::shared_ptr<Film> &film) {
            std::lock_guard<std::mutex> l(g_mutex);
            const int id = g_next++;
            g_films[id] = film;
            while (g_films.size() > REMEMBERED) {
                g_films.erase(g_films.begin());
            }
            return std::string(SCHEME) + "://" + std::to_string(id);
        }

        int idOf(const std::string &address) {
            const std::string prefix = std::string(SCHEME) + "://";
            if (address.compare(0, prefix.size(), prefix) != 0 || address.size() == prefix.size()
                || address.size() > prefix.size() + 9) {
                return -1;
            }
            int id = 0;
            for (size_t i = prefix.size(); i < address.size(); i++) {
                if (address[i] < '0' || address[i] > '9') {
                    return -1;
                }
                id = id * 10 + (address[i] - '0');
            }
            return id;
        }
    }
}
