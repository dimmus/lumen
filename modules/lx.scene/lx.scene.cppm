module;

#include <stdio.h>

import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.scheduler;
import lx.trace;

export module lx.scene;

import std;

export import :snapshot;

namespace {

constexpr lx::trace::category log_container{"scene.container"};

} // namespace

export namespace lx::scene {

enum class node_kind { container, surface, layer };

/// Views a scene publishes to: one per output slot (ADR 008 M3), then the capture views of
/// screen capture (design-app-compat-capture CC2: one window's tree projected into a client
/// buffer, `k_capture_view_base` onwards).
inline constexpr unsigned k_output_views = 16;
inline constexpr unsigned k_capture_views = 8;
inline constexpr unsigned k_capture_view_base = k_output_views;
inline constexpr unsigned k_max_views = k_output_views + k_capture_views;

/// How layout (logical) coordinates reach one output's pixels: `origin` is the output's
/// top-left in the layout, `scale` its scale (n/120 for a fractional one). The scene, the
/// window manager and input all work in logical coordinates; this is applied in exactly one
/// place, when the scene emits draw commands and converts damage. At scale 1 it is a pure
/// translation, so every draw and damage rect is what it was before scales existed.
struct output_projection {
    lx::point2i origin{};
    double scale = 1.0;
    /// The output's mode in pixels: what the visibility pass clips draws to. Empty means
    /// unbounded (tests, one-off emission).
    lx::size2i size{};
    /// wl_output.transform (ADR 008 §C.4): the output's pixels hold the projected content
    /// turned by it (`lx::gfx::transform_rect`). Emitters never see it — they draw into the
    /// untransformed content space (`content_size`), and the view turns every draw (its
    /// rect, clip and buffer transform) once, after emission; `project_damage` turns damage.
    lx::buffer_transform transform = lx::buffer_transform::normal;
};

/// The size of the content space a projection's draws are emitted in: `size`, with width and
/// height swapped for a 90° or 270° transform.
[[nodiscard]] constexpr lx::size2i content_size(const output_projection& p) {
    return (static_cast<unsigned>(p.transform) & 1u) != 0 ? lx::size2i{p.size.height, p.size.width}
                                                          : p.size;
}

/// The output-pixel rect of a node of `size` at logical `node`, in a tree whose root sits at
/// logical `root`: the root is anchored on the pixel grid (`R = round((root − origin)·s)`)
/// and every edge is rounded relative to it (`x0 = R + round((node − root)·s)`, `x1 = R +
/// round((node − root + w)·s)`). A fractional-scale client renders `round(w·s)` pixels for a
/// `w`-wide surface; with the root on whole pixels its draw is then exactly that wide — a
/// 1:1 texel mapping, pixel-exact — and the nodes of one window tile without gaps (wlroots'
/// `scale_box`). `round` is half away from zero, fractional-scale-v1's rule.
[[nodiscard]] lx::rect2i project_node(const output_projection& p, lx::point2i root,
                                      lx::point2i node, lx::size2i size);
/// A logical damage rect in output pixels: start floored, end ceiled, then one pixel wider
/// on every side at a non-integer scale (edge rounding moves a node's edges by up to half a
/// pixel either way relative to the exact product), then turned by the output's transform.
/// (`project_node` is the emitters' and works in the untransformed content space.)
[[nodiscard]] lx::rect2i project_damage(const output_projection& p, lx::rect2i logical);

/// The visibility pass, run once per published frame on draws in paint order (bottom
/// first), before they are batched: walks them top-down keeping up to eight opaque rects
/// (the largest, when more are found) seeded from opaque draws — `blend_mode::opaque`,
/// opacity and tint alpha 1, no linear transform — and from the `opaque_rects` of a blended
/// draw at full alpha (a partial opaque region). A draw they cover in part gets its
/// visible part — its clipped rect minus each of them, largest first, as long as that stays
/// within `gfx::k_max_visible_rects` disjoint rects (`draw_command::visible`; an occluder
/// that would split it further, or narrow a part while hiding under a quarter of its width,
/// is skipped, so the part kept only ever over-covers); a draw
/// they cover wholly, or that lies entirely outside `output` (when that is not empty), is
/// marked `occluded`. Every backend skips occluded draws and confines the others to their
/// visible rects; the pixels are identical, so damage and buffer age are untouched.
/// `shown[i]`, when given, receives whether draw `i` reaches the screen (not occluded).
/// Returns the number of draws marked. O(draws × 8 × 4), no allocation.
unsigned mark_occlusion(std::span<draw_command> draws, lx::rect2i output, bool* shown);
/// The same pass over a draw list that carries UI primitives (ADR-010 §4.11; the first
/// `k_max_draw_commands` draws). A quad that is a solid rectangle on whole pixels
/// (`gfx::quad_lowers_to_blit`: radius 0, borderless, one colour, integral bounds and clip)
/// at alpha 1 hides the draws pushed before it, exactly like an opaque draw — the only
/// primitive that may: it is drawn identically by every backend, the lowered paths too.
/// Primitives themselves are never marked: they are drawn wherever the damage reaches them,
/// so no surface hides one in a way that could change a pixel. A list without primitives
/// takes the span overload's path unchanged.
unsigned mark_occlusion(draw_list& list, lx::rect2i output, bool* shown);

/// What the blur of region `source` of `list` reads (ext-background-effect-v1), hashed:
/// everything painted before the region's first blur draw — in paint order, the sorted
/// stream's when the list has one — that reaches `footprint` and is drawn at all: a draw's
/// geometry, opacity, tint, blending, visible rects and content (texture id, content serial,
/// solid colour; a lower region's blur draw by `lower[its source]`), a primitive's instance
/// bytes, and the clear colour. Equal signatures paint the same backdrop, so the region's
/// blur is reused (`gfx::blur_planner`). Render affinity on an acquired snapshot; O(draws +
/// primitives), no allocation.
[[nodiscard]] std::uint64_t blur_backdrop_signature(const draw_list& list, unsigned source,
                                                    lx::rect2i footprint, lx::color clear,
                                                    std::span<const std::uint64_t> lower);

/// What `emit_draws` needs to place a node: the output projection, and the logical point
/// its tree rounds edges relative to (a window's root surface origin) when it has one.
struct emit_context {
    output_projection projection{};
    lx::point2i anchor{};
    bool anchored = false;
    /// The output view being built (`scene_graph::commit_frame`); 0 for one-off emission.
    unsigned view = 0;
};

/// One output as the scene sees it: where it sits in the layout and how layout coordinates
/// reach its pixels. An empty `logical` rect is unbounded (tests, one-off emission): damage
/// anywhere reaches it.
struct output_view_config {
    lx::rect2i logical{};
    output_projection projection{};
    /// The subtree the view draws (null: the whole scene). A capture view names one window's
    /// tree container: what is above or below the window never reaches its pixels.
    const class scene_node* root = nullptr;
};

/// A window's visual transform while it animates (the compositor's window animations,
/// config.toml `[animations]`): every draw its anchor container's subtree emits on an output
/// view is mapped by `p' = to + (p − from) · scale` — `from` and `to` logical points,
/// projected like everything else, the scale applied in that view's pixels — and drawn at
/// `opacity` times its own (`draw_list::animate_range`, after the subtree is emitted).
/// Layout, hit-testing, the nodes' damage and the client never see it, and capture views
/// draw where it ends: at rest, or nothing of a `leaving` one. An inactive one costs one test
/// per anchor container.
struct node_animation {
    bool active = false;
    double from_x = 0.0;
    double from_y = 0.0;
    double to_x = 0.0;
    double to_y = 0.0;
    double scale_x = 1.0;
    double scale_y = 1.0;
    float opacity = 1.f;
    /// The one output view it applies on (a workspace slide on that output); -1: every
    /// output view.
    int view = -1;
    /// With `view`: the other output views draw nothing of the subtree (it is leaving that
    /// output's workspace); otherwise they draw it at rest.
    bool elsewhere_hidden = false;
    /// It ends gone (a closing window's ghost, a window minimizing or sliding off its
    /// workspace): capture views draw nothing of the subtree.
    bool leaving = false;
};

class scene_node {
public:
    // Out-of-line so the Itanium key function (and thus the vtable) lives in exactly one
    // object file. An in-class `= default` makes Clang emit a strong vtable in every
    // importer under C++ modules, which then fails at link time.
    virtual ~scene_node();
    [[nodiscard]] virtual node_kind kind() const = 0;

    void set_transform(lx::point2i origin, float scale = 1.f, float opacity = 1.f);
    void set_visible(bool visible);
    void mark_dirty(lx::rect2i region);
    /// Colour multiplier for what the node draws (white: none). A dimmed window (a client
    /// that stopped answering pings) is drawn through a grey tint; every backend applies
    /// `draw_command::tint`. The caller damages what changed.
    void set_tint(lx::color tint);

