// SPDX-License-Identifier: GPL-3.0-only
// V7 native video path: libcross2d's SDL renderer without a window and without OpenGL. It stands in for
// src/platform/sdl_renderer.cpp in the V7_NATIVE build: SDL gives the controllers (and the sound, sdl2_audio.cpp), the
// picture is src/native/screen.h's.
#include "cross2d/c2d.h"

#include "../platform/log.h"
#include "../platform/sdl_renderer_shutdown.h"
#include "gl_shim.h"
#include "screen.h"
#include "../ui2/frame_stats.h"

using namespace c2d;

namespace {
    int screenWidth = 1920, screenHeight = 1080;
}

// gl_renderer.cpp asks the window for the size of the picture (linked with --wrap)
extern "C" void __wrap_SDL_GL_GetDrawableSize(SDL_Window *, int *w, int *h) {
    if (w != nullptr) *w = screenWidth;
    if (h != nullptr) *h = screenHeight;
}

SDL2Renderer::SDL2Renderer(const Vector2f &s) : GLRenderer(s) {
    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_NOPARACHUTE) < 0) {
        LOG_E("native", "SDL_Init: %s", SDL_GetError());
        return;
    }
    if (s.x > 0 && s.y > 0) {
        screenWidth = (int) s.x;
        screenHeight = (int) s.y;
    }
    setSize((float) screenWidth, (float) screenHeight);
    std::string error;
    if (!native::screen::open(screenWidth, screenHeight, error)) {
        LOG_E("native", "no picture: %s", error.c_str());
        return;
    }
    GLRenderer::initGL();
    available = true;
}

void SDL2Renderer::flip(bool draw, bool inputs) {
    native::screen::beginDrawing();
    GLRenderer::flip(draw, inputs);
    const double from = native::screen::seconds();
    native::screen::present();
    ui2::presentSeconds() += native::screen::seconds() - from;
}

void SDL2Renderer::delay(unsigned int ms) { SDL_Delay(ms); }

SDL_Window *SDL2Renderer::getWindow() { return nullptr; }

SDL_GLContext SDL2Renderer::getContext() { return nullptr; }

void SDL2Renderer::exitCallback() {}

// after the app and everything it drew with are gone (main.cpp): the output must be closed before the process ends
void v7_sdl_shutdown() {
    native::screen::close();
    if (SDL_WasInit(0)) SDL_Quit();
}
