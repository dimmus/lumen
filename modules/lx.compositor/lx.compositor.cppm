module;

import lx.foundation;
import lx.wayland.server;
import lx.gfx;
import lx.scene;
import lx.scheduler;
import lx.input;
import lx.drm;
import lx.runtime;

export module lx.compositor;

export import :surface;
export import :surface_tree;
export import :toplevel;
export import :shell_bridge;
export import :xcursor;
export import :cursor;
export import :input_router;
export import :output;
export import :output_policy;
export import :output_management;
export import :output_config_store;
export import :config_apply;
export import :buffer_lifecycle;
export import :protocol_managers;
export import :hotplug;
export import :protocols;
export import :wm;
export import :workspaces;
export import :tiling;
export import :window_animation;
export import :positioner;
export import :popup;
export import :decoration;
export import :layer_shell;
export import :data_transfer;
export import :dnd;
export import :liveness;
export import :activation;
export import :keybindings;
export import :session_state;
export import :viewport;
export import :presentation_feedback;
export import :idle;
export import :display_power;
export import :session_lock;
export import :text_input;
export import :content_update;
export import :toplevel_icon;
export import :foreign_registry;
export import :pointer_constraints;
export import :capture;
export import :capture_engine;
export import :ui_composite;
export import :control;
export import :window_rules;

export namespace lx::compositor {

/// Which composite path drives scanout.
///
/// `vulkan` is the production path: client dma-bufs are sampled by the GPU into an
/// exported scanout image. It is the wrong trade when the only Vulkan device is a software
/// rasterizer, because every frame then pays an upload, a tiling copy and a fullscreen
/// fragment shader to produce pixels the CPU already had. `cpu` composites straight into a
/// DRM dumb buffer instead — one pass over the frame, damage-limited.
enum class present_backend {
    /// Hardware Vulkan → `vulkan`; else hardware GL → `gl`; else `cpu`; no KMS → headless.
    automatic,
    vulkan,
    /// EGL + GLES on GBM. The path Mesa gives hardware acceleration on for drivers with no
    /// Vulkan driver — vmwgfx/SVGA3D, older radeon/nouveau, many SoCs.
    gl,
    cpu,
};

struct config {
    const char* socket_name = "lumen-0";
    /// The only executable allowed to bind zlm_shell_v1 (`--shell PATH`). A bare name is
    /// looked up next to the compositor's own binary, so the default is the lumen-shell
    /// installed or built alongside it; resolved to a canonical path at start.
    const char* shell_binary_path = "lumen-shell";
    bool privileged_shell_only = true;
    double target_fps = 60.0;
    unsigned worker_thread_count = 1;
    present_backend present = present_backend::automatic;
    /// Advertise zxdg_decoration_manager_v1 and draw server-side frames for clients that do
    /// not insist on their own. False (`--decorations=client`) leaves every client to
    /// decorate itself.
    bool server_side_decorations = true;
    /// xdg_wm_base.ping timeout (`--ping-timeout MS`): a client that does not answer a ping
    /// this long is shown as not responding (title suffix, dimmed window, the shell's
    /// flag) until it answers. Mutter's default. 0 disables pinging.
    unsigned ping_timeout_ms = 5000;
    /// Output scale (`--scale`), for every output: 1.25 shows a 1366x768 mode as a
    /// 1093x614 logical desktop. Rounded to the nearest n/120 — the unit
    /// wp_fractional_scale_v1 speaks — and logged. Fractional-scale clients render at
    /// exactly this; others at the integer ceiling, downscaled. 0 (the default): sway's
    /// HiDPI rule per monitor (2 on a dense panel of 1200 rows or more, else 1).
    double output_scale = 0.0;
    /// Per-connector scales over `output_scale` (`--output-scale NAME=S`, repeatable):
    /// "NAME=S[,NAME=S...]".
    const char* output_scales = nullptr;
    /// The scale clients render at (`--render-scale`), for every output: HiDPI supersampling —
    /// 2 on a scale-1 output has clients draw twice the pixels, which the compositor samples
    /// down. Geometry and wl_output.scale stay the output scale's. 0 (the default): follow
    /// the output scale. 0.25–4, rounded to n/120. config.toml's [[output]] render-scale
    /// overrides it.
    double render_scale = 0.0;
    /// Per-connector render scales (`--output-render-scale NAME=S`, repeatable):
    /// "NAME=S[,NAME=S...]".
    const char* output_render_scales = nullptr;
    /// Virtual outputs instead of the KMS display (`--virtual-outputs`, headless and
    /// multi-output protocol tests; no card is opened when set, and no logind session
    /// taken nor input seat opened — a seat-less start, unless `session_mode` says this
    /// is the session's own display server): "WxH[@S][,WxH[@S]...]", laid out left to
    /// right, each with its own frame clock. Null: the display's connectors, or one
    /// HEADLESS-1 without a display.
    const char* virtual_outputs = nullptr;
    /// Started as the session's display server by systemd (`--session`, the
    /// lumen-compositor.service unit): once the socket is served, the session environment
    /// (WAYLAND_DISPLAY, XDG_CURRENT_DESKTOP, …) is exported to the user manager and D-Bus
    /// activation, then READY=1 is sent; it is unset again at the end. Windows mapping
    /// before the shell's panel are placed once it has reserved its strip.
    bool session_mode = false;
    /// Serve the control socket ($XDG_RUNTIME_DIR/<socket>.varlink, io.lumen.Compositor:
    /// lumen-ctl). lumen-compositor turns it on unless `--no-control`.
    bool control_socket = false;
    /// Row-band threads for the CPU composite path, in addition to the render thread.
    ///
    /// Defaults to 0 on measurement, not principle: the fullscreen opaque case is a row
    /// memcpy, which one core already saturates memory bandwidth with, so bands only add
    /// dispatch latency (`bench_composite` shows this). Raise it on hosts with bandwidth
    /// to spare, or for scenes dominated by blended and format-converting draws, where it
    /// does pay.
    unsigned composite_thread_count = 0;
    scheduler::hot_path_budget hot_path{};
    scene::snapshot_config snapshot{
        .backpressure = scene::backpressure_policy::triple_buffer,
        .max_in_flight = 2,
    };
    gfx::import_cache_config import_cache{};
    runtime::memory_budget_config memory{};
};

namespace detail {
struct compositor_impl;
}

class seat_manager {
public:
    void set_focus(lx::surface_id surface);
    [[nodiscard]] lx::input::seat& seat();