    [[nodiscard]] lx::rect2i bounds() const;
    [[nodiscard]] bool is_dirty() const;
    [[nodiscard]] bool is_visible() const;
    [[nodiscard]] lx::point2i origin() const;
    [[nodiscard]] float scale() const;
    [[nodiscard]] float opacity() const;
    [[nodiscard]] lx::color tint() const;

    /// Optional draw emission hook (surface + widget nodes): appends draw commands with
    /// `dst` in output pixels, placed through `ctx`.
    virtual void emit_draws(draw_list& out, const emit_context& ctx) const;
    /// The same at the identity projection (tests, one-off emission).
    void emit_draws(draw_list& out) const { emit_draws(out, emit_context{}); }
    /// The visibility pass found a draw of this node on screen in published frame `frame` of
    /// output view `view`.
    virtual void on_shown(unsigned frame, unsigned view) {
        (void)frame;
        (void)view;
    }

protected:
    lx::point2i origin_{};
    float scale_ = 1.f;
    float opacity_ = 1.f;
    lx::color tint_ = lx::color::rgb(1.f, 1.f, 1.f, 1.f);
    bool visible_ = true;
    lx::rect2i bounds_{};
    bool dirty_ = true;
};

class container_node : public scene_node {
public:
    [[nodiscard]] node_kind kind() const override;
    [[nodiscard]] lx::runtime::overflow_action child_overflow_policy() const;
    void set_child_overflow_policy(lx::runtime::overflow_action policy);
    [[nodiscard]] bool add(scene_node* child);
    /// Unlinks `child` so the caller can destroy it. Without this a freed surface node
    /// stays reachable from the graph and the next traversal walks freed memory.
    bool remove(scene_node* child);

    [[nodiscard]] unsigned child_count() const;
    [[nodiscard]] scene_node* child_at(unsigned index) const;

    /// Moves `child` to paint position `index` (0 = bottom), clamped to the last slot,
    /// preserving the relative order of the others. False if `child` is not a child.
    bool move_to(scene_node* child, unsigned index);
    /// `move_to` the top (painted last). False if `child` is not a child.
    bool raise_to_top(scene_node* child);

    /// An anchor container (one window's surface tree): its origin is the logical point
    /// every node inside rounds its edges relative to (see `project_node`), so the window's
    /// surfaces and frame land on the pixel grid together.
    void set_anchor(bool anchor) { anchor_ = anchor; }
    [[nodiscard]] bool anchor() const { return anchor_; }
    /// An anchor container's visual transform (`node_animation`; inactive by default). UI
    /// affinity; the caller damages what it moves.
    void set_animation(const node_animation& a) { animation_ = a; }
    [[nodiscard]] const node_animation& animation() const { return animation_; }

private:
    bool anchor_ = false;
    node_animation animation_{};
    scene_node* children_[128]{};
    unsigned count_ = 0;
    lx::runtime::overflow_action child_overflow_ = lx::runtime::overflow_action::drop_newest;
    /// Set by the warn_and_drop path of `add`: a cap warns once per overflow episode, not
    /// once per push while it lasts (ADR-010 §4.4) — re-armed when `remove` makes room.
    bool child_overflow_warned_ = false;
};

class surface_node : public scene_node {
public:
    explicit surface_node(lx::surface_id surface);
    [[nodiscard]] node_kind kind() const override;

    void attach(lx::gfx::imported_image image);
    void set_source_damage(lx::rect2i region);
    /// Logical extents (`{0, 0, surface size}`): what the surface covers in the layout.
    void set_bounds(lx::rect2i bounds);
    /// What of the buffer is shown and how: the source box in buffer pixels (empty: the
    /// whole buffer) and the buffer transform (wl_surface + wp_viewport).
    void set_content(lx::rect2f src, lx::buffer_transform transform);
    [[nodiscard]] lx::rect2f source() const { return src_; }
    [[nodiscard]] lx::buffer_transform buffer_transform() const { return transform_; }

    [[nodiscard]] lx::surface_id surface() const;
    [[nodiscard]] lx::texture_id texture() const;
    [[nodiscard]] lx::gfx::imported_image image() const;
    /// The content covers its bounds with no translucency: a format without alpha, or an
    /// opaque region spanning the whole buffer. Only then may a draw skip blending, so the
    /// default is false — an ARGB client's transparent pixels (shadows, rounded corners)
    /// must blend, never be drawn as black.
    void set_opaque(bool opaque);
    [[nodiscard]] bool opaque() const;
    /// Rects (in the bounds' space) the content is opaque in although it is not opaque as a
    /// whole — the part of the opaque region inside the surface. The draw still blends; what
    /// lies wholly under one of them is occluded (`draw_command::opaque_rects`). The first
    /// `k_max_opaque_rects` are kept. No damage: no pixel changes.
    void set_opaque_rects(std::span<const lx::rect2i> rects);
    /// The content is one premultiplied, encoded colour (`wp_single_pixel_buffer_v1`)
    /// rather than a texture: the node emits a solid draw of its bounds (no sampling, no
    /// upload). `solid` false returns to the attached image.
    void set_solid(bool solid, lx::color color);
    [[nodiscard]] bool solid() const { return solid_; }
    [[nodiscard]] lx::color solid_color() const { return solid_color_; }
    /// The surface's blur region (ext-background-effect-v1): disjoint rects in the bounds'
    /// space, the first `k_max_blur_rects` kept (the caller merges a larger region). On an
    /// output view, each becomes a blur draw (`draw_command::blur`) under the surface's own,
    /// at its opacity and tint; empty: none. Capture views draw no blur. The caller damages
    /// what changed.
    static constexpr unsigned k_max_blur_rects = 8;
    void set_blur_region(std::span<const lx::rect2i> rects);
    [[nodiscard]] unsigned blur_rect_count() const { return blur_rect_count_; }
    [[nodiscard]] std::span<const lx::rect2i> blur_region() const {
        return {blur_rects_, blur_rect_count_};
    }
    /// The surface's colour transform (wp_color_manager_v1, `gfx::color_transform`): every
    /// draw of it carries it. Inactive by default. The caller damages what changed.
    void set_color(const lx::gfx::color_transform& color);
    [[nodiscard]] const lx::gfx::color_transform& color() const { return color_; }
    using scene_node::emit_draws;
    void emit_draws(draw_list& out, const emit_context& ctx) const override;
    void on_shown(unsigned frame, unsigned view) override {
        if (view < k_max_views)
            visible_frame_[view] = frame;
    }
    /// Whether this surface was on screen in published frame `frame` of output view `view`:
    /// its draw was emitted, reaches the output and is not covered by an opaque draw above
    /// it. O(1). What presentation feedback samples and frame callbacks are paced by.
    [[nodiscard]] bool visible_in(unsigned frame, unsigned view) const {
        return view < k_max_views && visible_frame_[view] == frame && frame != k_never_shown;
    }
    /// The single-view form (view 0): tests and one-output callers.
    [[nodiscard]] bool visible_in(unsigned frame) const { return visible_in(frame, 0); }
    /// The newest frame of `view` this surface was shown in (`k_never_shown`: never).
    [[nodiscard]] unsigned shown_frame(unsigned view) const {
        return view < k_max_views ? visible_frame_[view] : k_never_shown;
    }
    static constexpr unsigned k_never_shown = ~0u;

private:
    unsigned visible_frame_[k_max_views]{};
    lx::surface_id surface_{};
    lx::gfx::imported_image image_{};
    lx::texture_id texture_{};
    lx::rect2f src_{};
    lx::buffer_transform transform_ = lx::buffer_transform::normal;
    bool opaque_ = false;
    bool solid_ = false;
    lx::color solid_color_ = lx::color::rgb(0.f, 0.f, 0.f, 0.f);
    lx::rect2i opaque_rects_[k_max_opaque_rects]{};
    unsigned opaque_rect_count_ = 0;
    lx::rect2i blur_rects_[k_max_blur_rects]{};
    unsigned blur_rect_count_ = 0;
    lx::gfx::color_transform color_{};
    std::uint32_t content_serial_ = 0;
};

class scene_graph {
public:
    scene_graph();
    ~scene_graph();
    scene_graph(const scene_graph&) = delete;
    scene_graph& operator=(const scene_graph&) = delete;

    [[nodiscard]] container_node& root();

    /// Bounding box of view 0's damage noted since its last publish.
    void collect_damage(lx::rect2i& total_damage);

    // ── Output views (one per output slot; ADR 008 M3) ──
    /// Adds or reconfigures view `slot`. A changed rect or projection repaints the view (full
    /// damage). Its snapshot buffer (triple-buffered, index swap) is created on first use
    /// and kept.
    void set_output_view(unsigned slot, const output_view_config& config);
    /// The view stops being built; its snapshots stay (render may still hold one).
    void remove_output_view(unsigned slot);
    [[nodiscard]] bool has_view(unsigned slot) const;
    /// Bit per live view.
    [[nodiscard]] std::uint32_t view_mask() const { return live_views_; }
    [[nodiscard]] const output_view_config& view_config(unsigned slot) const;

