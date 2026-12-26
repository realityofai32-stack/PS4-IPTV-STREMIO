# Renders the real V7 interface on the PC (offscreen) for previews and controller navigation checks.
# Not part of the PS4 build. Headers: toolchain/host-ui/root (see README.md). Run build.sh.
cmake_minimum_required(VERSION 3.22)
project(v7_ui_preview C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 99)
set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(C2D "${REPO}/external/pplay-reference/libcross2d")
set(PPLAY "${REPO}/external/pplay-reference")
set(H "${REPO}/toolchain/host-ui/root/usr/include")
set(L /usr/lib/x86_64-linux-gnu)

file(GLOB C2D_SRC ${C2D}/source/widgets/*.cpp ${C2D}/source/skeleton/*.cpp ${C2D}/source/skeleton/sfml/*.cpp
        ${C2D}/source/skeleton/libconfig/*.c ${C2D}/source/platforms/gl2/*.cpp
        ${C2D}/source/platforms/gl2/shaders/*.cpp ${C2D}/source/platforms/posix/*.cpp
        ${C2D}/source/platforms/sdl2/*.cpp)
list(FILTER C2D_SRC EXCLUDE REGEX "sdl2_renderer\\.cpp$|physicsworld\\.cpp$")
file(GLOB_RECURSE APP_SRC CONFIGURE_DEPENDS ${REPO}/src/*.cpp)
list(FILTER APP_SRC EXCLUDE REGEX "/src/main\\.cpp$|/hwdec/validated/|/src/native/")
# next cycle: the preview is the features-off build (no Smart Audio Matching: private, CMakeLists.txt V7_SMART_AUDIO)
list(FILTER APP_SRC EXCLUDE REGEX "/src/sync/|/player/smart_audio\\.cpp$|/player/audio_match_job\\.cpp$|/screens/console_audio_validation\\.cpp$")
# NG26: V7_PREVIEW_CONSUMER=ON shows the consumer release's interface (no Validation, no engineering details), as the
# PS4 build with PS4IPTV_ENGINEERING=OFF / PS4IPTV_CONSOLE_TEST=OFF compiles it (CMakeLists.txt at the top)
option(V7_PREVIEW_CONSUMER "the consumer release's interface" OFF)
if (V7_PREVIEW_CONSUMER)
    list(FILTER APP_SRC EXCLUDE REGEX "/(screens/console_test_screen|app/console_test)\\.cpp$")
    list(FILTER APP_SRC EXCLUDE REGEX "/player/bench/")
endif ()
# the system's newer mpv header has one field less in this struct: a patched copy, the proven file is not changed
file(READ ${REPO}/src/player/pplay/mpv.cpp MPV_SRC)
string(REGEX REPLACE "nullptr,[ \n]*nullptr};" "nullptr};" MPV_SRC "${MPV_SRC}")
# newer mpv does not choose the libmpv video output by itself; no Lua helpers (yt-dlp), as on the PS4
string(REPLACE "set_option(handle, \"osd-scale\", \"0.5\");" "set_option(handle, \"osd-scale\", \"0.5\"); set_option(handle, \"vo\", \"libmpv\"); set_option(handle, \"load-scripts\", \"no\"); set_option(handle, \"ytdl\", \"no\");" MPV_SRC "${MPV_SRC}")
# mpv 0.38+ takes an index before the loadfile options; the PS4 has 0.34.1
string(REPLACE "type.c_str(), options.c_str()" "type.c_str(), \"-1\", options.c_str()" MPV_SRC "${MPV_SRC}")
file(WRITE ${CMAKE_BINARY_DIR}/generated/mpv_preview.cpp.new "${MPV_SRC}")
configure_file(${CMAKE_BINARY_DIR}/generated/mpv_preview.cpp.new ${CMAKE_BINARY_DIR}/generated/mpv_preview.cpp COPYONLY)
list(FILTER APP_SRC EXCLUDE REGEX "/pplay/mpv\\.cpp$")
list(APPEND APP_SRC ${REPO}/third_party/qrcodegen/qrcodegen.cpp)   # NG27-FIX1: the Stremio sign-in QR code
file(GLOB WEBP_SRC ${REPO}/third_party/libwebp/src/*/*.c)            # NG28: WebP posters (libwebp's decoder)
set_source_files_properties(${WEBP_SRC} PROPERTIES COMPILE_DEFINITIONS WEBP_USE_THREAD C_STANDARD 11)
list(APPEND APP_SRC ${WEBP_SRC})
add_executable(v7_ui_preview ${CMAKE_BINARY_DIR}/generated/mpv_preview.cpp preview_main.cpp ${APP_SRC} ${C2D_SRC}
        ${PPLAY}/src/media_info.cpp ${PPLAY}/src/utility.cpp)