    /// Binds to the compositor that owns the real seat. Until then `seat()` hands back an
    /// orphan instance so callers stay valid, and focus changes go nowhere.
    void bind(detail::compositor_impl* impl);

private:
    detail::compositor_impl* impl_ = nullptr;
};

namespace detail {
struct compositor_impl;
}

class compositor {
public:
    explicit compositor(config cfg = {});
    ~compositor();

    compositor(const compositor&) = delete;
    compositor& operator=(const compositor&) = delete;

    [[nodiscard]] lx::result<void> start();
    [[nodiscard]] int run();
    void request_stop();
    /// Re-read the configuration (SIGHUP: `systemctl --user reload`), from the loop.
    /// Async-signal-safe.
    void request_reload();
    /// Debug aid: the next frame is repainted in full, read back and written as a PPM to
    /// $LUMEN_SCREENSHOT_DIR (else $XDG_RUNTIME_DIR) — the GL and Vulkan paths (the CPU
    /// composite has no GPU frame to read). Async-signal-safe (lumen-compositor maps
    /// SIGUSR1 to it).
    void request_screenshot();

    [[nodiscard]] config configuration() const;
    [[nodiscard]] wayland::server& wayland();
    [[nodiscard]] surface_manager& surfaces();
    [[nodiscard]] toplevel_manager& toplevels();
    /// xdg-toplevel-icon-v1's icon store (tests read what a set_icon snapshotted).
    [[nodiscard]] const toplevel_icon_table& toplevel_icons() const;
    [[nodiscard]] window_manager& windows();
    [[nodiscard]] shell_bridge& shell_bridge();
    [[nodiscard]] cursor_manager& cursor();
    [[nodiscard]] scene::scene_graph& scene();
    [[nodiscard]] gfx::device& graphics();
    [[nodiscard]] gfx::dmabuf_import_cache& import_cache();
    [[nodiscard]] output_manager& outputs();
    /// xdg_wm_base.ping/pong liveness (tests read who is not responding).
    [[nodiscard]] liveness_tracker& liveness();
    [[nodiscard]] seat_manager& seats();
    /// Seat event delivery: focus, forwarded keys, the per-client input serials.
    [[nodiscard]] input_router& input();
    [[nodiscard]] scheduler::frame_scheduler& scheduler();
    [[nodiscard]] scheduler::budget_tracker& budget();
    [[nodiscard]] buffer_lifecycle_tracker& buffer_lifecycle();
    [[nodiscard]] runtime::memory_budget_coordinator& memory();
    [[nodiscard]] runtime::executor& executor();