    /// Layout (logical) coordinates, projected into the pending damage of every live view
    /// whose rect it touches (`project_damage`, ≤ 16 rect tests, no allocation): a rect that
    /// spans two outputs damages both. `margin_px` widens the result on every side: a
    /// resampled draw's linear filter reaches up to half a source texel past its own pixels.
    /// Kept as separate rects, merged only where cheap — see `gfx::damage_region`.
    void note_damage(lx::rect2i region, int margin_px = 0);
    /// Animation pixels of a stationary software cursor, with no ordinary scene change.
    void note_cursor_cue_damage(lx::rect2i region);
    /// The same for the views in `view_mask` only (bit per view): a window that is not shown
    /// (another workspace, minimized) damages the capture views that may draw it, never an
    /// output (design-session-and-wm W.3).
    void note_damage_views(lx::rect2i region, int margin_px, std::uint32_t view_mask);
    /// Damage already in view `slot`'s output pixels.
    void note_damage_output(unsigned slot, lx::rect2i region);
    /// View 0's pixels (single-output callers and tests).
    void note_damage_physical(lx::rect2i region) { note_damage_output(0, region); }
    /// Every pixel of every live view changed (the clear colour, a lock, the first frame).
    void note_full_damage();
    /// Every pixel of view `slot` changed (its mode or position, another master drew on it).
    void note_full_damage_output(unsigned slot);
    /// Views with damage pending: what needs a frame.
    [[nodiscard]] std::uint32_t pending_damage_mask() const;
    /// Damage noted for view `slot` since its last publish. Empty: its next snapshot
    /// changes nothing.
    [[nodiscard]] const lx::gfx::damage_region& pending_damage(unsigned slot) const;
    /// View 0's (single-output callers and tests).
    [[nodiscard]] const lx::gfx::damage_region& pending_damage() const { return pending_damage(0); }

    /// View 0 at `projection` (single-output callers and tests): its rect is the projected
    /// size at the origin, unbounded when the size is empty.
    void set_projection(output_projection projection);
    [[nodiscard]] const output_projection& projection() const { return view_config(0).projection; }
    /// What every published snapshot shows where no draw does (the session lock's solid
    /// colour; black otherwise). A change repaints: the caller notes full damage with it.
    void set_clear_color(lx::color c) { clear_color_ = c; }
    [[nodiscard]] lx::color clear_color() const { return clear_color_; }
    /// The snapshot policy of every view, current and future.
    void set_snapshot_config(snapshot_config config);

    /// UI thread: traverse the scene into `out` for view `slot` (zero interim copy).
    void build_draw_list_into(draw_list& out, unsigned slot = 0);

    /// UI thread: build view `slot`'s draw list in its write slot, run the visibility pass
    /// (`mark_occlusion` against the view's mode; every shown node learns `frame_index` for
    /// this view), sort, publish (index swap only). False when the view has no free slot
    /// (back-pressure): its damage is kept for the next publish.
    [[nodiscard]] bool commit_frame(unsigned slot, unsigned frame_index);
    /// View 0 (single-output callers and tests).
    [[nodiscard]] bool commit_frame(unsigned frame_index) { return commit_frame(0, frame_index); }
    /// Draws the last visibility pass of view `slot` marked occluded (skipped by the backend).
    [[nodiscard]] unsigned last_culled(unsigned slot = 0) const;

    /// Render thread: const ref to view `slot`'s latest snapshot (no copy). Takes a reader
    /// lease.
    [[nodiscard]] const immutable_frame_snapshot& acquire_render_snapshot(unsigned slot);
    [[nodiscard]] const immutable_frame_snapshot& acquire_render_snapshot() {
        return acquire_render_snapshot(0);
    }
    /// Render thread: after present — releases the in-flight slot.
    void release_render_frame(unsigned slot, const immutable_frame_snapshot& snapshot);
    void release_render_frame(const immutable_frame_snapshot& snapshot) {
        release_render_frame(0, snapshot);
    }

    [[nodiscard]] snapshot_buffer& snapshots(unsigned slot = 0);

private:
    struct view {
        output_view_config config{};
        lx::gfx::damage_region damage{};
        snapshot_buffer snapshots{};
        unsigned last_culled = 0;
        std::uint64_t content_generation = 0;
        bool content_damaged = false;
    };
    void note_damage_views(lx::rect2i region, int margin_px, std::uint32_t view_mask,
                           bool cursor_cue);
    void emit_node(scene_node* node, draw_list& out, const emit_context& ctx);
    /// An anchor container whose `node_animation` is active: its subtree, mapped.
    void emit_animated(container_node& box, draw_list& out, const emit_context& ctx);
    [[nodiscard]] view& ensure_view(unsigned slot);
    /// The slot pointer as the UI thread sees it. UI is the only writer of a slot; the
    /// render thread goes through `snapshots`, which loads with acquire so a view
    /// published by `ensure_view` is fully constructed before render can reach it.
    [[nodiscard]] view* view_at(unsigned slot) const {
        return slot < k_max_views ? views_[slot].load(std::memory_order_relaxed) : nullptr;
    }

    container_node root_{};
    lx::color clear_color_ = lx::color::rgb(0.f, 0.f, 0.f);
    snapshot_config snapshot_config_{};
    /// A slot's pointer is written once by UI (`ensure_view`) and read by render
    /// (`snapshots`) without a lock — the pointer itself is the only thing that crosses
    /// threads, so the slots are atomic (the view's contents follow the snapshot
    /// buffer's own handoff). Views are never freed while the scene lives.
    std::atomic<view*> views_[k_max_views]{};
    std::uint32_t live_views_ = 0;
    /// UI scratch of the visibility pass, parallel to the draw list being built: the node
    /// that emitted each draw, and whether the pass found it on screen. Never leaves the UI
    /// thread (the snapshot carries only `draw_command::occluded`). Shared by every view:
    /// views are built one after another on UI.
    scene_node* emitters_[k_max_draw_commands]{};
    bool shown_[k_max_draw_commands]{};
};

} // namespace lx::scene

module :private;

lx::scene::scene_node::~scene_node() = default;

lx::scene::node_kind lx::scene::container_node::kind() const {
    return node_kind::container;
}

lx::scene::node_kind lx::scene::surface_node::kind() const {
    return node_kind::surface;
}

void lx::scene::scene_node::set_transform(lx::point2i o, float s, float a) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    origin_ = o;
    scale_ = s;
    opacity_ = a;
    dirty_ = true;
}
void lx::scene::scene_node::set_visible(bool v) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    visible_ = v;
    dirty_ = true;
}
void lx::scene::scene_node::mark_dirty(lx::rect2i) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    dirty_ = true;
}
lx::rect2i lx::scene::scene_node::bounds() const { return bounds_; }
bool lx::scene::scene_node::is_dirty() const { return dirty_; }
bool lx::scene::scene_node::is_visible() const { return visible_; }
lx::point2i lx::scene::scene_node::origin() const { return origin_; }
float lx::scene::scene_node::scale() const { return scale_; }
float lx::scene::scene_node::opacity() const { return opacity_; }
lx::color lx::scene::scene_node::tint() const { return tint_; }
void lx::scene::scene_node::set_tint(lx::color t) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    tint_ = t;
    dirty_ = true;
}
void lx::scene::scene_node::emit_draws(draw_list&, const emit_context&) const {}

lx::rect2i lx::scene::project_node(const output_projection& p, lx::point2i root,
                                   lx::point2i node, lx::size2i size) {
    if (p.scale == 1.0)
        return {node.x - p.origin.x, node.y - p.origin.y, size.width, size.height};
    const double s = p.scale;
    const long rx = std::lround(static_cast<double>(root.x - p.origin.x) * s);
    const long ry = std::lround(static_cast<double>(root.y - p.origin.y) * s);
    const double dx = static_cast<double>(node.x) - root.x;
    const double dy = static_cast<double>(node.y) - root.y;
    const long x0 = rx + std::lround(dx * s);
    const long y0 = ry + std::lround(dy * s);
    const long x1 = rx + std::lround((dx + size.width) * s);
    const long y1 = ry + std::lround((dy + size.height) * s);
    return {static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0),
            static_cast<int>(y1 - y0)};
}

