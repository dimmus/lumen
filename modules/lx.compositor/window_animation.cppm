module;

// Window animations (config.toml [animations], off by default): a window maps fading in from
// slightly smaller, closes fading out to slightly smaller (a ghost of its last frame: the
// client's objects are gone), minimizes and comes back the same way, slides with a workspace
// switch, and moves and resizes visually from where it was when the window manager places it
// (maximize, restore, snap, tiling). Every value rides a damped spring (unit mass, stiffness
// and damping ratio from the configuration), evaluated in closed form from the instant it was
// released — a frame's pose depends on its time alone, never on how many frames ran before.
//
// Visual only: the window manager's geometry, hit-testing, configures and the client never see
// an animation (the scene maps the window's draws, `scene::node_animation`). UI affinity
// throughout; a fixed table, no allocation; nothing at all happens while disabled or idle. The
// member bodies are at the end of this unit.

export module lx.compositor:window_animation;

import lx.foundation;
import lx.runtime;
import lx.scene;

import std;

export namespace lx::compositor {

/// config.toml [animations].
struct animation_config {
    bool enabled = false;
    /// The springs' stiffness k (unit mass): ω₀ = √k rad/s.
    double stiffness = 800.0;
    /// ζ: 1 is critically damped (the fastest approach without overshoot), below 1 bounces,
    /// above 1 creeps.
    double damping_ratio = 1.0;
};

/// A spring's displacement from its target and its velocity (units, units/s).
struct spring_state {
    double offset = 0.0;
    double velocity = 0.0;
};

/// The state `seconds` after `s` of an unforced damped oscillator x'' + 2ζω₀x' + ω₀²x = 0
/// (ω₀ = √stiffness), in closed form: critically damped (|ζ − 1| < 1e-6), under- or
/// overdamped. `seconds` ≤ 0 returns `s`.
[[nodiscard]] spring_state spring_step(spring_state s, double seconds, double stiffness,
                                       double damping_ratio);
/// An upper bound on how far from its target a spring in state `s` can still get:
/// √(x² + v²/ω₀²), its energy as a displacement — the energy of a damped spring never grows,
/// so nothing it does later goes further.
[[nodiscard]] double spring_reach(spring_state s, double stiffness);

/// One animated value: released toward `target`, sampled at frame times. It starts at the
/// first sample after `launch` (a motion begun between frames starts with the frame that
/// first shows it) and stops, landing exactly on its target, at the first sample whose
/// `spring_reach` is below the threshold given — half a pixel, 1/255 of opacity.
struct spring_value {
    double value = 0.0;
    double velocity = 0.0;
    double target = 0.0;
    bool moving = false;
    bool started = false;
    /// Where the closed form starts from: value − target and velocity at `start_ns`.
    spring_state start{};
    lx::runtime::clock_time start_ns = 0;
    /// When `value` and `velocity` were last sampled.
    lx::runtime::clock_time sampled_ns = 0;

    /// From `from` at rest toward `to`.
    void launch(double from, double to);
    /// Toward `to` from where it is, at the velocity it has (continuous).
    void retarget(double to);
    /// The value jumps by `d`, the velocity kept (what it is measured from moved under it).
    void shift(double d);
    /// The value at `now`; true while it still moves.
    bool sample(lx::runtime::clock_time now, const animation_config& c, double threshold);
    /// On its target, at rest.
    void finish();
};

/// What a window's motion is measured against, both logical: the frame rect at rest (the
/// visual is that rect moved, resized, scaled about its centre and faded) and the bounds of
/// everything the window draws at rest (CSD shadows, a server-side frame) — what is damaged.
struct window_rest {
    lx::rect2i frame{};
    lx::rect2i bounds{};
};

/// What a window does.
enum class window_motion : unsigned char {
    open,      ///< fade in from `k_motion_scale`
    close,     ///< fade out to `k_motion_scale` (a ghost)
    minimize,  ///< fade out to `k_motion_scale`, then hidden
    restore,   ///< fade in from `k_motion_scale` (unminimized)
    slide_out, ///< a workspace switch away: off its output sideways, then hidden
    slide_in,  ///< a workspace switch to it: in from the side
};

/// How much smaller a window is when it opens and closes.
inline constexpr double k_motion_scale = 0.9;

/// The window animations. UI affinity.
class window_animator {
public:
    /// Windows animating at once; a motion beyond it is not animated.
    static constexpr unsigned k_max = 64;
    /// A window's rest now (its geometry may change while it animates); false when it has
    /// none (the motion ends).
    using rest_fn = bool (*)(void* user, lx::toplevel_id id, window_rest& out);
    /// A close motion ended: its ghost container (the caller's) can go.
    using done_fn = void (*)(void* user, lx::toplevel_id id, scene::container_node* ghost);