    void tick_ui(scheduler::frame_tick tick);
    void tick_render();

    /// Virtual input for headless tests and the client bench: each runs the same path a
    /// libinput event takes (window manager, router, serials, focus) and, as a libinput
    /// dispatch does, then starts the frame clock so a grab's configure or a cursor move is
    /// served by the next tick. UI affinity. A key updates the keymap
    /// state and the held keys first and sends the modifiers it changes after, exactly as
    /// the seat does; a motion puts the pointer at (`x`, `y`) in global coordinates.
    void inject_key(const lx::input::key_event& event);
    void inject_pointer_motion(const lx::input::pointer_motion_event& event);
    /// A relative device's motion by (`dx`, `dy`) (accelerated) with its unaccelerated
    /// deltas, as libinput reports it: what pointer locks, confinement and relative pointers
    /// see from a mouse.
    void inject_pointer_relative(double dx, double dy, double dx_unaccel, double dy_unaccel,
                                 unsigned long long time_us = 0);
    void inject_pointer_button(const lx::input::pointer_button_event& event);
    /// A touchpad gesture event (pointer-gestures), as libinput would deliver it.
    void inject_gesture(const lx::input::gesture_event& event);
    /// A tablet device appeared (tablet-unstable-v2), as libinput's DEVICE_ADDED would
    /// deliver it to lx.input's capture. UI affinity.
    void inject_tablet_added(const lx::input::tablet_device_info& info);
    /// A tablet tool event (axis, tip, proximity, button), as libinput would deliver it:
    /// position events move the pointer like an absolute device, and the wire serves the
    /// tool's proximity, motion, pressure and buttons to the focused client's objects.
    /// UI affinity.
    void inject_tablet_tool(const lx::input::tablet_tool_event& event);
    /// A tablet pad event (button, ring, strip; key and dial are not representable on
    /// tablet-v2), as libinput would deliver it. UI affinity.
    void inject_tablet_pad(const lx::input::tablet_pad_event& event);
    /// A tablet device is going away: `removed` on the device's objects before teardown.
    /// lx.input has no removal sink yet (its DEVICE_REMOVED clears only its own state), so
    /// this is the wire's removal path for tests; no frame follows (nobody wakes).
    void inject_tablet_removed(const lx::input::tablet_device_info& info);
    /// logind's Session.Unlock, as the signal delivers it (`loginctl unlock-session`): for
    /// headless tests. UI affinity.
    void inject_logind_unlock();
    /// A connector probe, as the hotplug monitor's would deliver it (ADR 008 §D.2): the
    /// diff, the policy, the output plans, the wl_output lifecycle and window migration run
    /// exactly as for a uevent. Without a KMS display the outputs it adds are virtual
    /// (composite-only), so headless tests reach every hotplug path. UI affinity.
    void simulate_connector_scan(const lx::drm::connector_scan& scan);
    /// Runs the work other threads posted to the UI thread, and a reload `request_reload`
    /// asked for (the event loop does this between dispatches; a test that drives `tick_ui`
    /// itself calls it). UI affinity.
    void run_posted_ui_tasks();
    /// Wakes the render thread and returns once it has run a tick (what `on_vsync` does after
    /// `tick_ui`; for tests that drive `tick_ui` themselves). False after 2 s without one.
    bool render_and_wait();
    /// The persisted output configuration as the compositor holds it (ADR 008 §C.5), and a
    /// save written now instead of after its 2 s debounce (tests). UI affinity.
    [[nodiscard]] const output_config& persisted_outputs() const;
    void save_output_config_now();
    /// The session lock's state (ext-session-lock-v1).
    [[nodiscard]] lock_state session_lock_state() const;

    [[nodiscard]] unsigned frame_index() const;
    [[nodiscard]] bool is_running() const;

private:
    friend struct detail::compositor_impl;
    detail::compositor_impl* impl_ = nullptr;
};

} // namespace lx::compositor
