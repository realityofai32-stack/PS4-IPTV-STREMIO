// SPDX-License-Identifier: GPL-3.0-only
#include "video_out.h"

#include <cstring>

namespace native {

    namespace {
        bool noTrace(const char *, ...) { return true; }

        TraceFn trace = noTrace;

        // shadPS4's layouts; every buffer the system writes is larger than its structure (a firmware that writes more
        // never writes past it)
        struct Mode {
            uint32_t size;
            uint8_t encoding, range, colorimetry, depth;
            uint64_t refreshRate;
            uint64_t resolution;
            uint8_t reserved[8];
        };
        static_assert(sizeof(Mode) == 32, "VideoOut mode");

        struct RawFlipStatus {
            uint64_t count, processTime, tsc;
            int64_t flipArg;
            uint64_t submitTsc, reserved0;
            int32_t gcQueue, pending, currentBuffer;
            uint32_t reserved1;
        };
        static_assert(sizeof(RawFlipStatus) == 64, "VideoOut flip status");

        struct RawVblank {
            uint64_t count, processTime, tsc, reserved;
            uint8_t flags, pad[7];
        };

        struct RawResolution {
            int32_t fullWidth, fullHeight, paneWidth, paneHeight;
            uint64_t refreshRate;
            float screenInches;
            uint16_t flags, reserved0;
            uint32_t reserved1[3];
        };
    }

    void setTrace(TraceFn t) { trace = t != nullptr ? t : noTrace; }

    const char *refreshName(uint64_t rate) {
        switch (rate) {
            case REFRESH_23_98: return "23.98 Hz";
            case REFRESH_50: return "50 Hz";
            case REFRESH_59_94: return "59.94 Hz";
            case REFRESH_119_88: return "119.88 Hz";
            case REFRESH_ANY: return "any";
            case REFRESH_UNKNOWN: return "unknown";
            default: return "other";
        }
    }

    double refreshHz(uint64_t rate) {
        switch (rate) {
            case REFRESH_23_98: return 24000.0 / 1001;
            case REFRESH_50: return 50;
            case REFRESH_59_94: return 60000.0 / 1001;
            case REFRESH_119_88: return 120000.0 / 1001;
            default: return 0;
        }
    }
}

#ifdef __PS4__

#include <orbis/libkernel.h>

namespace native {

    namespace {
        int loadedModule(const char *name) {
            OrbisKernelModule handles[256];
            size_t count = 0;
            if (sceKernelGetModuleList(handles, 256, &count) != 0) {
                return -1;
            }
            for (size_t i = 0; i < count && i < 256; i++) {
                OrbisKernelModuleInfo info;
                memset(&info, 0, sizeof(info));
                info.size = sizeof(info);
                if (sceKernelGetModuleInfo(handles[i], &info) == 0 && strstr(info.name, name) != nullptr) {
                    return (int) handles[i];
                }
            }
            return -1;
        }

        // its address, which must lie in an executable part of the module
        void *find(int module, const char *name) {
            void *address = nullptr;
            if (sceKernelDlsym(module, name, &address) != 0 || address == nullptr) {
                return nullptr;
            }
            OrbisKernelModuleInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (sceKernelGetModuleInfo(module, &info) != 0) {
                return nullptr;
            }
            const auto at = (uintptr_t) address;
            for (uint32_t i = 0; i < info.segmentCount && i < 4; i++) {
                const auto start = (uintptr_t) info.segmentInfo[i].address;
                if (at >= start && at - start < info.segmentInfo[i].size && (info.segmentInfo[i].prot & 4) != 0) {
                    return address;
                }
            }
            return nullptr;
        }

        template<typename F>
        bool resolve(int module, const char *name, F &f, std::string &missing) {
            void *address = find(module, name);
            memcpy(&f, &address, sizeof(f));
            if (address == nullptr) {
                missing += (missing.empty() ? "" : ", ") + std::string(name);
            }
            return address != nullptr;
        }
    }