    void bind(scene::scene_graph& scene, rest_fn rest, done_fn done, void* user);
    /// Disabled: every motion ends where it was going, at once.
    void set_config(const animation_config& c);
    [[nodiscard]] const animation_config& config() const { return config_; }
    [[nodiscard]] bool enabled() const { return config_.enabled; }
    /// Something moves: the frame clock has to keep running.
    [[nodiscard]] bool active() const { return live_ != 0; }
    [[nodiscard]] unsigned count() const { return live_; }
    /// Output pixels per logical pixel on the densest output: the settle threshold is half
    /// of one of those.
    void set_pixel_scale(double scale);

    /// Window `id`'s tree container `box` (an anchor) mapped: it fades in from
    /// `k_motion_scale`. A ghost of `id` still closing goes at once.
    bool open(lx::toplevel_id id, scene::container_node* box, const window_rest& r);
    /// The window manager placed `id` anew (maximize, restore, snap, tiling) from frame
    /// `old_frame`: it moves and resizes there from where it is shown now.
    bool geometry(lx::toplevel_id id, scene::container_node* box, lx::rect2i old_frame,
                  const window_rest& r);
    /// `minimize` or `slide_out` (`distance`: logical px it travels, its sign the direction,
    /// confined to output view `view`). `box` stays visible until the motion ends; then it
    /// is hidden. False: not animated (the caller hides it).
    bool hide(lx::toplevel_id id, scene::container_node* box, const window_rest& r,
              window_motion how, int view, double distance);
    /// `restore` or `slide_in` (from `distance` px aside, on `view`): `box` is visible.
    bool show(lx::toplevel_id id, scene::container_node* box, const window_rest& r,
              window_motion how, int view, double distance);
    /// Window `id` unmapped: `ghost` (an anchor container in the window layer holding copies
    /// of what it drew, at rest at `r`) fades out, taking over whatever `id` was doing, and is
    /// handed back through `done` when it is gone. False: not animated (the caller frees it).
    bool close(lx::toplevel_id id, scene::container_node* ghost, const window_rest& r);
    /// `id`'s motion ends now, its box drawn at rest (a grab starts, it goes fullscreen, it
    /// unmaps without a ghost, a visibility change that is not animated). No end action:
    /// the caller decides the box's visibility.
    void stop(lx::toplevel_id id);
    /// A closing ghost of `id` goes now, its content let go (before `id` makes a new one).
    void end_ghost(lx::toplevel_id id);
    [[nodiscard]] bool animating(lx::toplevel_id id) const;
    /// `node` is a closing window's ghost (in the window layer, but not a window).
    [[nodiscard]] bool is_ghost(const scene::scene_node* node) const;