lx::rect2i lx::scene::project_damage(const output_projection& p, lx::rect2i r) {
    if (r.width <= 0 || r.height <= 0)
        return {};
    if (p.scale == 1.0) {
        const lx::rect2i out{r.x - p.origin.x, r.y - p.origin.y, r.width, r.height};
        if (p.transform == lx::buffer_transform::normal || p.size.width <= 0 || p.size.height <= 0)
            return out;
        const lx::size2i c = content_size(p);
        return lx::gfx::transform_rect(out, p.transform, c.width, c.height);
    }
    const double s = p.scale;
    constexpr double lo = -1.0e9, hi = 1.0e9;
    const auto clamp = [](double v) { return v < lo ? lo : (v > hi ? hi : v); };
    const double fx0 = std::floor(clamp((static_cast<double>(r.x) - p.origin.x) * s));
    const double fy0 = std::floor(clamp((static_cast<double>(r.y) - p.origin.y) * s));
    const double fx1 =
        std::ceil(clamp((static_cast<double>(r.x) + r.width - p.origin.x) * s));
    const double fy1 =
        std::ceil(clamp((static_cast<double>(r.y) + r.height - p.origin.y) * s));
    const int widen = s == std::floor(s) ? 0 : 1;
    const long x0 = static_cast<long>(fx0) - widen;
    const long y0 = static_cast<long>(fy0) - widen;
    const long x1 = static_cast<long>(fx1) + widen;
    const long y1 = static_cast<long>(fy1) + widen;
    const lx::rect2i out{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0),
                         static_cast<int>(y1 - y0)};
    if (p.transform == lx::buffer_transform::normal || p.size.width <= 0 || p.size.height <= 0)
        return out;
    const lx::size2i c = content_size(p);
    return lx::gfx::transform_rect(out, p.transform, c.width, c.height);
}

void lx::scene::container_node::set_child_overflow_policy(lx::runtime::overflow_action policy) {
    child_overflow_ = policy;
}
lx::runtime::overflow_action lx::scene::container_node::child_overflow_policy() const {
    return child_overflow_;
}
bool lx::scene::container_node::add(scene_node* c) {
    if (count_ < 128) {
        children_[count_++] = c;
        return true;
    }
    if (child_overflow_ == lx::runtime::overflow_action::drop_oldest && count_ > 0) {
        for (unsigned i = 1; i < count_; ++i) children_[i - 1] = children_[i];
        children_[count_ - 1] = c;
        return true;
    }
    // The enum's warn_and_drop is "Log warn, then drop_newest" (lx.runtime/memory.cppm):
    // warn once per overflow episode, then keep refusing like drop_newest.
    if (child_overflow_ == lx::runtime::overflow_action::warn_and_drop && !child_overflow_warned_) {
        child_overflow_warned_ = true;
        log_container.warn("container child cap reached");
    }
    return false;
}
bool lx::scene::container_node::remove(scene_node* c) {
    if (!c)
        return false;
    for (unsigned i = 0; i < count_; ++i) {
        if (children_[i] != c)
            continue;
        // Preserve stacking order: shift the tail down rather than swapping with the end.
        for (unsigned j = i + 1; j < count_; ++j)
            children_[j - 1] = children_[j];
        children_[--count_] = nullptr;
        // Room again: a later overflow is a new episode and warns again (the draw_list
        // re-arm idiom, snapshot_buffer.cppm's clear_lists).
        child_overflow_warned_ = false;
        return true;
    }
    return false;
}
unsigned lx::scene::container_node::child_count() const { return count_; }
lx::scene::scene_node* lx::scene::container_node::child_at(unsigned index) const {
    return index < count_ ? children_[index] : nullptr;
}
bool lx::scene::container_node::move_to(scene_node* c, unsigned index) {
    if (!c || count_ == 0)
        return false;
    unsigned from = count_;
    for (unsigned i = 0; i < count_; ++i) {
        if (children_[i] == c) {
            from = i;
            break;
        }
    }
    if (from == count_)
        return false;
    const unsigned to = index < count_ ? index : count_ - 1;
    // Order-preserving shift of the span between the two positions.
    if (from < to) {
        for (unsigned i = from; i < to; ++i)
            children_[i] = children_[i + 1];
    } else {
        for (unsigned i = from; i > to; --i)
            children_[i] = children_[i - 1];
    }
    children_[to] = c;
    return true;
}
bool lx::scene::container_node::raise_to_top(scene_node* c) {
    return count_ > 0 && move_to(c, count_ - 1);
}

lx::scene::surface_node::surface_node(lx::surface_id s) : surface_{s} {
    for (unsigned& f : visible_frame_)
        f = k_never_shown;
}
void lx::scene::surface_node::attach(lx::gfx::imported_image img) {
    image_ = img;
    texture_ = lx::texture_id{img.image_id};
    dirty_ = true;
    ++content_serial_;
}
void lx::scene::surface_node::set_source_damage(lx::rect2i) {
    dirty_ = true;
    ++content_serial_;
}
void lx::scene::surface_node::set_bounds(lx::rect2i b) {
    bounds_ = b;
    dirty_ = true;
}
void lx::scene::surface_node::set_content(lx::rect2f src, lx::buffer_transform transform) {
    src_ = src;
    transform_ = transform;
    dirty_ = true;
}
lx::surface_id lx::scene::surface_node::surface() const { return surface_; }
lx::texture_id lx::scene::surface_node::texture() const { return texture_; }
lx::gfx::imported_image lx::scene::surface_node::image() const { return image_; }
void lx::scene::surface_node::set_opaque(bool opaque) {
    if (opaque_ != opaque) {
        opaque_ = opaque;
        dirty_ = true;
    }
}
bool lx::scene::surface_node::opaque() const { return opaque_; }
void lx::scene::surface_node::set_opaque_rects(std::span<const lx::rect2i> rects) {
    opaque_rect_count_ = 0;
    for (const lx::rect2i& r : rects) {
        if (opaque_rect_count_ == k_max_opaque_rects)
            break;
        opaque_rects_[opaque_rect_count_++] = r;
    }
}
void lx::scene::surface_node::set_solid(bool solid, lx::color color) {
    solid_ = solid;
    solid_color_ = color;
    dirty_ = true;
    ++content_serial_;
}

