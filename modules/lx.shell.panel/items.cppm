module;

// lx.shell.panel:items — the built-in items and the strip that hosts them (ADR-014 §3.2–§3.5,
// §4.1–§4.2): apps, workspaces, tasks, logout, the capture indicator and the notice, one
// strip per output. The strip is one lx.ui.host surface with the layer role on the output's
// top layer (32 px, exclusive zone 32, keyboard none, namespace lumen-panel); each item's
// subtree is a reducer_node<State, Action> in that tree, remembered in the item registry.
// Input reaches items through the context's seat router; the press-release and arm-confirm
// semantics are the strip's own state machine, as the in-shell panel's. Popups are
// popup_role surfaces of the strip's layer role; while a key-taking popup is open the strip
// counts it and commits on_demand keyboard interactivity, none otherwise. Retained text
// (labels, the notice, the clock, the "+k" label, workspace names) lives in member storage:
// a stack buffer would dangle — the retained text blocks read their strings at the NEXT
// tick's reconcile. Fixed-capacity tables everywhere; a steady frame allocates nothing.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>

#include <string.h>
#include <time.h>

#include <wayland-client.h>

import lx.foundation;
import lx.gfx;
import lx.layout;
import lx.shell.shared;
import lx.text;
import lx.trace;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;

// Implementation of lx.shell.panel:items — the strip's tree, its input state machine and
// the item builds. The drawing followed lx.shell:panel's describer cell for cell (the
// default item set yielded the in-shell strip's geometry; the parity test that pinned it
// was retired with the shell-side solver at the phase-4 switchover).

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif



#ifdef LUMEN_PROTOCOL_EXT_BACKGROUND_EFFECT_V1
#include "ext-background-effect-v1-client-protocol.h"
#define LUMEN_PANEL_BACKGROUND_EFFECT 1
#endif

export module lx.shell.panel:items;

import std;

import :item;
import :layout;
import :toplevels;

export namespace lx::panel {

inline constexpr lx::trace::category log_strip{"panel.strip"};

/// Per-item action: one refresh, carrying the snapshot revision the state should catch up
/// to. State and Action are trivially copyable and fixed-size (§3.2); the reducer functions
/// are plain function pointers.
struct item_refresh {
    unsigned rev = 0;
};

/// The items' states: the revision of the strip snapshot they describe, plus the small
/// decision each item owns. A build re-reads the strip's committed layout; the state's rev
/// tells whether anything could have changed.
struct apps_item_state {
    unsigned rev = 0;
};
struct workspaces_item_state {
    unsigned rev = 0;
};
struct tasks_item_state {
    unsigned rev = 0;
};
struct clock_item_state {
    unsigned rev = 0;
};
struct logout_item_state {
    unsigned rev = 0;
};
struct capture_item_state {
    unsigned rev = 0;
};
struct notice_item_state {
    unsigned rev = 0;
};
struct bell_item_state {
    unsigned rev = 0;
};
struct tray_item_state {
    unsigned rev = 0;
};

/// What a click on the strip asked for (the strip itself raises, activates, switches
/// workspaces and logs out; the launcher toggle goes to the shell link).
enum class strip_action : unsigned char {
    /// The Apps button was clicked: toggle the launcher (the shell link's ToggleLauncher).
    apps,
    /// A task entry was clicked (the window is being activated).
    task,
    /// A workspace cell was clicked: show workspace `arg` (the view index).
    workspace,
    /// The wheel over the indicator: the next (`arg` 1) or previous (-1) workspace.
    workspace_scroll,
    /// The logout button was clicked.
    logout,
};

/// One strip: the top bar of one output (§3.3). One lx.ui.host context serves every strip
/// of the process (§3.5); this class owns one surface of it and the items on it.
class panel_strip final {
public:
    /// The strip's sources: what the process feeds it each dispatch. Function pointers and
    /// one user word (the process), so nothing is captured and a steady frame allocates
    /// nothing.
    struct sources {
        /// The windows table (`:toplevels`), for the tasks item.
        const toplevel_table* toplevels = nullptr;
        void* user = nullptr;
        /// Whether the window slot lists on this strip (its output, its shown workspaces,
        /// the modal rule — the process's facts).
        bool (*task_listed)(unsigned slot, void* user) = nullptr;
        /// The slot's cell flags (cell_attention, cell_not_responding, cell_minimized).
        unsigned (*task_flags)(unsigned slot, void* user) = nullptr;
        /// The entry's label (the title, else the app id, else "untitled").
        const char* (*task_title)(unsigned slot, void* user) = nullptr;
        /// The entry's icon at `px`² pixels (premultiplied ARGB; null: a letter tile).
        const std::uint32_t* (*task_icon)(unsigned slot, int px, void* user) = nullptr;
        /// The workspace indicator's cells (the shell.shared workspace view's).
        void (*fill_workspaces)(panel_ws_input& out, void* user) = nullptr;
        /// The workspace a wheel step shows next (`dir` 1) or before.
        void (*scroll_workspaces)(int dir, void* user) = nullptr;
        /// The clock's text of now ([clock]).
        void (*fill_clock)(panel_clock& out, void* user) = nullptr;
        /// The bell's state of now (the shell link's §5.2 GetState cache: shown while the
        /// shell serves org.freedesktop.Notifications, the effective dnd, the unread).
        void (*fill_bell)(panel_bell& out, void* user) = nullptr;
        /// The clock was clicked: the calendar opens anchored at `cell` (§3.4's popup).
        void (*clock_popup)(const lx::rect2i& cell, unsigned serial, void* user) = nullptr;
        /// The bell was clicked: a middle button toggles do-not-disturb (SetDnd, KDE's
        /// gesture, ADR-011 N4), any other button the history menu — the app decides from
        /// `button` (a wl_pointer code), `cell` is the anchor (§3.4's popup, the token's
        /// press is the menu row's).
        void (*bell_click)(const lx::rect2i& cell, unsigned serial, unsigned button,
                           void* user) = nullptr;
        /// The tray's items of now (§5.1): key + rev per visible one — the strip's solver
        /// places the cells right to left from the bell.
        void (*fill_tray)(panel_tray_input& out, void* user) = nullptr;
        /// The item's icon at `px`² pixels (premultiplied ARGB; null: a letter tile).
        const std::uint32_t* (*tray_icon)(unsigned key, int px, void* user) = nullptr;
        /// The item's letter-tile glyph (the title's, else the id's, first character).
        char (*tray_letter)(unsigned key, void* user) = nullptr;
        /// A tray cell was clicked (every button: right, or left on a menu-only item,
        /// asks for the dbusmenu; `cell` is the anchor and the token's press, §3.4).
        void (*tray_click)(const lx::rect2i& cell, unsigned serial, unsigned button, unsigned key,
                           void* user) = nullptr;
        /// The pointer moved onto another tray cell (`key` 0: off the tray; the process
        /// times the tooltip from it, 500 ms).
        void (*tray_hover)(unsigned key, const lx::rect2i& cell, void* user) = nullptr;
        /// The wheel over a tray cell (`delta` discrete steps, positive down — the item's
        /// Scroll, KDE's units at the process).
        void (*tray_scroll)(unsigned key, int delta, void* user) = nullptr;
        /// The slot the session's focus is on (~0u: none) — the focused cell highlights.
        unsigned (*focused_slot)(void* user) = nullptr;
        /// The pointer came onto this strip (§5.3's PointerOutput: where the launcher
        /// opens when no window is focused).
        void (*pointer_entered)(void* user) = nullptr;
        /// The pointer state machine dirtied the strip (a hover transition): the process
        /// pokes its tick, so after_dispatch relayouts and repaints it — hover produces
        /// no other loop wakeup, and without the poke the loop sleeps with dirty_ set
        /// and the hover commit never lands (ADR-014 M2).
        void (*request_tick)(void* user) = nullptr;
    };

    /// What a click asked the process to do (strip_action) — and where an activation token
    /// comes from: the context's last press serial (§3.4).
    using action_fn = void (*)(strip_action action, int arg, void* user);

    panel_strip() = default;
    ~panel_strip();
    panel_strip(const panel_strip&) = delete;
    panel_strip& operator=(const panel_strip&) = delete;

    /// Creates the UI surface with the layer role on output slot `output_slot`
    /// (`display::output_at`; ~0u: the compositor picks) and sends its initial commit.
    /// `background_effect` is ext_background_effect_manager_v1* when the strip is to be
    /// translucent over a blur of what is behind it (config.toml `[panel] blur`, and the
    /// compositor offers blur; null: opaque). Read at `create`: the buffers are picked
    /// opaque-or-not and the blur effect asked for there — a change is a create again.
    [[nodiscard]] lx::result<void> create(lx::ui::host::context& ui, item_registry& items,
                                          strip_items want, sources src, action_fn fn, void* user,
                                          unsigned output_slot = ~0u,
                                          void* background_effect = nullptr);
    void destroy();

    /// Applies the live [panel] keys (§4.2): a switch redraws at the next frame.
    void set_items(strip_items want);
    /// Sets the Apps button (shown, and whether the launcher is open — the link's
    /// LauncherOpen).
    void set_apps(bool shown, bool open);
    /// Shows `text` in place of the task entries; null or "" clears it. A click clears it.
    void set_notice(const char* text);
    /// Sets the capture indicator (zlm_panel_v1.capture).
    void set_capturing(bool on);
    /// The bell's state changed (the link's GetState answered anew): redraw at the next
    /// frame — the relayout re-reads the fill_bell source.
    void bell_changed();
    /// The tray's items changed (the service's rev moved): redraw at the next frame —
    /// the relayout re-reads the fill_tray source.
    void tray_changed();
    /// The windows table changed (the process drains it once per dispatch and tells every
    /// strip): list changes rearrange, fact changes repaint the moved cells.
    void table_changed(unsigned changes);
    /// The clock's minute passed or [clock] changed live: its text changed, redraw.
    void clock_changed();
    /// The workspaces changed (an ext-workspace done): redraw what differs.
    void workspaces_changed();
    /// The compositor closed the layer surface (its output went away): the process exits.
    [[nodiscard]] bool closed() const { return closed_; }
    /// Whether the strip is translucent over a blur of what is behind it: the buffers and
    /// the blur effect were picked for that at `create` — a change is a create again (the
    /// process re-creates its strips when `[panel] blur` or the compositor's offer flips).
    [[nodiscard]] bool blurred() const { return blurred_; }
    // ── the frame snapshot the item builds read (UI affinity, inside a describe) ──
    [[nodiscard]] const panel_layout& committed() const { return committed_; }
    [[nodiscard]] const panel_ws_input& ws_input() const { return ws_input_; }
    [[nodiscard]] const char* clock_text_storage() const { return clock_text_; }
    [[nodiscard]] const char* notice_storage() const { return notice_; }
    [[nodiscard]] char* more_text() { return more_text_; }
    /// The bell's unread count as the build renders it (member storage, §3.5).
    [[nodiscard]] char* bell_count_text() { return bell_count_text_; }
    /// A tray cell's letter-tile glyph (member storage, §3.5).
    [[nodiscard]] char* tray_letter_text(unsigned cell) {
        return tray_letters_[cell % k_max_tray_cells];
    }
    /// The item's icon pixels at `px`² (the source's resolver; null: a letter tile).
    [[nodiscard]] const std::uint32_t* tray_icon_pixels(unsigned key, int px);
    /// The item's letter-tile glyph from the source ('?' without one).
    [[nodiscard]] char tray_letter_of(unsigned key);
    /// The atlas tile of a tray item's icon (its own table, so tray and task tiles
    /// never share a slot).
    [[nodiscard]] lx::gfx::atlas_tile_id tray_tile_of(unsigned key, unsigned rev,
                                                      const std::uint32_t* pixels, int px);
    /// The label of the window `slot` (its title, else app id, else "untitled").
    [[nodiscard]] const char* task_label(unsigned slot) const;
    /// The first letter of `label`, uppercased, into the letter tile's member storage.
    [[nodiscard]] const char* task_letter(unsigned cell, const char* label);
    /// The window's icon pixels at `px`² (the source's resolver; null: a letter tile).
    [[nodiscard]] const std::uint32_t* task_icon_pixels(unsigned slot, int px);
    /// The atlas tile of the window's icon (cached per slot and icon revision).
    [[nodiscard]] lx::gfx::atlas_tile_id icon_tile_of(unsigned slot, unsigned rev,
                                                      const std::uint32_t* pixels, int px);
    [[nodiscard]] float surface_scale() const { return surface_.valid() ? surface_.scale() : 1.f; }
    [[nodiscard]] lx::gfx::atlas& surface_atlas() { return surface_.atlas(); }
    /// For the describer's table scan (same context ⇒ same strip).
    [[nodiscard]] bool surface_valid_for_test() const {
        return surface_.valid() || test_ui_ != nullptr;
    }
    [[nodiscard]] const lx::ui::ui_context& surface_context() {
        return surface_.valid() ? surface_.ui() : *test_ui_;
    }
    /// Headless frame-loop state for unit tests (nullptr in production): lets a test
    /// exercise `after_dispatch()`'s frame gate and `line_owed_` latch without a Wayland
    /// surface.
    struct test_frame_state {
        bool frame_due = false;
        std::uint64_t frames = 0;
        std::uint32_t last_damage_rects = 0;
        bool damage_full = false;
        unsigned ran = 0;
    };
    /// Headless attachment for unit tests: binds `ui` and `width` without a Wayland surface.
    void attach_headless_for_test(const lx::ui::ui_context& ui, item_registry& items,
                                  strip_items want, sources src, int width);
    /// Attaches or detaches the headless test frame-loop state (nullptr in production).
    void set_test_frame_state(test_frame_state* state) { test_frame_ = state; }
    /// Whether the throttled-repaint draw-line latch is armed (unit-test observation).
    [[nodiscard]] bool line_owed_for_test() const { return line_owed_; }
    [[nodiscard]] lx::ui::child describe_for_test() { return build_ui(); }
    /// The strip has been configured and drawn once.
    [[nodiscard]] bool first_frame_committed() const {
        return surface_.valid() && surface_.configured() && surface_.stats().frames > 0;
    }
    /// zwlr_layer_surface_v1* (a popup's parent).
    [[nodiscard]] void* layer() const { return role_.valid() ? role_.layer().native() : nullptr; }
    /// The layer role (a popup's parent).
    [[nodiscard]] lx::ui::host::layer_role& popup_parent() { return role_; }
    /// wl_surface* (routing pointer events, activation tokens).
    [[nodiscard]] void* surface() const {
        return surface_.valid() ? surface_.wl().native() : nullptr;
    }
    /// The configured width (the output's, logical).
    [[nodiscard]] int width() const {
        return surface_.valid() ? surface_.logical_size().width : test_width_;
    }
    /// The output's preferred scale in 120ths, as the strip draws at.
    [[nodiscard]] unsigned scale120() const {
        return surface_.valid() ? static_cast<unsigned>(surface_.scale() * 120.f + 0.5f) : 120u;
    }
    /// The item registry the strip's builds remember their nodes in.
    [[nodiscard]] item_registry& registry() { return *items_; }
    /// The strip's enabled items.
    [[nodiscard]] const strip_items& items() const { return want_; }
    /// An activation token's serial: the last press on any of the process's strips (§3.4).
    [[nodiscard]] std::uint32_t press_serial() const { return ui_ ? ui_->last_press_serial() : 0; }

