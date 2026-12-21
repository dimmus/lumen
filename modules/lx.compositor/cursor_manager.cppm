module;

import lx.foundation;
import lx.runtime;
import lx.scene;
import lx.trace;

export module lx.compositor:cursor;

import std;

import :xcursor;
import :input_router;
import :window_animation;

namespace {

constexpr lx::trace::category log_cursor{"compositor.cursor"};

} // namespace

export namespace lx::compositor {

/// Texture id of the software cursor, outside the shm range (0x4000'0000 upward).
inline constexpr unsigned k_cursor_texture_id = 0x7FFF'FF00u;
/// Largest cursor image accepted from a client or a theme.
inline constexpr unsigned k_cursor_max_px = 256;

/// Single-producer single-consumer "latest value" triple buffer: the writer never waits,
/// the reader always gets the newest complete value, and intermediate values are dropped.
/// Lock-free and allocation-free after construction — the shape of a pointer position.
template <class T>
class latest_value {
public:
    /// Producer. The slot to fill before `publish`.
    [[nodiscard]] T& back() { return slots_[back_]; }
    void publish() {
        back_ = middle_.exchange(back_ | k_fresh, std::memory_order_acq_rel) & k_index;
    }
    /// Consumer. True when a value newer than the last `take` was published; it is then
    /// `front()`, which stays the consumer's own until the next successful `take`.
    [[nodiscard]] bool take() {
        if ((middle_.load(std::memory_order_acquire) & k_fresh) == 0)
            return false;
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & k_index;
        return true;
    }
    [[nodiscard]] const T& front() const { return slots_[front_]; }
    /// Either side. A value is published that the consumer has not taken yet.
    [[nodiscard]] bool fresh() const {
        return (middle_.load(std::memory_order_acquire) & k_fresh) != 0;
    }
    /// Either side, before the other thread runs (one-time sizing).
    [[nodiscard]] T& slot(unsigned i) { return slots_[i]; }

private:
    static constexpr unsigned k_fresh = 0x80u;
    static constexpr unsigned k_index = 0x3u;
    T slots_[3]{};
    std::atomic<unsigned> middle_{1};
    unsigned back_ = 0;
    unsigned front_ = 2;
};

/// Pointer state, UI → render. Plain data: crossing threads is a 40-byte copy.
struct cursor_frame {
    /// Pointer (hotspot) position, layout (logical) coordinates: each output's pipeline
    /// places its plane from it with its own projection (ADR 008 §A.7).
    double x = 0.0;
    double y = 0.0;
    /// Input event that produced this frame, CLOCK_MONOTONIC µs (latency
    /// instrumentation); 0 when the frame was not input-driven (a client set its cursor, a
    /// window under a still pointer unmapped), so such changes are not timed against
    /// whatever input happened last.
    unsigned long long input_time_us = 0;
    /// Generation of the image this frame shows; render stages the plane when it changes.
    unsigned image_generation = 0;
    bool visible = false;
    /// False: the plane must be off and the scene's cursor node draws the pointer.
    bool hardware = false;
};

/// A plane-sized premultiplied ARGB image, UI → render.
struct cursor_plane_image {
    std::vector<std::uint32_t> pixels{};
    unsigned width = 0;
    unsigned height = 0;
    int hot_x = 0;
    int hot_y = 0;
    unsigned generation = 0;
};

/// Distinct output scales a cursor image set covers (outputs with more distinct scales
/// share the nearest).
inline constexpr unsigned k_cursor_scales = 4;

/// The pointer image at every distinct output scale (ADR 008 §A.7): an output's pipeline
/// stages the one of its scale, so the pointer is sharp on a 1.0 and a 1.5 output alike.
/// Prepared when the image or the set of scales changes, never per motion.
struct cursor_image_set {
    cursor_plane_image images[k_cursor_scales]{};
    /// Scale of `images[i]`, in 120ths.
    unsigned scale120[k_cursor_scales]{};
    unsigned count = 0;
    /// Bumped with every new set.
    unsigned generation = 0;

    /// The image for an output at `s120`: its own scale's, else the nearest. Null when empty.
    [[nodiscard]] const cursor_plane_image* for_scale(unsigned s120) const {
        const cursor_plane_image* best = nullptr;
        unsigned best_d = ~0u;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned d = scale120[i] > s120 ? scale120[i] - s120 : s120 - scale120[i];
            if (d < best_d) {
                best_d = d;
                best = &images[i];
            }
        }
        return best;
    }
};

using cursor_frame_mailbox = latest_value<cursor_frame>;
using cursor_image_mailbox = latest_value<cursor_image_set>;

/// Compositor-owned textures (the software cursor; server-side frames, the snap preview and
/// the fullscreen backdrop stage none since ADR-010 Phase 5), staged through the same queue
/// as client shm content. Installed by the protocol layer, which owns the staging
/// and the texture queue; no Wayland or backend type crosses it.
struct compositor_texture_ops {
    /// Stages a premultiplied ARGB image (`width` x `height`, `stride_px` words per row) as
    /// texture `texture_id`, padded with transparent pixels to `canvas_w` x `canvas_h`
    /// (a fixed canvas keeps every backend on its in-place update path). The update becomes
    /// visible with the snapshot being built. False when staging is full this frame: retry.
    bool (*stage)(void* user, unsigned texture_id, const std::uint32_t* argb, unsigned width,
                  unsigned height, unsigned stride_px, unsigned canvas_w,
                  unsigned canvas_h) = nullptr;
    /// Dated retirement: dropped once no snapshot that may still draw it is in flight.
    void (*retire)(void* user, unsigned texture_id) = nullptr;
    void* user = nullptr;
};

/// The software cursor: a scene node drawn after every window. Used only when there is
/// no usable cursor plane, the plane rejected the image, or `LUMEN_CURSOR=software`.
class cursor_node final : public scene::scene_node {
public:
    ~cursor_node() override;
    [[nodiscard]] scene::node_kind kind() const override;
    using scene::scene_node::emit_draws;
    /// Placed per output view: the hotspot's pixel there, the image (rasterized for
    /// `image_scale`) resampled to the view's scale where it differs.
    void emit_draws(scene::draw_list& out, const scene::emit_context& ctx) const override;

    /// The hotspot at layout (`x`, `y`); a `w`x`h` image with its hotspot at (`hot_x`,
    /// `hot_y`), in pixels at `image_scale`.
    void show(double x, double y, unsigned w, unsigned h, int hot_x, int hot_y,
              double image_scale);
    void hide();
    [[nodiscard]] bool shown() const { return shown_; }
    /// The layout rect the image covers (a pixel wider on every side for rounding).
    [[nodiscard]] lx::rect2i logical_rect() const;

private:
    double x_ = 0.0;
    double y_ = 0.0;
    unsigned w_ = 0;
    unsigned h_ = 0;
    int hot_x_ = 0;
    int hot_y_ = 0;
    double image_scale_ = 1.0;
    bool shown_ = false;
};

/// What the pointer looks like and where it is. UI affinity; render reads it only through
/// the two mailboxes.
///
/// Precedence, resolved when an input to it changes (never per frame):
///   1. the compositor's override (an interactive move/resize sets one), else
///   2. the compositor's hover shape (the pointer is over a server-side frame), else
///   3. the pointer-focus client's request — a shape, a surface, or hidden, else
///   4. `default`.
/// A pointer-focus change resets the client request to `default`: clients set their cursor
/// on every `enter`, and a shape left over from the previous window must not persist.
class cursor_manager {
public:
    struct setup {
        /// One theme per distinct output scale, at that scale's pixel size, and the scale
        /// (120ths) each is for.
        const xcursor_theme* themes[k_cursor_scales]{};
        unsigned theme_scale120[k_cursor_scales]{};
        unsigned theme_count = 0;
        cursor_frame_mailbox* frames = nullptr;
        cursor_image_mailbox* images = nullptr;
        const input_router* router = nullptr;
        scene::scene_graph* scene = nullptr;
        scene::container_node* overlay = nullptr;
        /// Every output has a cursor plane; images up to `plane_size` go to them.
        bool hardware = false;
        lx::size2i plane_size{};
        /// The idle glow's image (the theme package's pointer_glow asset), loaded once by
        /// the owner; null when the host has none — no glow, never an error.
        const cursor_image_view* glow = nullptr;
    };