void lx::scene::surface_node::emit_draws(draw_list& out, const emit_context& ctx) const {
    if ((!texture() && !solid_) || !is_visible())
        return;

    lx::rect2i b = bounds();
    if (b.width <= 0 || b.height <= 0)
        b = {0, 0, 1, 1};
    const lx::point2i origin = this->origin();
    const lx::point2i at{origin.x + b.x, origin.y + b.y};
    lx::size2i size{b.width, b.height};
    if (scale() != 1.f) {
        size.width = static_cast<int>(static_cast<float>(size.width) * scale());
        size.height = static_cast<int>(static_cast<float>(size.height) * scale());
    }

    draw_command cmd{};
    cmd.texture = solid_ ? lx::texture_id{} : texture();
    cmd.solid = solid_;
    cmd.solid_color = solid_color_;
    // A root on its own rounds relative to itself; inside a window, relative to the window.
    cmd.dst = project_node(ctx.projection, ctx.anchored ? ctx.anchor : at, at, size);
    // Off this view entirely (another output's window): not emitted at all, so a view's draw
    // list holds only what can reach its pixels.
    if (ctx.projection.size.width > 0 && ctx.projection.size.height > 0 &&
        (cmd.dst.x >= ctx.projection.size.width || cmd.dst.y >= ctx.projection.size.height ||
         cmd.dst.x + cmd.dst.width <= 0 || cmd.dst.y + cmd.dst.height <= 0))
        return;
    cmd.src = solid_ ? lx::rect2f{} : src_;
    cmd.buffer_xform = solid_ ? lx::buffer_transform::normal : transform_;
    // 1:1 or resampled: the source box, turned the way the transform turns it, against dst.
    // A solid colour is the same at any size: never resampled.
    if (!solid_) {
        float sw = src_.width;
        float sh = src_.height;
        if (src_.empty()) {
            sw = static_cast<float>(image_.width);
            sh = static_cast<float>(image_.height);
        }
        if ((static_cast<unsigned>(transform_) & 1u) != 0) {
            const float t = sw;
            sw = sh;
            sh = t;
        }
        // A crop off whole texels samples between them too.
        const bool whole = src_.x == std::floor(src_.x) && src_.y == std::floor(src_.y);
        cmd.scaled = !whole || sw != static_cast<float>(cmd.dst.width) ||
                     sh != static_cast<float>(cmd.dst.height);
    }
    cmd.transform = lx::transform2d::translate(cmd.dst.x, cmd.dst.y);
    cmd.content = content_serial_;
    if (color_.active)
        cmd.color = color_;
    // Opacity rides `opacity` alone: every backend multiplies it with the tint's alpha, so
    // folding it into the tint as well (as this once did) faded a translucent node twice —
    // alpha-modifier-v1 at one half came out at one quarter.
    cmd.opacity = opacity();
    cmd.tint = tint_;
    // Blend from content, not from opacity: an ARGB buffer at opacity 1 still has to blend.
    cmd.blend = opaque_ && opacity() >= 1.f && tint_.a >= 1.f ? lx::blend_mode::opaque
                                            : lx::blend_mode::premultiplied;
    // A partial opaque region, for the visibility pass: on a 1:1 draw at full alpha each
    // rect becomes the output pixels whose texels lie wholly inside it — edges at the
    // surface-to-dst ratio, start ceiled and end floored, so a fractional scale rounds
    // inwards. A resampled draw's filter reaches past a rect's edge: it seeds nothing.
    if (opaque_rect_count_ > 0 && !solid_ && !cmd.scaled && opacity() >= 1.f &&
        tint_.a >= 1.f && bounds().width > 0 && bounds().height > 0) {
        const long long bw = b.width;
        const long long bh = b.height;
        // dst the size of the bounds (scale 1, the common case): no division.
        const bool same = cmd.dst.width == b.width && cmd.dst.height == b.height;
        for (unsigned k = 0; k < opaque_rect_count_; ++k) {
            const lx::rect2i& r = opaque_rects_[k];
            const long long u0 = std::max<long long>(r.x - b.x, 0);
            const long long v0 = std::max<long long>(r.y - b.y, 0);
            const long long u1 =
                std::min<long long>(static_cast<long long>(r.x) - b.x + r.width, bw);
            const long long v1 =
                std::min<long long>(static_cast<long long>(r.y) - b.y + r.height, bh);
            if (u1 <= u0 || v1 <= v0)
                continue;
            const long long x0 = same ? u0 : (u0 * cmd.dst.width + bw - 1) / bw;
            const long long y0 = same ? v0 : (v0 * cmd.dst.height + bh - 1) / bh;
            const long long x1 = same ? u1 : u1 * cmd.dst.width / bw;
            const long long y1 = same ? v1 : v1 * cmd.dst.height / bh;
            if (x1 <= x0 || y1 <= y0)
                continue;
            cmd.opaque_rects[cmd.opaque_rect_count++] = {
                cmd.dst.x + static_cast<int>(x0), cmd.dst.y + static_cast<int>(y0),
                static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
        }
    }
    // The blur region, under the surface: one draw per rect, in output pixels (edges at the
    // surface-to-dst ratio, rounded), all naming the region's bounds and this frame's number
    // for it. Output views only — a capture view shows the window, not what is behind it.
    if (blur_rect_count_ > 0 && ctx.view < k_output_views && bounds().width > 0 &&
        bounds().height > 0) {
        const long long bw = b.width;
        const long long bh = b.height;
        const bool same = cmd.dst.width == b.width && cmd.dst.height == b.height;
        const auto map = [&](long long v, long long full, int to) {
            return same ? v : (v * to + full / 2) / full;
        };
        lx::rect2i rects[k_max_blur_rects]{};
        unsigned count = 0;
        lx::rect2i box{};
        for (unsigned k = 0; k < blur_rect_count_; ++k) {
            const lx::rect2i& r = blur_rects_[k];
            const long long u0 = std::max<long long>(r.x - b.x, 0);
            const long long v0 = std::max<long long>(r.y - b.y, 0);
            const long long u1 = std::min<long long>(static_cast<long long>(r.x) - b.x + r.width, bw);
            const long long v1 = std::min<long long>(static_cast<long long>(r.y) - b.y + r.height, bh);
            if (u1 <= u0 || v1 <= v0)
                continue;
            const long long x0 = map(u0, bw, cmd.dst.width);
            const long long y0 = map(v0, bh, cmd.dst.height);
            const long long x1 = map(u1, bw, cmd.dst.width);
            const long long y1 = map(v1, bh, cmd.dst.height);
            if (x1 <= x0 || y1 <= y0)
                continue;
            const lx::rect2i d{cmd.dst.x + static_cast<int>(x0), cmd.dst.y + static_cast<int>(y0),
                               static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
            box = box.width > 0 ? lx::rect2i{std::min(box.x, d.x), std::min(box.y, d.y),
                                             std::max(box.x + box.width, d.x + d.width) -
                                                 std::min(box.x, d.x),
                                             std::max(box.y + box.height, d.y + d.height) -
                                                 std::min(box.y, d.y)}
                                : d;
            rects[count++] = d;
        }
        if (count > 0) {
            // The box first: a stream orders a blur draw by the region's footprint.
            draw_command blur{};
            blur.blur = true;
            blur.blur_box = box;
            blur.blur_source = out.next_blur_source();
            blur.clip = cmd.clip;
            blur.opacity = cmd.opacity;
            blur.tint = cmd.tint;
            blur.blend = lx::blend_mode::premultiplied;
            for (unsigned k = 0; k < count; ++k) {
                blur.dst = rects[k];
                blur.transform = lx::transform2d::translate(rects[k].x, rects[k].y);
                blur.sort_key = lx::draw_sort_key::make(0, out.size());
                out.push(blur);
            }
        }
    }
    cmd.sort_key = lx::draw_sort_key::make(0, out.size());
    out.push(cmd);
}

void lx::scene::surface_node::set_color(const lx::gfx::color_transform& color) {
    if (color_ == color)
        return;
    color_ = color;
    dirty_ = true;
}

void lx::scene::surface_node::set_blur_region(std::span<const lx::rect2i> rects) {
    blur_rect_count_ = 0;
    for (const lx::rect2i& r : rects)
        if (blur_rect_count_ < k_max_blur_rects && r.width > 0 && r.height > 0)
            blur_rects_[blur_rect_count_++] = r;
}

lx::scene::scene_graph::scene_graph() {
    // View 0 exists from the start, unbounded at the identity projection: a scene nobody
    // configured (tests, one-off emission) behaves as one output.
    (void)ensure_view(0);
    live_views_ = 1u;
}

lx::scene::scene_graph::~scene_graph() {
    for (std::atomic<view*>& slot : views_) {
        delete slot.load(std::memory_order_relaxed);
        slot.store(nullptr, std::memory_order_relaxed);
    }
}

lx::scene::scene_graph::view& lx::scene::scene_graph::ensure_view(unsigned slot) {
    if (view* existing = view_at(slot))
        return *existing;
    view* v = new view{};
    v->snapshots.set_config(snapshot_config_);
    // Release: render's acquire load in `snapshots` must see the constructed view.
    views_[slot].store(v, std::memory_order_release);
    return *v;
}

lx::scene::container_node& lx::scene::scene_graph::root() { return root_; }
void lx::scene::scene_graph::collect_damage(lx::rect2i& d) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    d = pending_damage(0).bounds();
}

namespace {
[[nodiscard]] bool same_config(const lx::scene::output_view_config& a,
                               const lx::scene::output_view_config& b) {
    return a.logical.x == b.logical.x && a.logical.y == b.logical.y &&
           a.logical.width == b.logical.width && a.logical.height == b.logical.height &&
           a.projection.origin.x == b.projection.origin.x &&
           a.projection.origin.y == b.projection.origin.y &&
           a.projection.scale == b.projection.scale &&
           a.projection.size.width == b.projection.size.width &&
           a.projection.size.height == b.projection.size.height &&
           a.projection.transform == b.projection.transform && a.root == b.root;
}
} // namespace

void lx::scene::scene_graph::set_output_view(unsigned slot, const output_view_config& config) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (slot >= k_max_views)
        return;
    view& v = ensure_view(slot);
    const bool live = (live_views_ >> slot) & 1u;
    if (live && same_config(v.config, config))
        return;
    v.config = config;
    live_views_ |= 1u << slot;
    // Every pixel moved (or none was drawn yet).
    v.damage.set_full();
    v.content_damaged = true;
}

void lx::scene::scene_graph::remove_output_view(unsigned slot) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (slot >= k_max_views)
        return;
    live_views_ &= ~(1u << slot);
    if (view* v = view_at(slot)) {
        v->damage.clear();
        v->content_damaged = false;
    }
}

bool lx::scene::scene_graph::has_view(unsigned slot) const {
    return slot < k_max_views && ((live_views_ >> slot) & 1u) != 0;
}

const lx::scene::output_view_config& lx::scene::scene_graph::view_config(unsigned slot) const {
    static const output_view_config k_none{};
    return slot < k_max_views && views_[slot].load(std::memory_order_relaxed)
               ? views_[slot].load(std::memory_order_relaxed)->config
               : k_none;
}

void lx::scene::scene_graph::set_projection(output_projection projection) {
    output_view_config c{};
    c.projection = projection;
    if (projection.size.width > 0 && projection.size.height > 0) {
        const double sc = projection.scale > 0.0 ? projection.scale : 1.0;
        c.logical = {projection.origin.x, projection.origin.y,
                     static_cast<int>(std::lround(projection.size.width / sc)),
                     static_cast<int>(std::lround(projection.size.height / sc))};
    }
    view& v = ensure_view(0);
    v.config = c;
    live_views_ |= 1u;
}

void lx::scene::scene_graph::set_snapshot_config(snapshot_config config) {
    snapshot_config_ = config;
    for (std::atomic<view*>& slot : views_)
        if (view* v = slot.load(std::memory_order_relaxed))
            v->snapshots.set_config(config);
}

void lx::scene::scene_graph::note_damage(lx::rect2i region, int margin_px) {
    note_damage_views(region, margin_px, ~0u);
}