    /// A key-taking popup opened or closed (§3.4): the layer role flips to on_demand while
    /// the count is non-zero, none otherwise. Committed at once.
    void key_popup(bool opened);
    [[nodiscard]] bool keyboard_taken() const { return popups_.any(); }

    /// Call after every dispatch: consumes the table's and the clock's changes, lays the
    /// strip out and draws at most once per frame.
    void after_dispatch();
    /// What the last paint request asked the surface's ledger to add — the changed cells'
    /// rects, or the whole strip once on an arrangement (a move, a size, a count). The
    /// pin's view of the strip's repaint decision; the surface's ledger is the consumer.
    [[nodiscard]] std::span<const lx::rect2i> paint_ledger() const {
        return {paint_ledger_, paint_ledger_n_};
    }
    /// A repaint is armed and its frame has not run yet (after_dispatch laid out and
    /// asked for it; the surface's frame is due). The process's tick source wakes once
    /// more for it — nothing else does, and the armed redraw then waits for whatever
    /// event comes next.
    [[nodiscard]] bool frame_due() const;
    /// A theme reload must repaint an otherwise idle strip.
    void theme_changed();

    // ── Pointer, forwarded from the UI tree's cells (the context's seat router) ──
    void pointer_enter(double x, double y);
    void pointer_leave();
    void pointer_motion(double x, double y);
    void pointer_button(unsigned button, bool pressed, unsigned serial = 0);
    /// Wheel steps (discrete; positive: down) — over the indicator, the next workspace.
    void pointer_scroll(int steps);

    // ── the lx.ui side (implementation below): the describer and the forwarding of the
    // cells' pointer events into the state machine. Public so the node types below the
    // class can carry them as callbacks.
    [[nodiscard]] lx::ui::child build_ui();
    static void cell_notify(void* user);
    static void cell_event(void* user, const lx::ui::pointer_event& e);
    static bool root_mouse(void* user, const lx::ui::mouse_event& e);

private:
    /// Fills the strip's inputs and lays it out into `next_` at the surface's current
    /// logical size; `committed_` follows for the input state machine.
    void relayout();
    /// The tasks item's view: this strip's windows in creation order (the process's
    /// `task_listed` applied).
    unsigned fill_task_order();
    /// Consumes `dirty_`: relayouts and answers what this snapshot changes against the
    /// last frame — the changed cells' rects into `out` (≤ cap; the whole-strip rect once
    /// they would not fit), with `arranged_` latched for an arrangement (a move, a size,
    /// a count) as before.
    unsigned refresh_layout(lx::rect2i* out, unsigned cap);
    /// The `draw entries=…` line of the surface's last frame (the smokes parse it).
    void log_draw_line();
    /// Whether item `id`'s described content (the slice its build renders: its cells'
    /// geometry and the facts the build reads — never the engine-painted hover or press
    /// states) differs between what the subtrees render (`described_`) and this snapshot.
    [[nodiscard]] bool item_stale(item_id id) const;
    /// Arms a frame for the whole strip: an arrangement change, a theme reload — anything
    /// that is not one item's cells.
    void request_repaint();
    /// Arms a frame for `cells` alone (the cell-rect ledger): the frame re-describes (the
    /// stale items' reducers dispatch inside it) and the surface repaints exactly those
    /// rects.
    void request_repaint(std::span<const lx::rect2i> cells);
    /// The pointer state machine dirtied the strip: the process's tick must run for the
    /// relayout+repaint (after_dispatch is the tick source's alone), so the strip pokes
    /// it through the request_tick sink. Null sink (headless fixtures): nothing.
    void poke_tick();
    /// The atlas tile of an entry's icon (its pixels converted into the context's atlas;
    /// cached per slot and icon revision).
    lx::gfx::atlas_tile_id icon_tile(unsigned slot, unsigned icon_rev, const std::uint32_t* pixels,
                                     int px);

    lx::ui::host::context* ui_ = nullptr;
    const lx::ui::ui_context* test_ui_ = nullptr;
    int test_width_ = 0;
    test_frame_state* test_frame_ = nullptr;
    item_registry* items_ = nullptr;
    strip_items want_{};
    sources src_{};
    action_fn action_fn_ = nullptr;
    void* action_user_ = nullptr;
    lx::ui::host::surface surface_{};
    lx::ui::host::layer_role role_{};
    /// ext_background_effect_surface_v1* while blurred.
    void* effect_ = nullptr;
    /// Translucent over a blur of what is behind it: the theme background draws at 72%
    /// opacity over the blur, opaque otherwise. Picked at `create` — a change is a
    /// create again (the buffers go with it).
    bool blurred_ = false;
    /// One entry per task slot: the icon pixels' tile in the context's atlas.
    struct icon_slot {
        unsigned index = ~0u;
        unsigned rev = 0;
        int px = 0;
        lx::gfx::atlas_tile_id tile{};
    };
    static constexpr unsigned k_icon_slots = 64;
    icon_slot icon_tiles_[k_icon_slots]{};
    /// The tray icons' tiles (the task table's slots are the windows'; the tray's keys
    /// share neither space nor index).
    icon_slot tray_tiles_[k_icon_slots]{};
    bool closed_ = false;
    bool dirty_ = false;
    bool capturing_ = false;
    double pointer_x_ = -1.0;
    double pointer_y_ = -1.0;
    unsigned pressed_ = ~0u;
    bool logout_pressed_ = false;
    unsigned logout_pressed_serial_ = 0;
    bool apps_shown_ = false;
    bool apps_open_ = false;
    bool apps_pressed_ = false;
    bool notice_pressed_ = false;
    char notice_[192]{};
    unsigned notice_rev_ = 0;
    bool bell_pressed_ = false;
    unsigned bell_pressed_button_ = 0;
    unsigned bell_pressed_serial_ = 0;
    unsigned tray_hovered_ = 0;
    unsigned tray_pressed_ = 0;
    unsigned tray_pressed_button_ = 0;
    unsigned tray_pressed_serial_ = 0;
    /// Stable storage for the short strings the builds render into tiles: a stack buffer
    /// of that frame would dangle, because the retained text blocks read their string at
    /// the NEXT tick's reconcile (ASan: stack-use-after-return).
    char task_letters_[k_max_panel_cells][2]{};
    char more_text_[16]{};                     ///< "+N" of the taskbar overflow
    char bell_count_text_[8]{};                ///< the bell's unread count
    char tray_letters_[k_max_tray_cells][2]{}; ///< the tray letter tiles' storage
    /// The tray cells' input of the layout being drawn (its items).
    panel_tray_input tray_input_{};
    bool clock_hovered_ = false;
    bool clock_pressed_ = false;
    unsigned clock_pressed_serial_ = 0;
    /// The clock's text of the layout being drawn (member storage, §3.5).
    char clock_text_[sizeof(panel_clock::text)]{};
    /// The text the clock's width was measured for, and the scale it was measured at:
    /// the strip measures the clock's width itself (the source leaves it 0), and shaping
    /// is worth one run per text or scale change, not one per dirty frame.
    char clock_measured_[sizeof(panel_clock::text)]{};
    float clock_measured_scale_ = 0.f;
    int clock_width_measured_ = 0;
    /// The indicator's input of the layout being drawn (its names).
    panel_ws_input ws_input_{};
    int ws_pressed_ = -1;
    /// The indicator as last logged.
    char ws_logged_[160]{};
    key_popup_count popups_{};
    /// The task order of the layout being drawn (slot per cell).
    unsigned task_order_[k_max_panel_cells]{};
    unsigned task_count_ = 0;
    /// Per-item snapshot revision: item i's bumps when its described content changes
    /// (item_stale). A reducer dispatches when its state's rev is behind its item's —
    /// a clock minute dispatches the clock alone, an idle frame nothing.
    unsigned item_rev_[k_item_count]{};
    panel_layout committed_{};
    panel_layout next_{};
    /// The layout the item subtrees describe: what item_stale measures the snapshot
    /// against, copied forward when the frame's builds have run.
    panel_layout described_{};
    /// The clock text described_ was built with (the clock's slice reads it: the width
    /// and revision alone do not name a text change).
    char described_clock_text_[sizeof(panel_clock::text)]{};
    /// The layout as last logged (`layout idx=…` lines, on an arrangement change).
    panel_layout logged_{};
    /// The layout of the last frame: what an arrangement change is measured against.
    panel_layout frame_{};
    /// The last frame answered an arrangement change (a whole-strip repaint).
    bool arranged_ = false;
    /// A repaint armed while the surface's frame callback was pending: the pass that
    /// armed it could not run the frame (the frame gate held), so the surface's own
    /// loop answers the ledger when the callback lands. The `draw entries=…` line
    /// sticks with this until the answering frame is logged — after_dispatch pays it
    /// (the session smokes parse the line; the app-smoke E2 silent window is the
    /// pinned failure this closes).
    bool line_owed_ = false;
    /// `surface_stats::frames` when the owed repaint was armed; a frame past this one
    /// answered it (uint64 to match the counter it is compared against).
    std::uint64_t line_owed_frames_ = 0;
    /// The last paint request's rects (paint_ledger's backing, §3.5's fixed capacity).
    lx::rect2i paint_ledger_[8]{};
    unsigned paint_ledger_n_ = 0;
    /// The configure size as last logged (`configure w=… h=…`, −1: none yet).
    int configure_logged_w_ = -1;
    int configure_logged_h_ = -1;