    bool VideoOut::load(std::string &info, std::string &error) {
        if (loaded()) {
            return true;
        }
        trace("BEFORE find libSceVideoOut");
        int module = loadedModule("libSceVideoOut.");
        trace("AFTER find libSceVideoOut handle=%d", module);
        const bool before = module >= 0;
        if (!before) {
            const char *word = sceKernelGetFsSandboxRandomWord();   // never logged
            if (word == nullptr || word[0] == 0 || strlen(word) > 64 || strchr(word, '/') != nullptr) {
                error = "no sandbox folder";
                return false;
            }
            const std::string path = "/" + std::string(word) + "/common/lib/libSceVideoOut.sprx";
            trace("BEFORE sceKernelLoadStartModule libSceVideoOut");
            module = (int) sceKernelLoadStartModule(path.c_str(), 0, nullptr, 0, nullptr, nullptr);
            trace("AFTER sceKernelLoadStartModule libSceVideoOut rc=0x%08x", (unsigned) module);
            if (module < 0) {
                error = "libSceVideoOut not loaded";
                return false;
            }
        }
        std::string missing, optional;
        Functions f;
        resolve(module, "sceVideoOutOpen", f.open, missing);
        resolve(module, "sceVideoOutClose", f.close, missing);
        resolve(module, "sceVideoOutSetBufferAttribute", f.setAttribute, missing);
        resolve(module, "sceVideoOutRegisterBuffers", f.registerBuffers, missing);
        resolve(module, "sceVideoOutUnregisterBuffers", f.unregisterBuffers, missing);
        resolve(module, "sceVideoOutSubmitFlip", f.submitFlip, missing);
        resolve(module, "sceVideoOutGetFlipStatus", f.getFlipStatus, missing);
        resolve(module, "sceVideoOutGetVblankStatus", f.getVblankStatus, missing);
        resolve(module, "sceVideoOutGetResolutionStatus", f.getResolutionStatus, missing);
        resolve(module, "sceVideoOutModeSetAny_", f.modeSetAny, optional);
        resolve(module, "sceVideoOutConfigureOutputMode_", f.configureOutputMode, optional);
        resolve(module, "sceVideoOutGetDeviceCapabilityInfo_", f.getDeviceCapabilityInfo, optional);
        resolve(module, "sceVideoOutGetCurrentOutputMode_", f.getCurrentOutputMode, optional);
        info = std::string("libSceVideoOut ") + (before ? "was loaded" : "loaded now");
        if (!optional.empty()) {
            info += "; missing (optional): " + optional;
        }
        if (!missing.empty()) {
            error = info + "; missing: " + missing;
            return false;
        }
        fn = f;
        return true;
    }

    int VideoOut::open() {
        if (handle >= 0) {
            return handle;
        }
        trace("BEFORE sceVideoOutOpen(system user, main bus)");
        const int rc = fn.open ? fn.open(0xff, 0, 0, nullptr) : -1;
        trace("AFTER sceVideoOutOpen rc=0x%08x", (unsigned) rc);
        if (rc >= 0) {
            handle = rc;
        }
        return rc;
    }

    int VideoOut::close() {
        if (handle < 0) {
            return 0;
        }
        trace("BEFORE sceVideoOutClose");
        const int rc = fn.close(handle);
        trace("AFTER sceVideoOutClose rc=0x%08x", (unsigned) rc);
        handle = -1;
        return rc;
    }

    int VideoOut::resolution(Resolution &r) {
        alignas(8) uint8_t buffer[128] = {};
        const int rc = fn.getResolutionStatus(handle, buffer);
        RawResolution raw;
        memcpy(&raw, buffer, sizeof(raw));
        r.fullWidth = raw.fullWidth, r.fullHeight = raw.fullHeight, r.paneWidth = raw.paneWidth,
        r.paneHeight = raw.paneHeight, r.refreshRate = raw.refreshRate, r.screenInches = raw.screenInches,
        r.flags = raw.flags;
        return rc;
    }

    int VideoOut::capability(uint64_t &caps) {
        if (!fn.getDeviceCapabilityInfo) {
            return -1;
        }
        alignas(8) uint8_t buffer[64] = {};
        trace("BEFORE sceVideoOutGetDeviceCapabilityInfo_");
        const int rc = fn.getDeviceCapabilityInfo(handle, buffer, 8);
        trace("AFTER sceVideoOutGetDeviceCapabilityInfo_ rc=0x%08x", (unsigned) rc);
        memcpy(&caps, buffer, 8);
        return rc;
    }

    int VideoOut::configure(uint8_t colorimetry, uint64_t refresh) {
        if (!fn.modeSetAny || !fn.configureOutputMode) {
            return -1;
        }
        alignas(8) uint8_t buffer[64];
        memset(buffer, 0, sizeof(buffer));
        fn.modeSetAny(buffer, sizeof(Mode));
        Mode m;
        memcpy(&m, buffer, sizeof(m));
        m.size = sizeof(Mode);
        m.colorimetry = colorimetry;
        m.refreshRate = refresh;
        memcpy(buffer, &m, sizeof(m));
        trace("BEFORE sceVideoOutConfigureOutputMode_ colorimetry=%u refresh=%s", colorimetry, refreshName(refresh));
        const int rc = fn.configureOutputMode(handle, 0, buffer, nullptr, sizeof(Mode), 0);
        trace("AFTER sceVideoOutConfigureOutputMode_ rc=0x%08x", (unsigned) rc);
        return rc;
    }

    int VideoOut::currentMode(uint8_t raw[32]) {
        if (!fn.getCurrentOutputMode) {
            return -1;
        }
        alignas(8) uint8_t buffer[256];
        memset(buffer, 0, sizeof(buffer));
        const uint32_t size = sizeof(Mode);
        memcpy(buffer, &size, 4);
        trace("BEFORE sceVideoOutGetCurrentOutputMode_ (experimental arguments)");
        const int rc = fn.getCurrentOutputMode(handle, buffer, sizeof(Mode));
        trace("AFTER sceVideoOutGetCurrentOutputMode_ rc=0x%08x", (unsigned) rc);
        memcpy(raw, buffer, 32);
        return rc;
    }