    /// Once per tick, before the scene is published: every motion sampled at `now_ns` (the
    /// frame's predicted presentation; never earlier than the last), each box's
    /// `node_animation` set, old and new visual bounds damaged; a settled motion lands on
    /// its rest (or hides its box, or hands its ghost back). O(motions), no allocation.
    void tick(lx::runtime::clock_time now_ns);
    /// The time of the last tick.
    [[nodiscard]] lx::runtime::clock_time now() const { return now_ns_; }

private:
    struct entry {
        lx::toplevel_id id{};
        scene::container_node* box = nullptr;
        bool used = false;
        bool ghost = false;
        bool hide_at_end = false;
        bool elsewhere_hidden = false;
        int view = -1;
        window_rest rest{};
        /// Visual frame rect − rest frame rect (logical px).
        spring_value dx{};
        spring_value dy{};
        spring_value dw{};
        spring_value dh{};
        /// Visual scale − 1, about the visual rect's centre.
        spring_value scale{};
        /// Visual opacity − 1.
        spring_value alpha{};
        /// Horizontal offset (logical px): a workspace slide.
        spring_value slide{};
        /// The visual bounds damaged last (logical); `drawn` once there is one.
        lx::rect2i shown{};
        bool drawn = false;
    };

    [[nodiscard]] entry* find(lx::toplevel_id id, bool ghost);
    [[nodiscard]] const entry* find(lx::toplevel_id id, bool ghost) const;
    [[nodiscard]] entry* take(lx::toplevel_id id, scene::container_node* box,
                              const window_rest& r);
    void damage(const entry& e, lx::rect2i logical) const;
    /// `logical` on the capture views (what they draw of a leaving window changed).
    void damage_captures(lx::rect2i logical) const;
    /// The motion is over: the box at rest (hidden at `hide_at_end`), a ghost handed back.
    void end(entry& e, bool damage_rest);

