/* video-probe: phase-0 probe client — libmpv render API onto an EGL window
 * surface on a Lumen compositor.
 *
 * Plain C on purpose: standalone proof, not part of the main build
 * (scripts/video-probe/build.sh builds it against the system libraries).
 *
 *   ./probe /path/to/clip.mp4 [seconds]
 *
 * Chain: wl_display -> xdg_wm_base + wl_surface -> wl_egl_window ->
 * EGL window surface -> GLES3 context -> libmpv render API
 * (MPV_RENDER_API_OPENGL) rendering each frame into the window surface.
 * Logs "PROBE:" lines that prove the whole chain initialized and that
 * render frames advance (frame counter + mpv time-pos + hwdec-current).
 * Exits 0 when playback reaches EOF, 2 on error.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglplatform.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include "xdg-shell.h"

#define WIN_W 960
#define WIN_H 540

static struct wl_display* display;
static struct wl_compositor* compositor;
static struct xdg_wm_base* wm_base;
static struct wl_surface* surface;
static struct xdg_surface* xdg_surface;
static struct xdg_toplevel* toplevel;
static int configured;

static void handle_configure(void* data, struct xdg_surface* s, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(s, serial);
    configured = 1;
}
static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = handle_configure,
};

static void wm_ping(void* data, struct xdg_wm_base* b, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_ping,
};

static void registry_global(void* data, struct wl_registry* reg, uint32_t name, const char* iface,
                            uint32_t version) {
    (void)data;
    (void)version;
    if (strcmp(iface, wl_compositor_interface.name) == 0)
        compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 1);
    else if (strcmp(iface, xdg_wm_base_interface.name) == 0)
        wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
}
static void registry_global_remove(void* data, struct wl_registry* reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}
static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void* get_proc_address(void* ctx, const char* name) {
    (void)ctx;
    return (void*)eglGetProcAddress(name);
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

#define die(msg)                                                                                   \
    do {                                                                                           \
        fprintf(stderr, "PROBE: FAIL %s\n", msg);                                                  \
        return 2;                                                                                  \
    } while (0)

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: probe CLIP.mp4 [seconds]\n");
        return 2;
    }
    const char* clip = argv[1];
    double max_seconds = argc > 2 ? atof(argv[2]) : 1e9;

    display = wl_display_connect(NULL);
    if (!display)
        die("wl_display_connect (is WAYLAND_DISPLAY set / is the compositor up?)");
    printf("PROBE: wayland display connected\n");

    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    if (!compositor || !wm_base)
        die("compositor does not advertise wl_compositor + xdg_wm_base");
    xdg_wm_base_add_listener(wm_base, &wm_base_listener, NULL);

    surface = wl_compositor_create_surface(compositor);
    xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xdg_surface, &xdg_surface_listener, NULL);
    toplevel = xdg_surface_get_toplevel(xdg_surface);
    xdg_toplevel_set_title(toplevel, "lumen video-probe");
    wl_surface_commit(surface);
    while (!configured)
        wl_display_dispatch(display); /* the xdg configure handshake */
    printf("PROBE: xdg surface configured (%dx%d)\n", WIN_W, WIN_H);

    struct wl_egl_window* egl_window = wl_egl_window_create(surface, WIN_W, WIN_H);
    EGLDisplay egl_dpy = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, display, NULL);
    if (egl_dpy == EGL_NO_DISPLAY || !eglInitialize(egl_dpy, NULL, NULL))
        die("eglGetPlatformDisplay/eglInitialize");
    EGLint cfg_attribs[] = {EGL_SURFACE_TYPE,
                            EGL_WINDOW_BIT,
                            EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES3_BIT,
                            EGL_RED_SIZE,
                            8,
                            EGL_GREEN_SIZE,
                            8,
                            EGL_BLUE_SIZE,
                            8,
                            EGL_ALPHA_SIZE,
                            8,
                            EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    if (!eglChooseConfig(egl_dpy, cfg_attribs, &cfg, 1, &n) || n < 1)
        die("eglChooseConfig");
    EGLSurface egl_surf =
        eglCreateWindowSurface(egl_dpy, cfg, (EGLNativeWindowType)egl_window, NULL);
    if (egl_surf == EGL_NO_SURFACE)
        die("eglCreateWindowSurface");
    if (!eglBindAPI(EGL_OPENGL_ES_API))
        die("eglBindAPI");
    EGLint ctx_attribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
    EGLContext egl_ctx = eglCreateContext(egl_dpy, cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (egl_ctx == EGL_NO_CONTEXT || !eglMakeCurrent(egl_dpy, egl_surf, egl_surf, egl_ctx))
        die("eglMakeCurrent");
    printf("PROBE: EGL client API GLES context current on Lumen-provided EGL surface\n");

    mpv_handle* mpv = mpv_create();
    if (!mpv)
        die("mpv_create");
    mpv_set_option_string(mpv, "vo", "libmpv");
    /* vaauto was the classic alias; mpv 0.42 only takes auto/auto-safe/vaapi
     * ("Unsupported hwdec: vaauto", probed empirically) and auto picks vaapi
     * on this host. */
    mpv_set_option_string(mpv, "hwdec", "auto");
    if (mpv_initialize(mpv) < 0)
        die("mpv_initialize");

    mpv_opengl_init_params gl_init = {.get_proc_address = get_proc_address};
    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, (void*)MPV_RENDER_API_TYPE_OPENGL},
                                 {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
                                 {0, NULL}};
    mpv_render_context* mpv_gl;
    if (mpv_render_context_create(&mpv_gl, mpv, params) < 0)
        die("mpv_render_context_create (MPV_RENDER_API_OPENGL)");
    /* The line the phase-0 gate looks for: */
    printf("PROBE: MPV_RENDER_API_OPENGL initialized on Lumen-provided EGL surface\n");

    const char* cmd[] = {"loadfile", clip, NULL};
    if (mpv_command(mpv, cmd) < 0)
        die("loadfile");
    printf("PROBE: loadfile %s (hwdec=auto)\n", clip);

    long frames = 0;
    double t0 = now_s(), last_log = t0, hwdec_logged = 0;
    int eof = 0;
    while (!eof) {
        wl_display_dispatch_pending(display);
        if (wl_display_get_error(display) != 0)
            die("wayland display error");
        if (configured && (mpv_render_context_update(mpv_gl) & MPV_RENDER_UPDATE_FRAME)) {
            mpv_opengl_fbo fbo = {0, WIN_W, WIN_H, 0};
            int flip = 1; /* window surface: GL y axis is inverted */
            mpv_render_param rp[] = {
                {MPV_RENDER_PARAM_OPENGL_FBO, &fbo}, {MPV_RENDER_PARAM_FLIP_Y, &flip}, {0, NULL}};
            if (mpv_render_context_render(mpv_gl, rp) >= 0 && eglSwapBuffers(egl_dpy, egl_surf)) {
                mpv_render_context_report_swap(mpv_gl);
                frames++;
            }
        }
        wl_display_flush(display);
        struct pollfd pfd = {wl_display_get_fd(display), POLLIN, 0};
        poll(&pfd, 1, 10);
        if (pfd.revents & POLLIN)
            wl_display_dispatch(display);

        mpv_event* ev = mpv_wait_event(mpv, 0);
        if (ev->event_id == MPV_EVENT_FILE_LOADED)
            printf("PROBE: file loaded, playback started\n");
        else if (ev->event_id == MPV_EVENT_END_FILE) {
            mpv_event_end_file* ef = ev->data;
            eof = 1;
            if (ef->reason != MPV_END_FILE_REASON_EOF)
                die("END_FILE without EOF (decode/playback error)");
        } else if (ev->event_id == MPV_EVENT_SHUTDOWN)
            die("mpv shutdown");

        double now = now_s();
        if (now - last_log >= 1.0) {
            last_log = now;
            char* hwdec = NULL;
            double pos = -1;
            mpv_get_property(mpv, "hwdec-current", MPV_FORMAT_STRING, &hwdec);
            mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &pos);
            printf("PROBE: frames=%ld time-pos=%.1fs hwdec-current=%s\n", frames, pos,
                   hwdec ? hwdec : "?");
            if (!hwdec_logged && hwdec && hwdec[0] && strcmp(hwdec, "?") != 0) {
                printf("PROBE: active hwdec resolved: %s\n", hwdec);
                hwdec_logged = 1;
            }
            mpv_free(hwdec);
            if (now - t0 > max_seconds)
                break;
        }
    }
    printf("PROBE: done frames=%ld elapsed=%.1fs\n", frames, now_s() - t0);

    mpv_render_context_free(mpv_gl);
    mpv_terminate_destroy(mpv);
    eglMakeCurrent(egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(egl_dpy, egl_ctx);
    eglDestroySurface(egl_dpy, egl_surf);
    eglTerminate(egl_dpy);
    wl_egl_window_destroy(egl_window);
    xdg_toplevel_destroy(toplevel);
    xdg_surface_destroy(xdg_surface);
    wl_surface_destroy(surface);
    xdg_wm_base_destroy(wm_base);
    wl_compositor_destroy(compositor);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    printf("PROBE: PASS\n");
    return 0;
}
