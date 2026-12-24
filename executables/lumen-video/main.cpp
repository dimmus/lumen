// lumen-video — a minimal file player on the Lumen UI stack: the ADR-010 UI engine draws
// the overlay controls, libmpv's render API (MPV_RENDER_API_OPENGL) renders the video.
//
//   lumen-video FILE
//
// The window is the usual lx.app toplevel, translucent (opaque = false). The video is NOT
// in the UI tree: it renders onto a wl_subsurface of the window's surface, placed below it
// and desynchronized (mpv paces its own commits; the UI stays free-running and idle-parked
// per G1). The subsurface's input region is empty, so every seat event lands on the UI
// surface and its controls. The GL chain is the phase-0 probe's (scripts/video-probe/
// probe.c, evidence/2026-12-22-video-egl-probe — GO): wl_egl_window → EGL window surface →
// GLES 3 context on the connection's native display, mpv renders into fbo 0 and
// eglSwapBuffers commits the subsurface. The egl window is sized in surface-local px (the
// window's logical size, its buffer_scale mirrored); the fbo dims come from
// wl_egl_window_get_attached_size, so whatever the driver attaches is what mpv paints.
//
// Controls (lx.ui, lumen.video.ui): play/pause, seek bar, time display, volume, fullscreen
// — nothing more by design. The reducer state is the single UI truth: user actions reach
// mpv / the toplevel through the bridge, and the engine mirrors mpv's own numbers back at
// 2 Hz, dispatching only actual changes (no repaints without damage).
//
// Instrumentation (the `video` trace category, grep-stable text — the fuel of the
// video-bench comparison): once a second (paused or playing)
//
//   t=<time-pos>s/<duration> hwdec=<hwdec-current> drop=<vo>+<decoder> fps=<estimated-vf-fps>
//
// plus one "hwdec active" line when hardware decoding resolves — or a warning
// when it does not resolve and the video is decoded in software (which costs
// CPU and the decoder's frame pool in RAM), state lines on
// pause/play/volume/seek/fullscreen, mpv's own warn+ diagnostics ("mpv[<prefix>] …",
// requested via mpv_request_log_messages), and a final "done" line with the presented-frame
// count. No config keys, no env vars, no files: everything above is the program's own
// stdout/stderr (LUMEN_LOG governs the level, like every Lumen executable).
//
// Teardown order is the reverse of the build (libmpv's threads stop before the EGL
// display and the Wayland proxies go), and the exit is clean: no leaked wl_buffers.

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

import std;

import lx.app;
import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.trace;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;
import lumen.video.ui;

namespace {

constexpr lx::trace::category log_video{"video"};

using lumen::video::action_kind;
using lumen::video::fmt_time;
using lumen::video::hwdec_report;
using lumen::video::hwdec_verdict;
using lumen::video::k_seek_steps;
using lumen::video::player_action;
using lumen::video::player_bridge;
using lumen::video::player_reducer;
using lumen::video::player_state;
using lumen::video::set_bridge;

void usage() {
    std::println("usage: lumen-video FILE  (a media file libmpv can play)");
}

// libmpv resolves GL through this (the EGL context is current when it asks).
void* gl_proc_address(void*, const char* name) {
    return reinterpret_cast<void*>(eglGetProcAddress(name));
}

// ── the player ──
// Owns the video path (subsurface + EGL + mpv render context) and the mpv core, and is an
// event source on the application's loop: mpv's wakeup/update callbacks (its threads) wake
// an eventfd, the loop dispatches, and everything else — event pump, frame render, state
// mirror, stats, geometry sync — runs on the UI thread only. A 2 Hz timer_source owns the
// mirror/stats/geometry so they keep running while paused (mpv silent, no wakeups): the
// first measured run without it never resized the video into a fullscreen configure and
// emitted no stats at all.
class video_player final : public lx::runtime::event_source {
public:
    video_player() = default;
    ~video_player() override { stop(); }
    video_player(const video_player&) = delete;
    video_player& operator=(const video_player&) = delete;