    friend lx::ui::child strip_describe(lx::ui::build_context&);
};

/// The strip whose tree is being described (the UI thread builds one frame at a time).
[[nodiscard]] panel_strip* describing_strip();

/// The describer the surface's options name.
[[nodiscard]] lx::ui::child strip_describe(lx::ui::build_context& ctx);

// ── the bell's history menu (N4 as amended — the panel's) ────────────────────

/// Reserved ids of the menu's own entries (the history rows' ids index the action table).
inline constexpr int k_menu_id_dnd = -1;
inline constexpr int k_menu_id_clear = -2;
inline constexpr int k_menu_id_submenu = -3;

/// One history row's activation: whose entry, and what to do with it (an "Open" invokes
/// the entry's "default" action over the link's Invoke, a remove Forgets it).
struct history_menu_action {
    unsigned note_id = 0;
    bool open = false;
};

/// The history menu's rows → action table (§3.5: fixed capacity, overflow reject —
/// unreachable at the menu's 24-row cap, which bounds the table before it fills).
inline constexpr unsigned k_history_menu_rows = 24;
inline constexpr unsigned k_history_menu_actions = k_history_menu_rows * 2 + 2;
class history_menu_actions {
public:
    /// Records `note_id` + what to do and answers the menu id naming it (-1: full).
    [[nodiscard]] int add(unsigned note_id, bool open);
    /// The action of menu `id`, or null (a reserved id, or out of the table).
    [[nodiscard]] const history_menu_action* get(int id) const;
    /// Starts a new menu's table (a menu is built from scratch each open).
    void reset() { count_ = 0; }
    [[nodiscard]] unsigned count() const { return count_; }

private:
    history_menu_action rows_[k_history_menu_actions]{};
    unsigned count_ = 0;
};

/// Builds the bell's history menu over the §5.2 state: "Do not disturb" (id −1, the
/// check the bell's middle click sets), "Clear all" (−2, enabled while rows exist), a
/// separator, then the history newest first — at most k_history_menu_rows rows (§3.5's
/// fixed cap; the wire holds the newest 50, so the rows cut here are the oldest, the
/// model's own overflow rule) — "No notifications" as a header when there are none. A
/// row with an invokable action gets the "Open"/"Remove" submenu (the wire carries
/// whether one could be invoked now, not the keys); one without removes itself on a
/// click. The actions it reserved go into `actions` (reset here); the labels'
/// "HH:MM" stamps come from the rows' unix seconds. Allocation: the menu's transient
/// build on a click, never a steady frame.
[[nodiscard]] std::vector<lx::shell::menu_entry>
build_history_menu(const lx::shell::shell_notify_state& st,
                   const lx::shell::shell_notify_entry* rows, unsigned n,
                   history_menu_actions& actions);

} // namespace lx::panel

namespace {

constexpr lx::ui::tok k_text = lx::ui::tok::text;
constexpr lx::ui::tok k_text_focused = lx::ui::tok::text;
constexpr lx::ui::tok k_text_more = lx::ui::tok::text_muted;
constexpr lx::ui::tok k_text_warning = lx::ui::tok::warning;
constexpr lx::text::font_desc k_panel_font{"Sans", 10.f, lx::text::weight::normal,
                                           lx::text::style::normal};
constexpr lx::text::font_desc k_panel_font_bold{"Sans", 8.f, lx::text::weight::bold,
                                                lx::text::style::normal};

/// wl_pointer button codes, as the strip's state machine has always spoken them.
constexpr unsigned k_btn_left = 0x110;
constexpr unsigned k_btn_right = 0x111;
constexpr unsigned k_btn_middle = 0x112;

[[nodiscard]] unsigned button_code(lx::ui::mouse_button b) {
    switch (b) {
    case lx::ui::mouse_button::right:
        return k_btn_right;
    case lx::ui::mouse_button::middle:
        return k_btn_middle;
    default:
        return k_btn_left;
    }
}

// The strips of the process, so a describer (the surface's, or an automatic first frame
// from the configure source) finds the tree's owner by the active context. UI-affinity
// only; the host bounds its surface table to 32.
std::array<lx::panel::panel_strip*, 32> strips{};

[[nodiscard]] lx::panel::panel_strip* strip_of_active_context() {
    for (lx::panel::panel_strip* s : strips)
        if (s && s->surface_valid_for_test() && &s->surface_context() == &lx::ui::active_context())
            return s;
    return nullptr;
}

// ── the UI nodes the strip is built from ─────────────────────────────────────

/// A cell of the strip: a control (it takes hover and press, so the engine paints the
/// states) that forwards every pointer event and interaction change to the strip's own
/// state machine — which keeps the press-release, wheel and arm-confirm semantics.
struct strip_cell_props {
    lx::ui::control_props control{};
    /// Hover or press changed on the cell.
    void (*notify)(void* user) = nullptr;
    /// A pointer event on the cell (press, release, wheel, secondary, middle).
    void (*event)(void* user, const lx::ui::pointer_event& e) = nullptr;
    void* user = nullptr;
};

class strip_cell_node final : public lx::ui::control_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "panel_cell"; }

    bool apply(const strip_cell_props& p) {
        props_ = p;
        return lx::ui::control_node::apply(p.control);
    }

    void on_interaction_changed() override {
        control_node::on_interaction_changed();
        if (props_.notify)
            props_.notify(props_.user);
    }

    bool on_pointer(const lx::ui::pointer_event& e) override {
        if (props_.event)
            props_.event(props_.user, e);
        return true;
    }

private:
    strip_cell_props props_{};
};

/// The strip's root: a flex container that receives what no cell took (a left press or
/// release on the strip's background, a secondary or middle button's release) and forwards
/// it to the state machine as well.
struct strip_root_props {
    lx::ui::flex_props flex{};
    /// A mouse event nothing else took; false lets it go.
    bool (*mouse)(void* user, const lx::ui::mouse_event& e) = nullptr;
    void* user = nullptr;
};

class strip_root_node final : public lx::ui::flex_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "panel_root"; }

    bool apply(const strip_root_props& p) {
        props_ = p;
        return lx::ui::flex_node::apply(p.flex);
    }

    bool on_mouse(lx::ui::mouse_event e) override {
        return props_.mouse ? props_.mouse(props_.user, e) : false;
    }

private:
    strip_root_props props_{};
};

/// A plain flex row holding one item's cells (the item subtree's wrapper; absolute at the
/// surface's origin, so it takes no space in the root's row and its cells' surface-absolute
/// boxes resolve against a (0,0)-anchored padding box — strip_group below).
struct strip_group_props {
    lx::ui::flex_props flex{};
};

class strip_group_node final : public lx::ui::flex_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "panel_group"; }

    bool apply(const strip_group_props& p) { return lx::ui::flex_node::apply(p.flex); }

private:
    strip_group_props props_{};
};

// ── builders (as the in-shell panel's) ───────────────────────────────────────

/// One cell of the strip: an interactive rounded box at the layout's place, its background
/// following the pointer through the engine (hover, press), its `rest` colour the state
/// the layout gives it (focused, attention, armed …).
[[nodiscard]] lx::ui::child strip_button(const lx::ui::style& box, lx::ui::tok rest,
                                         std::span<const lx::ui::child> children, void* user,
                                         lx::ui::element_key key) {
    lx::ui::control_props c{};
    c.layout = box;
    c.paint.rest = {lx::ui::paint(rest), lx::ui::k_transparent};
    c.paint.hover = {rest == lx::ui::tok::none ? lx::ui::paint(lx::ui::tok::element_hover)
                                               : lx::ui::paint(rest),
                     lx::ui::k_transparent};
    c.paint.active = {lx::ui::paint(lx::ui::tok::element_active), lx::ui::k_transparent};
    for (lx::ui::radius& r : c.paint.corners)
        r = lx::ui::radius::sm;
    c.interactive = true;
    const strip_cell_props p{c, &lx::panel::panel_strip::cell_notify,
                             &lx::panel::panel_strip::cell_event,
                             static_cast<lx::panel::panel_strip*>(user)};
    return lx::ui::with_children(lx::ui::describe<strip_cell_node, strip_cell_props>(p, key),
                                 children);
}

/// A fixed box in a theme colour (a dot, a tile, a pill): not interactive, painted by a
/// control so its corners come from the paint.
[[nodiscard]] lx::ui::child strip_box(const lx::ui::style& box, lx::ui::tok bg, lx::ui::radius r,
                                      std::span<const lx::ui::child> children) {
    lx::ui::control_props c{};
    c.layout = box;
    c.paint = lx::ui::control_paint::fixed({lx::ui::paint(bg), lx::ui::k_transparent});
    for (lx::ui::radius& corner : c.paint.corners)
        corner = r;
    return lx::ui::control(c, children);
}

/// One line of text in the strip's font, ellipsized at its box.
[[nodiscard]] lx::ui::child strip_text(const char* text, lx::ui::tok color, bool bold,
                                       lx::ui::element_key key) {
    lx::ui::text_block_props t{};
    t.text = text;
    t.font = bold ? k_panel_font_bold : k_panel_font;
    t.color = lx::ui::active_theme().color(color);
    t.wrap = lx::text::text_wrap::none;
    t.ellipsize = true;
    t.context = lx::ui::active_ui_resources().text;
    return lx::ui::text_block(t, key);
}

[[nodiscard]] lx::ui::style cell_box(int y, int x, int w, int h) {
    return lx::ui::style{}
        .absolute()
        .top(lx::layout::px(static_cast<float>(y)))
        .left(lx::layout::px(static_cast<float>(x)))
        .w(lx::layout::px(static_cast<float>(w)))
        .h(lx::layout::px(static_cast<float>(h)));
}

[[nodiscard]] lx::ui::child strip_group(std::span<const lx::ui::child> children,
                                        lx::ui::element_key key) {
    strip_group_props p{};
    // The cells' boxes are surface-absolute (the solver's committed geometry); an in-flow
    // wrapper re-anchors their insets to its own box — two 100%-width wrappers split the
    // root's flex row and put the tasks cells at +W/2 (ADR-014 M2's painted-vs-solver
    // divergence). Absolute at the origin: out of the row, insets resolve against a box
    // that starts at (0,0), so painted geometry equals the committed geometry.
    p.flex.style.position = lx::layout::positioning::absolute;
    p.flex.style.inset.top = lx::layout::px(0.f);
    p.flex.style.inset.left = lx::layout::px(0.f);
    p.flex.style.width = lx::layout::percent(100.f);
    p.flex.style.height = lx::layout::percent(100.f);
    return lx::ui::with_children(lx::ui::describe<strip_group_node, strip_group_props>(p, key),
                                 children);
}

// ── the item builds (§3.2): each remembers its node and draws from the snapshot ──

using apps_reducer = lx::ui::reducer_node<lx::panel::apps_item_state, lx::panel::item_refresh>;
using ws_reducer = lx::ui::reducer_node<lx::panel::workspaces_item_state, lx::panel::item_refresh>;
using tasks_reducer = lx::ui::reducer_node<lx::panel::tasks_item_state, lx::panel::item_refresh>;
using clock_reducer = lx::ui::reducer_node<lx::panel::clock_item_state, lx::panel::item_refresh>;
using logout_reducer = lx::ui::reducer_node<lx::panel::logout_item_state, lx::panel::item_refresh>;
using capture_reducer =
    lx::ui::reducer_node<lx::panel::capture_item_state, lx::panel::item_refresh>;
using notice_reducer = lx::ui::reducer_node<lx::panel::notice_item_state, lx::panel::item_refresh>;
using bell_reducer = lx::ui::reducer_node<lx::panel::bell_item_state, lx::panel::item_refresh>;
using tray_reducer = lx::ui::reducer_node<lx::panel::tray_item_state, lx::panel::item_refresh>;