void lx::scene::scene_graph::note_cursor_cue_damage(lx::rect2i region) {
    note_damage_views(region, 0, ~0u, true);
}

void lx::scene::scene_graph::note_damage_views(lx::rect2i region, int margin_px,
                                               std::uint32_t view_mask) {
    note_damage_views(region, margin_px, view_mask, false);
}

void lx::scene::scene_graph::note_damage_views(lx::rect2i region, int margin_px,
                                               std::uint32_t view_mask, bool cursor_cue) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (region.width <= 0 || region.height <= 0)
        return;
    // One logical pixel of slack for the projection's edge rounding and the margin.
    const long long rx0 = static_cast<long long>(region.x) - 1;
    const long long ry0 = static_cast<long long>(region.y) - 1;
    const long long rx1 = static_cast<long long>(region.x) + region.width + 1;
    const long long ry1 = static_cast<long long>(region.y) + region.height + 1;
    for (unsigned slot = 0; slot < k_max_views; ++slot) {
        if (!((live_views_ >> slot) & 1u) || !((view_mask >> slot) & 1u))
            continue;
        view& v = *view_at(slot);
        const lx::rect2i l = v.config.logical;
        if (l.width > 0 && l.height > 0 &&
            (rx1 <= l.x || ry1 <= l.y || rx0 >= static_cast<long long>(l.x) + l.width ||
             ry0 >= static_cast<long long>(l.y) + l.height))
            continue;
        lx::rect2i r = project_damage(v.config.projection, region);
        if (r.width <= 0 || r.height <= 0)
            continue;
        if (margin_px > 0)
            r = {r.x - margin_px, r.y - margin_px, r.width + 2 * margin_px,
                 r.height + 2 * margin_px};
        // Only what lands on the view's pixels: the slack above lets a rect at a
        // neighbour's edge through, which must not make this output repaint (and then wait
        // for a flip that has nothing to show).
        const lx::size2i px = v.config.projection.size;
        if (px.width > 0 && px.height > 0) {
            const int x0 = r.x > 0 ? r.x : 0;
            const int y0 = r.y > 0 ? r.y : 0;
            const long long x1e = static_cast<long long>(r.x) + r.width;
            const long long y1e = static_cast<long long>(r.y) + r.height;
            const int x1 = x1e < px.width ? static_cast<int>(x1e) : px.width;
            const int y1 = y1e < px.height ? static_cast<int>(y1e) : px.height;
            if (x1 <= x0 || y1 <= y0)
                continue;
            r = {x0, y0, x1 - x0, y1 - y0};
        }
        v.damage.add(r);
        v.content_damaged |= !cursor_cue;
    }
}

void lx::scene::scene_graph::note_damage_output(unsigned slot, lx::rect2i region) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!has_view(slot) || region.width <= 0 || region.height <= 0)
        return;
    view& v = *view_at(slot);
    v.damage.add(region);
    v.content_damaged = true;
}

void lx::scene::scene_graph::note_full_damage() {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    for (unsigned slot = 0; slot < k_max_views; ++slot)
        if ((live_views_ >> slot) & 1u) {
            view& v = *view_at(slot);
            v.damage.set_full();
            v.content_damaged = true;
        }
}

void lx::scene::scene_graph::note_full_damage_output(unsigned slot) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (has_view(slot)) {
        view& v = *view_at(slot);
        v.damage.set_full();
        v.content_damaged = true;
    }
}

std::uint32_t lx::scene::scene_graph::pending_damage_mask() const {
    std::uint32_t mask = 0;
    for (unsigned slot = 0; slot < k_max_views; ++slot)
        if (((live_views_ >> slot) & 1u) && !view_at(slot)->damage.empty())
            mask |= 1u << slot;
    return mask;
}

const lx::gfx::damage_region& lx::scene::scene_graph::pending_damage(unsigned slot) const {
    static const lx::gfx::damage_region k_none{};
    return slot < k_max_views && view_at(slot) ? view_at(slot)->damage : k_none;
}

unsigned lx::scene::scene_graph::last_culled(unsigned slot) const {
    return slot < k_max_views && view_at(slot) ? view_at(slot)->last_culled : 0;
}

void lx::scene::scene_graph::emit_node(scene_node* node, draw_list& out,
                                       const emit_context& ctx) {
    if (!node || !node->is_visible())
        return;

    if (node->kind() == node_kind::container) {
        auto* container = static_cast<container_node*>(node);
        if (container->anchor()) {
            emit_context inner = ctx;
            inner.anchor = container->origin();
            inner.anchored = true;
            if (container->animation().active) [[unlikely]] {
                emit_animated(*container, out, inner);
                return;
            }
            for (unsigned i = 0; i < container->child_count(); ++i)
                emit_node(container->child_at(i), out, inner);
            return;
        }
        for (unsigned i = 0; i < container->child_count(); ++i)
            emit_node(container->child_at(i), out, ctx);
        return;
    }

    const unsigned before = out.size();
    node->emit_draws(out, ctx);
    for (unsigned i = before; i < out.size() && i < k_max_draw_commands; ++i)
        emitters_[i] = node;
}