    scene::scene_graph* scene_ = nullptr;
    rest_fn rest_ = nullptr;
    done_fn done_ = nullptr;
    void* user_ = nullptr;
    animation_config config_{};
    double pixel_scale_ = 1.0;
    lx::runtime::clock_time now_ns_ = 0;
    entry entries_[k_max]{};
    unsigned live_ = 0;
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

/// 1/255: an opacity step no 8-bit output shows.
constexpr double k_alpha_threshold = 1.0 / 255.0;

[[nodiscard]] double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

[[nodiscard]] double omega0(double stiffness) {
    return std::sqrt(stiffness > 1e-6 ? stiffness : 1e-6);
}

[[nodiscard]] bool empty(lx::rect2i r) { return r.width <= 0 || r.height <= 0; }

} // namespace

spring_state spring_step(spring_state s, double t, double stiffness, double damping_ratio) {
    if (t <= 0.0)
        return s;
    const double w0 = omega0(stiffness);
    const double zeta = damping_ratio > 0.0 ? damping_ratio : 0.0;
    const double beta = zeta * w0;
    const double x0 = s.offset;
    const double v0 = s.velocity;
    const double env = std::exp(-beta * t);
    spring_state out{};
    if (std::abs(zeta - 1.0) < 1e-6) {
        // x = e^(−ω₀t)·(x₀ + (v₀ + ω₀x₀)·t)
        const double c = v0 + w0 * x0;
        out.offset = env * (x0 + c * t);
        out.velocity = env * (v0 - c * w0 * t);
    } else if (zeta < 1.0) {
        const double wd = w0 * std::sqrt(1.0 - zeta * zeta);
        const double c2 = (v0 + beta * x0) / wd;
        const double cs = std::cos(wd * t);
        const double sn = std::sin(wd * t);
        out.offset = env * (x0 * cs + c2 * sn);
        out.velocity = env * (v0 * cs - (x0 * wd + beta * c2) * sn);
    } else {
        const double wd = w0 * std::sqrt(zeta * zeta - 1.0);
        const double c2 = (v0 + beta * x0) / wd;
        const double ch = std::cosh(wd * t);
        const double sh = std::sinh(wd * t);
        out.offset = env * (x0 * ch + c2 * sh);
        out.velocity = env * (v0 * ch + (x0 * wd - beta * c2) * sh);
    }
    return out;
}

double spring_reach(spring_state s, double stiffness) {
    return std::hypot(s.offset, s.velocity / omega0(stiffness));
}

// ── spring_value ─────────────────────────────────────────────────────────────

void spring_value::launch(double from, double to) {
    value = from;
    velocity = 0.0;
    target = to;
    started = false;
    moving = from != to;
}

void spring_value::retarget(double to) {
    target = to;
    // Restarting the closed form from the state last shown follows the same trajectory the
    // old start would have (the motion has no memory beyond its state), now toward `to`.
    // One that had settled was sampled last frames ago: it starts again with the next frame.
    if (started && moving) {
        start = {value - target, velocity};
        start_ns = sampled_ns;
    } else {
        started = false;
    }
    moving = value != target || velocity != 0.0;
}

void spring_value::shift(double d) {
    value += d;
    retarget(target);
}

bool spring_value::sample(lx::runtime::clock_time now, const animation_config& c,
                          double threshold) {
    if (!moving)
        return false;
    if (!started) {
        started = true;
        start = {value - target, velocity};
        start_ns = now;
    }
    const double t = static_cast<double>(now - start_ns) * 1e-9;
    const spring_state s = spring_step(start, t, c.stiffness, c.damping_ratio);
    sampled_ns = now;
    if (spring_reach(s, c.stiffness) < threshold) {
        finish();
        return false;
    }
    value = target + s.offset;
    velocity = s.velocity;
    return true;
}

void spring_value::finish() {
    value = target;
    velocity = 0.0;
    moving = false;
}

// ── window_animator ──────────────────────────────────────────────────────────

void window_animator::bind(scene::scene_graph& scene, rest_fn rest, done_fn done, void* user) {
    scene_ = &scene;
    rest_ = rest;
    done_ = done;
    user_ = user;
}

void window_animator::set_config(const animation_config& c) {
    config_ = c;
    if (config_.enabled)
        return;
    for (entry& e : entries_)
        if (e.used)
            end(e, true);
}

void window_animator::set_pixel_scale(double scale) { pixel_scale_ = scale >= 1.0 ? scale : 1.0; }

window_animator::entry* window_animator::find(lx::toplevel_id id, bool ghost) {
    for (entry& e : entries_)
        if (e.used && e.id == id && e.ghost == ghost)
            return &e;
    return nullptr;
}

const window_animator::entry* window_animator::find(lx::toplevel_id id, bool ghost) const {
    for (const entry& e : entries_)
        if (e.used && e.id == id && e.ghost == ghost)
            return &e;
    return nullptr;
}

window_animator::entry* window_animator::take(lx::toplevel_id id, scene::container_node* box,
                                              const window_rest& r) {
    if (!config_.enabled || !box || !id || empty(r.frame))
        return nullptr;
    if (entry* e = find(id, false)) {
        e->box = box;
        e->rest = r;
        return e;
    }
    for (entry& e : entries_) {
        if (e.used)
            continue;
        e = {};
        e.used = true;
        e.id = id;
        e.box = box;
        e.rest = r;
        ++live_;
        return &e;
    }
    return nullptr;
}

bool window_animator::open(lx::toplevel_id id, scene::container_node* box, const window_rest& r) {
    // The window is back before its ghost faded: the ghost goes (it holds the content the new
    // map replaces).
    end_ghost(id);
    entry* e = take(id, box, r);
    if (!e)
        return false;
    e->alpha.launch(-1.0, 0.0);
    e->scale.launch(k_motion_scale - 1.0, 0.0);
    e->hide_at_end = false;
    return true;
}

bool window_animator::geometry(lx::toplevel_id id, scene::container_node* box,
                               lx::rect2i old_frame, const window_rest& r) {
    const entry* before = find(id, false);
    // What the visual was measured from: the rest last sampled while it animates, else the
    // frame it had.
    const lx::rect2i from = before ? before->rest.frame : old_frame;
    if (empty(from))
        return false;
    entry* e = take(id, box, r);
    if (!e)
        return false;
    // The visual stays where it was shown; only what it is measured from moves under it.
    e->dx.shift(static_cast<double>(from.x) - r.frame.x);
    e->dy.shift(static_cast<double>(from.y) - r.frame.y);
    e->dw.shift(static_cast<double>(from.width) - r.frame.width);
    e->dh.shift(static_cast<double>(from.height) - r.frame.height);
    return true;
}

bool window_animator::hide(lx::toplevel_id id, scene::container_node* box, const window_rest& r,
                           window_motion how, int view, double distance) {
    entry* e = take(id, box, r);
    if (!e)
        return false;
    if (how == window_motion::slide_out) {
        e->slide.retarget(distance);
        e->view = view;
        e->elsewhere_hidden = true;
    } else {
        e->alpha.retarget(-1.0);
        e->scale.retarget(k_motion_scale - 1.0);
    }
    e->hide_at_end = true;
    return true;
}

bool window_animator::show(lx::toplevel_id id, scene::container_node* box, const window_rest& r,
                           window_motion how, int view, double distance) {
    const bool was = find(id, false) != nullptr;
    entry* e = take(id, box, r);
    if (!e)
        return false;
    e->hide_at_end = false;
    if (how == window_motion::slide_in) {
        // Coming back while it slid away: from where it is now. Else from the side.
        if (was && e->slide.moving)
            e->slide.retarget(0.0);
        else
            e->slide.launch(distance, 0.0);
        e->view = view;
        e->elsewhere_hidden = false;
    } else {
        if (was && (e->alpha.moving || e->scale.moving)) {
            e->alpha.retarget(0.0);
            e->scale.retarget(0.0);
        } else {
            e->alpha.launch(-1.0, 0.0);
            e->scale.launch(k_motion_scale - 1.0, 0.0);
        }
    }
    return true;
}

bool window_animator::close(lx::toplevel_id id, scene::container_node* ghost,
                            const window_rest& r) {
    if (!config_.enabled || !ghost || !id || empty(r.frame))
        return false;
    // An older ghost of the same window is done.
    end_ghost(id);
    entry* e = find(id, false);
    if (!e) {
        e = take(id, ghost, r);
        if (!e)
            return false;
    }
    // The ghost takes over the window's motion: the window's own box is about to go.
    e->box->set_animation({});
    e->box = ghost;
    e->rest = r;
    e->ghost = true;
    e->hide_at_end = false;
    e->alpha.retarget(-1.0);
    e->scale.retarget(k_motion_scale - 1.0);
    return true;
}

void window_animator::stop(lx::toplevel_id id) {
    entry* e = find(id, false);
    if (!e)
        return;
    e->hide_at_end = false;
    end(*e, true);
}

void window_animator::end_ghost(lx::toplevel_id id) {
    if (entry* g = find(id, true))
        end(*g, true);
}

bool window_animator::animating(lx::toplevel_id id) const { return find(id, false) != nullptr; }

bool window_animator::is_ghost(const scene::scene_node* node) const {
    if (live_ == 0 || !node)
        return false;
    for (const entry& e : entries_)
        if (e.used && e.ghost && e.box == node)
            return true;
    return false;
}

void window_animator::damage(const entry& e, lx::rect2i r) const {
    if (!scene_ || empty(r))
        return;
    // One pixel more on every side: a resampled draw's filter reaches past its own pixels.
    if (e.view >= 0)
        scene_->note_damage_views(r, 1, 1u << static_cast<unsigned>(e.view));
    else
        scene_->note_damage(r, 1);
}

void window_animator::damage_captures(lx::rect2i r) const {
    if (!scene_ || empty(r))
        return;
    constexpr std::uint32_t captures = ((std::uint32_t{1} << scene::k_capture_views) - 1u)
                                       << scene::k_capture_view_base;
    scene_->note_damage_views(r, 1, captures);
}

void window_animator::end(entry& e, bool damage_rest) {
    if (e.drawn)
        damage(e, e.shown);
    if (e.box)
        e.box->set_animation({});
    const bool ghost = e.ghost;
    const lx::toplevel_id id = e.id;
    scene::container_node* box = e.box;
    // The rest, on every view (a confined motion drew it at rest elsewhere, or not at all).
    if (damage_rest && scene_ && !empty(e.rest.bounds))
        scene_->note_damage(e.rest.bounds, 1);
    if (!ghost && e.hide_at_end && box)
        box->set_visible(false);
    e = {};
    --live_;
    if (ghost && done_)
        done_(user_, id, box);
}

void window_animator::tick(lx::runtime::clock_time now_ns) {
    if (live_ == 0)
        return;
    if (now_ns < now_ns_)
        now_ns = now_ns_;
    now_ns_ = now_ns;
    const double px = 0.5 / pixel_scale_;
    for (entry& e : entries_) {
        if (!e.used)
            continue;
        if (!e.ghost && rest_) {
            window_rest r{};
            if (!rest_(user_, e.id, r) || empty(r.frame)) {
                end(e, true);
                continue;
            }
            e.rest = r;
        }
        const lx::rect2i R = e.rest.frame;
        // Scale is about the centre: half the longer side is how far a corner moves.
        const double half = (R.width > R.height ? R.width : R.height) * 0.5;
        bool moving = false;
        moving |= e.dx.sample(now_ns, config_, px);
        moving |= e.dy.sample(now_ns, config_, px);
        moving |= e.dw.sample(now_ns, config_, px);
        moving |= e.dh.sample(now_ns, config_, px);
        moving |= e.slide.sample(now_ns, config_, px);
        moving |= e.scale.sample(now_ns, config_, px / (half > 1.0 ? half : 1.0));
        moving |= e.alpha.sample(now_ns, config_, k_alpha_threshold);
        if (!moving) {
            end(e, true);
            continue;
        }
        const double cw = R.width + e.dw.value;
        const double ch = R.height + e.dh.value;
        const double cx = R.x + e.dx.value + cw * 0.5;
        const double cy = R.y + e.dy.value + ch * 0.5;
        const double s = 1.0 + e.scale.value > 0.01 ? 1.0 + e.scale.value : 0.01;
        const double vw = (cw > 1.0 ? cw : 1.0) * s;
        const double vh = (ch > 1.0 ? ch : 1.0) * s;
        scene::node_animation a{};
        a.active = true;
        a.from_x = R.x;
        a.from_y = R.y;
        a.to_x = cx - vw * 0.5 + e.slide.value;
        a.to_y = cy - vh * 0.5;
        a.scale_x = vw / R.width;
        a.scale_y = vh / R.height;
        a.opacity = static_cast<float>(clamp01(1.0 + e.alpha.value));
        a.view = e.view;
        a.elsewhere_hidden = e.elsewhere_hidden;
        a.leaving = e.ghost || e.hide_at_end;
        // Capture views draw the end state: one that starts or stops leaving changes there.
        if (a.leaving != (e.box->animation().active && e.box->animation().leaving))
            damage_captures(e.rest.bounds);
        e.box->set_animation(a);
        // What it draws, where it is drawn now (outward to whole pixels).
        const lx::rect2i B = e.rest.bounds;
        const double x0 = std::floor(a.to_x + (B.x - R.x) * a.scale_x);
        const double y0 = std::floor(a.to_y + (B.y - R.y) * a.scale_y);
        const double x1 =
            std::ceil(a.to_x + (static_cast<double>(B.x) + B.width - R.x) * a.scale_x);
        const double y1 =
            std::ceil(a.to_y + (static_cast<double>(B.y) + B.height - R.y) * a.scale_y);
        const lx::rect2i v{static_cast<int>(x0), static_cast<int>(y0),
                           static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
        if (e.drawn)
            damage(e, e.shown);
        damage(e, v);
        e.shown = v;
        e.drawn = true;
    }
}

} // namespace lx::compositor