    [[nodiscard]] lx::result<void> start(lx::app::application& app, lx::app::window& win,
                                         const char* file) {
        app_ = &app;
        win_ = &win;
        started_ns_ = now_ns();

        // ── the video surface: a dedicated wl_surface under the UI surface ──
        auto* const wl = static_cast<struct wl_display*>(app.display().native());
        auto* const compositor = static_cast<struct wl_compositor*>(
            app.display().native_global(lx::wayland::global_kind::compositor));
        auto* const subcompositor = static_cast<struct wl_subcompositor*>(
            app.display().native_global(lx::wayland::global_kind::subcompositor));
        if (!wl || !compositor || !subcompositor)
            return lx::make_error(lx::wayland_err::bind_failed,
                                  "wl_compositor / wl_subcompositor missing");
        parent_ = static_cast<struct wl_surface*>(win.surface().native());
        video_surface_ = wl_compositor_create_surface(compositor);
        video_sub_ = wl_subcompositor_get_subsurface(subcompositor, video_surface_, parent_);
        if (!parent_ || !video_surface_ || !video_sub_)
            return lx::make_error(lx::wayland_err::bind_failed, "video subsurface create failed");
        wl_subsurface_set_desync(video_sub_);
        wl_subsurface_set_position(video_sub_, 0, 0);
        wl_subsurface_place_below(video_sub_, parent_);
        // Input stays on the UI surface: every click lands on the controls.
        struct wl_region* none = wl_compositor_create_region(compositor);
        wl_surface_set_input_region(video_surface_, none);
        wl_region_destroy(none);

        // The egl window speaks surface-local px; the buffer scale mirrors the window's.
        const lx::size2i logical = win.logical_size();
        logical_w_ = logical.width > 0 ? logical.width : 960;
        logical_h_ = logical.height > 0 ? logical.height : 540;
        synced_scale_ = std::max(win.buffer_scale(), 1);
        wl_surface_set_buffer_scale(video_surface_, synced_scale_);
        egl_window_ = wl_egl_window_create(video_surface_, logical_w_, logical_h_);
        if (!egl_window_)
            return lx::make_error(lx::gl_err::target_failed, "wl_egl_window_create failed");
        // What the driver will attach before the first swap lands (logical × scale).
        attached_w_ = logical_w_ * synced_scale_;
        attached_h_ = logical_h_ * synced_scale_;

        // ── EGL/GLES: the probe-proven chain on the connection's display ──
        egl_dpy_ = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, wl, nullptr);
        if (egl_dpy_ == EGL_NO_DISPLAY || !eglInitialize(egl_dpy_, nullptr, nullptr))
            return lx::make_error(lx::gl_err::no_context, "EGL display init failed");
        const EGLint cfg_attribs[] = {EGL_SURFACE_TYPE,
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
        EGLConfig cfg{};
        EGLint n = 0;
        if (!eglChooseConfig(egl_dpy_, cfg_attribs, &cfg, 1, &n) || n < 1)
            return lx::make_error(lx::gl_err::no_context, "eglChooseConfig found no config");
        egl_surf_ =
            eglCreateWindowSurface(egl_dpy_, cfg, (EGLNativeWindowType)egl_window_, nullptr);
        if (egl_surf_ == EGL_NO_SURFACE)
            return lx::make_error(lx::gl_err::target_failed, "eglCreateWindowSurface failed");
        if (!eglBindAPI(EGL_OPENGL_ES_API))
            return lx::make_error(lx::gl_err::no_context, "eglBindAPI failed");
        const EGLint ctx_attribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
        egl_ctx_ = eglCreateContext(egl_dpy_, cfg, EGL_NO_CONTEXT, ctx_attribs);
        if (egl_ctx_ == EGL_NO_CONTEXT || !eglMakeCurrent(egl_dpy_, egl_surf_, egl_surf_, egl_ctx_))
            return lx::make_error(lx::gl_err::no_context, "EGL GLES 3 context failed");
        // Swap interval 0: eglSwapBuffers must never block. The default interval 1 waits
        // for the surface's Wayland frame callback — and a desync subsurface under an
        // idle UI has no frame clock of its own, so the first measured run deadlocked
        // there (UI thread stuck in ppoll inside the swap; the compositor marked the
        // client not-responding at +6 s). This is the owner's design anyway: mpv paces
        // the commits off its own video clock (report_swap feeds it); the display's
        // vblank is the compositor's business.
        eglSwapInterval(egl_dpy_, 0);

        // ── mpv: the render API, hardware decoding where a VA driver exists ──
        mpv_ = mpv_create();
        if (!mpv_)
            return lx::make_error(lx::gl_err::no_context, "mpv_create failed");
        mpv_set_option_string(mpv_, "vo", "libmpv");
        // "vaauto" was the classic alias; mpv 0.42 dropped it (the phase-0 probe measured
        // "Unsupported hwdec: vaauto") and "auto" picks VA-API on hosts that have it,
        // falling back to software where they do not (the vmware VM).
        mpv_set_option_string(mpv_, "hwdec", "auto");
        // Decoder threads: ffmpeg allocates a frame pool PER THREAD, and with no
        // hardware decoder those frames are the client's biggest heap consumer
        // (61 MB peak at av_malloc for 1080p60 — measured with heaptrack). Two
        // threads keep 1080p60 real-time with zero dropped frames and cut the
        // player's private memory 106 MB -> 86 MB (measured A/B on the seat,
        // same clip and window); one thread drops frames. The cap has to be set
        // BEFORE the decoder opens: changing it later re-initialises the decoder
        // and the old pool is never given back (measured: +26 MB, no saving).
        mpv_set_option_string(mpv_, "vd-lavc-threads", "2");
        mpv_set_option_string(mpv_, "terminal", "no");
        mpv_set_option_string(mpv_, "osc", "no");
        mpv_set_option_string(mpv_, "input-default-bindings", "no");
        mpv_set_option_string(mpv_, "input-vo-keyboard", "no");
        // mpv's own diagnostics: the terminal stays off, but warn+ reaches us as
        // MPV_EVENT_LOG_MESSAGE events (pump_events → log_video), so a mid-play
        // decode/demux failure is grep-able like every other failure here. The
        // default delivery level is "no" — without this call nothing is sent.
        mpv_request_log_messages(mpv_, "warn");
        if (mpv_initialize(mpv_) < 0)
            return lx::make_error(lx::gl_err::no_context, "mpv_initialize failed");

        mpv_opengl_init_params gl_init{.get_proc_address = &gl_proc_address};
        // The DRM render node of the device this client renders on. mpv's VAAPI
        // interop needs it (MPV_RENDER_PARAM_DRM_DISPLAY_V2's render_fd): mpv's own
        // default — the --vaapi-device option, /dev/dri/renderD128 — names whichever
        // GPU got that DRM minor first, and on a dual-GPU host that is the discrete
        // card, whose VA driver may carry no decode profile at all. Without the
        // interop mpv falls back to vaapi-copy (a CPU copy per frame) or to software
        // decoding. The node is the client's own device — the compositor's, chosen from
        // the dmabuf feedback — the same GPU the EGL context above runs on, so the
        // decoded frames stay on the GPU (zero-copy vaapi).
        mpv_opengl_drm_params_v2 drm_params{};
        drm_params.fd = -1;
        drm_params.crtc_id = -1;
        drm_params.connector_id = -1;
        drm_params.atomic_request_ptr = nullptr;
        drm_params.render_fd = -1;
        if (const int node = win.gpu().drm_fd(); node >= 0) {
            // mpv keeps the node for the render context's life: our own copy.
            render_node_fd_ = lx::unique_fd{::dup(node)};
            drm_params.render_fd = render_node_fd_.get();
        }
        mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, (void*)MPV_RENDER_API_TYPE_OPENGL},
                                     {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
                                     {MPV_RENDER_PARAM_DRM_DISPLAY_V2, &drm_params},
                                     {MPV_RENDER_PARAM_INVALID, nullptr}};
        if (mpv_render_context_create(&mpv_gl_, mpv_, params) < 0)
            return lx::make_error(lx::gl_err::no_context,
                                  "mpv_render_context_create (MPV_RENDER_API_OPENGL) failed");
        mpv_render_context_set_update_callback(mpv_gl_, &video_player::on_mpv_update, this);