    void init(const setup& s);
    /// The themes changed (an output configuration brought a new scale, ADR 008 §C.4): the
    /// image is resolved again at the next tick for every scale. Same shape as `setup`.
    void set_themes(const xcursor_theme* const* themes, const unsigned* scale120, unsigned count);
    void set_texture_ops(compositor_texture_ops ops) { tex_ops_ = ops; }

    // Client requests. The protocol layer has already checked that the client holds
    // pointer focus and quoted the enter serial.
    void set_client_shape(cursor_shape shape);
    /// `surface` empty: hide the pointer.
    void set_client_surface(lx::surface_id surface, int hot_x, int hot_y);
    /// A cursor-role surface committed. `argb` null = no content. XRGB content (`opaque`) is
    /// given full alpha. `dx`/`dy` is the attach offset (logical), which moves the hotspot
    /// by −d. `logical_w`×`logical_h` is the surface's size after its buffer scale and
    /// viewport (0: the buffer's): the image is resampled once per output scale, when it is
    /// resolved, to that size in that scale's pixels where the buffer differs (a scale-2
    /// cursor on a 1.25 output), so planes and the software node always show it at its
    /// logical size.
    void on_client_surface_commit(lx::surface_id surface, const std::uint32_t* argb,
                                  unsigned width, unsigned height, unsigned stride_px,
                                  bool opaque, int dx, int dy, int logical_w = 0,
                                  int logical_h = 0);
    void on_surface_destroyed(lx::surface_id surface);
    /// Called when the client cursor surface being shown changes (either may be null): the
    /// protocol layer sends it wl_surface.enter/leave for the output under the pointer — a
    /// client picks its cursor buffer scale from that (GTK does).
    using surface_hook = void (*)(void* user, lx::surface_id old_surface,
                                  lx::surface_id new_surface);
    void set_surface_hook(surface_hook fn, void* user) {
        surface_hook_ = fn;
        surface_hook_user_ = user;
    }
    /// The client surface the pointer shows, null when it shows a shape or nothing.
    [[nodiscard]] lx::surface_id shown_surface() const {
        return mode_ == client_mode::surface ? client_surface_ : lx::surface_id{};
    }

    // Compositor.
    void set_override(cursor_shape shape);
    void clear_override();
    /// The pointer is over something the compositor draws (a server-side frame): its shape
    /// wins over the client's, below a grab's override.
    void set_hover_shape(cursor_shape shape);
    void clear_hover_shape();
    /// Per input event, O(1), no allocation. Outside a grab the new position is published
    /// at once, so render picks up the newest one when it builds its commit; inside a grab
    /// it waits for `on_tick`, so pointer and dragged window land in the same commit.
    void on_motion(double x, double y, unsigned long long time_us, bool in_grab);
    /// Once per frame, before the scene is published. `now_ns` is the compositor's clock:
    /// the idle deadline and the springs sample it (the manager keeps no clock of its own,
    /// so tests drive time synthetically).
    void on_tick(lx::runtime::clock_time now_ns);
    /// Render reported a plane unusable: software from now on.
    void on_hardware_failed();

    [[nodiscard]] bool hardware_active() const { return hardware_ && !hw_failed_; }
    /// The pointer as shown on screen, for screen capture's cursor sessions (UI; the view
    /// stays valid until the next tick): its image at the theme scale nearest `scale120`,
    /// and that image's generation. The settled image even while the idle animation runs —
    /// a session's buffer keeps a stable size (the screen keeps the animation through the
    /// plane and the software paths); an idle-hidden pointer shows nothing. False while no
    /// pointer is shown.
    [[nodiscard]] bool image_for_scale(unsigned scale120, cursor_image_view& out,
                                       unsigned& generation) const {
        if (!visible_ || idle_gated_ || theme_count_ == 0)
            return false;
        unsigned best = 0;
        unsigned best_d = ~0u;
        for (unsigned k = 0; k < theme_count_; ++k) {
            const unsigned d = theme_scale120_[k] > scale120 ? theme_scale120_[k] - scale120
                                                             : scale120 - theme_scale120_[k];
            if (d < best_d) {
                best_d = d;
                best = k;
            }
        }
        if (active_view(best).empty())
            return false;
        out = active_view(best);
        generation = image_generation_;
        return true;
    }
    /// The pointer's hotspot, layout coordinates.
    [[nodiscard]] double x() const { return x_; }
    [[nodiscard]] double y() const { return y_; }
    [[nodiscard]] cursor_shape shape() const { return shown_shape_; }

    // Cursor idle show/hide ([cursor] idle-hide-ms; sway/niri semantics, Enlightenment's
    // animation grammar). After `idle_hide_ms` of no real input the pointer hides with an
    // animated exit (fade + scale toward the hotspot, in place); the next real input brings
    // it back with the animated entrance. The gate covers the published frame only: the
    // resolved state stays current underneath, and a client-hidden pointer (set_cursor null)
    // stays hidden through a wake — its own request wins.
    /// The idle timeout, ms; 0 = the feature is off. Live: 0 also lifts an idle hide at once.
    void set_idle_hide_ms(unsigned ms);
    /// The springs' taste ([animations] stiffness and damping ratio). Shared taste only —
    /// the cursor idle animation is its own switch and ignores [animations] enabled.
    void set_anim_taste(double stiffness, double damping_ratio);
    /// Real input that wakes the pointer (the same set `idle_.note_activity` gets for real
    /// input, minus touch: keys, device pointer motion, buttons and wheel, a tablet tool's
    /// motion — no key repeat, no compositor-synthesised motion, no virtual-device echoes).
    /// Re-arms the deadline; starts or reverses the animation.
    void note_activity(lx::runtime::clock_time now_ns);
    /// A device pointer button changed. While any is down the deadline never fires (a held
    /// button never hides the pointer, sway's rule); the release re-arms it as the activity
    /// it is.
    void note_pointer_button(bool pressed);

    // Cursor idle glow ([cursor] idle-glow): the theme package's glow image, composited
    // under whatever the pointer shows, breathing sinusoidally between faded 128 and
    // visible 255 once the pointer has been idle past the glow delay — Enlightenment's
    // blue halo. Any real input kills it at once. The glow is baked into the published
    // cursor image (one generation bump per quantized step), so it rides the hardware
    // plane, the software node, the idle fade/scale and capture alike.
    /// The glow image, after `init` (the owner keeps the pixels alive). Null: no glow.
    void set_glow(const cursor_image_view* glow);
    /// Live: false ends a running glow at once (one rebuild back to the plain image).
    void set_glow_enabled(bool on);

private:
    enum class client_mode : unsigned char { none, shape, surface, hidden };

    struct surface_image {
        lx::surface_id surface{};
        /// The client's buffer as committed (premultiplied, packed), and its logical size.
        std::vector<std::uint32_t> pixels{};
        unsigned width = 0;
        unsigned height = 0;
        int logical_w = 0;
        int logical_h = 0;
        bool has_content = false;
        unsigned long long stamp = 0;
    };

    void sync_focus();
    /// Fires the surface hook when `shown_surface()` changed since it last did.
    void notify_surface();
    void resolve();
    void publish_frame();
    void update_software(bool want);
    /// The idle deadline and animation, once per tick: fires the exit, samples the springs,
    /// renders the animation's frame.
    void idle_tick(lx::runtime::clock_time now_ns);
    /// The glow's breath, once per tick in the steady state: arms it after the glow
    /// delay, steps the quantized sine while idle, stops it when its conditions go.
    void idle_glow_tick(lx::runtime::clock_time now_ns);
    /// Renders one animation frame (opacity and scale as the springs hold them) into the
    /// plane images and the software scratch, bumps the generation, and marks the frame.
    void idle_render_frame();
    /// Ends the glow at once (input, the switch going off): the plain resolved image goes
    /// back out under a new generation — one rebuild, the very next frame clean.
    void glow_stop();
    /// One quantized glow step: composes the glow under every scale's resolved image,
    /// publishes the set, bumps the generation.
    void glow_compose(unsigned alpha);
    /// The image scale `k` shows now: the glow's bake while it is active, else the
    /// resolved one (the plane, the software node and capture all read through this).
    [[nodiscard]] const cursor_image_view& active_view(unsigned k) const {
        return glow_active_ && !glow_views_[k].empty() ? glow_views_[k] : views_[k];
    }
    [[nodiscard]] surface_image* find_surface(lx::surface_id surface);