    int VideoOut::registerBuffers(int start, void *const *addresses, int count, uint32_t format, uint32_t width,
                                  uint32_t height, uint32_t pitch) {
        alignas(8) uint8_t attribute[128];
        memset(attribute, 0, sizeof(attribute));
        fn.setAttribute(attribute, format, 1 /* linear */, 0 /* 16:9 */, width, height, pitch);
        trace("BEFORE sceVideoOutRegisterBuffers start=%d count=%d format=0x%08x %ux%u pitch=%u linear", start, count,
              format, width, height, pitch);
        const int rc = fn.registerBuffers(handle, start, addresses, count, attribute);
        trace("AFTER sceVideoOutRegisterBuffers rc=0x%08x", (unsigned) rc);
        return rc;
    }

    int VideoOut::unregisterBuffers(int group) {
        trace("BEFORE sceVideoOutUnregisterBuffers group=%d", group);
        const int rc = fn.unregisterBuffers(handle, group);
        trace("AFTER sceVideoOutUnregisterBuffers rc=0x%08x", (unsigned) rc);
        return rc;
    }

    int VideoOut::flip(int index, int64_t arg) { return fn.submitFlip(handle, index, 1 /* vsync */, arg); }

    int VideoOut::flipStatus(FlipStatus &s) {
        alignas(8) uint8_t buffer[128] = {};
        const int rc = fn.getFlipStatus(handle, buffer);
        RawFlipStatus raw;
        memcpy(&raw, buffer, sizeof(raw));
        s.count = raw.count, s.processTime = raw.processTime, s.tsc = raw.tsc, s.flipArg = raw.flipArg,
        s.submitTsc = raw.submitTsc, s.gcQueue = raw.gcQueue, s.pending = raw.pending,
        s.currentBuffer = raw.currentBuffer;
        return rc;
    }

    int VideoOut::vblank(VblankStatus &s) {
        alignas(8) uint8_t buffer[128] = {};
        const int rc = fn.getVblankStatus(handle, buffer);
        RawVblank raw;
        memcpy(&raw, buffer, sizeof(raw));
        s.count = raw.count, s.processTime = raw.processTime, s.tsc = raw.tsc, s.flags = raw.flags;
        return rc;
    }

    double VideoOut::sinceBlank(const VblankStatus &s) {
        const uint64_t now = sceKernelGetProcessTime();
        return s.processTime == 0 || now < s.processTime ? -1 : (double) (now - s.processTime) * 1e-6;
    }

    bool VideoOut::waitFlip(int64_t arg, double seconds) {
        const uint64_t until = sceKernelGetProcessTime() + (uint64_t) (seconds * 1e6);
        FlipStatus s;
        while (sceKernelGetProcessTime() < until) {
            if (flipStatus(s) == 0 && s.flipArg == arg && s.pending == 0) {
                return true;
            }
            sceKernelUsleep(500);
        }
        return false;
    }

    double VideoOut::measureRefresh(double seconds) {
        VblankStatus a, b;
        if (vblank(a) != 0) {
            return 0;
        }
        sceKernelUsleep((unsigned) (seconds * 1e6));
        if (vblank(b) != 0 || b.processTime <= a.processTime || b.count <= a.count) {
            return 0;
        }
        return (double) (b.count - a.count) * 1e6 / (double) (b.processTime - a.processTime);
    }
}

#else   // the PC: nothing to show on (the native lab's logic is tested on the console; compose.cl on the PC)

namespace native {
    bool VideoOut::load(std::string &, std::string &error) {
        error = "no video output on this system";
        return false;
    }
    int VideoOut::open() { return -1; }
    int VideoOut::close() { return 0; }
    int VideoOut::resolution(Resolution &) { return -1; }
    int VideoOut::capability(uint64_t &) { return -1; }
    int VideoOut::configure(uint8_t, uint64_t) { return -1; }
    int VideoOut::currentMode(uint8_t *) { return -1; }
    int VideoOut::registerBuffers(int, void *const *, int, uint32_t, uint32_t, uint32_t, uint32_t) { return -1; }
    int VideoOut::unregisterBuffers(int) { return -1; }
    int VideoOut::flip(int, int64_t) { return -1; }
    int VideoOut::flipStatus(FlipStatus &) { return -1; }
    int VideoOut::vblank(VblankStatus &) { return -1; }
    double VideoOut::sinceBlank(const VblankStatus &) { return -1; }

    bool VideoOut::waitFlip(int64_t, double) { return false; }
    double VideoOut::measureRefresh(double) { return 0; }
}

#endif
