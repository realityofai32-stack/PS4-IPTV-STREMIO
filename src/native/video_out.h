// SPDX-License-Identifier: GPL-3.0-only
// V7 native video path: the console's video output (libSceVideoOut), looked up at run time and never linked (a
// program that imported the graphics libraries did not start on this console, HWDG00010). Display buffers are the
// caller's direct memory; the GPU (compose.cl) or the processor writes them; a flip shows one on a vertical blank.
//
// Structures and numbers: shadPS4's model of the library (GPL-2.0-or-later; facts only, no code), the OpenOrbis
// toolchain's headers and stub names. Every call can be traced (setTrace): the native lab writes a durable line before
// and after each, so a crash names the call. Nothing here has been on a console before the native lab (NATIVE cycle).
#ifndef V7_NATIVE_VIDEO_OUT_H
#define V7_NATIVE_VIDEO_OUT_H

#include <cstdint>
#include <string>

namespace native {

    using TraceFn = bool (*)(const char *format, ...);

    void setTrace(TraceFn trace);

    // what the system's video output reports
    struct Resolution {
        int32_t fullWidth = 0, fullHeight = 0, paneWidth = 0, paneHeight = 0;
        uint64_t refreshRate = 0;   // REFRESH_*
        float screenInches = 0;
        uint16_t flags = 0;
    };

    struct FlipStatus {
        uint64_t count = 0, processTime = 0, tsc = 0;
        int64_t flipArg = -1;
        uint64_t submitTsc = 0;
        int32_t gcQueue = 0, pending = 0, currentBuffer = -1;
    };

    struct VblankStatus {
        uint64_t count = 0, processTime = 0, tsc = 0;   // processTime: microseconds
        uint8_t flags = 0;
    };

    enum : uint64_t {
        REFRESH_UNKNOWN = 0, REFRESH_23_98 = 1, REFRESH_50 = 2, REFRESH_59_94 = 3, REFRESH_119_88 = 13,
        REFRESH_ANY = ~0ull
    };
    enum : uint8_t { COLORIMETRY_BT2020_PQ = 12, COLORIMETRY_ANY = 0xff };
    enum : uint64_t { CAPABILITY_BT2020_PQ = 0x80 };

    const char *refreshName(uint64_t rate);

    double refreshHz(uint64_t rate);   // 0: unknown

    class VideoOut {
    public:
        // finds or loads the library and its functions; error: what is missing
        bool load(std::string &info, std::string &error);

        bool loaded() const { return fn.open != nullptr; }

        int open();               // >= 0: open (the handle is kept); < 0: the system's error

        int close();

        bool isOpen() const { return handle >= 0; }

        int resolution(Resolution &r);

        int capability(uint64_t &caps);

        // the output mode: colorimetry (COLORIMETRY_*), refresh (REFRESH_*); everything else left to the system
        int configure(uint8_t colorimetry, uint64_t refresh);

        // EXPERIMENTAL (unknown arguments): sceVideoOutGetCurrentOutputMode_(handle, mode, sizeof mode). raw gets the
        // 32-byte mode as the system wrote it. Only the native lab calls it, journaled, quarantined after a crash.
        int currentMode(uint8_t raw[32]);

        // count buffers of one format at [start, start + count): returns the group index (>= 0) or an error
        int registerBuffers(int start, void *const *addresses, int count, uint32_t format, uint32_t width,
                            uint32_t height, uint32_t pitchInPixels);

        int unregisterBuffers(int group);

        int flip(int index, int64_t arg);    // on the next vertical blank

        int flipStatus(FlipStatus &s);

        int vblank(VblankStatus &s);

        static double sinceBlank(const VblankStatus &s);   // s since that refresh; negative: not known

        // waits until the flip with `arg` is on screen (or `seconds` passed): true when it is
        bool waitFlip(int64_t arg, double seconds);

        // the vertical blanks' rate over `seconds`, measured (Hz; 0 when not measurable)
        double measureRefresh(double seconds);

        int handleValue() const { return handle; }

    private:
        struct Functions {
            int32_t (*open)(int32_t, int32_t, int32_t, const void *) = nullptr;
            int32_t (*close)(int32_t) = nullptr;
            void (*setAttribute)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
            int32_t (*registerBuffers)(int32_t, int32_t, void *const *, int32_t, const void *) = nullptr;
            int32_t (*unregisterBuffers)(int32_t, int32_t) = nullptr;
            int32_t (*submitFlip)(int32_t, int32_t, int32_t, int64_t) = nullptr;
            int32_t (*getFlipStatus)(int32_t, void *) = nullptr;
            int32_t (*getVblankStatus)(int32_t, void *) = nullptr;
            int32_t (*getResolutionStatus)(int32_t, void *) = nullptr;
            void (*modeSetAny)(void *, uint32_t) = nullptr;
            int32_t (*configureOutputMode)(int32_t, uint32_t, const void *, const void *, uint32_t, uint32_t) = nullptr;
            int32_t (*getDeviceCapabilityInfo)(int32_t, void *, uint32_t) = nullptr;
            int32_t (*getCurrentOutputMode)(int32_t, void *, uint32_t) = nullptr;
        } fn;
        int handle = -1;
    };
}

#endif