namespace {

[[nodiscard]] lx::rect2i intersect(lx::rect2i a, lx::rect2i b) {
    const int x0 = a.x > b.x ? a.x : b.x;
    const int y0 = a.y > b.y ? a.y : b.y;
    const int x1 = a.x + a.width < b.x + b.width ? a.x + a.width : b.x + b.width;
    const int y1 = a.y + a.height < b.y + b.height ? a.y + a.height : b.y + b.height;
    if (x1 <= x0 || y1 <= y0)
        return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

[[nodiscard]] bool inside(lx::rect2i inner, lx::rect2i outer) {
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.width <= outer.x + outer.width &&
           inner.y + inner.height <= outer.y + outer.height;
}

/// `v` minus `o` as up to four disjoint rects (the bands above and below `o`, then the
/// parts left and right of it), written to `out`. Returns their count; `v` itself (1) when
/// the two do not meet.
[[nodiscard]] unsigned subtract(lx::rect2i v, lx::rect2i o, lx::rect2i out[4]) {
    const lx::rect2i i = intersect(v, o);
    if (i.width <= 0 || i.height <= 0) {
        out[0] = v;
        return 1;
    }
    unsigned n = 0;
    if (i.y > v.y)
        out[n++] = {v.x, v.y, v.width, i.y - v.y};
    if (i.y + i.height < v.y + v.height)
        out[n++] = {v.x, i.y + i.height, v.width, v.y + v.height - i.y - i.height};
    if (i.x > v.x)
        out[n++] = {v.x, i.y, i.x - v.x, i.height};
    if (i.x + i.width < v.x + v.width)
        out[n++] = {i.x + i.width, i.y, v.x + v.width - i.x - i.width, i.height};
    return n;
}

/// At full opacity and tint, placed by translation only: content of full alpha stays so.
[[nodiscard]] bool full_alpha_translation(const lx::scene::draw_command& d) {
    return d.opacity >= 1.f && d.tint.a >= 1.f && d.transform.m0 == 1.f &&
           d.transform.m1 == 0.f && d.transform.m2 == 0.f && d.transform.m3 == 1.f;
}

/// Covers every pixel of its (clipped) dst with full alpha: opaque blending of a buffer
/// whose content is opaque, at full opacity and tint, placed by translation only.
[[nodiscard]] bool covers_opaquely(const lx::scene::draw_command& d) {
    return d.blend == lx::blend_mode::opaque && full_alpha_translation(d);
}

/// The pixels a quad covers at full coverage, if it may occlude (see `mark_occlusion`).
[[nodiscard]] bool lx_scene_quad_occluder(const lx::gfx::quad_instance& q, lx::rect2i& out) {
    if (!lx::gfx::quad_lowers_to_blit(q) || q.background[3] != lx::gfx::to_half(1.f))
        return false;
    lx::rect2i r{static_cast<int>(q.bounds[0]), static_cast<int>(q.bounds[1]),
                 static_cast<int>(q.bounds[2]), static_cast<int>(q.bounds[3])};
    if (q.clip[2] > 0.f && q.clip[3] > 0.f)
        r = intersect(r, {static_cast<int>(q.clip[0]), static_cast<int>(q.clip[1]),
                          static_cast<int>(q.clip[2]), static_cast<int>(q.clip[3])});
    out = r;
    return r.width > 0 && r.height > 0;
}

unsigned lx_scene_mark_occlusion(std::span<lx::scene::draw_command> draws,
                                 std::span<const lx::gfx::primitive_ref> prims,
                                 std::span<const std::uint32_t> prim_pos,
                                 std::span<const lx::gfx::quad_instance> quads, lx::rect2i output,
                                 bool* shown) {
    using lx::scene::draw_command;
    constexpr unsigned k_max_occluders = 8;
    constexpr unsigned k_max_visible = lx::gfx::k_max_visible_rects;
    // Largest first: they hide the most, so they are tried first.
    lx::rect2i occluders[k_max_occluders]{};
    long long areas[k_max_occluders]{};
    unsigned n = 0;
    unsigned marked = 0;
    const bool bounded = output.width > 0 && output.height > 0;
    const auto add_occluder = [&](lx::rect2i r) {
        const long long area = static_cast<long long>(r.width) * r.height;
        // Full: the eight largest are kept — the smallest (last) gives way to a larger one.
        if (n == k_max_occluders && area <= areas[n - 1])
            return;
        unsigned k = n < k_max_occluders ? n++ : n - 1;
        for (; k > 0 && areas[k - 1] < area; --k) {
            occluders[k] = occluders[k - 1];
            areas[k] = areas[k - 1];
        }
        occluders[k] = r;
        areas[k] = area;
    };
    // Primitives above draw `i` are those pushed after it: walked top-down beside the draws.
    std::size_t prim = prims.size() < prim_pos.size() ? prims.size() : prim_pos.size();
    for (std::size_t i = draws.size(); i-- > 0;) {
        for (; prim > 0 && prim_pos[prim - 1] > i; --prim) {
            const lx::gfx::primitive_ref& ref = prims[prim - 1];
            lx::rect2i q{};
            if (ref.kind != lx::gfx::primitive_kind::quad || ref.index >= quads.size() ||
                !lx_scene_quad_occluder(quads[ref.index], q))
                continue;
            if (bounded)
                q = intersect(q, output);
            if (q.width > 0 && q.height > 0)
                add_occluder(q);
        }
        draw_command& d = draws[i];
        lx::rect2i r = d.dst;
        if (d.clip.width > 0 && d.clip.height > 0)
            r = intersect(r, d.clip);
        if (bounded)
            r = intersect(r, output);
        // The visible part: `r` minus each occluder that meets it, as long as what is left
        // stays within `k_max_visible` disjoint rects (an occluder that would split it
        // further is not subtracted — the part kept is never smaller than what shows).
        // A part is cut short of its full width only when the occluder hides at least a
        // quarter of it: a narrower cut costs the CPU backend more in split rows than it
        // saves (a 300 px menu over a 1920 px window: +4-6 %; break-even near 1/4).
        // Nothing left: occluded.
        lx::rect2i vis[k_max_visible]{r};
        unsigned vis_n = 1;
        bool cut = false;
        bool on_screen = r.width > 0 && r.height > 0;
        for (unsigned k = 0; on_screen && k < n; ++k) {
            if (inside(r, occluders[k])) {
                on_screen = false;
                break;
            }
            const lx::rect2i hit = intersect(r, occluders[k]);
            if (hit.width <= 0 || hit.height <= 0)
                continue;
            lx::rect2i next[k_max_visible]{};
            unsigned next_n = 0;
            bool fits = true;
            bool changed = false;
            for (unsigned v = 0; v < vis_n && fits; ++v) {
                lx::rect2i parts[4]{vis[v]};
                unsigned m = 1;
                const lx::rect2i part_hit = intersect(vis[v], occluders[k]);
                if (part_hit.width > 0 && part_hit.height > 0 &&
                    (part_hit.width == vis[v].width ||
                     static_cast<long long>(part_hit.width) * 4 >= vis[v].width)) {
                    m = subtract(vis[v], occluders[k], parts);
                    changed = true;
                }
                if (next_n + m > k_max_visible)
                    fits = false;
                for (unsigned p = 0; p < m && fits; ++p)
                    next[next_n++] = parts[p];
            }
            if (!fits || !changed)
                continue;
            for (unsigned v = 0; v < next_n; ++v)
                vis[v] = next[v];
            vis_n = next_n;
            cut = true;
            on_screen = vis_n > 0;
        }
        d.occluded = !on_screen;
        d.visible_count = on_screen && cut ? vis_n : 0;
        for (unsigned v = 0; v < d.visible_count; ++v)
            d.visible[v] = vis[v];
        if (shown)
            shown[i] = on_screen;
        if (!on_screen) {
            ++marked;
            continue;
        }
        if (d.blur) {
            // A backdrop blur reads what is under it across its footprint: nothing above it
            // may hide a draw there. Its own pixels are what the blur makes: no occluder.
            lx::rect2i f = d.blur_box;
            if (bounded)
                f = lx::gfx::blur_footprint(f, output.width, output.height);
            else
                f = {f.x - lx::gfx::k_blur_margin, f.y - lx::gfx::k_blur_margin,
                     f.width + 2 * lx::gfx::k_blur_margin, f.height + 2 * lx::gfx::k_blur_margin};
            unsigned kept = 0;
            for (unsigned k = 0; k < n; ++k) {
                const lx::rect2i hit = intersect(occluders[k], f);
                if (hit.width > 0 && hit.height > 0)
                    continue;
                occluders[kept] = occluders[k];
                areas[kept] = areas[k];
                ++kept;
            }
            n = kept;
            continue;
        }
        if (covers_opaquely(d)) {
            add_occluder(r);
            continue;
        }
        // A blended draw with a partial opaque region: its opaque rects, clipped as `r` is.
        if (d.opaque_rect_count == 0 || !full_alpha_translation(d))
            continue;
        for (unsigned k = 0; k < d.opaque_rect_count && k < lx::scene::k_max_opaque_rects; ++k) {
            const lx::rect2i o = intersect(d.opaque_rects[k], r);
            if (o.width > 0 && o.height > 0)
                add_occluder(o);
        }
    }
    return marked;
}

} // namespace

void lx::scene::scene_graph::emit_animated(container_node& box, draw_list& out,
                                           const emit_context& ctx) {
    const node_animation& a = box.animation();
    // Capture views draw where it ends (at rest, or nothing of one leaving); a confined
    // animation, on its view only.
    const bool capture = ctx.view >= k_output_views;
    const bool here = !capture && (a.view < 0 || static_cast<unsigned>(a.view) == ctx.view);
    if (capture ? a.leaving : !here && a.view >= 0 && a.elsewhere_hidden)
        return;
    const unsigned first_draw = out.size();
    const unsigned first_primitive = out.primitive_count();
    for (unsigned i = 0; i < box.child_count(); ++i)
        emit_node(box.child_at(i), out, ctx);
    if (!here)
        return;
    // Logical `p' = to + (p - from) * s` in this view's pixels: P(p') = P(to) + (P(p) - P(from)) * s,
    // with P(p) = (p - origin) * scale (the content space the emitters drew in).
    const output_projection& p = ctx.projection;
    const double fx = (a.from_x - p.origin.x) * p.scale;
    const double fy = (a.from_y - p.origin.y) * p.scale;
    const double tx = (a.to_x - p.origin.x) * p.scale;
    const double ty = (a.to_y - p.origin.y) * p.scale;
    draw_xform x{};
    x.scale_x = a.scale_x;
    x.scale_y = a.scale_y;
    x.offset_x = tx - a.scale_x * fx;
    x.offset_y = ty - a.scale_y * fy;
    x.opacity = a.opacity;
    out.animate_range(first_draw, first_primitive, x);
}

namespace {

/// FNV-1a, 64-bit: the backdrop signature's hash (a cache key, not a security boundary).
struct lx_scene_hash {
    std::uint64_t h = 1469598103934665603ull;
    void bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ull;
        }
    }
    template <typename T>
    void value(const T& v) {
        bytes(&v, sizeof v);
    }
    void rect(lx::rect2i r) {
        value(r.x);
        value(r.y);
        value(r.width);
        value(r.height);
    }
    void color(lx::color c) {
        value(c.r);
        value(c.g);
        value(c.b);
        value(c.a);
    }
};

[[nodiscard]] bool lx_scene_meets(lx::rect2i a, lx::rect2i b) {
    return a.width > 0 && a.height > 0 && b.width > 0 && b.height > 0 && a.x < b.x + b.width &&
           b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

} // namespace