template <typename State>
void item_refresh_state(State& s, const lx::panel::item_refresh& a) {
    s.rev = a.rev;
}

lx::ui::child build_apps(const lx::panel::apps_item_state&, apps_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::apps, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.apps_w <= 0)
        return nullptr;
    const lx::ui::child text[1] = {strip_text(
        "Apps", (l.apps_flags & lx::panel::apps_open) ? k_text_focused : k_text, false, 0x7011u)};
    return strip_button(cell_box(l.cell_y, l.apps_x, l.apps_w, l.cell_h)
                            .flex_row()
                            .items_center()
                            .pl(lx::layout::px(8.f))
                            .overflow_hidden(),
                        (l.apps_flags & lx::panel::apps_open) ? lx::ui::tok::element_selected
                                                              : lx::ui::tok::none,
                        text, &strip, 0x7001u);
}

lx::ui::child build_workspaces(const lx::panel::workspaces_item_state&, ws_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::workspaces, host);
    const lx::panel::panel_layout& l = strip.committed();
    const lx::panel::panel_ws_input& in = strip.ws_input();
    if (l.ws_count == 0)
        return nullptr;
    lx::ui::child kids[lx::panel::k_max_ws_cells];
    unsigned n = 0;
    for (unsigned i = 0; i < l.ws_count; ++i) {
        const lx::panel::panel_ws_cell& c = l.ws[i];
        const char* name = i < in.count ? in.items[i].name : "";
        const lx::ui::tok rest =
            (c.flags & lx::panel::ws_cell_active)   ? lx::ui::tok::element_selected
            : (c.flags & lx::panel::ws_cell_urgent) ? lx::ui::tok::warning_background
                                                    : lx::ui::tok::none;
        lx::ui::child parts[2];
        unsigned k = 0;
        parts[k++] =
            strip_text(name, (c.flags & lx::panel::ws_cell_active) ? k_text_focused : k_text, false,
                       0x7100u + i);
        if (c.flags & lx::panel::ws_cell_occupied) {
            parts[k++] = strip_box(
                lx::ui::style{}.flex_none().w(lx::layout::px(4.f)).h(lx::layout::px(4.f)),
                (c.flags & lx::panel::ws_cell_active) ? lx::ui::tok::text : lx::ui::tok::text_muted,
                lx::ui::radius::full, {});
        }
        kids[n++] = strip_button(cell_box(l.cell_y, c.x, c.w, l.cell_h)
                                     .flex_col()
                                     .items_center()
                                     .justify_center()
                                     .overflow_hidden(),
                                 rest, {parts, k}, &strip, 0x7100'0000u + i);
    }
    return strip_group({kids, n}, 0x7102u);
}

lx::ui::child build_tasks(const lx::panel::tasks_item_state&, tasks_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::tasks, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.notice_w > 0 || l.count == 0)
        return nullptr; // the notice item shows in the entries' place
    lx::ui::child kids[lx::panel::k_max_panel_cells + 1];
    unsigned n = 0;
    const float scale = strip.surface_scale();
    const int icon_px = static_cast<int>(std::lround(lx::panel::k_panel_icon * scale));
    for (unsigned i = 0; i < l.count; ++i) {
        const lx::panel::panel_cell& c = l.cells[i];
        const char* label = strip.task_label(c.index);
        lx::ui::child parts[2];
        unsigned k = 0;
        const bool with_icon = c.w >= lx::panel::k_entry_min_width + lx::panel::k_panel_icon;
        if (with_icon) {
            const std::uint32_t* pixels = strip.task_icon_pixels(c.index, icon_px);
            lx::gfx::atlas_tile_id tile = strip.icon_tile_of(c.index, c.icon_rev, pixels, icon_px);
            if (tile.valid()) {
                parts[k++] = lx::ui::image(strip.surface_atlas(), tile, {icon_px, icon_px},
                                           0x7300'0000u + i);
            } else {
                // No icon: a letter tile, the first letter of the app.
                const char* letter = strip.task_letter(i, label);
                const lx::ui::child glyph =
                    strip_text(letter[0] ? letter : "?", k_text_focused, true, 0x7301'0000u + i);
                parts[k++] =
                    strip_box(lx::ui::style{}
                                  .flex_none()
                                  .w(lx::layout::px(16.f))
                                  .h(lx::layout::px(16.f))
                                  .flex_row()
                                  .items_center()
                                  .justify_center(),
                              lx::ui::tok::element_disabled, lx::ui::radius::sm, {&glyph, 1u});
            }
        }
        const lx::ui::tok label_color =
            (c.flags & (lx::panel::cell_not_responding | lx::panel::cell_minimized)) ? k_text_more
            : (c.flags & lx::panel::cell_focused) ? k_text_focused
                                                  : k_text;
        parts[k++] = strip_text(label, label_color, false, 0x7302'0000u + i);
        lx::ui::style box = cell_box(l.cell_y, c.x, c.w, l.cell_h)
                                .flex_row()
                                .items_center()
                                .gap(lx::layout::px(6.f))
                                .overflow_hidden();
        box.pl(lx::layout::px(with_icon ? 6.f : 8.f));
        kids[n++] =
            strip_button(box,
                         (c.flags & lx::panel::cell_focused)     ? lx::ui::tok::element_selected
                         : (c.flags & lx::panel::cell_attention) ? lx::ui::tok::warning_background
                                                                 : lx::ui::tok::none,
                         {parts, k}, &strip, 0x7300'0000u + i);
    }
    if (l.hidden) {
        char* const more = strip.more_text();
        *std::format_to_n(more, 15, "+{}", l.hidden).out = '\0';
        const lx::ui::child text = strip_text(more, k_text_more, false, 0x7400u);
        kids[n++] =
            lx::ui::styled(cell_box(l.cell_y, l.more_x, lx::panel::k_panel_more_width, l.cell_h)
                               .flex_row()
                               .items_center()
                               .pl(lx::layout::px(4.f))
                               .overflow_hidden(),
                           text);
    }
    return strip_group({kids, n}, 0x7303u);
}

lx::ui::child build_clock(const lx::panel::clock_item_state&, clock_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::clock, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.clock_w <= 0)
        return nullptr;
    const lx::ui::child text[1] = {
        strip_text(strip.clock_text_storage(),
                   l.clock_flags & lx::panel::bell_flag_pressed ? k_text_focused
                   : l.clock_flags & lx::panel::bell_flag_hover ? k_text_focused
                                                                : k_text,
                   false, 0x7700u)};
    return strip_button(cell_box(l.cell_y, l.clock_x, l.clock_w, l.cell_h)
                            .flex_row()
                            .items_center()
                            .justify_center(),
                        lx::ui::tok::none, {text, 1u}, &strip, 0x7701u);
}

lx::ui::child build_logout(const lx::panel::logout_item_state&, logout_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::logout, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.logout_w <= 0)
        return nullptr;
    const lx::ui::child icon[1] = {
        lx::ui::icon_view(lx::ui::icon::log_out, 16.f, lx::ui::tok::icon)};
    return strip_button(cell_box(l.cell_y, l.logout_x, l.logout_w, l.cell_h)
                            .flex_row()
                            .items_center()
                            .justify_center(),
                        lx::ui::tok::none, icon, &strip, 0x7801u);
}

lx::ui::child build_capture(const lx::panel::capture_item_state&, capture_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::capture, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.capture_w <= 0)
        return nullptr;
    const lx::ui::child dot =
        strip_box(lx::ui::style{}.flex_none().w(lx::layout::px(10.f)).h(lx::layout::px(10.f)),
                  lx::ui::tok::error, lx::ui::radius::full, {});
    return lx::ui::styled(cell_box(l.cell_y, l.capture_x, l.capture_w, l.cell_h)
                              .flex_row()
                              .items_center()
                              .justify_center(),
                          dot);
}

lx::ui::child build_notice(const lx::panel::notice_item_state&, notice_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::notice, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.notice_w <= 0)
        return nullptr;
    const lx::ui::child text[1] = {
        strip_text(strip.notice_storage(), k_text_warning, false, 0x7200u)};
    return strip_button(cell_box(l.cell_y, l.notice_x, l.notice_w, l.cell_h)
                            .flex_row()
                            .items_center()
                            .pl(lx::layout::px(8.f))
                            .overflow_hidden(),
                        lx::ui::tok::none, text, &strip, 0x7201u);
}

lx::ui::child build_bell(const lx::panel::bell_item_state&, bell_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::bell, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.bell_w <= 0)
        return nullptr;
    // The notification indicator (N.4): a bell — crossed out under do-not-disturb — and
    // the unread count beside it, as the in-shell one drew.
    const bool dnd = (l.bell_flags & lx::panel::bell_flag_dnd) != 0;
    lx::ui::child parts[2];
    unsigned k = 0;
    const lx::ui::child bell[1] = {
        lx::ui::icon_view(dnd ? lx::ui::icon::bell_off : lx::ui::icon::bell, 16.f,
                          dnd ? lx::ui::tok::icon_muted : lx::ui::tok::icon)};
    parts[k++] = lx::ui::styled(lx::ui::style{}.flex_none().flex_row().items_center(), bell[0]);
    if (l.bell_unread > 0) {
        char* const count = strip.bell_count_text();
        *std::format_to_n(count, 7, "{}", l.bell_unread > 999 ? 999u : l.bell_unread).out = '\0';
        const lx::ui::child label = strip_text(count, k_text_focused, true, 0x7600u);
        parts[k++] = strip_box(lx::ui::style{}
                                   .flex_none()
                                   .h(lx::layout::px(16.f))
                                   .flex_row()
                                   .items_center()
                                   .px(lx::layout::px(6.f))
                                   .overflow_hidden(),
                               lx::ui::tok::element_selected, lx::ui::radius::full, {&label, 1u});
    }
    return strip_button(cell_box(l.cell_y, l.bell_x, l.bell_w, l.cell_h)
                            .flex_row()
                            .items_center()
                            .pl(lx::layout::px(6.f))
                            .gap(lx::layout::px(4.f))
                            .overflow_hidden(),
                        lx::ui::tok::none, {parts, k}, &strip, 0x7601u);
}