    static constexpr unsigned k_surface_cache = 4;

    const xcursor_theme* themes_[k_cursor_scales]{};
    unsigned theme_scale120_[k_cursor_scales]{};
    unsigned theme_count_ = 0;
    /// The theme of the largest scale: what the software cursor draws (resampled down on
    /// smaller outputs).
    unsigned sw_index_ = 0;
    /// A client surface's image at each scale (resampled when its logical size in that
    /// scale's pixels differs from its buffer). Grows to the largest seen, then stays.
    std::vector<std::uint32_t> scaled_[k_cursor_scales]{};
    cursor_frame_mailbox* frames_ = nullptr;
    cursor_image_mailbox* images_ = nullptr;
    const input_router* router_ = nullptr;
    scene::scene_graph* scene_ = nullptr;
    compositor_texture_ops tex_ops_{};
    cursor_node node_{};

    bool hardware_ = false;
    bool hw_failed_ = false;
    lx::size2i plane_size_{};
    unsigned canvas_ = 64;

    cursor_shape override_ = cursor_shape::none;
    cursor_shape hover_ = cursor_shape::none;
    client_mode mode_ = client_mode::none;
    cursor_shape client_shape_ = cursor_shape::default_;
    lx::surface_id client_surface_{};
    int client_hot_x_ = 0;
    int client_hot_y_ = 0;
    unsigned focus_generation_ = 0;
    surface_image cache_[k_surface_cache]{};
    unsigned long long cache_stamp_ = 0;
    bool needs_resolve_ = true;
    bool force_image_ = false;
    surface_hook surface_hook_ = nullptr;
    void* surface_hook_user_ = nullptr;
    lx::surface_id notified_surface_{};

    // Resolved, per scale.
    cursor_image_view views_[k_cursor_scales]{};
    bool visible_ = false;
    bool frame_hardware_ = false;
    unsigned image_generation_ = 0;
    cursor_shape shown_shape_ = cursor_shape::default_;

    double x_ = 0.0;
    double y_ = 0.0;
    unsigned long long input_time_us_ = 0;
    /// `input_time_us_` as last published: a frame carries an input time only once.
    unsigned long long published_input_us_ = 0;
    bool frame_pending_ = true;
    unsigned sw_staged_generation_ = 0;

    // Cursor idle show/hide ([cursor] idle-hide-ms).
    /// The idle timeout, ms; 0 = off.
    unsigned idle_hide_ms_ = 0;
    /// The springs' shared taste; `enabled` stays false (this feature has its own switch).
    animation_config anim_{};
    /// steady: shown or hidden, nothing animating; hide: the exit animating; show: the
    /// entrance animating.
    enum class idle_phase : unsigned char { steady, hide, show };
    idle_phase idle_phase_ = idle_phase::steady;
    /// True between the exit's landing and the wake's first entrance frame: the published
    /// frame is gated off while the resolved state stays current underneath.
    bool idle_gated_ = false;
    /// The deadline's base: the last real input, or the last time the pointer appeared.
    /// Set by the first tick (a deadline counted from process start would hide the pointer
    /// no user has touched yet).
    lx::runtime::clock_time idle_base_ns_ = 0;
    bool idle_base_set_ = false;
    /// Device pointer buttons down: any held, the deadline never fires.
    unsigned idle_buttons_down_ = 0;
    /// The resolved visibility last seen in `idle_tick`: a client's cursor appearing is its
    /// own intent (it lifts the gate and restarts the deadline); one disappearing leaves
    /// nothing to gate, and stays hidden through a wake.
    bool idle_resolved_visible_ = false;
    /// The exit's and entrance's springs: opacity, and scale about the hotspot (the image
    /// shrinks toward the point that never moves — Enlightenment's suspend/resume grammar).
    spring_value idle_alpha_{};
    spring_value idle_scale_{};
    /// The software path's animation frame, preallocated scratch (grows with the canvas).
    std::vector<std::uint32_t> scratch_{};
    cursor_image_view idle_sw_{};
    bool idle_sw_valid_ = false;

    // Cursor idle glow ([cursor] idle-glow).
    /// The theme package's glow image; null when the host has none.
    const cursor_image_view* glow_ = nullptr;
    /// The configuration switch.
    bool glow_enabled_ = true;
    /// Compositing now: the published images are the glow's bakes.
    bool glow_active_ = false;
    /// The quantized alpha (steps of 16 within 128..255) the current bake carries.
    unsigned glow_alpha_ = 0;
    /// The generation the bake reflects: a resolve underneath an active glow re-composes.
    unsigned glow_built_generation_ = 0;
    /// Glow under the resolved image, per scale, preallocated and reused (no steady-state
    /// allocation — the buffers grow once to the largest image seen).
    std::vector<std::uint32_t> glow_under_[k_cursor_scales]{};
    cursor_image_view glow_views_[k_cursor_scales]{};
};

} // namespace lx::compositor


// ── cursor_node ────────────────────────────────────────────────────────────

lx::compositor::cursor_node::~cursor_node() = default;

lx::scene::node_kind lx::compositor::cursor_node::kind() const {
    // Not a container, so `scene_graph::emit_node` asks it for draws.
    return scene::node_kind::surface;
}

void lx::compositor::cursor_node::emit_draws(scene::draw_list& out,
                                            const scene::emit_context& ctx) const {
    if (!shown_ || w_ == 0 || h_ == 0)
        return;
    const scene::output_projection& p = ctx.projection;
    const double vs = p.scale > 0.0 ? p.scale : 1.0;
    const double k = vs / (image_scale_ > 0.0 ? image_scale_ : 1.0);
    // The hotspot's pixel on this output, as the plane is placed.
    const long px = static_cast<long>(std::floor((x_ - p.origin.x) * vs));
    const long py = static_cast<long>(std::floor((y_ - p.origin.y) * vs));
    scene::draw_command cmd{};
    cmd.texture = lx::texture_id{k_cursor_texture_id};
    cmd.dst = {static_cast<int>(px - std::lround(hot_x_ * k)),
               static_cast<int>(py - std::lround(hot_y_ * k)),
               static_cast<int>(std::lround(w_ * k)), static_cast<int>(std::lround(h_ * k))};
    if (p.size.width > 0 && p.size.height > 0 &&
        (cmd.dst.x >= p.size.width || cmd.dst.y >= p.size.height ||
         cmd.dst.x + cmd.dst.width <= 0 || cmd.dst.y + cmd.dst.height <= 0))
        return; // not on this output
    cmd.src = lx::rect2f{0.f, 0.f, static_cast<float>(w_), static_cast<float>(h_)};
    cmd.scaled = k != 1.0;
    cmd.opacity = 1.f;
    cmd.tint = lx::color::rgb(1.f, 1.f, 1.f, 1.f);
    // Set explicitly: the surface path calls anything at full opacity opaque, and a cursor
    // is mostly transparent.
    cmd.blend = lx::blend_mode::premultiplied;
    cmd.sort_key = lx::draw_sort_key::make(0, out.size());
    out.push(cmd);
}

void lx::compositor::cursor_node::show(double x, double y, unsigned w, unsigned h, int hot_x,
                                       int hot_y, double image_scale) {
    x_ = x;
    y_ = y;
    w_ = w;
    h_ = h;
    hot_x_ = hot_x;
    hot_y_ = hot_y;
    image_scale_ = image_scale > 0.0 ? image_scale : 1.0;
    shown_ = true;
    mark_dirty({});
}

void lx::compositor::cursor_node::hide() {
    shown_ = false;
    mark_dirty({});
}

lx::rect2i lx::compositor::cursor_node::logical_rect() const {
    const double s = image_scale_ > 0.0 ? image_scale_ : 1.0;
    const double x0 = x_ - hot_x_ / s;
    const double y0 = y_ - hot_y_ / s;
    const int lx0 = static_cast<int>(std::floor(x0)) - 1;
    const int ly0 = static_cast<int>(std::floor(y0)) - 1;
    const int lx1 = static_cast<int>(std::ceil(x0 + w_ / s)) + 1;
    const int ly1 = static_cast<int>(std::ceil(y0 + h_ / s)) + 1;
    return {lx0, ly0, lx1 - lx0, ly1 - ly0};
}