# NG26: libass's headers for the subtitle preview (player/subtitle_render.cpp): the console's own (PacBrew 0.14.0), so
# the preview compiles against the API the console has; the system's libass.so.9 runs it (the same ABI)
set(PS4_ASS_H "${REPO}/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/ass")
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/generated/ass)
configure_file(${PS4_ASS_H}/ass.h ${CMAKE_BINARY_DIR}/generated/ass/ass.h COPYONLY)
configure_file(${PS4_ASS_H}/ass_types.h ${CMAKE_BINARY_DIR}/generated/ass/ass_types.h COPYONLY)
target_include_directories(v7_ui_preview PRIVATE ${CMAKE_BINARY_DIR}/generated ${REPO}/src ${REPO}/src/player/pplay ${PPLAY}/src
        ${REPO}/third_party/libwebp
        ${REPO}/third_party/stb   # 1.0.0: stb_image v2.34 (third_party/stb) before libcross2d's v2.23, as the PS4 build
        ${C2D}/include ${C2D}/source/skeleton/libconfig ${C2D}/source/platforms/posix
        ${H} ${H}/x86_64-linux-gnu ${H}/SDL2 ${H}/freetype2 ${H}/libpng16)
target_compile_definitions(v7_ui_preview PRIVATE __SDL2__ __GL2__ __GLES2__ __LINUX__ __CROSS2D__ LIBCONFIG_STATIC
        _GNU_SOURCE V7_UI_PREVIEW=1 PS4IPTV_FFMPEG_FORMATS=1 C2D_SCREEN_WIDTH=1920 C2D_SCREEN_HEIGHT=1080
        "APP_DATA_DIR=\"${CMAKE_BINARY_DIR}/data/\"")
# the app's own renderer file, with the buffer swap handed to preview_main.cpp (captures a frame before the swap)
set_source_files_properties(${REPO}/src/platform/sdl_renderer.cpp PROPERTIES COMPILE_DEFINITIONS
        "SDL_GL_SwapWindow=v7_preview_swap")
target_compile_options(v7_ui_preview PRIVATE -O1 -g -w)
# preview_main.cpp's "slow": the app's clock passes through it
target_link_options(v7_ui_preview PRIVATE LINKER:--wrap=_ZN6clockx9monotonicEv)
if (NOT V7_PREVIEW_CONSUMER)
    target_compile_definitions(v7_ui_preview PRIVATE PS4IPTV_CONSOLE_TEST=1 PS4IPTV_ENGINEERING=1)
endif ()
# NG25: the edition the preview shows (src/app/edition.h): build.sh passes PREVIEW_EDITION (default premium)
set(V7_PREVIEW_EDITION "premium" CACHE STRING "lite or premium")
if (V7_PREVIEW_EDITION STREQUAL "lite")
    target_compile_definitions(v7_ui_preview PRIVATE V7_EDITION_PREMIUM=0)
else ()
    target_compile_definitions(v7_ui_preview PRIVATE V7_EDITION_PREMIUM=1)
