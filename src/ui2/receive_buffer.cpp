
#include "receive_buffer.h"

#include <sys/socket.h>
#include <unistd.h>

#include "../platform/log.h"

namespace receivebuffer {

    namespace {
        int of(int fd) {
            int v = 0;
            socklen_t len = sizeof(v);
            return getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &v, &len) == 0 ? v : 0;
        }

        Size find() {
            Size s;
            const int fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0) {
                LOG_W("net", "receive buffer: no socket to ask with");
                return s;
            }
            s.system = s.used = of(fd);
            for (int want = WANTED; want >= LEAST && want > s.system; want /= 2) {
                if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &want, sizeof(want)) == 0 && of(fd) > s.system) {
                    s.used = of(fd);
                    s.asked = want;
                    break;
                }
            }
            close(fd);
            LOG_I("net", "receive buffer: the system's %d KB; streams ask for %d KB and get %d KB", s.system / 1024,
                  s.asked / 1024, s.used / 1024);
            return s;
        }
    }

    const Size &size() {
        static const Size s = find();
        return s;
    }

    std::string option(const std::string &address, const Size &s) {
        const bool network = address.compare(0, 7, "http://") == 0 || address.compare(0, 8, "https://") == 0;
        const bool here = address.compare(0, 16, "http://127.0.0.1") == 0;      // V7's own bridge (torrents)
        return network && !here && s.asked > 0 ? "stream-lavf-o-append=recv_buffer_size=" + std::to_string(s.asked) : "";   // i18n-exempt: mpv option
    }

    std::string option(const std::string &address) { return option(address, size()); }
}