std::uint64_t lx::scene::blur_backdrop_signature(const draw_list& list, unsigned source,
                                                 lx::rect2i footprint, lx::color clear,
                                                 std::span<const std::uint64_t> lower) {
    lx_scene_hash h{};
    h.color(clear);
    h.rect(footprint);
    const draw_command* d = list.data();
    const unsigned n = list.size();
    // True once the region itself is reached: what follows is above it.
    const auto surface = [&](unsigned i) {
        const draw_command& c = d[i];
        if (c.blur && c.blur_source == source)
            return true;
        if (c.occluded || !(c.opacity * c.tint.a > 0.f))
            return false;
        lx::rect2i r = c.dst;
        if (c.clip.width > 0 && c.clip.height > 0)
            r = intersect(r, c.clip);
        if (!lx_scene_meets(r, footprint))
            return false;
        h.value(c.texture.id());
        h.value(c.content);
        h.rect(c.dst);
        h.value(c.src.x);
        h.value(c.src.y);
        h.value(c.src.width);
        h.value(c.src.height);
        h.rect(c.clip);
        h.color(c.tint);
        h.value(c.opacity);
        h.value(c.blend);
        h.value(c.buffer_xform);
        h.value(c.src_space);
        h.value(c.image_desc);
        if (c.color.active) {
            h.value(c.color.tf);
            h.value(c.color.power);
            h.value(c.color.peak);
            for (const float m : c.color.matrix)
                h.value(m);
        }
        h.value(c.solid);
        h.color(c.solid_color);
        h.value(c.visible_count);
        for (unsigned v = 0; v < c.visible_count && v < lx::gfx::k_max_visible_rects; ++v)
            h.rect(c.visible[v]);
        if (c.blur) {
            h.rect(c.blur_box);
            h.value(c.blur_source < lower.size() ? lower[c.blur_source] : 0ull);
        }
        return false;
    };
    const auto refs = list.refs();
    if (refs.empty()) {
        for (unsigned i = 0; i < n; ++i)
            if (surface(i))
                break;
        return h.h;
    }
    const auto quads = list.quad_instances();
    const auto shadows = list.shadow_instances();
    const auto sprites = list.sprite_instances();
    const auto underlines = list.underline_instances();
    for (const lx::gfx::primitive_ref& r : refs) {
        const void* inst = nullptr;
        std::size_t size = 0;
        const float* b = nullptr;
        switch (r.kind) {
        case lx::gfx::primitive_kind::surface:
            if (r.index < n && surface(r.index))
                return h.h;
            continue;
        case lx::gfx::primitive_kind::quad:
            if (r.index < quads.size()) {
                inst = &quads[r.index];
                size = sizeof quads[r.index];
                b = quads[r.index].bounds;
            }
            break;
        case lx::gfx::primitive_kind::shadow:
            if (r.index < shadows.size()) {
                inst = &shadows[r.index];
                size = sizeof shadows[r.index];
                b = shadows[r.index].bounds;
            }
            break;
        case lx::gfx::primitive_kind::underline:
            if (r.index < underlines.size()) {
                inst = &underlines[r.index];
                size = sizeof underlines[r.index];
                b = underlines[r.index].bounds;
            }
            break;
        case lx::gfx::primitive_kind::mono_sprite:
        case lx::gfx::primitive_kind::poly_sprite:
        case lx::gfx::primitive_kind::path:
            if (r.index < sprites.size()) {
                inst = &sprites[r.index];
                size = sizeof sprites[r.index];
                b = sprites[r.index].bounds;
            }
            break;
        }
        if (!inst)
            continue;
        const int x0 = static_cast<int>(std::floor(b[0]));
        const int y0 = static_cast<int>(std::floor(b[1]));
        const int x1 = static_cast<int>(std::ceil(b[0] + b[2]));
        const int y1 = static_cast<int>(std::ceil(b[1] + b[3]));
        if (!lx_scene_meets({x0, y0, x1 - x0, y1 - y0}, footprint))
            continue;
        h.value(r.kind);
        h.value(r.page);
        h.bytes(inst, size);
    }
    return h.h;
}

unsigned lx::scene::mark_occlusion(std::span<draw_command> draws, lx::rect2i output, bool* shown) {
    return lx_scene_mark_occlusion(draws, {}, {}, {}, output, shown);
}

unsigned lx::scene::mark_occlusion(draw_list& list, lx::rect2i output, bool* shown) {
    const unsigned n = list.size() < k_max_draw_commands ? list.size() : k_max_draw_commands;
    return lx_scene_mark_occlusion({list.data(), n}, list.pushed_primitives(),
                                   list.primitive_draw_positions(), list.quad_instances(), output,
                                   shown);
}

void lx::scene::scene_graph::build_draw_list_into(draw_list& out, unsigned slot) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    // The order grid covers the space emitters draw in (empty: unbounded): the view's
    // pixels, or a turned output's content space (sizes swapped) — orders compare what
    // overlaps there, the same overlaps once turned.
    out.begin(content_size(view_config(slot).projection));
    emit_context ctx{};
    ctx.projection = view_config(slot).projection;
    ctx.view = slot;
    scene_node* const from = view_config(slot).root
                                 ? const_cast<scene_node*>(view_config(slot).root)
                                 : &root_;
    const lx::buffer_transform t = ctx.projection.transform;
    // A capture view draws its window even while the window is not shown on any output
    // (another workspace, minimized: design-session-and-wm W.3) — the root's own visibility
    // is not asked, everything below it is.
    const auto emit_from = [&](emit_context& c) {
        if (from != &root_ && from->kind() == node_kind::container) {
            auto* box = static_cast<container_node*>(from);
            for (unsigned i = 0; i < box->child_count(); ++i)
                emit_node(box->child_at(i), out, c);
            return;
        }
        emit_node(from, out, c);
    };
    if (t == lx::buffer_transform::normal || ctx.projection.size.width <= 0 ||
        ctx.projection.size.height <= 0) {
        emit_from(ctx);
        return;
    }
    // A turned output (ADR 008 §C.4): emitters draw into the untransformed content space;
    // every draw is then turned into the output's pixels once — its rect, its clip, and its
    // buffer transform composed with the output's — so no emitter knows about transforms
    // and occlusion still runs on axis-aligned output-pixel rects.
    const lx::size2i c = content_size(ctx.projection);
    ctx.projection.size = c;
    ctx.projection.transform = lx::buffer_transform::normal;
    emit_from(ctx);
    draw_command* d = out.data();
    for (unsigned i = 0; i < out.size(); ++i) {
        d[i].dst = lx::gfx::transform_rect(d[i].dst, t, c.width, c.height);
        if (d[i].clip.width > 0 && d[i].clip.height > 0)
            d[i].clip = lx::gfx::transform_rect(d[i].clip, t, c.width, c.height);
        for (unsigned k = 0; k < d[i].opaque_rect_count; ++k)
            d[i].opaque_rects[k] =
                lx::gfx::transform_rect(d[i].opaque_rects[k], t, c.width, c.height);
        if (d[i].blur)
            d[i].blur_box = lx::gfx::transform_rect(d[i].blur_box, t, c.width, c.height);
        d[i].buffer_xform = lx::gfx::compose_output_transform(d[i].buffer_xform, t);
    }
    out.transform_primitives(t, c);
}

bool lx::scene::scene_graph::commit_frame(unsigned slot, unsigned frame_index) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!has_view(slot))
        return false;
    view& v = *view_at(slot);

    // Take the slot before building. Beyond correctness this skips the whole scene walk
    // and sort when there is nowhere to publish, instead of doing the work and throwing
    // the result away.
    auto lease = v.snapshots.begin_frame();
    if (!lease.valid())
        return false;

    build_draw_list_into(lease.draws(), slot);
    // The visibility pass, in paint order (before batching reorders opaque draws): what is
    // covered is skipped by the backend, and every node with a draw on screen learns this
    // frame — presentation feedback and frame-callback pacing ask it.
    draw_list& draws = lease.draws();
    const unsigned n = draws.size() < k_max_draw_commands ? draws.size() : k_max_draw_commands;
    const output_projection& p = v.config.projection;
    const lx::rect2i output{0, 0, p.size.width, p.size.height};
    v.last_culled = mark_occlusion(draws, output, shown_);
    for (unsigned i = 0; i < n; ++i)
        if (shown_[i] && emitters_[i])
            emitters_[i]->on_shown(frame_index, slot);
    draws.batch_for_render();

    // Ordinary damage survives both a dropped publish and subsequent cue-only snapshots.
    const auto content = v.content_generation + static_cast<unsigned>(v.content_damaged);
    const bool published = v.snapshots.publish(lease, v.damage, frame_index, clear_color_, content);
    if (published) {
        v.content_generation = content;
        v.content_damaged = false;
        v.damage.clear();
    }
    return published;
}

const lx::scene::immutable_frame_snapshot&
lx::scene::scene_graph::acquire_render_snapshot(unsigned slot) {
    lx::runtime::assert_affinity(lx::runtime::affinity::render);
    return snapshots(slot).acquire();
}

void lx::scene::scene_graph::release_render_frame(unsigned slot,
                                                  const immutable_frame_snapshot& snapshot) {
    lx::runtime::assert_affinity(lx::runtime::affinity::render);
    snapshots(slot).release(snapshot);
}

lx::scene::snapshot_buffer& lx::scene::scene_graph::snapshots(unsigned slot) {
    // Never creates a view: render asks only for views UI configured (views are created on
    // UI by `set_output_view` and never freed while the scene lives). View 0 always exists.
    // Acquire pairs with ensure_view's release store, so a hotplug's new view is fully
    // constructed before the render thread can reach its snapshot buffer.
    view* v = slot < k_max_views ? views_[slot].load(std::memory_order_acquire) : nullptr;
    if (!v)
        v = views_[0].load(std::memory_order_acquire);
    return v->snapshots;
}