// ── cursor_manager ─────────────────────────────────────────────────────────

namespace {

[[nodiscard]] bool rects_equal(lx::rect2i a, lx::rect2i b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

/// Bilinear resample of a premultiplied ARGB image (`sw`×`sh`, `stride` words a row) into
/// `out` (`dw`×`dh`, tightly packed): pixel centres mapped onto each other, taps clamped at
/// the edges. Once per cursor image change, never per frame.
void resample_bilinear(const std::uint32_t* src, unsigned sw, unsigned sh, unsigned stride,
                       std::uint32_t* out, unsigned dw, unsigned dh) {
    const double kx = static_cast<double>(sw) / dw;
    const double ky = static_cast<double>(sh) / dh;
    for (unsigned y = 0; y < dh; ++y) {
        double fy = (y + 0.5) * ky - 0.5;
        if (fy < 0.0)
            fy = 0.0;
        const unsigned y0 = static_cast<unsigned>(fy);
        const unsigned y1 = y0 + 1 < sh ? y0 + 1 : y0;
        const unsigned wy = static_cast<unsigned>((fy - y0) * 256.0);
        for (unsigned x = 0; x < dw; ++x) {
            double fx = (x + 0.5) * kx - 0.5;
            if (fx < 0.0)
                fx = 0.0;
            const unsigned x0 = static_cast<unsigned>(fx);
            const unsigned x1 = x0 + 1 < sw ? x0 + 1 : x0;
            const unsigned wx = static_cast<unsigned>((fx - x0) * 256.0);
            const std::uint32_t p00 = src[static_cast<std::size_t>(y0) * stride + x0];
            const std::uint32_t p10 = src[static_cast<std::size_t>(y0) * stride + x1];
            const std::uint32_t p01 = src[static_cast<std::size_t>(y1) * stride + x0];
            const std::uint32_t p11 = src[static_cast<std::size_t>(y1) * stride + x1];
            std::uint32_t pixel = 0;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                const unsigned c = (((p00 >> shift) & 0xFFu) * (256u - wx) * (256u - wy) +
                                    ((p10 >> shift) & 0xFFu) * wx * (256u - wy) +
                                    ((p01 >> shift) & 0xFFu) * (256u - wx) * wy +
                                    ((p11 >> shift) & 0xFFu) * wx * wy + 32768u) >>
                                   16;
                pixel |= (c > 255u ? 255u : c) << shift;
            }
            out[static_cast<std::size_t>(y) * dw + x] = pixel;
        }
    }
}

/// 1/255: an opacity step no 8-bit output shows (the window animations' landing threshold).
constexpr double k_idle_alpha_threshold = 1.0 / 255.0;

[[nodiscard]] double idle_clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

/// The idle animation's frame: a bilinear resample with a premultiplied alpha scale, in one
/// pass (fade + scale toward the hotspot — Enlightenment's suspend/resume grammar). Alpha is
/// 8.8 fixed point; at size 1:1 and alpha 256 the scale is exact and the pass is a copy, so
/// the entrance lands bit-exactly on the full image.
void scale_alpha_premult(const lx::compositor::cursor_image_view& src, std::uint32_t* out,
                         unsigned dw, unsigned dh, unsigned a256) {
    const unsigned sw = src.width;
    const unsigned sh = src.height;
    if (dw == sw && dh == sh && a256 == 256) {
        for (unsigned y = 0; y < dh; ++y)
            std::memcpy(out + static_cast<std::size_t>(y) * dw,
                        src.pixels + static_cast<std::size_t>(y) * src.stride_px,
                        static_cast<std::size_t>(dw) * 4u);
        return;
    }
    const double kx = static_cast<double>(sw) / dw;
    const double ky = static_cast<double>(sh) / dh;
    for (unsigned y = 0; y < dh; ++y) {
        double fy = (y + 0.5) * ky - 0.5;
        if (fy < 0.0)
            fy = 0.0;
        const unsigned y0 = static_cast<unsigned>(fy);
        const unsigned y1 = y0 + 1 < sh ? y0 + 1 : y0;
        const unsigned wy = static_cast<unsigned>((fy - y0) * 256.0);
        for (unsigned x = 0; x < dw; ++x) {
            double fx = (x + 0.5) * kx - 0.5;
            if (fx < 0.0)
                fx = 0.0;
            const unsigned x0 = static_cast<unsigned>(fx);
            const unsigned x1 = x0 + 1 < sw ? x0 + 1 : x0;
            const unsigned wx = static_cast<unsigned>((fx - x0) * 256.0);
            const std::uint32_t p00 = src.pixels[static_cast<std::size_t>(y0) * src.stride_px + x0];
            const std::uint32_t p10 = src.pixels[static_cast<std::size_t>(y0) * src.stride_px + x1];
            const std::uint32_t p01 = src.pixels[static_cast<std::size_t>(y1) * src.stride_px + x0];
            const std::uint32_t p11 = src.pixels[static_cast<std::size_t>(y1) * src.stride_px + x1];
            std::uint32_t pixel = 0;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                unsigned c = (((p00 >> shift) & 0xFFu) * (256u - wx) * (256u - wy) +
                              ((p10 >> shift) & 0xFFu) * wx * (256u - wy) +
                              ((p01 >> shift) & 0xFFu) * (256u - wx) * wy +
                              ((p11 >> shift) & 0xFFu) * wx * wy + 32768u) >>
                             16;
                c = (c * a256 + 128u) >> 8;
                pixel |= (c > 255u ? 255u : c) << shift;
            }
            out[static_cast<std::size_t>(y) * dw + x] = pixel;
        }
    }
}

/// The idle glow's frame: `glow` bilinearly resampled to the `dw`×`dh` frame, the cursor
/// image premultiplied over it (E draws the halo under the arrow it shares pixels with),
/// then everything scaled by `a256`/256 so the idle fade rides the glow. Premultiplied
/// ARGB in and out; `out` is the caller's (preallocated) buffer.
void compose_glow_under(const lx::compositor::cursor_image_view& src,
                        const lx::compositor::cursor_image_view& glow, std::uint32_t* out,
                        unsigned dw, unsigned dh, unsigned a256) {
    const unsigned sw = src.width;
    const unsigned sh = src.height;
    const unsigned gw = glow.width;
    const unsigned gh = glow.height;
    for (unsigned y = 0; y < dh; ++y) {
        double fy = (y + 0.5) * static_cast<double>(sh) / dh - 0.5;
        if (fy < 0.0)
            fy = 0.0;
        const unsigned sy0 = static_cast<unsigned>(fy);
        const unsigned sy1 = sy0 + 1 < sh ? sy0 + 1 : sy0;
        const unsigned swy = static_cast<unsigned>((fy - sy0) * 256.0);
        double gy = (y + 0.5) * static_cast<double>(gh) / dh - 0.5;
        if (gy < 0.0)
            gy = 0.0;
        const unsigned gy0 = static_cast<unsigned>(gy);
        const unsigned gy1 = gy0 + 1 < gh ? gy0 + 1 : gy0;
        const unsigned gwy = static_cast<unsigned>((gy - gy0) * 256.0);
        for (unsigned x = 0; x < dw; ++x) {
            double fx = (x + 0.5) * static_cast<double>(sw) / dw - 0.5;
            if (fx < 0.0)
                fx = 0.0;
            const unsigned sx0 = static_cast<unsigned>(fx);
            const unsigned sx1 = sx0 + 1 < sw ? sx0 + 1 : sx0;
            const unsigned swx = static_cast<unsigned>((fx - sx0) * 256.0);
            double gx = (x + 0.5) * static_cast<double>(gw) / dw - 0.5;
            if (gx < 0.0)
                gx = 0.0;
            const unsigned gx0 = static_cast<unsigned>(gx);
            const unsigned gx1 = gx0 + 1 < gw ? gx0 + 1 : gx0;
            const unsigned gwx = static_cast<unsigned>((gx - gx0) * 256.0);
            const std::uint32_t s00 =
                src.pixels[static_cast<std::size_t>(sy0) * src.stride_px + sx0];
            const std::uint32_t s10 =
                src.pixels[static_cast<std::size_t>(sy0) * src.stride_px + sx1];
            const std::uint32_t s01 =
                src.pixels[static_cast<std::size_t>(sy1) * src.stride_px + sx0];
            const std::uint32_t s11 =
                src.pixels[static_cast<std::size_t>(sy1) * src.stride_px + sx1];
            const std::uint32_t g00 = glow.pixels[static_cast<std::size_t>(gy0) * gw + gx0];
            const std::uint32_t g10 = glow.pixels[static_cast<std::size_t>(gy0) * gw + gx1];
            const std::uint32_t g01 = glow.pixels[static_cast<std::size_t>(gy1) * gw + gx0];
            const std::uint32_t g11 = glow.pixels[static_cast<std::size_t>(gy1) * gw + gx1];
            std::uint32_t pixel = 0;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                const unsigned c = (((s00 >> shift) & 0xFFu) * (256u - swx) * (256u - swy) +
                                    ((s10 >> shift) & 0xFFu) * swx * (256u - swy) +
                                    ((s01 >> shift) & 0xFFu) * (256u - swx) * swy +
                                    ((s11 >> shift) & 0xFFu) * swx * swy + 32768u) >>
                                   16;
                const unsigned g = (((g00 >> shift) & 0xFFu) * (256u - gwx) * (256u - gwy) +
                                    ((g10 >> shift) & 0xFFu) * gwx * (256u - gwy) +
                                    ((g01 >> shift) & 0xFFu) * (256u - gwx) * gwy +
                                    ((g11 >> shift) & 0xFFu) * gwx * gwy + 32768u) >>
                                   16;
                unsigned v = c + (g * (255u - (c >> 24)) + 127u) / 255u;
                v = (v * a256 + 128u) >> 8;
                pixel |= (v > 255u ? 255u : v) << shift;
            }
            out[static_cast<std::size_t>(y) * dw + x] = pixel;
        }
    }
}

} // namespace

