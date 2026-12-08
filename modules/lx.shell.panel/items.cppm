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
    unsigned hovered_ = ~0u;
    unsigned pressed_ = ~0u;
    bool logout_hovered_ = false;
    bool logout_pressed_ = false;
    unsigned logout_pressed_serial_ = 0;
    bool apps_hovered_ = false;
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