        // The first frame before the window's first visible commit: the subsurface is
        // black from the first frame the compositor ever blends it, no see-through flash.
        render_frame();

        const char* cmd[] = {"loadfile", file, nullptr};
        if (mpv_command(mpv_, cmd) < 0)
            return lx::invalid_argument("lumen-video: libmpv cannot load that file");

        // mpv's threads tell the loop through one eventfd; the 2 Hz tick keeps the
        // state mirror, the stats and the geometry alive while mpv is quiet (paused).
        wake_fd_ = lx::unique_fd{::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)};
        if (wake_fd_.get() < 0)
            return lx::make_error(lx::wayland_err::bind_failed, "eventfd failed");
        mpv_set_wakeup_callback(mpv_, &video_player::on_mpv_wakeup, this);
        app.event_loop().add_source(this);
        app.event_loop().add_source(&tick_timer_);
        added_ = true;
        set_bridge(player_bridge{&video_player::on_user_bridge, this});
        controls_.emplace(app.display(), app.context(), win.toplevel(), win.root(),
                          app.event_loop());
        log_video.info("video path up: subsurface below the UI, hwdec=auto, file={}", file);
        return {};
    }

    /// Loop source, mpv's threads and the EGL context go before the Wayland proxies do.
    void stop() {
        controls_.reset();
        set_bridge(player_bridge{});
        if (app_ && added_) {
            app_->event_loop().remove_source(&tick_timer_);
            app_->event_loop().remove_source(this);
        }
        added_ = false;
        stopping_ = true;
        if (mpv_gl_)
            mpv_render_context_set_update_callback(mpv_gl_, nullptr, nullptr);
        if (mpv_)
            mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
        if (mpv_gl_)
            mpv_render_context_free(mpv_gl_);
        mpv_gl_ = nullptr;
        if (mpv_)
            mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        if (egl_dpy_ != EGL_NO_DISPLAY)
            eglMakeCurrent(egl_dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl_ctx_ != EGL_NO_CONTEXT)
            eglDestroyContext(egl_dpy_, egl_ctx_);
        if (egl_surf_ != EGL_NO_SURFACE)
            eglDestroySurface(egl_dpy_, egl_surf_);
        if (egl_dpy_ != EGL_NO_DISPLAY)
            eglTerminate(egl_dpy_);
        egl_ctx_ = EGL_NO_CONTEXT;
        egl_surf_ = EGL_NO_SURFACE;
        egl_dpy_ = EGL_NO_DISPLAY;
        if (egl_window_)
            wl_egl_window_destroy(egl_window_);
        egl_window_ = nullptr;
        if (video_sub_)
            wl_subsurface_destroy(video_sub_);
        if (video_surface_)
            wl_surface_destroy(video_surface_);
        video_sub_ = nullptr;
        video_surface_ = nullptr;
        parent_ = nullptr;
        wake_fd_ = {};
        stopping_ = false;
    }