lx::ui::child build_tray(const lx::panel::tray_item_state&, tray_reducer& host) {
    auto& strip = *lx::panel::describing_strip();
    strip.registry().remember(lx::panel::item_id::tray, host);
    const lx::panel::panel_layout& l = strip.committed();
    if (l.tray_count == 0)
        return nullptr;
    // The tray: one cell per StatusNotifierItem, its icon or a letter tile — as the
    // in-shell strip drew (the tiles' key space is the tray's own, 0x7500…).
    const float scale = strip.surface_scale();
    const int icon_px = static_cast<int>(std::lround(lx::panel::k_tray_icon * scale));
    lx::ui::child kids[lx::panel::k_max_tray_cells];
    unsigned n = 0;
    for (unsigned i = 0; i < l.tray_count; ++i) {
        const lx::panel::panel_tray_cell& c = l.tray[i];
        lx::ui::child parts[1];
        unsigned k = 0;
        const std::uint32_t* pixels = strip.tray_icon_pixels(c.key, icon_px);
        lx::gfx::atlas_tile_id tile = strip.tray_tile_of(c.key, c.rev, pixels, icon_px);
        if (tile.valid()) {
            parts[k++] =
                lx::ui::image(strip.surface_atlas(), tile, {icon_px, icon_px}, 0x7500'0000u + i);
        } else {
            char* const letter = strip.tray_letter_text(i);
            letter[0] = strip.tray_letter_of(c.key);
            letter[1] = '\0';
            if (letter[0] >= 'a' && letter[0] <= 'z')
                letter[0] = static_cast<char>(letter[0] - 32);
            const lx::ui::child glyph =
                strip_text(letter[0] ? letter : "?", k_text_focused, true, 0x7501'0000u + i);
            parts[k++] = strip_box(lx::ui::style{}
                                       .flex_none()
                                       .w(lx::layout::px(16.f))
                                       .h(lx::layout::px(16.f))
                                       .flex_row()
                                       .items_center()
                                       .justify_center(),
                                   lx::ui::tok::element_disabled, lx::ui::radius::sm, {&glyph, 1u});
        }
        kids[n++] = strip_button(
            cell_box(l.cell_y, c.x, c.w, l.cell_h).flex_row().items_center().justify_center(),
            lx::ui::tok::none, {parts, k}, &strip, 0x7500'0000u + i);
    }
    return strip_group({kids, n}, 0x7503u);
}

} // namespace

lx::panel::panel_strip* lx::panel::describing_strip() {
    return strip_of_active_context();
}

lx::ui::child lx::panel::strip_describe(lx::ui::build_context&) {
    panel_strip* p = strip_of_active_context();
    return p ? p->build_ui() : nullptr;
}

// ── the bell's history menu (N4 as amended — the panel's) ────────────────────

int lx::panel::history_menu_actions::add(unsigned note_id, bool open) {
    if (count_ >= k_history_menu_actions)
        return -1; // §3.5's overflow: reject — unreachable below, the menu's rows are
                   // capped before the table fills
    rows_[count_] = {note_id, open};
    return static_cast<int>(count_++);
}

const lx::panel::history_menu_action* lx::panel::history_menu_actions::get(int id) const {
    if (id < 0 || static_cast<unsigned>(id) >= count_)
        return nullptr;
    return &rows_[static_cast<unsigned>(id)];
}

std::vector<lx::shell::menu_entry>
lx::panel::build_history_menu(const lx::shell::shell_notify_state& st,
                              const lx::shell::shell_notify_entry* rows, unsigned n,
                              history_menu_actions& actions) {
    std::vector<lx::shell::menu_entry> items;
    actions.reset();
    lx::shell::menu_entry dnd{};
    dnd.label = "_Do not disturb";
    dnd.id = k_menu_id_dnd;
    dnd.toggle_kind = lx::shell::menu_entry::toggle::check;
    // The wire's dnd is the effective one (manual, or capturing and configured to); the
    // shell's SetDnd persists the manual bit — the menu's check reads what the bell drew.
    dnd.toggled = st.dnd;
    items.push_back(std::move(dnd));
    lx::shell::menu_entry clear{};
    clear.label = "_Clear all";
    clear.id = k_menu_id_clear;
    clear.enabled = n > 0;
    items.push_back(std::move(clear));
    lx::shell::menu_entry sep{};
    sep.separator = true;
    items.push_back(std::move(sep));
    if (n == 0) {
        lx::shell::menu_entry none{};
        none.label = "No notifications";
        none.header = true;
        items.push_back(std::move(none));
        return items;
    }
    // The rows, newest first (the wire's order), at most the menu's fixed cap of 24
    // (§3.5): the wire holds the newest 50 already, so the rows cut here are the oldest
    // — the model's own overflow rule, one level further.
    for (unsigned i = 0; i < n && items.size() - 3 < k_history_menu_rows; ++i) {
        const lx::shell::shell_notify_entry& row = rows[i];
        // When it came: the row's unix seconds → the menu's clock ("HH:MM").
        const std::time_t at = static_cast<std::time_t>(row.at);
        std::tm tm{};
        localtime_r(&at, &tm);
        char when[8];
        *std::format_to_n(when, sizeof(when) - 1, "{:02}:{:02}", tm.tm_hour, tm.tm_min).out = '\0';
        std::string label = std::string{when} + "  ";
        if (row.application[0])
            label += std::string{row.application} + ": ";
        label += row.summary;
        lx::shell::menu_entry entry{};
        entry.label = std::move(label);
        if (row.has_actions) {
            // An action is invokable: a submenu with "Open" (the "default" key — §5.2's
            // wire carries whether one could be invoked now, not the keys) and "Remove"
            // (Forget). The submenu's parent row is never activated.
            entry.submenu = true;
            entry.id = k_menu_id_submenu;
            lx::shell::menu_entry open{};
            open.label = "Open";
            open.id = actions.add(row.id, true);
            entry.children.push_back(std::move(open));
            lx::shell::menu_entry rm{};
            rm.label = "Remove";
            rm.id = actions.add(row.id, false);
            entry.children.push_back(std::move(rm));
        } else {
            // A click removes it from the history (Forget), as the shell's menu did.
            entry.id = actions.add(row.id, false);
        }
        items.push_back(std::move(entry));
    }
    return items;
}

// ── the frame snapshot the item builds read ──────────────────────────────────

const char* lx::panel::panel_strip::task_label(unsigned slot) const {
    if (!src_.toplevels)
        return "";
    const toplevel_record* r = src_.toplevels->record(slot);
    if (!r)
        return "untitled";
    return r->title[0] ? r->title : (r->app_id[0] ? r->app_id : "untitled");
}

const char* lx::panel::panel_strip::task_letter(unsigned cell, const char* label) {
    char* const letter = task_letters_[cell % k_max_panel_cells];
    const char* src = label && label[0] ? label : "?";
    if (const char* dot = std::strrchr(src, '.'); dot && dot[1])
        src = dot + 1;
    letter[0] = src[0] >= 'a' && src[0] <= 'z' ? static_cast<char>(src[0] - 32) : src[0];
    letter[1] = '\0';
    return letter;
}

const std::uint32_t* lx::panel::panel_strip::task_icon_pixels(unsigned slot, int px) {
    if (!src_.task_icon)
        return nullptr;
    return src_.task_icon(slot, px, src_.user);
}

const std::uint32_t* lx::panel::panel_strip::tray_icon_pixels(unsigned key, int px) {
    if (!src_.tray_icon)
        return nullptr;
    return src_.tray_icon(key, px, src_.user);
}

char lx::panel::panel_strip::tray_letter_of(unsigned key) {
    if (!src_.tray_letter)
        return '?';
    return src_.tray_letter(key, src_.user);
}

lx::gfx::atlas_tile_id lx::panel::panel_strip::tray_tile_of(unsigned key, unsigned rev,
                                                            const std::uint32_t* pixels, int px) {
    if (!pixels || px <= 0 || !surface_.valid())
        return {};
    icon_slot& s = tray_tiles_[key % std::size(tray_tiles_)];
    lx::gfx::atlas_tile place{};
    if (s.index == key && s.rev == rev && s.px == px && s.tile.valid() &&
        surface_.atlas().lookup(s.tile, place))
        return s.tile;
    // The pixels are premultiplied ARGB (0xAARRGGBB); the atlas wants premultiplied RGBA.
    std::uint8_t rgba[64 * 64 * 4];
    if (static_cast<unsigned>(px) > 64)
        return {};
    for (int i = 0; i < px * px; ++i) {
        const std::uint32_t v = pixels[i];
        rgba[i * 4 + 0] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
        rgba[i * 4 + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
        rgba[i * 4 + 2] = static_cast<std::uint8_t>(v & 0xFF);
        rgba[i * 4 + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
    }
    auto made = surface_.atlas().insert(
        lx::gfx::atlas_format::rgba8, static_cast<unsigned>(px), static_cast<unsigned>(px),
        std::span<const std::uint8_t>{rgba, sizeof(rgba)}, static_cast<unsigned>(px * 4));
    if (!made) {
        log_strip.warn("icon tile insert failed: {}", made.error().message);
        return {};
    }
    s.index = key;
    s.rev = rev;
    s.px = px;
    s.tile = made.value();
    return s.tile;
}

void lx::panel::panel_strip::tray_changed() {
    dirty_ = true;
    poke_tick();
}

// ── input forwarding (the context's seat router → the state machine) ─────────

void lx::panel::panel_strip::cell_notify(void* user) {
    auto& p = *static_cast<panel_strip*>(user);
    if (!p.ui_ || !p.surface_.valid())
        return;
    if (p.surface_.input().pointer_inside()) {
        const lx::point2i at = p.surface_.root().pointer().position();
        p.pointer_motion(static_cast<double>(at.x), static_cast<double>(at.y));
    } else {
        p.pointer_leave();
    }
}

void lx::panel::panel_strip::cell_event(void* user, const lx::ui::pointer_event& e) {
    auto& p = *static_cast<panel_strip*>(user);
    if (!p.ui_)
        return;
    const unsigned serial = p.ui_->last_press_serial();
    switch (e.kind) {
    case lx::ui::pointer_kind::press:
        p.pointer_button(button_code(e.button), true, serial);
        break;
    case lx::ui::pointer_kind::release:
        p.pointer_button(button_code(e.button), false, 0);
        break;
    case lx::ui::pointer_kind::secondary:
        p.pointer_button(k_btn_right, true, serial);
        break;
    case lx::ui::pointer_kind::middle:
        p.pointer_button(k_btn_middle, true, serial);
        break;
    case lx::ui::pointer_kind::wheel:
        // Discrete steps, positive down, as the state machine has always taken them.
        p.pointer_scroll(e.dy > 0.f ? 1 : -1);
        break;
    default:
        break;
    }
}

bool lx::panel::panel_strip::root_mouse(void* user, const lx::ui::mouse_event& e) {
    auto& p = *static_cast<panel_strip*>(user);
    if (!p.ui_)
        return false;
    const unsigned serial = p.ui_->last_press_serial();
    p.pointer_button(button_code(e.button), e.pressed, serial);
    return true;
}

void lx::panel::panel_strip::pointer_enter(double x, double y) {
    if (x >= 0.0 && src_.pointer_entered)
        src_.pointer_entered(src_.user);
    pointer_motion(x, y);
}

void lx::panel::panel_strip::pointer_leave() {
    pressed_ = ~0u;
    logout_pressed_ = false;
    logout_pressed_serial_ = 0;
    apps_pressed_ = false;
    notice_pressed_ = false;
    ws_pressed_ = -1;
    bell_pressed_ = false;
    bell_pressed_button_ = 0;
    bell_pressed_serial_ = 0;
    tray_pressed_ = 0;
    tray_pressed_button_ = 0;
    tray_pressed_serial_ = 0;
    // The clock's hover and press are the strip's to repaint (its build reads them);
    // every other cell's leave states are the engine's (its own pointer_leave damages
    // what it un-hovers), so they reset without waking the process.
    if (clock_hovered_ || clock_pressed_) {
        dirty_ = true;
        poke_tick();
    }
    clock_hovered_ = false;
    clock_pressed_ = false;
    clock_pressed_serial_ = 0;
    pointer_motion(-1.0, -1.0);
}

void lx::panel::panel_strip::pointer_motion(double x, double y) {
    pointer_x_ = x;
    pointer_y_ = y;
    // Hover is judged against what is on screen; the CELLS' hover painting is the
    // engine's — the cells are interactive nodes, and their state changes damage their
    // ink bounds and answer on the surface's own frame. Click and scroll semantics
    // hit-test committed_ directly from pointer_x_/pointer_y_, so motion wakes the
    // process only when a transition changes something its builds render: the clock's
    // text colour.
    const bool on_clock = committed_.clock_w > 0 && x >= committed_.clock_x &&
                          x < committed_.clock_x + committed_.clock_w && y >= committed_.cell_y &&
                          y < committed_.cell_y + committed_.cell_h;
    if (on_clock != clock_hovered_) {
        clock_hovered_ = on_clock;
        dirty_ = true;
        poke_tick();
    }
    // The tray: the process hears which item the pointer is on (its tooltip timer); the
    // cell's own hover painting is the engine's.
    {
        const int on_tray = panel_hit_tray(committed_, x, y);
        const unsigned key = on_tray >= 0 ? committed_.tray[on_tray].key : 0u;
        if (key != tray_hovered_) {
            tray_hovered_ = key;
            if (src_.tray_hover) {
                const lx::rect2i cell =
                    on_tray >= 0 ? lx::rect2i{committed_.tray[on_tray].x, committed_.cell_y,
                                              committed_.tray[on_tray].w, committed_.cell_h}
                                 : lx::rect2i{};
                src_.tray_hover(key, cell, src_.user);
            }
        }
    }
}

void lx::panel::panel_strip::pointer_scroll(int steps) {
    if (steps == 0)
        return;
    // Over the tray the wheel is the item's Scroll (the process translates to KDE's units).
    if (const int t = panel_hit_tray(committed_, pointer_x_, pointer_y_);
        t >= 0 && src_.tray_scroll) {
        src_.tray_scroll(committed_.tray[t].key, steps, src_.user);
        return;
    }
    if (panel_hit_workspace(committed_, pointer_x_, pointer_y_) < 0 || !src_.scroll_workspaces)
        return;
    src_.scroll_workspaces(steps > 0 ? 1 : -1, src_.user);
}

void lx::panel::panel_strip::pointer_button(unsigned button, bool down, unsigned serial) {
    const double px = pointer_x_, py = pointer_y_;
    // The tray takes every button: press and release on the same cell is a click, handed
    // to the process with the press's serial (the activation token's press, §3.4). The
    // cells' pressed painting is the engine's; the dirty+poke on every press and release
    // below is the click's wake, not the paint: the strip's own damage keeps the
    // surface's frame-callback chain primed, and the click's async consequences (this
    // click's redraw, an activation's) time against the compositor's flip cadence. The
    // app-smoke E2 A/B pinned it: without the wake the focused-highlight redraw starved
    // behind that cadence — base drew at once, the scoped tree seconds late.
    {
        const int on_tray = panel_hit_tray(committed_, px, py);
        if (down && on_tray >= 0) {
            tray_pressed_ = committed_.tray[on_tray].key;
            tray_pressed_button_ = button;
            tray_pressed_serial_ = serial;
            dirty_ = true;
            poke_tick();
            return;
        }
        if (!down && tray_pressed_) {
            const unsigned key = tray_pressed_;
            tray_pressed_ = 0;
            dirty_ = true;
            poke_tick();
            if (button == tray_pressed_button_ && on_tray >= 0 &&
                committed_.tray[on_tray].key == key && src_.tray_click) {
                const lx::rect2i cell{committed_.tray[on_tray].x, committed_.cell_y,
                                      committed_.tray[on_tray].w, committed_.cell_h};
                src_.tray_click(cell, tray_pressed_serial_, button, key, src_.user);
            }
            tray_pressed_button_ = 0;
            tray_pressed_serial_ = 0;
            return;
        }
    }
    // The clock: press and release on it opens the calendar (its cell is the anchor).
    // Its build renders the pressed flag (the text colour), so both transitions dirty —
    // and poke: a bare press is no loop event of its own.
    {
        const bool on_clock = committed_.clock_w > 0 && px >= committed_.clock_x &&
                              px < committed_.clock_x + committed_.clock_w &&
                              py >= committed_.cell_y && py < committed_.cell_y + committed_.cell_h;
        if (down && on_clock && src_.clock_popup) {
            clock_pressed_ = true;
            clock_pressed_serial_ = serial;
            dirty_ = true;
            poke_tick();
            return;
        }
        if (!down && clock_pressed_) {
            clock_pressed_ = false;
            dirty_ = true;
            poke_tick();
            if (on_clock && src_.clock_popup) {
                const lx::rect2i cell{committed_.clock_x, committed_.cell_y, committed_.clock_w,
                                      committed_.cell_h};
                src_.clock_popup(cell, clock_pressed_serial_, src_.user);
            }
            return;
        }
    }
    // The bell: press and release on it — a middle click toggles do-not-disturb (KDE's
    // gesture, ADR-011 N4), any other click the history menu; the source carries the
    // button and the click's serial (§3.4: the token's press is the menu row's).
    {
        const bool on_bell = panel_hit_bell(committed_, px, py);
        if (down && on_bell) {
            bell_pressed_ = true;
            bell_pressed_button_ = button;
            bell_pressed_serial_ = serial;
            dirty_ = true;
            poke_tick();
            return;
        }
        if (!down && bell_pressed_) {
            bell_pressed_ = false;
            dirty_ = true;
            poke_tick();
            if (on_bell && button == bell_pressed_button_ && src_.bell_click) {
                const lx::rect2i cell{committed_.bell_x, committed_.cell_y, committed_.bell_w,
                                      committed_.cell_h};
                src_.bell_click(cell, bell_pressed_serial_, button, src_.user);
            }
            bell_pressed_button_ = 0;
            bell_pressed_serial_ = 0;
            return;
        }
    }
    if (button != k_btn_left)
        return;
    const bool on_logout = panel_hit_logout(committed_, px, py);
    if (down && on_logout) {
        logout_pressed_ = true;
        logout_pressed_serial_ = serial;
        dirty_ = true;
        poke_tick();
        return;
    }
    if (!down && logout_pressed_) {
        logout_pressed_ = false;
        dirty_ = true;
        poke_tick();
        if (on_logout && action_fn_)
            action_fn_(strip_action::logout, 0, action_user_);
        logout_pressed_serial_ = 0;
        return;
    }
    // Apps: press and release on the button toggles the launcher.
    const bool on_apps = panel_hit_apps(committed_, px, py);
    if (down && on_apps) {
        apps_pressed_ = true;
        dirty_ = true;
        poke_tick();
        return;
    }
    if (!down && apps_pressed_) {
        apps_pressed_ = false;
        dirty_ = true;
        poke_tick();
        if (on_apps && action_fn_)
            action_fn_(strip_action::apps, 0, action_user_);
        return;
    }
    // A workspace cell: press and release on the same cell shows that workspace.
    const int on_ws = panel_hit_workspace(committed_, px, py);
    if (down && on_ws >= 0) {
        ws_pressed_ = on_ws;
        dirty_ = true;
        poke_tick();
        return;
    }
    if (!down && ws_pressed_ >= 0) {
        const int was = ws_pressed_;
        ws_pressed_ = -1;
        dirty_ = true;
        poke_tick();
        if (on_ws == was && action_fn_ && static_cast<unsigned>(was) < ws_input_.count)
            action_fn_(strip_action::workspace, ws_input_.items[was].id, action_user_);
        return;
    }
    // The notice: a click dismisses it.
    const bool on_notice = panel_hit_notice(committed_, px, py);
    if (down && on_notice) {
        notice_pressed_ = true;
        dirty_ = true;
        poke_tick();
        return;
    }
    if (!down && notice_pressed_) {
        notice_pressed_ = false;
        dirty_ = true;
        poke_tick();
        if (on_notice)
            set_notice(nullptr);
        return;
    }
    const int hit = panel_hit(committed_, px, py);
    const unsigned under = hit >= 0 ? committed_.cells[hit].index : ~0u;
    if (down) {
        pressed_ = under;
        dirty_ = true;
        poke_tick();
        return;
    }
    const unsigned pressed = pressed_;
    pressed_ = ~0u;
    dirty_ = true;
    poke_tick();
    if (pressed == ~0u || pressed != under || !src_.toplevels)
        return;
    if (log_strip.enabled(lx::trace::level::debug)) {
        const toplevel_record* r = src_.toplevels->record(pressed);
        log_strip.debug("click idx={} slot={} title=\"{}\"", hit, pressed, r ? r->title : "");
    }
    if (action_fn_)
        action_fn_(strip_action::task, static_cast<int>(pressed), action_user_);
    // The process asks the compositor to raise and activate (the wlr activate path
    // unminimizes and switches workspace too).
}

// ── the strip proper ─────────────────────────────────────────────────────────

lx::result<void> lx::panel::panel_strip::create(lx::ui::host::context& ui, item_registry& items,
                                                strip_items want, sources src, action_fn fn,
                                                void* user, unsigned output_slot,
                                                void* background_effect) {
    if (!ui.started())
        return lx::invalid_argument("panel_strip: the lx.ui.host context is not started");
    ui_ = &ui;
    items_ = &items;
    want_ = want;
    src_ = src;
    action_fn_ = fn;
    action_user_ = user;
    // Translucent over a blur of what is behind it, else opaque: the buffers are picked
    // here and stay for the surface's life.
    const bool blur = background_effect != nullptr;
    lx::ui::host::surface_options so{};
    so.describe = &strip_describe;
    so.size = {0, k_panel_height};
    so.opaque = !blur;
    blurred_ = blur;
    so.frame_records = false;
    if (auto made = surface_.create(*ui_, so); !made) {
        log_strip.error(made.get_error());
        return made.get_error();
    }
    lx::ui::host::layer_role_options lo{};
    lo.layer.output_slot = output_slot;
    lo.layer.level = lx::wayland::layer::top;
    lo.layer.name_space = "lumen-panel";
    lo.size = {0, k_panel_height};
    lo.anchor = lx::wayland::anchor_top | lx::wayland::anchor_left | lx::wayland::anchor_right;
    lo.exclusive_zone = k_panel_height;
    if (auto made = role_.create(surface_, lo); !made) {
        log_strip.error(made.get_error());
        surface_.destroy();
        return made.get_error();
    }
    role_.set_closed_handler(
        [](void* user) {
            auto& p = *static_cast<panel_strip*>(user);
            p.closed_ = true;
            log_strip.warn("layer surface closed by the compositor");
        },
        this);
#ifdef LUMEN_PANEL_BACKGROUND_EFFECT
    if (blur) {
        // Translucent over a blur of everything behind it: no opaque region, the whole
        // surface the blur region (the compositor clips it).
        auto* effect = ext_background_effect_manager_v1_get_background_effect(
            static_cast<ext_background_effect_manager_v1*>(background_effect),
            static_cast<wl_surface*>(surface_.wl().native()));
        if (auto* region = wl_compositor_create_region(static_cast<wl_compositor*>(
                ui.display().native_global(lx::wayland::global_kind::compositor)))) {
            wl_region_add(region, 0, 0, 1 << 30, 1 << 30);
            ext_background_effect_surface_v1_set_blur_region(effect, region);
            wl_region_destroy(region);
        }
        effect_ = effect;
    }
#endif
    if (auto shown = surface_.show(); !shown) {
        log_strip.error(shown.get_error());
        role_.destroy();
        surface_.destroy();
        return shown.get_error();
    }
    // Join the describer's table (one slot per strip; destroyed before the surface is).
    for (panel_strip*& s : strips)
        if (s == nullptr) {
            s = this;
            break;
        }
    dirty_ = true;
    return {};
}

void lx::panel::panel_strip::attach_headless_for_test(const lx::ui::ui_context& ui,
                                                      item_registry& items, strip_items want,
                                                      sources src, int width) {
    destroy();
    test_ui_ = &ui;
    test_width_ = width;
    items_ = &items;
    want_ = want;
    src_ = src;
    for (panel_strip*& s : strips)
        if (s == nullptr) {
            s = this;
            break;
        }
    relayout();
}

void lx::panel::panel_strip::destroy() {
    for (panel_strip*& s : strips)
        if (s == this)
            s = nullptr;
#ifdef LUMEN_PANEL_BACKGROUND_EFFECT
    if (effect_)
        ext_background_effect_surface_v1_destroy(
            static_cast<ext_background_effect_surface_v1*>(effect_));
#endif
    effect_ = nullptr;
    blurred_ = false;
    role_.destroy();
    surface_.destroy();
    ui_ = nullptr;
    test_ui_ = nullptr;
    test_width_ = 0;
    test_frame_ = nullptr;
    line_owed_ = false;
    line_owed_frames_ = 0;
    items_ = nullptr;
}

lx::panel::panel_strip::~panel_strip() {
    destroy();
}

void lx::panel::panel_strip::set_items(strip_items want) {
    if (want.apps == want_.apps && want.workspaces == want_.workspaces &&
        want.tasks == want_.tasks && want.clock == want_.clock && want.logout == want_.logout &&
        want.bell == want_.bell)
        return;
    want_ = want;
    dirty_ = true;
}

void lx::panel::panel_strip::bell_changed() {
    dirty_ = true;
}

void lx::panel::panel_strip::set_apps(bool shown, bool open) {
    if (shown == apps_shown_ && open == apps_open_)
        return;
    apps_shown_ = shown;
    apps_open_ = open;
    dirty_ = true;
}

void lx::panel::panel_strip::set_notice(const char* text) {
    const char* t = text ? text : "";
    if (std::strcmp(t, notice_) == 0)
        return;
    *std::format_to_n(notice_, sizeof(notice_) - 1, "{}", t).out = '\0';
    ++notice_rev_;
    dirty_ = true;
}

void lx::panel::panel_strip::set_capturing(bool on) {
    if (on == capturing_)
        return;
    capturing_ = on;
    dirty_ = true;
}

bool lx::panel::panel_strip::frame_due() const {
    return ui_ && surface_.valid() && surface_.frame_due();
}

void lx::panel::panel_strip::table_changed(unsigned changes) {
    if (!changes)
        return;
    dirty_ = true;
    // The entry under a still pointer may be a different one now.
    if (changes & table_list)
        pointer_motion(pointer_x_, pointer_y_);
    // A press on an entry that went away is no press.
    if (pressed_ != ~0u && src_.toplevels && !src_.toplevels->record(pressed_))
        pressed_ = ~0u;
}

void lx::panel::panel_strip::clock_changed() {
    dirty_ = true;
}

void lx::panel::panel_strip::workspaces_changed() {
    dirty_ = true;
}

void lx::panel::panel_strip::theme_changed() {
    dirty_ = true;
    // Every item's build resolves its colours from the active theme: all nine re-render.
    for (unsigned& rev : item_rev_)
        ++rev;
    request_repaint();
}

void lx::panel::panel_strip::key_popup(bool opened) {
    if (opened)
        popups_.opened();
    else
        popups_.closed();
    if (!role_.valid())
        return;
    // on_demand is layer-shell v4's; below it the popup takes the pointer only.
    if (!role_.set_keyboard_interactivity(popups_.any()
                                              ? lx::wayland::keyboard_interactivity::on_demand
                                              : lx::wayland::keyboard_interactivity::none))
        return;
    surface_.commit_state();
}

unsigned lx::panel::panel_strip::fill_task_order() {
    task_count_ = 0;
    if (!src_.toplevels || !want_.tasks)
        return 0;
    unsigned order[k_max_toplevels];
    const unsigned n = src_.toplevels->ordered(order, k_max_toplevels);
    for (unsigned i = 0; i < n && task_count_ < k_max_panel_cells; ++i)
        if (!src_.task_listed || src_.task_listed(order[i], src_.user))
            task_order_[task_count_++] = order[i];
    return task_count_;
}

void lx::panel::panel_strip::relayout() {
    ws_input_.count = 0;
    if (src_.fill_workspaces)
        src_.fill_workspaces(ws_input_, src_.user);
    ws_input_.pressed = ws_pressed_;
    panel_clock clock{};
    if (src_.fill_clock)
        src_.fill_clock(clock, src_.user);
    clock.flags |=
        (clock_hovered_ ? bell_flag_hover : 0u) | (clock_pressed_ ? bell_flag_pressed : 0u);
    // The width is the strip's: the text is laid out at this surface's scale. Shaping
    // runs once per text or scale change — a relayout whose clock text is unchanged
    // reuses the measured width instead of shaping again.
    if (clock.width <= 0 && clock.text[0]) {
        const float scale = surface_scale();
        if (std::strcmp(clock.text, clock_measured_) != 0 || clock_measured_scale_ != scale) {
            clock_width_measured_ = panel_text_width(clock.text, scale);
            *std::format_to_n(clock_measured_, sizeof(clock_measured_) - 1, "{}", clock.text).out =
                '\0';
            clock_measured_scale_ = scale;
        }
        clock.width = clock_width_measured_;
    }
    *std::format_to_n(clock_text_, sizeof(clock_text_) - 1, "{}", clock.text).out = '\0';
    task_view view{};
    panel_bell bell{};
    if (src_.fill_bell)
        src_.fill_bell(bell, src_.user);
    tray_input_.count = 0;
    if (want_.tray && src_.fill_tray)
        src_.fill_tray(tray_input_, src_.user);
    unsigned order[k_max_toplevels];
    if (want_.tasks) {
        const unsigned n = fill_task_order();
        std::memcpy(order, task_order_, n * sizeof(unsigned));
        view.order = order;
        view.count = n;
        view.focused = src_.focused_slot ? src_.focused_slot(src_.user) : ~0u;
        view.label_rev = src_.toplevels ? src_.toplevels->label_revs() : nullptr;
        view.icon_rev = src_.toplevels ? src_.toplevels->icon_revs() : nullptr;
        view.flags = src_.task_flags;
        view.flags_user = src_.user;
        view.pressed = pressed_;
    }
    layout_panel(view, width(), k_panel_height, pointer_x_, pointer_y_, want_, next_,
                 panel_logout{true, logout_pressed_},
                 panel_apps{apps_shown_, apps_open_, apps_pressed_},
                 panel_notice{notice_[0] != '\0', notice_rev_}, capturing_, &ws_input_,
                 want_.tray ? &tray_input_ : nullptr, tray_pressed_, bell, bell_pressed_, clock);
    copy_layout(committed_, next_);
}

unsigned lx::panel::panel_strip::refresh_layout(lx::rect2i* out, unsigned cap) {
    relayout();
    // What this snapshot changes against the last frame: one rect per changed cell,
    // button or indicator — the whole strip when the arrangement moved (a size, a count,
    // any position or width) or the rects would not fit.
    const unsigned n = panel_diff(frame_, next_, out, cap);
    // Sticks until the frame that answers it is logged: a change seen while a frame
    // callback is outstanding belongs to that frame.
    arranged_ = arranged_ ||
                (next_.width > 0 && (frame_.width == 0 || (n == 1 && out[0].width == next_.width &&
                                                           out[0].height == next_.height)));
    copy_layout(frame_, next_);
    return n;
}

bool lx::panel::panel_strip::item_stale(const item_id id) const {
    // Exactly the slice the item's build renders: its cells' geometry and the facts the
    // build reads. The engine-painted hover and press states (cell_hover, cell_pressed,
    // their ws/logout/apps/bell/tray kin) are deliberately absent — the cells are
    // interactive nodes and the engine damages and paints their states itself; the
    // clock's hover and press ARE here (its build renders the text colour from them).
    const panel_layout& a = described_;
    const panel_layout& b = next_;
    switch (id) {
    case item_id::apps:
        return a.apps_w != b.apps_w || a.apps_x != b.apps_x ||
               (a.apps_flags & apps_open) != (b.apps_flags & apps_open);
    case item_id::workspaces:
        if (a.ws_count != b.ws_count)
            return true;
        for (unsigned i = 0; i < b.ws_count; ++i)
            if (a.ws[i].x != b.ws[i].x || a.ws[i].w != b.ws[i].w || a.ws[i].rev != b.ws[i].rev ||
                (a.ws[i].flags & (ws_cell_active | ws_cell_occupied | ws_cell_urgent)) !=
                    (b.ws[i].flags & (ws_cell_active | ws_cell_occupied | ws_cell_urgent)))
                return true;
        return false;
    case item_id::tasks: {
        if (a.count != b.count || a.hidden != b.hidden || a.more_x != b.more_x)
            return true;
        constexpr unsigned mask =
            cell_focused | cell_attention | cell_not_responding | cell_minimized;
        for (unsigned i = 0; i < b.count; ++i)
            if (a.cells[i].index != b.cells[i].index || a.cells[i].x != b.cells[i].x ||
                a.cells[i].w != b.cells[i].w || a.cells[i].label_rev != b.cells[i].label_rev ||
                a.cells[i].icon_rev != b.cells[i].icon_rev ||
                (a.cells[i].flags & mask) != (b.cells[i].flags & mask))
                return true;
        return false;
    }
    case item_id::clock:
        return a.clock_w != b.clock_w || a.clock_x != b.clock_x || a.clock_rev != b.clock_rev ||
               (a.clock_flags & (bell_flag_hover | bell_flag_pressed)) !=
                   (b.clock_flags & (bell_flag_hover | bell_flag_pressed)) ||
               std::strcmp(clock_text_, described_clock_text_) != 0;
    case item_id::logout:
        return a.logout_w != b.logout_w || a.logout_x != b.logout_x;
    case item_id::capture:
        return a.capture_w != b.capture_w || a.capture_x != b.capture_x;
    case item_id::notice:
        return a.notice_w != b.notice_w || a.notice_x != b.notice_x || a.notice_rev != b.notice_rev;
    case item_id::bell:
        return a.bell_w != b.bell_w || a.bell_x != b.bell_x || a.bell_unread != b.bell_unread ||
               (a.bell_flags & bell_flag_dnd) != (b.bell_flags & bell_flag_dnd);
    case item_id::tray:
        if (a.tray_count != b.tray_count)
            return true;
        for (unsigned i = 0; i < b.tray_count; ++i)
            if (a.tray[i].key != b.tray[i].key || a.tray[i].rev != b.tray[i].rev ||
                a.tray[i].x != b.tray[i].x || a.tray[i].w != b.tray[i].w)
                return true;
        return false;
    default:
        return false;
    }
}

lx::gfx::atlas_tile_id lx::panel::panel_strip::icon_tile_of(unsigned slot, unsigned rev,
                                                            const std::uint32_t* pixels, int px) {
    if (!pixels || px <= 0 || !surface_.valid())
        return {};
    icon_slot& s = icon_tiles_[slot % k_icon_slots];
    lx::gfx::atlas_tile place{};
    if (s.index == slot && s.rev == rev && s.px == px && s.tile.valid() &&
        surface_.atlas().lookup(s.tile, place))
        return s.tile;
    // The pixels are premultiplied ARGB (0xAARRGGBB); the atlas wants premultiplied RGBA.
    std::uint8_t rgba[64 * 64 * 4];
    if (static_cast<unsigned>(px) > 64)
        return {};
    for (int i = 0; i < px * px; ++i) {
        const std::uint32_t v = pixels[i];
        rgba[i * 4 + 0] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
        rgba[i * 4 + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
        rgba[i * 4 + 2] = static_cast<std::uint8_t>(v & 0xFF);
        rgba[i * 4 + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
    }
    auto made = surface_.atlas().insert(
        lx::gfx::atlas_format::rgba8, static_cast<unsigned>(px), static_cast<unsigned>(px),
        std::span<const std::uint8_t>{rgba, sizeof(rgba)}, static_cast<unsigned>(px * 4));
    if (!made) {
        log_strip.warn("icon tile insert failed: {}", made.error().message);
        return {};
    }
    s.index = slot;
    s.rev = rev;
    s.px = px;
    s.tile = made.value();
    return s.tile;
}

void lx::panel::panel_strip::poke_tick() {
    // The transition that dirtied the strip needs the process's tick (after_dispatch) to
    // become a relayout+repaint: hover wakes nothing else — the loop would sleep with
    // dirty_ set (ADR-014 M2). Null sink (the headless fixtures): nothing.
    if (src_.request_tick)
        src_.request_tick(src_.user);
}

void lx::panel::panel_strip::request_repaint() {
    const lx::rect2i whole{0, 0, width(), k_panel_height};
    request_repaint(std::span{&whole, 1});
}

void lx::panel::panel_strip::request_repaint(const std::span<const lx::rect2i> cells) {
    // The repaint ledger records what this strip asked for (the pin's view); the surface's
    // ledger is the consumer. The frame re-describes (`set_describer` re-arms the
    // describe — the stale items' reducers dispatch inside it) and paints exactly `cells`:
    // a clock minute repaints the clock's cell, not the strip.
    paint_ledger_n_ = 0;
    for (const lx::rect2i& r : cells)
        if (paint_ledger_n_ < std::size(paint_ledger_))
            paint_ledger_[paint_ledger_n_++] = r;
    if (!surface_.valid())
        return;
    surface_.root().set_describer(&strip_describe);
    for (const lx::rect2i& r : cells)
        surface_.root().add_repaint(r);
}

lx::ui::child lx::panel::panel_strip::build_ui() {
    // §2.2's barrier: nothing draws until both managers' initial dumps are whole.
    if (!src_.toplevels || !src_.toplevels->synced())
        return nullptr;
    // `after_dispatch` laid the strip out at the size it knew; the first frame (and a
    // configure's) runs after the surface's geometry settled: refresh when it differs.
    if (next_.width != width() || next_.height != k_panel_height)
        relayout();
    const panel_layout& l = next_;

    // What the indicator shows, logged when it changes (a workspace switch, a window
    // moving): `1* 2+ 3` — * active, + occupied, ! urgent.
    {
        char line[sizeof(ws_logged_)];
        unsigned n = 0;
        line[0] = '\0';
        for (unsigned i = 0; i < l.ws_count && i < ws_input_.count; ++i) {
            const unsigned f = l.ws[i].flags;
            const auto seg = std::format_to_n(
                line + n, sizeof(line) - n - 1, "{}{}{}{}{}", i ? " " : "", ws_input_.items[i].name,
                (f & ws_cell_active) ? "*" : "", (f & ws_cell_occupied) ? "+" : "",
                (f & ws_cell_urgent) ? "!" : "");
            *seg.out = '\0';
            if (seg.size == 0 || n + static_cast<unsigned>(seg.size) >= sizeof(line))
                break;
            n += static_cast<unsigned>(seg.size);
        }
        if (std::strcmp(line, ws_logged_) != 0) {
            std::memcpy(ws_logged_, line, sizeof(line));
            log_strip.info("workspaces [{}]", line[0] ? line : "-");
        }
    }

    // The `layout idx=… x=… w=…` lines the smokes parse, on an arrangement change (a size,
    // an entry count, any position or width) — as the in-shell panel logged them.
    if (log_strip.enabled(lx::trace::level::debug)) {
        lx::rect2i diff[1];
        const unsigned nd = panel_diff(logged_, next_, diff, 1);
        if (nd == 1 && diff[0].width == next_.width && diff[0].height == next_.height) {
            for (unsigned i = 0; i < next_.count; ++i) {
                const toplevel_record* r =
                    src_.toplevels ? src_.toplevels->record(next_.cells[i].index) : nullptr;
                log_strip.debug("layout idx={} x={} w={} slot={} title=\"{}\"", i, next_.cells[i].x,
                                next_.cells[i].w, next_.cells[i].index, r ? r->title : "");
            }
            if (next_.hidden)
                log_strip.debug("layout more={} x={}", next_.hidden, next_.more_x);
            if (next_.apps_w > 0)
                log_strip.debug("layout apps x={} w={}", next_.apps_x, next_.apps_w);
            for (unsigned i = 0; i < next_.tray_count; ++i)
                log_strip.debug("layout tray key={} x={} w={}", next_.tray[i].key, next_.tray[i].x,
                                next_.tray[i].w);
            if (next_.bell_w > 0)
                log_strip.debug("layout bell x={} w={} unread={}", next_.bell_x, next_.bell_w,
                                next_.bell_unread);
            copy_layout(logged_, next_);
        }
    }

    // The items' reducers: exactly the stale ones dispatch — the items whose described
    // content this snapshot changes (a clock minute dispatches the clock alone; an idle
    // frame dispatches nothing). Their rebuilds re-describe those subtrees; the
    // reconciler reuses every unchanged node, so the engine damages only what changed.
    for (unsigned i = 0; i < k_item_count; ++i)
        if (item_stale(static_cast<item_id>(i)))
            ++item_rev_[i];
    if (auto* n = static_cast<apps_reducer*>(items_->node(item_id::apps));
        n && n->state().rev != item_rev_[unsigned(item_id::apps)])
        n->dispatch({item_rev_[unsigned(item_id::apps)]});
    if (auto* n = static_cast<ws_reducer*>(items_->node(item_id::workspaces));
        n && n->state().rev != item_rev_[unsigned(item_id::workspaces)])
        n->dispatch({item_rev_[unsigned(item_id::workspaces)]});
    if (auto* n = static_cast<tasks_reducer*>(items_->node(item_id::tasks));
        n && n->state().rev != item_rev_[unsigned(item_id::tasks)])
        n->dispatch({item_rev_[unsigned(item_id::tasks)]});
    if (auto* n = static_cast<clock_reducer*>(items_->node(item_id::clock));
        n && n->state().rev != item_rev_[unsigned(item_id::clock)])
        n->dispatch({item_rev_[unsigned(item_id::clock)]});
    if (auto* n = static_cast<logout_reducer*>(items_->node(item_id::logout));
        n && n->state().rev != item_rev_[unsigned(item_id::logout)])
        n->dispatch({item_rev_[unsigned(item_id::logout)]});
    if (auto* n = static_cast<capture_reducer*>(items_->node(item_id::capture));
        n && n->state().rev != item_rev_[unsigned(item_id::capture)])
        n->dispatch({item_rev_[unsigned(item_id::capture)]});
    if (auto* n = static_cast<notice_reducer*>(items_->node(item_id::notice));
        n && n->state().rev != item_rev_[unsigned(item_id::notice)])
        n->dispatch({item_rev_[unsigned(item_id::notice)]});
    if (auto* n = static_cast<bell_reducer*>(items_->node(item_id::bell));
        n && n->state().rev != item_rev_[unsigned(item_id::bell)])
        n->dispatch({item_rev_[unsigned(item_id::bell)]});
    if (auto* n = static_cast<tray_reducer*>(items_->node(item_id::tray));
        n && n->state().rev != item_rev_[unsigned(item_id::tray)])
        n->dispatch({item_rev_[unsigned(item_id::tray)]});

    // The frame's builds render this snapshot: the staleness base moves with it.
    copy_layout(described_, next_);
    *std::format_to_n(described_clock_text_, sizeof(described_clock_text_) - 1, "{}", clock_text_)
         .out = '\0';

    // The root: the strip's background over everything, the items' subtrees placed on it.
    // Each item is a reducer subtree (§3.2); the builds emit its cells from the snapshot.
    strip_root_props root{};
    root.flex.style.width = lx::layout::percent(100.f);
    root.flex.style.height = lx::layout::percent(100.f);
    root.flex.fill = lx::ui::active_theme().color(lx::ui::tok::panel_background);
    // Keep the theme background at 72% opacity over the blur, opaque otherwise (picked
    // at create with the buffers).
    root.flex.fill.a = blurred_ ? 0.72f : 1.f;
    root.mouse = &root_mouse;
    root.user = this;
    lx::ui::child items[k_item_count];
    unsigned n = 0;
    items[n++] = lx::ui::reducer<apps_item_state, item_refresh>(
        apps_item_state{item_rev_[unsigned(item_id::apps)]}, &item_refresh_state<apps_item_state>,
        &build_apps, 0x7000'0001u);
    items[n++] = lx::ui::reducer<workspaces_item_state, item_refresh>(
        workspaces_item_state{item_rev_[unsigned(item_id::workspaces)]},
        &item_refresh_state<workspaces_item_state>, &build_workspaces, 0x7000'0002u);
    items[n++] = lx::ui::reducer<tasks_item_state, item_refresh>(
        tasks_item_state{item_rev_[unsigned(item_id::tasks)]},
        &item_refresh_state<tasks_item_state>, &build_tasks, 0x7000'0003u);
    items[n++] = lx::ui::reducer<clock_item_state, item_refresh>(
        clock_item_state{item_rev_[unsigned(item_id::clock)]},
        &item_refresh_state<clock_item_state>, &build_clock, 0x7000'0004u);
    items[n++] = lx::ui::reducer<logout_item_state, item_refresh>(
        logout_item_state{item_rev_[unsigned(item_id::logout)]},
        &item_refresh_state<logout_item_state>, &build_logout, 0x7000'0005u);
    items[n++] = lx::ui::reducer<capture_item_state, item_refresh>(
        capture_item_state{item_rev_[unsigned(item_id::capture)]},
        &item_refresh_state<capture_item_state>, &build_capture, 0x7000'0006u);
    items[n++] = lx::ui::reducer<notice_item_state, item_refresh>(
        notice_item_state{item_rev_[unsigned(item_id::notice)]},
        &item_refresh_state<notice_item_state>, &build_notice, 0x7000'0007u);
    items[n++] = lx::ui::reducer<bell_item_state, item_refresh>(
        bell_item_state{item_rev_[unsigned(item_id::bell)]}, &item_refresh_state<bell_item_state>,
        &build_bell, 0x7000'0008u);
    items[n++] = lx::ui::reducer<tray_item_state, item_refresh>(
        tray_item_state{item_rev_[unsigned(item_id::tray)]}, &item_refresh_state<tray_item_state>,
        &build_tray, 0x7000'0009u);
    return lx::ui::with_children(lx::ui::describe<strip_root_node, strip_root_props>(root, 0x7000u),
                                 {items, n});
}

void lx::panel::panel_strip::log_draw_line() {
    int focused = -1;
    for (unsigned i = 0; i < next_.count; ++i)
        if (next_.cells[i].flags & cell_focused)
            focused = static_cast<int>(i);
    const std::uint32_t damage_rects = surface_.valid()
                                           ? surface_.stats().last_damage_rects
                                           : (test_frame_ ? test_frame_->last_damage_rects : 0u);
    const bool damage_full =
        surface_.valid() ? surface_.last_damage().full : (test_frame_ && test_frame_->damage_full);
    log_strip.debug("draw entries={} hidden={} focused={} damage={}{} ", next_.count, next_.hidden,
                    focused, damage_rects, (arranged_ || damage_full) ? "(full)" : "");
}

void lx::panel::panel_strip::after_dispatch() {
    if (closed_)
        return;
    const bool has_surface = (ui_ != nullptr && surface_.valid()) || test_frame_ != nullptr;
    const auto current_frames = [&]() -> std::uint64_t {
        return surface_.valid() ? surface_.stats().frames : test_frame_->frames;
    };
    const auto is_frame_due = [&]() -> bool {
        return surface_.valid() ? surface_.frame_due() : test_frame_->frame_due;
    };
    // A repaint armed while the surface's frame callback was pending (the frame gate
    // below held) is answered by the surface's own loop when the callback lands —
    // outside this dirty path, with `dirty_` already consumed. Its `draw entries=…`
    // line sticks with the latch until that frame is logged: a frame past the armed
    // count committed (whoever ran it — the ledger's damage paints with it), or the
    // surface is due now and this pass runs it (the tick source dispatches before the
    // frame sources). Without it the strip paints the redraw and nothing logs the line
    // the session smokes parse — the app-smoke E2 A/B pinned the silent window (base
    // PASS, every tree carrying ee7a6bf FAIL).
    bool owed_due = false;
    if (line_owed_ && has_surface) {
        if (current_frames() != line_owed_frames_) {
            if (log_strip.enabled(lx::trace::level::debug))
                log_draw_line();
            arranged_ = false;
            line_owed_ = false;
        } else {
            owed_due = is_frame_due();
        }
    }
    if (!dirty_ && !arranged_ && !owed_due)
        return;
    // What this snapshot changes: the changed cells, or the whole strip on an
    // arrangement (a size, an entry count, any position or width) — the arrangement
    // repaints everything in one pass (the freed cell, the moved ones and the dirty
    // cells together), a content change repaints its cells alone. The headless fixtures
    // run this far for the layout and the plan; the surface steps below are the seat's.
    lx::rect2i cells[8];
    const unsigned n = refresh_layout(cells, std::size(cells));
    if (arranged_)
        request_repaint();
    else if (n > 0)
        request_repaint(std::span{cells, n});
    dirty_ = false;
    if (!has_surface) {
        // Headless (the fixtures): no frame loop to log the answer — the plan is the
        // output, and the arrangement latch clears with it.
        arranged_ = false;
        return;
    }
    // The surface's frame loop: a frame when its frame callback allows one and the ledger
    // has work (our repaint, the engine's hover damage, a configure).
    if (is_frame_due()) {
        if (surface_.valid()) {
            surface_.run_frame();
            // The `configure w=… h=…` line the session scripts wait for before starting the
            // first client (run-desktop.sh: the strip reserved): logged when a configure's size
            // settled — the first, and any later one that changes it.
            if (surface_.configured()) {
                const auto settled = surface_.logical_size();
                if (settled.width != configure_logged_w_ || settled.height != configure_logged_h_) {
                    configure_logged_w_ = settled.width;
                    configure_logged_h_ = settled.height;
                    log_strip.info("configure w={} h={}", settled.width, settled.height);
                }
            }
        } else {
            ++test_frame_->frames;
            ++test_frame_->ran;
            test_frame_->frame_due = false;
        }
        const std::uint64_t frames = current_frames();
        if (log_strip.enabled(lx::trace::level::debug) && frames > 0)
            log_draw_line();
        arranged_ = false;
        line_owed_ = false;
        if (frames == 1)
            log_strip.info("panel drawn {}×{}", width(), k_panel_height);
    } else if (arranged_ || n > 0) {
        // The frame callback is pending: the ledger answers one flip later, in the
        // surface's own loop. The line moves to the latch above — nothing else would
        // log it (`dirty_` is consumed here and the content path latches nothing else).
        line_owed_ = true;
        line_owed_frames_ = current_frames();
    }
}