void lx::compositor::cursor_manager::init(const setup& s) {
    glow_ = s.glow;
    theme_count_ = s.theme_count < k_cursor_scales ? s.theme_count : k_cursor_scales;
    sw_index_ = 0;
    for (unsigned i = 0; i < theme_count_; ++i) {
        themes_[i] = s.themes[i];
        theme_scale120_[i] = s.theme_scale120[i] ? s.theme_scale120[i] : 120u;
        if (theme_scale120_[i] > theme_scale120_[sw_index_])
            sw_index_ = i;
    }
    frames_ = s.frames;
    images_ = s.images;
    router_ = s.router;
    scene_ = s.scene;
    hardware_ = s.hardware && s.plane_size.width > 0 && s.plane_size.height > 0 && s.images;
    plane_size_ = s.plane_size;
    if (hardware_) {
        // Allocated once: render owns whichever slot it has taken, so every slot must be
        // plane-sized before the render thread starts.
        const std::size_t px = static_cast<std::size_t>(plane_size_.width) *
                               static_cast<std::size_t>(plane_size_.height);
        for (unsigned i = 0; i < 3; ++i)
            for (unsigned k = 0; k < k_cursor_scales; ++k)
                images_->slot(i).images[k].pixels.assign(px, 0u);
    }
    // The software cursor's texture is one fixed square, so every image change is an
    // in-place update on each backend: the smallest power of two the theme fits in.
    unsigned need = theme_count_ > 0 && themes_[sw_index_] ? themes_[sw_index_]->max_dimension()
                                                           : 32u;
    canvas_ = 32;
    while (canvas_ < need && canvas_ < k_cursor_max_px)
        canvas_ *= 2;
    // The idle animation's software frames resample into it, allocated once (it grows with
    // the canvas in `update_software`, as the texture does).
    scratch_.assign(static_cast<std::size_t>(canvas_) * canvas_, 0u);
    for (auto& c : cache_)
        c = {};
    if (s.overlay)
        (void)s.overlay->add(&node_);
    if (router_)
        focus_generation_ = router_->pointer_focus_generation();
    needs_resolve_ = true;
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::set_themes(const xcursor_theme* const* themes,
                                                const unsigned* scale120, unsigned count) {
    theme_count_ = count < k_cursor_scales ? count : k_cursor_scales;
    sw_index_ = 0;
    for (unsigned i = 0; i < theme_count_; ++i) {
        themes_[i] = themes[i];
        theme_scale120_[i] = scale120[i] ? scale120[i] : 120u;
        if (theme_scale120_[i] > theme_scale120_[sw_index_])
            sw_index_ = i;
        views_[i] = {};
    }
    force_image_ = true;
    needs_resolve_ = true;
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::sync_focus() {
    if (!router_)
        return;
    const unsigned g = router_->pointer_focus_generation();
    if (g == focus_generation_)
        return;
    focus_generation_ = g;
    mode_ = client_mode::none;
    client_surface_ = {};
    needs_resolve_ = true;
    notify_surface();
}

void lx::compositor::cursor_manager::notify_surface() {
    const lx::surface_id now = shown_surface();
    if (now == notified_surface_)
        return;
    const lx::surface_id old = notified_surface_;
    notified_surface_ = now;
    if (surface_hook_)
        surface_hook_(surface_hook_user_, old, now);
}

lx::compositor::cursor_manager::surface_image*
lx::compositor::cursor_manager::find_surface(lx::surface_id surface) {
    if (!surface)
        return nullptr;
    for (auto& c : cache_)
        if (c.surface == surface)
            return &c;
    return nullptr;
}

void lx::compositor::cursor_manager::set_client_shape(cursor_shape shape) {
    sync_focus();
    mode_ = client_mode::shape;
    client_shape_ = shape;
    needs_resolve_ = true;
    notify_surface();
}

void lx::compositor::cursor_manager::set_client_surface(lx::surface_id surface, int hot_x,
                                                        int hot_y) {
    sync_focus();
    if (!surface) {
        mode_ = client_mode::hidden;
        client_surface_ = {};
    } else {
        mode_ = client_mode::surface;
        client_surface_ = surface;
        client_hot_x_ = hot_x;
        client_hot_y_ = hot_y;
        force_image_ = true;
    }
    notify_surface();
    needs_resolve_ = true;
}

void lx::compositor::cursor_manager::on_client_surface_commit(lx::surface_id surface,
                                                              const std::uint32_t* argb,
                                                              unsigned width, unsigned height,
                                                              unsigned stride_px, bool opaque,
                                                              int dx, int dy, int logical_w,
                                                              int logical_h) {
    if (!surface)
        return;
    surface_image* slot = find_surface(surface);
    if (!slot && (!argb || width == 0 || height == 0)) {
        // Nothing cached and nothing to cache: "no content" needs no slot.
        if (surface == client_surface_)
            needs_resolve_ = true;
        return;
    }
    if (!slot) {
        // Least recently committed entry. A client normally has one cursor surface; the
        // cache only covers ones that commit before set_cursor names them.
        // Never the surface currently shown: the resolved image points into its pixels.
        slot = nullptr;
        for (auto& c : cache_) {
            if (!c.surface) {
                slot = &c;
                break;
            }
            if (c.surface == client_surface_)
                continue;
            if (!slot || c.stamp < slot->stamp)
                slot = &c;
        }
        if (!slot)
            return;
        slot->surface = surface;
        slot->has_content = false;
    }
    slot->stamp = ++cache_stamp_;
    if (!argb || width == 0 || height == 0) {
        slot->has_content = false;
    } else if (width > k_cursor_max_px || height > k_cursor_max_px || stride_px < width) {
        static bool reported = false;
        if (!reported && log_cursor.enabled(lx::trace::level::debug)) {
            reported = true;
            log_cursor.debug("client cursor larger than 256x256 ignored");
        }
        return;
    } else {
        // Kept as the client drew it; each output scale's image is made from it when the
        // cursor is resolved. Grows to the largest buffer the surface has used, then stays:
        // no steady-state allocation.
        const std::size_t n = static_cast<std::size_t>(width) * height;
        if (slot->pixels.size() < n)
            slot->pixels.resize(n);
        for (unsigned y = 0; y < height; ++y) {
            const std::uint32_t* src = argb + static_cast<std::size_t>(y) * stride_px;
            std::uint32_t* dst = slot->pixels.data() + static_cast<std::size_t>(y) * width;
            if (opaque) {
                for (unsigned x = 0; x < width; ++x)
                    dst[x] = src[x] | 0xFF000000u;
            } else {
                std::memcpy(dst, src, static_cast<std::size_t>(width) * 4u);
            }
        }
        slot->width = width;
        slot->height = height;
        slot->logical_w = logical_w > 0 ? logical_w : static_cast<int>(width);
        slot->logical_h = logical_h > 0 ? logical_h : static_cast<int>(height);
        slot->has_content = true;
    }
    if (surface == client_surface_ && mode_ == client_mode::surface) {
        client_hot_x_ -= dx;
        client_hot_y_ -= dy;
        force_image_ = true;
        needs_resolve_ = true;
    }
}

void lx::compositor::cursor_manager::on_surface_destroyed(lx::surface_id surface) {
    if (surface_image* slot = find_surface(surface))
        *slot = {};
    if (surface && surface == client_surface_) {
        // The pointer keeps no image of a surface that no longer exists.
        mode_ = client_mode::hidden;
        client_surface_ = {};
        needs_resolve_ = true;
    }
    notify_surface();
}

void lx::compositor::cursor_manager::set_override(cursor_shape shape) {
    if (override_ == shape)
        return;
    override_ = shape;
    needs_resolve_ = true;
}

void lx::compositor::cursor_manager::clear_override() { set_override(cursor_shape::none); }

void lx::compositor::cursor_manager::set_hover_shape(cursor_shape shape) {
    if (hover_ == shape)
        return;
    hover_ = shape;
    needs_resolve_ = true;
}

void lx::compositor::cursor_manager::clear_hover_shape() { set_hover_shape(cursor_shape::none); }

void lx::compositor::cursor_manager::on_motion(double x, double y, unsigned long long time_us,
                                               bool in_grab) {
    x_ = x;
    y_ = y;
    input_time_us_ = time_us;
    if (in_grab || needs_resolve_ || !frames_) {
        frame_pending_ = true;
        return;
    }
    publish_frame();
}

void lx::compositor::cursor_manager::on_hardware_failed() {
    if (hw_failed_)
        return;
    hw_failed_ = true;
    log_cursor.info("software cursor: the cursor plane rejected the image");
    force_image_ = true;
    needs_resolve_ = true;
}

void lx::compositor::cursor_manager::resolve() {
    needs_resolve_ = false;
    if (theme_count_ == 0)
        return;

    bool show = true;
    cursor_shape shape = cursor_shape::default_;
    const char* source = "default";
    const surface_image* client = nullptr;
    if (override_ != cursor_shape::none) {
        shape = override_;
        source = "override";
    } else if (hover_ != cursor_shape::none) {
        shape = hover_;
        source = "hover";
    } else {
        switch (mode_) {
        case client_mode::shape:
            shape = client_shape_;
            source = "client-shape";
            break;
        case client_mode::surface: {
            shape = cursor_shape::none;
            source = "client-surface";
            const surface_image* img = find_surface(client_surface_);
            if (img && img->has_content)
                client = img;
            else
                show = false; // a surface without content draws nothing
            break;
        }
        case client_mode::hidden:
            shape = cursor_shape::none;
            source = "hidden";
            show = false;
            break;
        case client_mode::none:
            shape = cursor_shape::default_;
            break;
        }
    }

    // One view per scale: the theme loaded at that scale's size, or the client's image at
    // its logical size in that scale's pixels (resampled only where they differ).
    cursor_image_view v[k_cursor_scales]{};
    for (unsigned k = 0; k < theme_count_; ++k) {
        const double sc = theme_scale120_[k] / 120.0;
        if (!show)
            continue;
        if (!client) {
            if (themes_[k])
                v[k] = themes_[k]->image(shape);
            continue;
        }
        const long pw = std::lround(client->logical_w * sc);
        const long ph = std::lround(client->logical_h * sc);
        const unsigned out_w = pw < 1 ? 1u : (pw > static_cast<long>(k_cursor_max_px)
                                                  ? k_cursor_max_px
                                                  : static_cast<unsigned>(pw));
        const unsigned out_h = ph < 1 ? 1u : (ph > static_cast<long>(k_cursor_max_px)
                                                  ? k_cursor_max_px
                                                  : static_cast<unsigned>(ph));
        if (out_w == client->width && out_h == client->height) {
            v[k].pixels = client->pixels.data();
        } else {
            const std::size_t n = static_cast<std::size_t>(out_w) * out_h;
            if (scaled_[k].size() < n)
                scaled_[k].resize(n);
            resample_bilinear(client->pixels.data(), client->width, client->height,
                              client->width, scaled_[k].data(), out_w, out_h);
            v[k].pixels = scaled_[k].data();
        }
        v[k].width = out_w;
        v[k].height = out_h;
        v[k].stride_px = out_w;
        // set_cursor's hotspot is surface-local (logical); the image is in pixels.
        v[k].hot_x = static_cast<int>(std::lround(client_hot_x_ * sc));
        v[k].hot_y = static_cast<int>(std::lround(client_hot_y_ * sc));
    }
    if (show && v[sw_index_].empty())
        show = false;

    bool changed = force_image_ || show != visible_;
    for (unsigned k = 0; k < theme_count_; ++k)
        changed = changed || v[k].pixels != views_[k].pixels || v[k].width != views_[k].width ||
                  v[k].height != views_[k].height || v[k].hot_x != views_[k].hot_x ||
                  v[k].hot_y != views_[k].hot_y;
    // A client image resampled into the same buffer changes without its pointer changing.
    changed = changed || client != nullptr;
    force_image_ = false;
    for (unsigned k = 0; k < theme_count_; ++k)
        views_[k] = v[k];
    visible_ = show;
    shown_shape_ = shape;

    // Hardware unless a plane is gone or cannot hold an image.
    bool fits = true;
    for (unsigned k = 0; k < theme_count_; ++k)
        fits = fits && static_cast<int>(v[k].width) <= plane_size_.width &&
               static_cast<int>(v[k].height) <= plane_size_.height;
    frame_hardware_ = hardware_ && !hw_failed_ && fits;

    if (changed) {
        ++image_generation_;
        if (show && frame_hardware_ && images_) {
            cursor_image_set& set = images_->back();
            for (unsigned k = 0; k < theme_count_; ++k) {
                cursor_plane_image& img = set.images[k];
                const cursor_image_view& iv = v[k];
                for (unsigned y = 0; y < iv.height; ++y)
                    std::memcpy(img.pixels.data() + static_cast<std::size_t>(y) * iv.width,
                                iv.pixels + static_cast<std::size_t>(y) * iv.stride_px,
                                static_cast<std::size_t>(iv.width) * 4u);
                img.width = iv.width;
                img.height = iv.height;
                img.hot_x = iv.hot_x;
                img.hot_y = iv.hot_y;
                img.generation = image_generation_;
                set.scale120[k] = theme_scale120_[k];
            }
            set.count = theme_count_;
            set.generation = image_generation_;
            images_->publish();
        }
        if (log_cursor.enabled(lx::trace::level::debug)) {
            log_cursor.debug("cursor shape={} source={} hardware={}", static_cast<unsigned>(shape),
                             source, frame_hardware_ ? 1 : 0);
        }
    }
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::publish_frame() {
    frame_pending_ = false;
    if (!frames_)
        return;
    cursor_frame& f = frames_->back();
    // Layout coordinates: each pipeline projects them onto its own output.
    f.x = x_;
    f.y = y_;
    f.input_time_us = input_time_us_ != published_input_us_ ? input_time_us_ : 0;
    published_input_us_ = input_time_us_;
    f.image_generation = image_generation_;
    // The idle gate covers the published frame only — the resolved state stays current
    // underneath it (a wake restores whatever that is, not an unconditional show).
    f.visible = visible_ && !idle_gated_;
    f.hardware = frame_hardware_;
    frames_->publish();
}

void lx::compositor::cursor_manager::update_software(bool want) {
    if (!scene_)
        return;
    if (!want) {
        if (node_.shown()) {
            scene_->note_damage(node_.logical_rect());
            node_.hide();
        }
        return;
    }
    // While the idle animation runs, the staged image is its frame (the scratch it was
    // rendered into); otherwise the view the pointer shows now (the glow's bake while
    // it breathes, else the resolved one).
    const cursor_image_view& view =
        idle_phase_ != idle_phase::steady && idle_sw_valid_ ? idle_sw_ : active_view(sw_index_);
    if (sw_staged_generation_ != image_generation_) {
        // The canvas only grows: a client cursor larger than the theme's (a HiDPI client's
        // 48 px image over a 24 px theme) must not be cropped, hotspot and all. Growing
        // reallocates the texture once; later changes are in-place again.
        const unsigned need = view.width > view.height ? view.width : view.height;
        while (canvas_ < need && canvas_ < k_cursor_max_px)
            canvas_ *= 2;
        if (const std::size_t cap = static_cast<std::size_t>(canvas_) * canvas_;
            scratch_.size() < cap) {
            scratch_.resize(cap); // content kept: the animation's frame survives the move
            if (idle_sw_valid_)
                idle_sw_.pixels = scratch_.data();
        }
        if (!tex_ops_.stage ||
            !tex_ops_.stage(tex_ops_.user, k_cursor_texture_id, view.pixels, view.width,
                            view.height, view.stride_px, canvas_, canvas_)) {
            // Staging full this frame; keep the previous image and retry next tick.
            return;
        }
        sw_staged_generation_ = image_generation_;
        if (node_.shown())
            scene_->note_damage(node_.logical_rect()); // same rect, new pixels
    }
    const unsigned w = view.width < canvas_ ? view.width : canvas_;
    const unsigned h = view.height < canvas_ ? view.height : canvas_;
    const lx::rect2i before = node_.logical_rect();
    const bool was_shown = node_.shown();
    node_.show(x_, y_, w, h, view.hot_x, view.hot_y, theme_scale120_[sw_index_] / 120.0);
    const lx::rect2i after = node_.logical_rect();
    if (was_shown && rects_equal(before, after))
        return;
    // Old and new as separate rects: a pointer that jumped far is two small repaints, and
    // each reaches every output it touches (the damage fans out).
    if (was_shown)
        scene_->note_damage(before);
    scene_->note_damage(after);
}

void lx::compositor::cursor_manager::on_tick(lx::runtime::clock_time now_ns) {
    lx::trace::scoped_span span{"compositor.cursor", "on_tick"};
    sync_focus();
    if (needs_resolve_)
        resolve();
    idle_tick(now_ns);
    if (frame_pending_)
        publish_frame();
    update_software(visible_ && !idle_gated_ && !frame_hardware_);
}

// ── cursor idle show/hide ──────────────────────────────────────────────────

void lx::compositor::cursor_manager::set_idle_hide_ms(unsigned ms) {
    if (idle_hide_ms_ == ms)
        return;
    idle_hide_ms_ = ms;
    if (ms != 0)
        return;
    // The feature is off: nothing of it may own the pointer's visibility any more. An
    // animation stops here and the gate lifts at once — the resolved state shows as it is.
    const bool owned = idle_phase_ != idle_phase::steady || idle_gated_;
    idle_phase_ = idle_phase::steady;
    idle_gated_ = false;
    idle_sw_valid_ = false;
    if (owned) {
        // What render last staged was an animation frame (or nothing was published while
        // gated): the resolved image goes out again under a new generation, so the plane
        // and the software node restage it instead of keeping the last animation frame.
        force_image_ = true;
        needs_resolve_ = true;
    }
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::set_anim_taste(double stiffness, double damping_ratio) {
    anim_.stiffness = stiffness;
    anim_.damping_ratio = damping_ratio;
}

void lx::compositor::cursor_manager::note_activity(lx::runtime::clock_time now_ns) {
    idle_base_set_ = true;
    idle_base_ns_ = now_ns;
    if (glow_active_)
        glow_stop(); // E: active → glow alpha 0, pulse stopped; no flash (no mouse-down
                     // glow in Lumen — buttons are just activity)
    if (idle_phase_ == idle_phase::steady) {
        if (idle_gated_ && visible_) {
            // Wake: the entrance runs from nothing up to the resolved image (the resume of
            // E's suspend). The gate lifts with its first frame, so no full-size flash
            // precedes the animation.
            idle_phase_ = idle_phase::show;
            idle_alpha_.launch(0.0, 1.0);
            idle_scale_.launch(0.0, 1.0);
            log_cursor.debug("cursor idle: wake");
        }
        // A gated pointer whose client keeps it hidden has nothing to wake — the client's
        // own request wins.
        return;
    }
    if (idle_phase_ == idle_phase::hide) {
        // An exit interrupted: the same springs, retargeted from where they are.
        idle_phase_ = idle_phase::show;
        idle_alpha_.retarget(1.0);
        idle_scale_.retarget(1.0);
    }
}

void lx::compositor::cursor_manager::note_pointer_button(bool pressed) {
    if (pressed)
        ++idle_buttons_down_;
    else if (idle_buttons_down_ != 0)
        --idle_buttons_down_;
}

// ── cursor idle glow ───────────────────────────────────────────────────────

void lx::compositor::cursor_manager::set_glow(const cursor_image_view* glow) {
    if (glow_ == glow)
        return;
    glow_ = glow;
    glow_built_generation_ = 0; // an active glow re-composes on the next tick
}

void lx::compositor::cursor_manager::set_glow_enabled(bool on) {
    if (glow_enabled_ == on)
        return;
    glow_enabled_ = on;
    if (!on && glow_active_)
        glow_stop();
}

void lx::compositor::cursor_manager::glow_stop() {
    glow_active_ = false;
    glow_alpha_ = 0;
    glow_built_generation_ = 0;
    // What render last staged was a glow bake: the plain image goes out again under a
    // new generation, so plane and software node restage it.
    ++image_generation_;
    if (frame_hardware_ && images_) {
        cursor_image_set& set = images_->back();
        for (unsigned k = 0; k < theme_count_; ++k) {
            const cursor_image_view& iv = views_[k];
            cursor_plane_image& img = set.images[k];
            if (iv.empty())
                continue;
            for (unsigned y = 0; y < iv.height; ++y)
                std::memcpy(img.pixels.data() + static_cast<std::size_t>(y) * iv.width,
                            iv.pixels + static_cast<std::size_t>(y) * iv.stride_px,
                            static_cast<std::size_t>(iv.width) * 4u);
            img.width = iv.width;
            img.height = iv.height;
            img.hot_x = iv.hot_x;
            img.hot_y = iv.hot_y;
            img.generation = image_generation_;
            set.scale120[k] = theme_scale120_[k];
        }
        set.count = theme_count_;
        set.generation = image_generation_;
        images_->publish();
    }
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::glow_compose(unsigned alpha) {
    glow_active_ = true;
    glow_alpha_ = alpha;
    ++image_generation_;
    // Every scale: the glow resampled to the resolved image's rect, the image over it.
    for (unsigned k = 0; k < theme_count_; ++k) {
        const cursor_image_view& iv = views_[k];
        if (iv.empty())
            continue;
        const std::size_t n = static_cast<std::size_t>(iv.width) * iv.height;
        if (glow_under_[k].size() < n)
            glow_under_[k].resize(n);
        compose_glow_under(iv, *glow_, glow_under_[k].data(), iv.width, iv.height, 256);
        glow_views_[k] = {glow_under_[k].data(), iv.width, iv.height, iv.width, iv.hot_x, iv.hot_y};
    }
    if (frame_hardware_ && images_) {
        cursor_image_set& set = images_->back();
        for (unsigned k = 0; k < theme_count_; ++k) {
            const cursor_image_view& iv = glow_views_[k];
            cursor_plane_image& img = set.images[k];
            if (iv.empty())
                continue;
            for (unsigned y = 0; y < iv.height; ++y)
                std::memcpy(img.pixels.data() + static_cast<std::size_t>(y) * iv.width,
                            iv.pixels + static_cast<std::size_t>(y) * iv.stride_px,
                            static_cast<std::size_t>(iv.width) * 4u);
            img.width = iv.width;
            img.height = iv.height;
            img.hot_x = iv.hot_x;
            img.hot_y = iv.hot_y;
            img.generation = image_generation_;
            set.scale120[k] = theme_scale120_[k];
        }
        set.count = theme_count_;
        set.generation = image_generation_;
        images_->publish();
    }
    glow_built_generation_ = image_generation_;
    frame_pending_ = true;
}

void lx::compositor::cursor_manager::idle_tick(lx::runtime::clock_time now_ns) {
    if (!idle_base_set_) {
        idle_base_set_ = true;
        idle_base_ns_ = now_ns;
    }
    // A client's cursor appearing lifts the gate (the client's own intent) and restarts the
    // deadline; one disappearing leaves nothing to gate.
    if (visible_ != idle_resolved_visible_) {
        idle_resolved_visible_ = visible_;
        if (visible_) {
            if (idle_phase_ == idle_phase::steady && idle_gated_) {
                idle_gated_ = false;
                frame_pending_ = true;
            }
            idle_base_ns_ = now_ns;
        }
    }
    if (idle_phase_ != idle_phase::steady) {
        const cursor_image_view& v = views_[sw_index_];
        const double img =
            v.width > v.height ? static_cast<double>(v.width) : static_cast<double>(v.height);
        bool moved = idle_alpha_.sample(now_ns, anim_, k_idle_alpha_threshold);
        moved |= idle_scale_.sample(now_ns, anim_, 0.5 / (img > 1.0 ? img : 1.0));
        if (moved) {
            idle_gated_ = false; // the entrance's first frame takes over from the gate
            idle_render_frame();
            return;
        }
        // Landed: the exit gates the published frame off; the entrance's last frame is the
        // full image, exactly (the springs finish on their target).
        idle_phase_ = idle_phase::steady;
        if (idle_alpha_.target == 0.0) {
            idle_gated_ = true;
            idle_sw_valid_ = false;
            glow_active_ = false; // hidden: nothing to glow, nothing to rebuild
            glow_alpha_ = 0;
            frame_pending_ = true;
        } else {
            idle_render_frame();
        }
        return;
    }
    // The deadline: only while the pointer shows something of its own to hide, no device
    // button is held (sway's rule) and no grab override (an interactive move/resize, a
    // drag) pauses it.
    if (visible_ && !idle_gated_ && idle_hide_ms_ != 0 && idle_buttons_down_ == 0 &&
        override_ == cursor_shape::none &&
        now_ns - idle_base_ns_ >= static_cast<lx::runtime::clock_time>(idle_hide_ms_) * 1'000'000) {
        idle_phase_ = idle_phase::hide;
        idle_alpha_.launch(1.0, 0.0);
        idle_scale_.launch(1.0, 0.0);
        log_cursor.debug("cursor idle: hiding");
        return;
    }
    idle_glow_tick(now_ns);
}

// ── cursor idle glow: the breath ───────────────────────────────────────────

void lx::compositor::cursor_manager::idle_glow_tick(lx::runtime::clock_time now_ns) {
    // The glow is E's idle decoration: it rides whatever the pointer shows, but only
    // while the pointer is really idle — no grab override (the user is dragging), no
    // gate (hidden), nothing of its own conditions missing.
    const bool wants = glow_enabled_ && glow_ && !glow_->empty() && visible_ && !idle_gated_ &&
                       override_ == cursor_shape::none;
    if (!wants) {
        if (glow_active_)
            glow_stop();
        return;
    }
    // The delay: 2/5 of the hide timeout (2 s into the 5 s default — the glow breathes
    // through the last 3 s before the fade-hide); E's fixed 10 s when the timeout is 0
    // and the pointer never hides. The breath is at least 3 s: with the steps of 16
    // below that bounds the rebuild rate at a handful per second for every timeout.
    const unsigned long long delay_ms =
        idle_hide_ms_ != 0 ? idle_hide_ms_ * 2ull / 5ull : 10'000ull;
    const unsigned long long breath_ms =
        idle_hide_ms_ != 0 ? std::max(idle_hide_ms_ - delay_ms, 3'000ull) : 3'000ull;
    const unsigned long long elapsed_ms =
        static_cast<unsigned long long>(now_ns - idle_base_ns_) / 1'000'000;
    if (elapsed_ms < delay_ms) {
        if (glow_active_)
            glow_stop();
        return;
    }
    // The breath: E's pulse (sinusoidal, brighten : dim = 0.5 s : 0.25 s in the edc)
    // stretched to the window the glow has here, its alpha quantized to steps of 16
    // within 128..255 — 8 steps up, 8 down per breath, a handful of cursor-image
    // rebuilds per second, never one per frame (the idle-stillness invariant extends
    // to zero per-frame work outside the fade/scale animations and these steps).
    const unsigned long long brighten_ms = breath_ms * 2ull / 3ull;
    const unsigned long long t_ms = (elapsed_ms - delay_ms) % breath_ms;
    // Quarter-wave both ways: the sine rises 0 → 1 across the brighten phase and the
    // cosine falls 1 → 0 across the dim one, so the alpha peaks once per breath (at
    // the junction, where E's pulse2 hands back to pulse) and the cycle joins
    // smoothly at 128 — never below faded, never above visible.
    const double phase =
        t_ms < brighten_ms
            ? std::sin(static_cast<double>(t_ms) / static_cast<double>(brighten_ms) *
                       1.5707963267948966)
            : std::cos(static_cast<double>(t_ms - brighten_ms) /
                       static_cast<double>(breath_ms - brighten_ms) * 1.5707963267948966);
    const long raw = std::lround(128.0 + 127.0 * phase);
    const unsigned q = std::min(255u, static_cast<unsigned>(128 + ((raw - 128 + 8) / 16) * 16));
    if (!glow_active_) {
        log_cursor.debug("cursor idle: glow"); // once per idle episode, not per step
        glow_compose(q);
    } else if (q != glow_alpha_ || glow_built_generation_ != image_generation_) {
        glow_compose(q);
    }
}

void lx::compositor::cursor_manager::idle_render_frame() {
    const double s = idle_clamp01(idle_scale_.value);
    const unsigned a256 =
        static_cast<unsigned>(std::lround(idle_clamp01(idle_alpha_.value) * 256.0));
    ++image_generation_;
    if (frame_hardware_ && images_) {
        // The plane slots are preallocated plane-sized and the animation only shrinks the
        // image: each frame resamples straight into them, no allocation.
        cursor_image_set& set = images_->back();
        for (unsigned k = 0; k < theme_count_; ++k) {
            cursor_plane_image& img = set.images[k];
            const cursor_image_view& iv = views_[k];
            if (iv.empty())
                continue;
            int w = static_cast<int>(std::lround(iv.width * s));
            int h = static_cast<int>(std::lround(iv.height * s));
            if (w < 1)
                w = 1;
            if (h < 1)
                h = 1;
            if (glow_active_ && glow_ && !glow_->empty())
                compose_glow_under(iv, *glow_, img.pixels.data(), static_cast<unsigned>(w),
                                   static_cast<unsigned>(h), a256);
            else
                scale_alpha_premult(iv, img.pixels.data(), static_cast<unsigned>(w),
                                    static_cast<unsigned>(h), a256);
            img.width = static_cast<unsigned>(w);
            img.height = static_cast<unsigned>(h);
            img.hot_x = static_cast<int>(std::lround(iv.hot_x * s));
            img.hot_y = static_cast<int>(std::lround(iv.hot_y * s));
            img.generation = image_generation_;
            set.scale120[k] = theme_scale120_[k];
        }
        set.count = theme_count_;
        set.generation = image_generation_;
        images_->publish();
    }
    if (!frame_hardware_) {
        // The software path stages one scratch frame in place (`update_software`).
        const cursor_image_view& iv = views_[sw_index_];
        if (!iv.empty()) {
            int w = static_cast<int>(std::lround(iv.width * s));
            int h = static_cast<int>(std::lround(iv.height * s));
            if (w < 1)
                w = 1;
            if (h < 1)
                h = 1;
            const std::size_t need = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
            if (scratch_.size() < need)
                scratch_.resize(need); // grows to the largest frame, then stays
            if (glow_active_ && glow_ && !glow_->empty())
                compose_glow_under(iv, *glow_, scratch_.data(), static_cast<unsigned>(w),
                                   static_cast<unsigned>(h), a256);
            else
                scale_alpha_premult(iv, scratch_.data(), static_cast<unsigned>(w),
                                    static_cast<unsigned>(h), a256);
            idle_sw_ = {scratch_.data(),
                        static_cast<unsigned>(w),
                        static_cast<unsigned>(h),
                        static_cast<unsigned>(w),
                        static_cast<int>(std::lround(iv.hot_x * s)),
                        static_cast<int>(std::lround(iv.hot_y * s))};
            idle_sw_valid_ = true;
        }
    } else {
        idle_sw_valid_ = false;
    }
    frame_pending_ = true;
}