private:
    // ── mpv's threads → the UI loop (one eventfd write, nothing else) ──
    static void on_mpv_wakeup(void* self) { static_cast<video_player*>(self)->wake(); }
    static void on_mpv_update(void* self) { static_cast<video_player*>(self)->wake(); }
    static void on_user_bridge(void* self, const player_action& a) {
        static_cast<video_player*>(self)->apply_user(a);
    }

    void wake() {
        if (stopping_ || wake_fd_.get() < 0)
            return;
        const std::uint64_t one = 1;
        (void)::write(wake_fd_.get(), &one, sizeof one);
    }

    // ── event_source: the loop dispatches when mpv had anything to say ──
    bool prepare(lx::runtime::clock_time& timeout) override {
        timeout = -1;
        return readable_;
    }
    bool check() override { return readable_; }
    void on_readable() override { readable_ = true; }
    [[nodiscard]] int poll_fd() const override { return wake_fd_.get(); }
    bool dispatch() override {
        readable_ = false;
        std::uint64_t n = 0;
        while (::read(wake_fd_.get(), &n, sizeof n) == sizeof n) {
        }
        pump_events();
        if (mpv_gl_ && (mpv_render_context_update(mpv_gl_) & MPV_RENDER_UPDATE_FRAME))
            render_frame();
        return false;
    }

    // ── the 2 Hz tick: state mirror, stats, geometry, alive while mpv is quiet ──
    // While paused mpv produces no frames, so the eventfd never fires: without this
    // tick the first measured run never resized the video into a fullscreen configure
    // (the window kept its windowed size on screen) and emitted no stats at all. The
    // timer is the only periodic waker the player owns; playback rendering stays
    // event-driven (mpv's update callback → the eventfd → dispatch). A resize that
    // lands while paused re-renders here — mpv has nothing to react to, and the only
    // commit is render_frame's swap.
    void ui_tick() {
        mirror_state();
        stats_line();
        if (sync_geometry() && !ui_state().playing)
            render_frame(); // mpv re-renders the current frame on demand
        input_probe();
    }

    // Every ~2 s at debug: what the host router actually delivered. The measured
    // once-per-control click anomaly is root-caused to the player's own UI — a relabeled
    // toggle shrank or grew its content-sized control under the resting pointer (the
    // cells in player_ui.cppm hold the bounds now), and the wire, the host router and the
    // engine delivered and resolved every press correctly. This line stays as the per-side
    // evidence: it shows the router seeing every button while only the control's own
    // geometry decides what a press resolves to.
    void input_probe() {
        if (!win_)
            return;
        const std::uint64_t now = now_ns();
        if (now - last_input_probe_ns_ < 2 * k_stats_interval_ns)
            return;
        last_input_probe_ns_ = now;
        const lx::app::input_stats& s = win_->input().stats();
        log_video.debug("input frames={} motions={} hit_tests={} buttons={} coalesced={}",
                        s.pointer_frames, s.motions, s.hit_tests, s.buttons, s.motions_coalesced);
    }

    // ── mpv events ──
    void pump_events() {
        while (mpv_) {
            const mpv_event* ev = mpv_wait_event(mpv_, 0);
            switch (ev->event_id) {
            case MPV_EVENT_NONE:
                return;
            case MPV_EVENT_FILE_LOADED:
                log_video.info("file loaded, playback started");
                file_loaded_ = true;
                force_mirror_ = true;
                break;
            case MPV_EVENT_PLAYBACK_RESTART:
                force_mirror_ = true;
                break;
            case MPV_EVENT_END_FILE: {
                const auto* end = static_cast<const mpv_event_end_file*>(ev->data);
                if (end && end->reason != MPV_END_FILE_REASON_EOF) {
                    log_video.warn("playback ended early: {} (reason {})",
                                   end->reason == MPV_END_FILE_REASON_ERROR
                                       ? mpv_error_string(end->error)
                                       : "redirected/stopped",
                                   static_cast<int>(end->reason));
                    done("ended early", 1);
                    return;
                }
                done("eof", 0);
                return;
            }
            case MPV_EVENT_LOG_MESSAGE: {
                const auto* msg = static_cast<const mpv_event_log_message*>(ev->data);
                if (!msg || !msg->text)
                    break;
                // mpv delivers each message newline-terminated; the logger adds its own.
                std::string_view text{msg->text};
                if (!text.empty() && text.back() == '\n')
                    text.remove_suffix(1);
                if (msg->log_level <= MPV_LOG_LEVEL_ERROR) // fatal, error
                    log_video.error("mpv[{}] {}", msg->prefix, text);
                else
                    log_video.warn("mpv[{}] {}", msg->prefix, text);
                break;
            }
            case MPV_EVENT_SHUTDOWN:
                log_video.warn("mpv core shut down");
                done("shutdown", 1);
                return;
            default:
                break;
            }
        }
    }

    // ── the frame: mpv paints into fbo 0 (the window surface), swap commits the
    //    subsurface. The UI's GL tier may have been current in between, so the context is
    //    re-made current every frame (its swapchain re-claims its own the same way,
    //    client_swapchain::acquire_gl).
    void render_frame() {
        if (egl_dpy_ == EGL_NO_DISPLAY || !egl_surf_ || !mpv_gl_)
            return;
        eglMakeCurrent(egl_dpy_, egl_surf_, egl_surf_, egl_ctx_);
        (void)sync_geometry(); // the fbo must match what this swap will commit
        mpv_opengl_fbo fbo{0, attached_w_, attached_h_, 0};
        int flip = 1; // window surface: GL's y axis is inverted
        mpv_render_param rp[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                                 {MPV_RENDER_PARAM_FLIP_Y, &flip},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
        if (mpv_render_context_render(mpv_gl_, rp) >= 0 && eglSwapBuffers(egl_dpy_, egl_surf_)) {
            mpv_render_context_report_swap(mpv_gl_);
            ++frames_;
            // What is actually attached drives the next fbo (the driver's buffer px, the
            // scale already applied).
            int w = 0, h = 0;
            wl_egl_window_get_attached_size(egl_window_, &w, &h);
            if (w > 0 && h > 0) {
                attached_w_ = w;
                attached_h_ = h;
            }
        }
    }

    // ── user actions (the UI dispatched them into the state already) ──
    void apply_user(const player_action& a) {
        if (!mpv_ || !win_)
            return;
        const player_state& s = ui_state();
        switch (a.kind) {
        case action_kind::toggle_play: {
            int pause = s.playing ? 0 : 1; // mpv_set_property wants a non-const pointer
            if (mpv_set_property(mpv_, "pause", MPV_FORMAT_FLAG, &pause) >= 0)
                log_video.info("{} (mpv)", s.playing ? "playing" : "paused");
            break;
        }
        case action_kind::user_seek: {
            if (s.duration <= 0.0)
                break;
            double t = s.duration * static_cast<double>(a.value) / k_seek_steps;
            if (mpv_set_property(mpv_, "time-pos", MPV_FORMAT_DOUBLE, &t) >= 0)
                log_video.info("seek to {:.1f}s", t);
            break;
        }
        case action_kind::user_volume: {
            double v = static_cast<double>(a.value);
            if (mpv_set_property(mpv_, "volume", MPV_FORMAT_DOUBLE, &v) >= 0)
                log_video.info("volume {}%", a.value);
            break;
        }
        case action_kind::toggle_fullscreen: {
            const bool target = controls_->request_fullscreen();
            log_video.info("{}", target ? "fullscreen requested" : "windowed requested");
            break;
        }
        default:
            break;
        }
    }

    // ── the mirror: mpv's numbers → reducer state, only actual changes dispatch ──
    [[nodiscard]] const player_state& ui_state() {
        static const player_state empty{};
        return reducer_ ? reducer_->state() : empty;
    }

    void mirror_state() {
        if (!mpv_ || !win_)
            return;
        if (!reducer_) {
            reducer_ = player_reducer(win_->root());
            if (!reducer_)
                return; // the first frame has not described yet
        }
        const std::uint64_t now = now_ns();
        if (!force_mirror_ && now - last_mirror_ns_ < k_mirror_interval_ns)
            return;
        last_mirror_ns_ = now;
        force_mirror_ = false;

        const player_state& s = reducer_->state();
        double t = -1.0, d = -1.0, v = -1.0;
        int paused = -1;
        if (mpv_get_property(mpv_, "time-pos", MPV_FORMAT_DOUBLE, &t) >= 0 && t >= 0.0 &&
            std::abs(t - s.time_pos) >= 0.05)
            reducer_->dispatch(player_action{action_kind::set_time, 0, t});
        if (mpv_get_property(mpv_, "duration", MPV_FORMAT_DOUBLE, &d) >= 0 && d >= 0.0 &&
            std::abs(d - s.duration) >= 0.05)
            reducer_->dispatch(player_action{action_kind::set_duration, 0, d});
        if (mpv_get_property(mpv_, "pause", MPV_FORMAT_FLAG, &paused) >= 0 && paused >= 0 &&
            s.playing == (paused != 0))
            reducer_->dispatch(player_action{action_kind::set_playing, paused == 0 ? 1 : 0});
        if (mpv_get_property(mpv_, "volume", MPV_FORMAT_DOUBLE, &v) >= 0 && v >= 0.0 &&
            static_cast<int>(v + 0.5) != s.volume)
            reducer_->dispatch(player_action{action_kind::set_volume, static_cast<int>(v + 0.5)});
    }

    // ── the comparison's fuel: one grep-stable line a second while playing ──
    void stats_line() {
        if (!mpv_)
            return;
        const std::uint64_t now = now_ns();
        if (now - last_stats_ns_ < k_stats_interval_ns)
            return;
        last_stats_ns_ = now;

        double fps = -1.0;
        std::int64_t vo_drops = -1, dec_drops = -1;
        mpv_get_property(mpv_, "estimated-vf-fps", MPV_FORMAT_DOUBLE, &fps);
        mpv_get_property(mpv_, "frame-drop-count", MPV_FORMAT_INT64, &vo_drops);
        mpv_get_property(mpv_, "decoder-frame-drop-count", MPV_FORMAT_INT64, &dec_drops);
        char* hwdec = nullptr;
        double t = -1.0, d = -1.0;
        const bool have_hwdec =
            mpv_get_property(mpv_, "hwdec-current", MPV_FORMAT_STRING, &hwdec) >= 0;
        mpv_get_property(mpv_, "time-pos", MPV_FORMAT_DOUBLE, &t);
        mpv_get_property(mpv_, "duration", MPV_FORMAT_DOUBLE, &d);
        report_hwdec(have_hwdec ? hwdec : nullptr);
        log_video.info("t={:.1f}s/{} hwdec={} drop={}+{} fps={:.1f}", std::max(t, 0.0), fmt_time(d),
                       hwdec ? hwdec : "?", vo_drops, dec_drops, fps);
        mpv_free(hwdec);
    }

    /// The decode path mpv settled on, reported once: the hardware decoder that
    /// is actually in use, or the fallback to software decoding. The fallback is
    /// worth a warning — nothing else says it out loud, and it costs CPU and the
    /// decoder's frame pool in RAM.
    void report_hwdec(const char* hwdec) {
        if (!file_loaded_)
            return;
        switch (hwdec_report_.observe(hwdec ? std::string_view{hwdec} : std::string_view{})) {
        case hwdec_verdict::active:
            log_video.info("hwdec active: {}", hwdec);
            break;
        case hwdec_verdict::software:
            log_video.warn(
                "no hardware decoding: hwdec=auto resolved to 'no' — decoding in software "
                "(the video costs CPU and the decoder's frame pool in RAM)");
            break;
        case hwdec_verdict::none:
            break;
        }
    }

    // ── geometry: the video follows the window's size and scale, logical px ──
    /// Returns true when a resize or a scale flip landed this call.
    [[nodiscard]] bool sync_geometry() {
        if (!win_ || !egl_window_ || !video_surface_)
            return false;
        const lx::size2i logical = win_->logical_size();
        const int scale = std::max(win_->buffer_scale(), 1);
        bool resized = false;
        if (logical.width > 0 && logical.height > 0 &&
            (logical.width != logical_w_ || logical.height != logical_h_)) {
            logical_w_ = logical.width;
            logical_h_ = logical.height;
            wl_egl_window_resize(egl_window_, logical_w_, logical_h_, 0, 0);
            resized = true;
        }
        if (scale != synced_scale_) {
            synced_scale_ = scale;
            wl_surface_set_buffer_scale(video_surface_, scale);
            resized = true;
            // Known caveat: the fbo learns the new buffer size only from the next
            // successful swap (wl_egl_window_get_attached_size in render_frame), so
            // the transition frame may render into the previous scale's dims —
            // self-correcting after that swap (a paused flip re-renders on the next
            // tick; a playing one on mpv's next frame). Verified at scale 2
            // fullscreen on this host only; unverified for other scales.
        }
        return resized;
    }

    void done(const char* why, int code) {
        log_video.info("done frames={} elapsed={:.1f}s ({})", frames_, elapsed_s(), why);
        app_->quit(code);
    }

    [[nodiscard]] std::uint64_t now_ns() const {
        return app_ ? static_cast<std::uint64_t>(app_->event_loop().now()) : 0;
    }
    [[nodiscard]] double elapsed_s() const {
        return static_cast<double>(now_ns() - started_ns_) / 1e9;
    }

    static constexpr std::uint64_t k_mirror_interval_ns = 500'000'000;   // 2 Hz
    static constexpr std::uint64_t k_stats_interval_ns = 1'000'000'000;  // 1 Hz
    static constexpr lx::runtime::clock_time k_ui_tick_ns = 500'000'000; // the tick, 2 Hz

    lx::app::application* app_ = nullptr;
    lx::app::window* win_ = nullptr;
    std::optional<lumen::video::controls_input> controls_;
    lx::runtime::timer_source tick_timer_{k_ui_tick_ns, lx::runtime::task{[this] { ui_tick(); }}};

    // the video path
    struct wl_surface* parent_ = nullptr;
    struct wl_surface* video_surface_ = nullptr;
    struct wl_subsurface* video_sub_ = nullptr;
    struct wl_egl_window* egl_window_ = nullptr;
    EGLDisplay egl_dpy_ = EGL_NO_DISPLAY;
    EGLSurface egl_surf_ = EGL_NO_SURFACE;
    EGLContext egl_ctx_ = EGL_NO_CONTEXT;
    int logical_w_ = 0;
    int logical_h_ = 0;
    int attached_w_ = 0;
    int attached_h_ = 0;
    int synced_scale_ = 0;

    // mpv
    mpv_handle* mpv_ = nullptr;
    mpv_render_context* mpv_gl_ = nullptr;
    // The DRM render node mpv's VAAPI interop uses (our copy of the client's node).
    lx::unique_fd render_node_fd_{};

    // the loop side
    lx::unique_fd wake_fd_{};
    bool readable_ = false;
    bool added_ = false;
    bool force_mirror_ = false;
    // The decode path mpv settled on, reported once (report_hwdec).
    bool file_loaded_ = false;
    hwdec_report hwdec_report_{};
    // Written on the UI thread (stop), read from mpv's threads (wake).
    std::atomic<bool> stopping_ = false;
    long frames_ = 0;
    std::uint64_t started_ns_ = 0;
    std::uint64_t last_mirror_ns_ = 0;
    std::uint64_t last_stats_ns_ = 0;
    std::uint64_t last_input_probe_ns_ = 0;
    lx::ui::reducer_node<player_state, player_action>* reducer_ = nullptr;
};