endif ()
option(V7_PREVIEW_SANITIZE "ASan + UBSan (bounds checks in the screens' own code)" OFF)
if (V7_PREVIEW_SANITIZE)
    target_compile_options(v7_ui_preview PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
            -fno-sanitize=vptr)
    target_link_options(v7_ui_preview PRIVATE -fsanitize=address,undefined)
endif ()
# NG27: the torrent engine against the PC build of the patched libtorrent (scripts/build-libtorrent.sh --host), with
# the console's configuration defines; only engine.cpp sees libtorrent (as in the PS4 build)
set(LT "${REPO}/toolchain/libtorrent-host")
if (NOT EXISTS "${LT}/lib/libtorrent-rasterbar.a")
    message(FATAL_ERROR "missing ${LT}: scripts/build-libtorrent.sh --host")
endif ()
file(STRINGS ${REPO}/scripts/libtorrent-ps4/defines.txt LT_DEFINE_LINES)
set(LT_DEFS TORRENT_V7_ORBIS_LIKE TORRENT_CLOCK_GETTIME_ID=1 TORRENT_USE_IOSTREAM=1)
foreach (d ${LT_DEFINE_LINES})
    string(REGEX REPLACE "#.*" "" d "${d}")
    string(STRIP "${d}" d)
    if (NOT d STREQUAL "")
        list(APPEND LT_DEFS "${d}")
    endif ()
endforeach ()
set_source_files_properties(${REPO}/src/torrent/engine.cpp PROPERTIES COMPILE_DEFINITIONS "${LT_DEFS}"
        COMPILE_OPTIONS "-isystem;${LT}/include;-isystem;${LT}/boost")
target_link_libraries(v7_ui_preview ${LT}/lib/libtorrent-rasterbar.a)
# NEXT1 P8: network shares against the PC build of libsmb2 (scripts/build-libsmb2.sh --host)
set(SMB2 "${REPO}/toolchain/libsmb2-host")
if (NOT EXISTS "${SMB2}/lib/libsmb2.a")
    message(FATAL_ERROR "missing ${SMB2}: scripts/build-libsmb2.sh --host")
endif ()
target_include_directories(v7_ui_preview SYSTEM PRIVATE ${SMB2}/include)
target_link_libraries(v7_ui_preview ${SMB2}/lib/libsmb2.a)
target_link_libraries(v7_ui_preview ${L}/libSDL2-2.0.so.0 ${L}/libGLESv2.so.2 ${L}/libfreetype.so.6
        ${L}/libfribidi.so.0 ${L}/libass.so.9 ${L}/libpng16.so.16 ${L}/libz.so.1 ${L}/libcurl.so.4 ${L}/libmpv.so.2
        ${L}/libavformat.so.62 ${L}/libavcodec.so.62 ${L}/libavutil.so.60 pthread dl)

# NATIVE cycle: a second program from the same objects, whose interface is drawn by the console's native path
# (src/native: its GL subset, and its kernel as C++) and not by OpenGL
option(V7_PREVIEW_NATIVE "also build v7_ui_preview_native" OFF)
if (V7_PREVIEW_NATIVE)
    add_executable(v7_ui_preview_native $<TARGET_OBJECTS:v7_ui_preview> native_host.cpp
            ${REPO}/src/native/gl_shim.cpp ${REPO}/src/native/ui_raster.cpp)
    get_target_property(_includes v7_ui_preview INCLUDE_DIRECTORIES)
    get_target_property(_libraries v7_ui_preview LINK_LIBRARIES)
    target_include_directories(v7_ui_preview_native PRIVATE ${_includes})
    target_link_libraries(v7_ui_preview_native ${_libraries})
    target_compile_options(v7_ui_preview_native PRIVATE -O2 -g -Wall)
    target_link_options(v7_ui_preview_native PRIVATE LINKER:--wrap=_ZN6clockx9monotonicEv)
    if (V7_PREVIEW_SANITIZE)   # its objects are v7_ui_preview's: the runtime has to be linked here too
        target_link_options(v7_ui_preview_native PRIVATE -fsanitize=address,undefined)
    endif ()
endif ()