struct args {
    const char* file = nullptr;
};

[[nodiscard]] bool parse(int argc, char** argv, args& out) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--help" || a == "-h") {
            usage();
            std::exit(0);
        } else if (!a.empty() && a[0] == '-') {
            log_video.error("unknown argument '{}' (--help lists them)", a);
            return false;
        } else if (out.file) {
            log_video.error("one FILE at a time (got '{}' and '{}')", out.file, a);
            return false;
        } else {
            out.file = argv[i];
        }
    }
    if (!out.file)
        usage();
    return out.file != nullptr;
}

} // namespace

int main(int argc, char* argv[]) {
    lx::application app{argc, argv};
    args a{};
    if (!parse(argc, argv, a))
        return 2;

    if (auto started = app.start(); !started) {
        log_video.error(started.get_error());
        return 1;
    }

    lx::app::window w;
    lx::app::window_options o{};
    o.title = "lumen-video";
    o.app_id = "org.lumen.video";
    o.size = {960, 540};
    o.min_size = {480, 270};
    o.describe = &lumen::video::describe_player;
    // The video subsurface below this surface must show through.
    o.opaque = false;
    if (auto opened = w.open(app, o); !opened) {
        log_video.error(opened.get_error());
        return 1;
    }

    // Declared after the window: destroyed before it (and before the application's
    // display), so mpv's threads and the EGL context never outlive the Wayland socket.
    video_player player;
    if (auto up = player.start(app, w, a.file); !up) {
        log_video.error(up.get_error());
        return 1;
    }

    return app.run();
}
