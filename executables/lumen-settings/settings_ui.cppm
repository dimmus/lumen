// lumen-settings' window (ADR-013 Phase B): the schema-driven settings surface. Every
// configurable key renders from `lx.config`'s own descriptors (`schema_keys()` /
// `pointer_keys()`) — the value kind picks the control, the range constrains it, the reload
// class writes its badge — so a key added to the schema appears here with no pane code.
//
// Layout: Zed's settings window (crates/settings_ui), measured against it on One Dark at
// scale 2. A 226 px navigation sidebar on the panel background — the search field, the
// pane tree (`TreeViewItem`s: roots with a disclosure, sections on an indentation line),
// the Ctrl-Shift-E hint in its footer — beside the page on the editor background: the
// files header fixed at the top, then the title, and per section a mono header over a
// faded rule and its rows (14 px label, 12 px wrapping description, the control centred
// beside them), ruled off from each other, `pb_10` after the last. Values edit in place:
// a control's change mutates the session's snapshot and asks for one frame.
//
// Values edit the session's snapshot and the user's config.toml: every edit splices the
// user layer (lx.config:edit), re-parses to verify and renames atomically (ADR-013
// Phase C); Varlink reads feed the Session and read-only About panes.
module;

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

export module lumen.settings_ui;

import std;
import lx.foundation;
import lx.a11y;
import lx.config;
import lx.layout;
import lx.text;
import lx.trace;
import lx.ui;

export import :displays;
export import :ipc;

export namespace settings {

// ── Panes (the rail; ADR-013 §5.5's order) ────────────────────────────────────────────

enum class pane_id : unsigned char {
    appearance, ///< cursor, background, panel
    displays,   ///< per-output render scale (the wlr manager arrives in Phase F)
    input,      ///< keyboard, touchpad, mouse, trackpoint
    shortcuts,  ///< the bindings editor (Phase E)
    windows,    ///< focus, snapping, tiling, workspaces, switcher, animations
    notifications,
    idle,    ///< idle & lock
    session, ///< general (version and health arrive with the Varlink reads)
    about,   ///< read-only system and compositor information
};

inline constexpr unsigned k_pane_count = 9;

inline constexpr std::string_view k_pane_names[k_pane_count] = {
    "Appearance",    "Displays",    "Input",   "Shortcuts", "Windows & Workspaces",
    "Notifications", "Idle & Lock", "Session", "About",
};

inline constexpr lx::ui::icon k_pane_icons[k_pane_count] = {
    lx::ui::icon::sun,      lx::ui::icon::monitor, lx::ui::icon::keyboard,
    lx::ui::icon::settings, lx::ui::icon::folder,  lx::ui::icon::bell,
    lx::ui::icon::clock,    lx::ui::icon::power,   lx::ui::icon::info,
};

// ── The key catalog ───────────────────────────────────────────────────────────────────

/// One renderable setting: a `key_desc` (non-pointer sections) or a `pointer_key_desc` in
/// one of the three pointer sections, with its pane, group header, human label and the
/// lower-case text the search matches ("section key label").
struct row_ref {
    const lx::config::key_desc* desc = nullptr;
    const lx::config::pointer_key_desc* pdesc = nullptr;
    /// Pointer sections only: 0 touchpad, 1 mouse, 2 trackpoint.
    unsigned pointer_section = 0;
    const char* label = nullptr;
    const char* description = nullptr;
    const char* group = nullptr;
    pane_id owner = pane_id::appearance;
    /// The unit readout suffix ("ms", "s", "px"), "" when none.
    const char* unit = nullptr;
    char search[72]{};
};

/// Every schema key, in file order, assigned to its pane and group. Built once on first
/// use (start-up, UI thread); a key added to the schema appears here with no change.
[[nodiscard]] const std::vector<row_ref>& catalog();

/// The string-key rows' slots: row catalog index → `session::string_buffer` slot.
[[nodiscard]] unsigned string_slot(unsigned row);

// ── The session ───────────────────────────────────────────────────────────────────────

/// A string key's editable buffer, viewing storage the session owns.
struct string_field {
    char storage[560]{};
    lx::ui::text_buffer buffer{};
    std::uint32_t revision = 1;

    void bind() {
        buffer.storage = {storage, sizeof(storage)};
        buffer.size = static_cast<std::uint32_t>(std::strlen(storage));
        buffer.revision = ++revision;
    }
    void set(std::string_view text) {
        const std::size_t n = std::min(text.size(), sizeof(storage) - 1);
        if (n > 0) // memcpy of an empty view would pass its null data(): UB, flagged by UBSan
            std::memcpy(storage, text.data(), n);
        storage[n] = '\0';
        bind();
    }
};

/// This process's settings state: the snapshot the rows render and edit, the selected
/// pane, the search query, one text buffer per string key. One per process (UI affinity).
///
/// No binding: a `combo{}` is `{key, 0, 0}` — its kind is not `tap` — so "unbound" is no
/// modifier and no code, whatever the kind (a tap always carries its modifier). Testing
/// the kind instead read every default as present-but-empty and printed keysym 0's name,
/// "NoSymbol", on every row of the Shortcuts pane.
[[nodiscard]] constexpr bool combo_empty(const lx::config::combo& c) {
    return c.mods == 0 && c.code == 0;
}

class session {
public:
    static constexpr unsigned k_no_row = ~0u;
    /// The string, integer and number keys each get their own edit buffer (the strings'
    /// fields, the numeric keys' spinners — 9 + 16 + 12 today, the pointer sections'
    /// numbers counted per section). Headroom for the editors still open (per-device
    /// overrides, window rules); a key past the cap renders read-only — never two rows
    /// sharing one buffer.
    static constexpr unsigned k_max_string_rows = 48;

    /// `load_files`: read the layered configuration (main does this; tests keep the
    /// defaults). Seeds `config_` and the string buffers from what Lumen runs with.
    explicit session(bool load_files = false) {
        for (string_field& f : strings_)
            f.bind();
        if (load_files)
            load_from_files();
        load_strings();
        // The query buffer starts empty.
        query_.storage[0] = '\0';
        query_.bind();
        query_.buffer.size = 0;
        // Zed's settings open with the current category expanded.
        expanded_[static_cast<unsigned>(current_)] = true;
    }

    /// The layered configuration the compositor itself reads (locate → read → parse).
    void load_from_files();

    [[nodiscard]] const lx::config::config_snapshot& config() const { return config_; }
    [[nodiscard]] lx::config::config_snapshot& config() { return config_; }

    [[nodiscard]] pane_id current() const { return current_; }
    void set_current(pane_id p) {
        stop_binding_capture();
        current_ = p;
        open_menu_ = k_no_row;
        focus_group_[0] = '\0';
        expanded_[static_cast<unsigned>(p) % k_pane_count] = true;
        refresh();
    }

    // ── the sidebar tree (Zed's settings navigation) ──
    /// The pane's section in the tree is expanded (its groups listed under it).
    [[nodiscard]] bool expanded(pane_id p) const {
        return expanded_[static_cast<unsigned>(p) % k_pane_count];
    }
    void toggle_expanded(pane_id p) {
        bool& on = expanded_[static_cast<unsigned>(p) % k_pane_count];
        on = !on;
        refresh();
    }
    /// The group the pane is narrowed to (the tree's leaf click); "" shows every group.
    [[nodiscard]] std::string_view focus_group() const { return focus_group_; }
    /// Opens `pane` narrowed to `group` (an empty `group` shows the whole pane).
    void open_group(pane_id p, const char* group) {
        stop_binding_capture();
        current_ = p;
        expanded_[static_cast<unsigned>(p) % k_pane_count] = true;
        open_menu_ = k_no_row;
        std::snprintf(focus_group_, sizeof(focus_group_), "%s", group ? group : "");
        refresh();
    }

    [[nodiscard]] lx::ui::text_buffer& query_buffer() { return query_.buffer; }
    [[nodiscard]] std::string_view query() const { return {query_.storage, query_.buffer.size}; }
    [[nodiscard]] bool about_visible() const {
        return current_ == pane_id::about && query().empty();
    }
    void open_about() {
        if (!query().empty())
            (void)query_.buffer.assign("");
        set_current(pane_id::about);
    }

    /// The slot's buffer (a string key's field edits through it).
    [[nodiscard]] lx::ui::text_buffer& string_buffer(unsigned slot) {
        return strings_[slot < k_max_string_rows ? slot : 0].buffer;
    }

    /// A boolean key's value flips.
    void set_bool(unsigned row, bool v);
    /// An integer key takes `v` (already clamped to the descriptor's range).
    void set_int(unsigned row, int v);
    /// A spinner's − / +: the snapshot's value steps by `delta` (±1) and writes through
    /// the same path; the row's buffer re-seeds with the canonical text.
    void step_int(unsigned row, int delta);
    /// A spinner's field submit: the buffer's text becomes the value (invalid text
    /// re-seeds from the snapshot).
    void commit_int(unsigned row);
    /// The user layer's path ("" when there is none — LUMEN_CONFIG=0 or a missing
    /// location).
    [[nodiscard]] std::string_view config_path() const {
        return std::string_view(user_file_);
    }
    /// A number key takes `v` (clamped to the range, rounded to the key's step); the
    /// row's spinner buffer re-seeds with the canonical text.
    void set_number(unsigned row, double v);
    /// A number spinner's − / +: one step of the key (`number_step`) down or up.
    void step_number(unsigned row, int delta);
    /// A number spinner's field submit: the buffer's text becomes the value (invalid
    /// text re-seeds from the snapshot).
    void commit_number(unsigned row);
    /// An enumeration key takes the word index.
    void set_enum(unsigned row, unsigned v);
    /// A string key's buffer applies to its field (an input's change or submit).
    void commit_string(unsigned row);
    /// Applies the [ui] section to this app live (the theme and the density; the font size
    /// applies to applications at their start). `theme_too` false keeps the context's
    /// theme — an explicit `--theme` themed it at app.start() — and applies the density
    /// only (main's one startup call).
    void apply_ui_live(bool theme_too = true);
    /// Compiles a Zed theme-family JSON into the user theme directory, loads it live and
    /// writes [ui].theme. `status` gets a short human result either way.
    void import_theme(std::string_view json_path);
    /// The user theme directory (created on demand): $XDG_CONFIG_HOME/lumen/themes.
    [[nodiscard]] static std::string user_theme_dir();
    /// The installed themes: the two built-ins plus the user directory's .lxtheme files.
    [[nodiscard]] static const std::vector<std::string>& installed_themes();
    /// The theme-import row's buffer and its last status (the pane shows both).
    [[nodiscard]] lx::ui::text_buffer& import_buffer() { return import_.buffer; }
    [[nodiscard]] std::string_view import_status() const { return import_status_; }

    // ── the Session pane's Varlink reads (ADR-013 Phase G; the ipc partition delivers) ──
    void set_health(const health_snapshot& h) {
        health_ = h;
        if (root && root->tree())
            invalidate_layout(*root->tree());
    }
    [[nodiscard]] const health_snapshot& health() const { return health_; }

    /// IPC delivers on the UI strand. Keep the data even while another pane is open.
    void set_about(const about_snapshot& snapshot) {
        if (about_ == snapshot)
            return;
        about_ = snapshot;
        if (about_visible())
            refresh();
    }
    [[nodiscard]] const about_snapshot& about() const { return about_; }

    // ── the bindings editor (ADR-013 Phase E) ──
    /// The action being edited (an index into `actions()`), `k_no_row` when none.
    [[nodiscard]] unsigned editing_action() const { return editing_action_; }
    void begin_edit_action(unsigned index) {
        editing_action_ = index;
        stop_binding_capture();
        error_[0] = '\0';
        const std::vector<row_ref>& rows = catalog(); // (no-op: keeps the catalog warm)
        (void)rows;
        const lx::config::combo current = binding_of_action(index);
        if (!combo_empty(current)) {
            char canon[64];
            lx::config::format_combo(current, canon, sizeof(canon));
            edit_.set(canon);
        } else {
            edit_.set({});
        }
        refresh();
    }
    void cancel_edit_action() {
        stop_binding_capture();
        editing_action_ = k_no_row;
        refresh();
    }
    [[nodiscard]] lx::ui::text_buffer& edit_buffer() { return edit_.buffer; }
    /// Explicit recording keeps the text grammar available for pointer bindings.
    void begin_binding_capture() {
        if (editing_action_ == k_no_row)
            return;
        capturing_binding_ = true;
        tap_keysym_ = tap_mod_ = 0;
        error_[0] = '\0';
        refresh();
    }
    /// Also main's keymap handler, at every launch and every refocus, and the window's
    /// loss of keyboard focus: a re-describe, never a save-state change.
    void stop_binding_capture() {
        capturing_binding_ = false;
        tap_keysym_ = tap_mod_ = 0;
        refresh();
    }
    [[nodiscard]] bool capturing_binding() const { return capturing_binding_; }
    /// sym: active layout first-level keysym; mods: config::key_mod. No file I/O.
    bool capture_binding_key(unsigned sym, unsigned mods, bool pressed, bool repeated = false);
    /// The current binding of the action `index` (its first; a fresh combo when unbound).
    [[nodiscard]] lx::config::combo binding_of_action(unsigned index) const;
    /// The canonical spelling of the combo bound to this action in the user layer, "" when
    /// it comes from a default or a lower layer.
    [[nodiscard]] std::string_view binding_is_user(const lx::config::combo& c) const;
    /// Applies the edit: validates, checks conflicts and reserved keys, splices
    /// `[bindings]`. `error_` says why not; empty means applied.
    void apply_edit_action();
    /// The edit's validation error ("" while clean); live as the user types.
    [[nodiscard]] std::string_view edit_error() const { return error_; }
    /// Removes the user layer's line for this binding (the default returns).
    void reset_binding(unsigned index);
    [[nodiscard]] std::string_view reset_note() const { return reset_note_; }

private:
    /// The user layer's bytes ("" when missing; false-returning when unreadable).
    [[nodiscard]] bool user_layer_text(std::string& out) const;
    /// Verifies the edited layer parses cleanly, then writes it atomically (the write_key
    /// tail); `config_` re-reads the layers afterwards.
    bool commit_layer(const std::string& edited);

public:
    /// The row whose select's dropdown is open, or `k_no_row`.
    void set_open_menu(unsigned row) {
        open_menu_ = row;
        refresh();
    }
    [[nodiscard]] unsigned open_menu() const { return open_menu_; }

    /// One repaint after an edit that did not reach the file (the status bar's note):
    /// the one place the state escalates to `memory_only` — from `untouched` and from
    /// `written` alike (one successful write must not silence a later unwritable edit),
    /// so only an edit's failure tail calls it. Navigation and menus re-describe
    /// through `refresh()` — through here they raised "there is no writable
    /// config.toml" over a file that was writable.
    void repaint();
    /// A re-describe after an edit that did (the file is the truth now).
    void written() {
        save_ = save_state::written;
        refresh();
    }
    /// A re-describe without touching the save state (including when search covers About).
    void refresh() {
        const bool visible = about_visible();
        if (about_open_ != visible) {
            about_open_ = visible;
            if (visible &&
                (about_.state == about_state::live || about_.state == about_state::partial))
                about_.state = about_state::stale;
            settings::set_about_open(visible);
        }
        if (root && root->tree())
            invalidate_layout(*root->tree());
    }

    enum class save_state : unsigned char { untouched, written, memory_only };
    [[nodiscard]] save_state state() const { return save_; }

    /// The window's root, set once by main; handlers repaint through it.
    lx::ui::ui_root* root = nullptr;
    /// Tests point the write path at their own file (load_from_files names the real one).
    void force_user_file(const char* path) {
        std::snprintf(user_file_, sizeof(user_file_), "%s", path);
        user_file_disabled_ = !path || !path[0];
        forced_user_file_ = !user_file_disabled_;
    }

    /// Hook invoked after `[panel] enable` is written to config.toml to drive the live
    /// `lumen-panel.service` (`main()` wires `settings::set_panel_service`; tests leave it
    /// null or install a recorder so unit tests never touch the host user's panel service).
    using panel_service_fn = void (*)(bool enable, void* user);
    void set_panel_service_handler(panel_service_fn fn, void* user = nullptr) {
        panel_service_fn_ = fn;
        panel_service_user_ = user;
    }

private:
    void load_strings();
    /// Re-reads the configuration the rows show after a write: the located layers, or
    /// just the forced user file (tests). `config_` stands when they do not parse — the
    /// layer just written verified, so an older one is the problem (the compositor
    /// reports it on its reload).
    void reload_effective();
    /// The file dance of one edit (ADR-013 §4.3): splice the user layer, re-parse to
    /// verify, atomic rename. False (the in-memory edit already happened) when there is
    /// no writable user layer or the verification refused.
    bool write_key(unsigned row, const lx::config::edit_value& v);
    [[nodiscard]] void* field_of(unsigned row);
    [[nodiscard]] string_field& slot_buffer(unsigned row) {
        return strings_[row < k_max_string_rows ? row : 0];
    }

    /// Lumen's defaults until a layer parses over them — what the compositor runs with when
    /// there is no file, it is disabled (LUMEN_CONFIG=0) or it does not parse. An empty
    /// `config_snapshot{}` is not that: it has no bindings and libinput's own touchpad
    /// defaults, so the panes showed values Lumen never runs.
    lx::config::config_snapshot config_{lx::config::default_config()};
    pane_id current_ = pane_id::appearance;
    unsigned open_menu_ = k_no_row;
    /// The sidebar tree's expansion, and the group the pane is narrowed to.
    bool expanded_[k_pane_count]{};
    char focus_group_[64]{};
    save_state save_ = save_state::untouched;
    bool user_file_disabled_ = true;
    /// The user file came from `force_user_file` (a test's temp file), not the located
    /// layers — the post-write reload reads it alone.
    bool forced_user_file_ = false;
    char user_file_[512]{};
    string_field query_{};
    string_field import_{};
    std::string import_status_{"Paste the path to a Zed theme-family JSON, then Import."};
    /// The last Varlink poll (the Session pane; ipc.cppm delivers on the UI strand).
    health_snapshot health_{};
    about_snapshot about_{};
    bool about_open_ = false;
    /// The bindings editor's state.
    unsigned editing_action_ = k_no_row;
    bool capturing_binding_ = false;
    unsigned tap_keysym_ = 0;
    unsigned tap_mod_ = 0;
    string_field edit_{};
    char error_[128]{};
    std::string reset_note_{};
    /// The last [ui] theme string applied live (skips re-work on unrelated edits).
    std::string live_theme_{"\x01"}; // not a valid name: the first apply runs
    lx::config::ui_appearance live_appearance_ = lx::config::ui_appearance::dark;
    lx::config::ui_density_kind live_density_ = lx::config::ui_density_kind::regular;
    /// The user theme directory's file list (refreshed by import_theme).
    static std::vector<std::string> g_installed;
    string_field strings_[k_max_string_rows]{};
    /// Catalog row index each `strings_` slot edits, `k_no_row` for the unused ones.
    unsigned string_rows_[k_max_string_rows]{};
    panel_service_fn panel_service_fn_ = nullptr;
    void* panel_service_user_ = nullptr;
};

/// The session `describe` renders (UI affinity; main sets it before the run).
void set_active_session(session* s);
[[nodiscard]] session* active_session();

/// The window's UI (Zed's settings window): the navigation sidebar — search, tree,
/// keybinding hint — beside the page, whose files header stays put over the scrolling items.
[[nodiscard]] lx::ui::child describe(lx::ui::build_context& ctx);

/// A subsequence match of `query` (lower case) against a row's search text.
[[nodiscard]] bool row_matches(const row_ref& r, std::string_view query);

// ── Element keys (tests find nodes by them) ───────────────────────────────────────────
inline constexpr lx::ui::element_key k_search_key = 0x73'0001;
inline constexpr lx::ui::element_key k_rail_key = 0x73'0002;
inline constexpr lx::ui::element_key k_content_key = 0x73'0003;
/// The page column (the files header and the scrolling list).
inline constexpr lx::ui::element_key k_page_key = 0x73'0005;
/// The "changes are not being saved" banner under the files header: in the tree only
/// while an edit did not reach the user layer (`session::state() == memory_only`).
inline constexpr lx::ui::element_key k_banner_key = 0x73'0006;
/// Pane `i`'s root entry in the navigation tree: `k_nav_key_base + i`.
inline constexpr lx::ui::element_key k_nav_key_base = 0x73'0100;
/// Row `i`'s value control: `k_row_control_base + i` (the catalog index).
inline constexpr lx::ui::element_key k_row_control_base = 0x73'1000;

} // namespace settings

// ── implementation ──────────────────────────────────────────────────────────────────
// (The engine's convention: no private fragment — plain definitions, file-local helpers
// in anonymous namespaces, declared-exported names defined in `namespace settings`.)

namespace {

using namespace settings;
using namespace lx::ui;
namespace cfg = lx::config;

settings::session* g_session = nullptr; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)

constexpr float k_rail_w = 226.f;   ///< px at the rem (Zed's SIDEBAR_WIDTH)
/// Zed's `SettingsInputField`: `min_w_64` — a string field is 256 px wide.
constexpr float k_field_w = 256.f;
/// Zed's setting row: `pt_4().pb_4()` around a label (14 px) over its description (12 px),
/// the control top-aligned beside them, a rule (`Divider::horizontal`) between rows.
constexpr float k_row_pad = 16.f;
/// A section's last row: `pb_10` instead of the rule, the space before the next header.
constexpr float k_section_end_pad = 40.f;
/// Zed's content gutter: the page header and every item sit `px_8` in from both edges.
constexpr float k_content_px = 32.f;
/// Zed's `TextSize`: `Default` 14 px (labels, the tree), `Small` 12 px (descriptions,
/// section headers), `Large` 16 px — the page title is a `Label` at `LabelSize::Large`
/// (measured: the title's "General" is 1.14× the sidebar's 14 px one).
constexpr float k_text_default = 14.f;
constexpr float k_text_small = 12.f;
constexpr float k_text_title = 16.f;
/// The "Edit in config.toml" popover's slot in the session's open-menu state (beyond the
/// catalog rows and the displays pane's 0x4000+head keys).
constexpr unsigned k_path_menu = 0x6000u;

// ── The components' file-local vocabulary, mirrored ───────────────────────────────────

[[nodiscard]] float st_rem() { return lx::ui::ui_rem_px(); }
[[nodiscard]] lx::layout::length st_px16(float px) { return lx::layout::rem(px / 16.f); }
[[nodiscard]] lx::ui::style st_h_flex() { return lx::ui::style{}.flex_row().items_center(); }
[[nodiscard]] lx::ui::style st_v_flex() { return lx::ui::style{}.flex_col(); }

[[nodiscard]] lx::ui::control_paint st_rounded(lx::ui::control_paint p, lx::ui::radius r) {
    for (auto& c : p.corners)
        c = r;
    return p;
}

[[nodiscard]] lx::ui::control_paint st_bordered(lx::ui::control_paint p, std::uint8_t w) {
    for (auto& b : p.border_widths)
        b = w;
    return p;
}

[[nodiscard]] lx::ui::child st_box(const lx::ui::style& s, const lx::ui::control_paint& p,
                                   std::span<const lx::ui::child> kids,
                                   lx::ui::element_key key = 0) {
    lx::ui::control_props c{};
    c.layout = s;
    c.paint = p;
    return control(c, kids, key);
}

/// A plain column of `kids`, however many: a node keeps at most `ui_node::k_max_children`
/// children and drops the rest without a word, so a longer list is stacked as columns of
/// at most that many inside one column (no gap, no padding: it lays out identically).
[[nodiscard]] lx::ui::child st_column(const lx::ui::element** kids, unsigned n) {
    constexpr unsigned cap = lx::ui::ui_node::k_max_children;
    const lx::ui::style col = lx::ui::style{}.flex_col().flex_none().w_full();
    if (n <= cap)
        return st_box(col, control_paint{}, {kids, n});
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const unsigned chunks = (n + cap - 1) / cap;
    const auto** outer = ctx ? ctx->alloc_children(chunks) : nullptr;
    if (!outer || chunks > cap)
        return nullptr;
    for (unsigned c = 0; c < chunks; ++c) {
        const unsigned from = c * cap;
        outer[c] = st_box(col, control_paint{}, {kids + from, std::min(cap, n - from)});
    }
    return st_box(col, control_paint{}, {outer, chunks});
}

[[nodiscard]] lx::ui::child st_text(const char* text, float px, tok color, bool bold = false,
                                    bool muted_line = false, bool wrap = false) {
    lx::ui::text_block_props p{};
    p.text = text ? text : "";
    const char* family = active_theme().fonts().ui_family;
    p.font = {family && family[0] ? family : lx::text::k_ui_family, px * 0.75f,
              bold ? lx::text::weight::bold : lx::text::weight::normal, lx::text::style::normal};
    p.color = active_theme().color(color);
    p.line_height = muted_line ? 1.f : lx::ui::k_phi;
    p.wrap = wrap ? lx::text::text_wrap::word : lx::text::text_wrap::none;
    p.context = active_ui_resources().text;
    return text_block(p);
}

[[nodiscard]] float st_text_px(float px) { return px * st_rem() / 16.f; }

/// Text in the theme's buffer (mono) family — Zed's section subtitles and the status line.
[[nodiscard]] lx::ui::child st_mono(const char* text, float px, tok color) {
    lx::ui::text_block_props p{};
    p.text = text ? text : "";
    const char* family = active_theme().fonts().buffer_family;
    p.font = {family && family[0] ? family : lx::text::k_ui_family, px * 0.75f,
              lx::text::weight::normal, lx::text::style::normal};
    p.color = active_theme().color(color);
    p.line_height = 1.f;
    p.wrap = lx::text::text_wrap::none;
    p.context = active_ui_resources().text;
    return text_block(p);
}

[[nodiscard]] unsigned st_a11y(lx::a11y::state_flag f) { return static_cast<unsigned>(f); }

/// `n` pointer slots in the current build's frame arena, aligned for pointers (null outside
/// a build or when the arena is spent). `alloc_chars` hands out bytes at alignment 1, so a
/// pointer array cast straight from it is misaligned.
[[nodiscard]] const char** frame_ptrs(unsigned n) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    if (!ctx || n == 0)
        return nullptr;
    std::size_t space = sizeof(const char*) * n + alignof(const char*);
    void* raw = ctx->alloc_chars(static_cast<unsigned>(space));
    if (!raw)
        return nullptr;
    void* aligned = std::align(alignof(const char*), sizeof(const char*) * n, raw, space);
    return static_cast<const char**>(aligned);
}

/// `text` with its first letter upper-cased, in the frame arena (ASCII: the schema's).
[[nodiscard]] const char* sentence_case(const char* text) {
    if (!text || !text[0])
        return text ? text : "";
    char* out = const_cast<char*>(frame_format("{}", text));
    if (out && out[0] >= 'a' && out[0] <= 'z')
        out[0] = static_cast<char>(out[0] - 'a' + 'A');
    return out ? out : text;
}

// ── Labels ────────────────────────────────────────────────────────────────────────────

constexpr std::string_view k_label_overrides[][2] = {
    {"dnd-while-sharing", "Do not disturb while sharing"},
    {"tap-button-map", "Tap button map"},
    {"numlock", "Num Lock at start"},
    {"lock-command", "Screen lock command"},
    {"blank-after", "Blank after"},
    {"blank-locked-after", "Blank (session locked) after"},
    {"render-scale", "Render scale"},
    {"default-bindings", "Default key bindings"},
    {"scroll-method", "Scroll method"},
    {"click-method", "Click method"},
    {"accel-profile", "Acceleration profile"},
    {"accel-speed", "Acceleration speed"},
    {"natural-scroll", "Natural scrolling"},
    {"disable-while-typing", "Disable while typing"},
    {"middle-emulation", "Middle-button emulation"},
    {"three-finger-drag", "Three-finger drag"},
    {"drag-lock", "Drag lock"},
    {"left-handed", "Left-handed"},
    {"scroll-factor", "Scroll factor"},
    {"tap", "Tap to click"},
    {"drag", "Tap and drag"},
    {"master-ratio", "Master width"},
    {"master-count", "Master windows"},
    {"gaps", "Gaps"},
    {"switch-on-activate", "Switch on activate"},
    {"move-follows", "Window moves follow"},
    {"include-minimized", "Include minimized"},
    {"open-delay", "Open delay"},
    {"raise-on-click", "Raise on click"},
    {"raise-on-sloppy", "Raise on hover"},
    {"edge-snap", "Edge snapping"},
    {"edge-snap-distance", "Snap distance"},
    {"edge-snap-corner", "Corner size"},
    {"snap-preview", "Snap preview"},
    {"drag-restore", "Restore on drag"},
    {"critical-timeout", "Critical timeout"},
    {"timeout-low", "Low-urgency timeout"},
    {"timeout", "Timeout"},
    {"max-visible", "Most visible"},
    {"history", "History size"},
    {"layout", "Layout"},
    {"variant", "Variant"},
    {"options", "Options"},
    {"model", "Model"},
    {"rules", "Rules"},
    {"repeat-rate", "Repeat rate"},
    {"repeat-delay", "Repeat delay"},
    {"theme", "Theme"},
    {"size", "Size"},
    {"spec", "Background"},
    {"blur", "Blur"},
    {"mode", "Mode"},
    {"count", "Count"},
    {"names", "Names"},
    {"stiffness", "Stiffness"},
    {"damping-ratio", "Damping"},
    {"enabled", "Enabled"},
    {"policy", "Policy"},
    {"lock-on-blank", "Lock on blank"},
    {"position", "Position"},
    {"format", "Time format"},
    {"show-seconds", "Show seconds"},
    {"show-date", "Show date"},
    {"show-weekday", "Show weekday"},
    {"first-day", "First day of calendar week"},
    {"week-numbers", "Calendar week numbers"},
};

/// One-line explanations for the keys that need one (the label says the rest). The value
/// block's control states the effect; the description says the trade-off.
constexpr std::string_view k_descriptions[][2] = {
    {"repeat-rate", "Keys repeat this often while held"},
    {"repeat-delay", "Delay before a held key starts repeating"},
    {"numlock", "Num Lock's state when the session opens"},
    {"blank-after", "Blank the screen after this long idle (0: never)"},
    {"blank-locked-after", "Lock the session after this long idle"},
    {"lock-command", "Runs to lock the session (blanking runs it too when set to lock)"},
    {"master-ratio", "The master column's share of the tiling area"},
    {"gaps", "Space between tiled windows"},
    {"stiffness", "How fast windows animate (higher: snappier)"},
    {"damping-ratio", "1: no overshoot; below springs past"},
    {"open-delay", "How long Alt is held before the switcher opens"},
    {"max-visible", "Notifications on screen at once; the rest queue"},
    {"history", "Dismissed notifications kept for review"},
    {"critical-timeout", "0: critical notifications wait for dismissal"},
    {"render-scale", "Supersampling for this output (1: follows its scale)"},
    {"default-bindings", "Start from the default key bindings"},
    {"edge-snap-distance", "Distance from an edge that snaps a dragged window"},
    {"edge-snap-corner", "Corner size that snaps to quarter tiling"},
    {"scroll-factor", "Multiplier on lines scrolled per notch"},
    {"accel-speed", "-1 slowest, 1 fastest"},
    {"format", "Choose a 24-hour or 12-hour clock"},
    {"show-seconds", "Include seconds in the panel clock"},
    {"show-date", "Show the date in the clock"},
    {"show-weekday", "Show the weekday in the clock"},
    {"first-day", "Set the calendar week start"},
    {"week-numbers", "Show week numbers in the calendar"},
    {"enable", "Run the top panel service (turn off to free its memory)"},
};

/// One string key's placeholder: the example an empty field shows (its section, its
/// key, the example). The config file's own documented forms.
constexpr std::string_view k_string_examples[][3] = {
    {"input.keyboard", "layout", "us,ru (empty: the system default)"},
    {"input.keyboard", "variant", "dvorak, (per layout, comma separated)"},
    {"input.keyboard", "options", "grp:alt_shift_toggle,caps:escape"},
    {"input.keyboard", "model", "pc105"},
    {"input.keyboard", "rules", "evdev"},
    {"cursor", "theme", "Enlightenment (empty: $XCURSOR_THEME)"},
    {"ui", "theme", "one-dark (empty: LUMEN_THEME, else One Dark)"},
    {"background", "spec", "lumen | #RRGGBB | gradient:… | image:PATH"},
    {"idle", "lock-command", "swaylock -f (empty: no locking)"},
};

/// The example for a string row, or null.
[[nodiscard]] const char* example_of(std::string_view section, std::string_view key) {
    for (const auto& e : k_string_examples)
        if (e[0] == section && e[1] == key)
            return e[2].data();
    return nullptr;
}

/// The description for `key`, or null.
[[nodiscard]] const char* description_of(std::string_view key) {
    for (const auto& [k, text] : k_descriptions)
        if (k == key)
            return text.data();
    return nullptr;
}

/// "repeat-rate" → "Repeat rate", the overrides above taking precedence. Interned once.
///
/// The storage is a deque, not a vector: every one of these labels is shorter than
/// libstdc++'s 16-byte small-string buffer, so a `std::string` inside a growing vector
/// keeps its characters inline — and the reallocation that steals them is what the
/// previous `push_back` did, leaving every earlier label a dangling pointer mid-string
/// ("Tile" rendered "ile", "appearance" rendered a fragment). A deque never moves its
/// elements, so a returned `c_str()` stays valid for the process.
[[nodiscard]] const char* intern_label(std::string_view key) {
    static std::deque<std::string> g_interned; // filled during catalog(), then stable
    for (const auto& [k, label] : k_label_overrides)
        if (k == key)
            return label.data();
    std::string out;
    out.reserve(key.size());
    for (std::size_t i = 0; i < key.size(); ++i) {
        const char c = key[i];
        out.push_back(i == 0 || key[i - 1] == '-' ? (c >= 'a' && c <= 'z') ? char(c - 32) : c
                                                  : c == '-' ? ' ' : c);
    }
    g_interned.push_back(std::move(out));
    return g_interned.back().c_str();
}

constexpr const char* k_pointer_section_names[3] = {"input.touchpad", "input.mouse",
                                                    "input.trackpoint"};

/// A pointer section's field mask — the same keys the schema's parser accepts per class.
[[nodiscard]] bool section_accepts(unsigned section, std::string_view key) {
    static constexpr std::string_view k_mouse[] = {"natural-scroll", "accel-profile",
                                                   "accel-speed", "left-handed",
                                                   "middle-emulation", "scroll-factor"};
    static constexpr std::string_view k_trackpoint[] = {"accel-profile", "accel-speed",
                                                        "scroll-factor"};
    if (section == 0)
        return true;
    const std::span<const std::string_view> mask =
        section == 1 ? std::span<const std::string_view>{k_mouse}
                     : std::span<const std::string_view>{k_trackpoint};
    return std::find(mask.begin(), mask.end(), key) != mask.end();
}

/// A key's unit for the readout ("", when none).
[[nodiscard]] const char* unit_of(const char* section, const char* key) {
    const std::string_view k = key;
    if (k == "repeat-rate" || k == "repeat-delay" || k == "open-delay")
        return "ms";
    if (k == "timeout" || k == "timeout-low" || k == "critical-timeout")
        return "s";
    if (k == "blank-after" || k == "blank-locked-after")
        return "s";
    if (k == "size" || k == "gaps" || k == "edge-snap-distance" || k == "edge-snap-corner")
        return "px";
    (void)section;
    return "";
}

/// The pane and group header a section renders under (ADR-013 §5.5's table).
void assign_section(std::string_view section, pane_id& owner, const char*& group) {
    struct section_route {
        std::string_view section;
        pane_id pane;
        const char* group;
    };
    static constexpr section_route k_routes[] = {
        {"input.keyboard", pane_id::input, "Keyboard"},
        {"input.touchpad", pane_id::input, "Touchpad"},
        {"input.mouse", pane_id::input, "Mouse"},
        {"input.trackpoint", pane_id::input, "Trackpoint"},
        {"cursor", pane_id::appearance, "Cursor"},
        {"ui", pane_id::appearance, "Theme & density"},
        {"clock", pane_id::appearance, "Clock"},
        {"background", pane_id::appearance, "Background"},
        {"panel", pane_id::appearance, "Panel"},
        {"output", pane_id::displays, "Per-output rendering"},
        {"focus", pane_id::windows, "Focus"},
        {"windows", pane_id::windows, "Snapping"},
        {"tiling", pane_id::windows, "Tiling"},
        {"workspaces", pane_id::windows, "Workspaces"},
        {"switcher", pane_id::windows, "Window switcher"},
        {"animations", pane_id::windows, "Animations"},
        {"notifications", pane_id::notifications, "Notifications"},
        {"idle", pane_id::idle, "Idle"},
        {"general", pane_id::session, "General"},
    };
    for (const section_route& r : k_routes)
        if (r.section == section) {
            owner = r.pane;
            group = r.group;
            return;
        }
    owner = pane_id::session;
    group = "General";
}

} // namespace

// ── catalog (public: the anon-namespace helpers must come first) ───────────────────────

namespace {

std::vector<row_ref> g_catalog; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)
/// Catalog row index → `session` string-buffer slot (`k_no_row`: no slot), for the
/// schema's string keys.
unsigned g_string_slots[128]{}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)

/// This file's channel (main.cpp declares its own in its translation unit) — for the one
/// warning build_catalog can raise.
constexpr lx::trace::category log_settings{"settings"};

void build_catalog() {
    g_catalog.clear();
    g_catalog.reserve(96);
    const auto push = [&](row_ref r) {
        std::string s;
        if (r.desc)
            s = std::string(r.desc->section) + ' ' + r.desc->key + ' ' + r.label;
        else
            s = std::string(k_pointer_section_names[r.pointer_section]) + ' ' + r.pdesc->key +
                ' ' + r.label;
        for (char& c : s)
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        std::snprintf(r.search, sizeof(r.search), "%s", s.c_str());
        if (r.desc)
            r.unit = unit_of(r.desc->section, r.desc->key);
        else
            r.unit = unit_of(k_pointer_section_names[r.pointer_section], r.pdesc->key);
        assign_section(r.desc ? std::string_view(r.desc->section)
                              : std::string_view(k_pointer_section_names[r.pointer_section]),
                       r.owner, r.group);
        g_catalog.push_back(std::move(r));
    };

    for (const cfg::key_desc& d : cfg::schema_keys()) {
        row_ref r{};
        r.desc = &d;
        r.label = intern_label(d.key);
        r.description = description_of(d.key);
        push(std::move(r));
    }
    for (unsigned section = 0; section < 3; ++section)
        for (const cfg::pointer_key_desc& p : cfg::pointer_keys()) {
            if (!section_accepts(section, p.key))
                continue;
            row_ref r{};
            r.pdesc = &p;
            r.pointer_section = section;
            r.label = intern_label(p.key);
            push(std::move(r));
        }
    // The string rows take their buffer slots in catalog order, the integer rows follow
    // and then the number rows (their spinners edit through a buffer too); a row past the
    // cap gets k_no_row (read-only) — never another row's buffer.
    for (unsigned& s : g_string_slots)
        s = session::k_no_row;
    unsigned slot = 0;
    const auto take = [&](unsigned i) {
        if (slot >= session::k_max_string_rows) {
            log_settings.warn("settings: more than {} editable keys, the session holds {} — "
                              "the rest render read-only",
                              session::k_max_string_rows + 1, session::k_max_string_rows);
            return;
        }
        g_string_slots[i] = slot++;
    };
    for (unsigned i = 0; i < g_catalog.size() && i < std::size(g_string_slots); ++i) {
        if (g_catalog[i].desc && g_catalog[i].desc->kind == cfg::value_kind::string)
            take(i);
    }
    for (unsigned i = 0; i < g_catalog.size() && i < std::size(g_string_slots); ++i) {
        if (g_catalog[i].desc && g_catalog[i].desc->kind == cfg::value_kind::integer)
            take(i);
    }
    for (unsigned i = 0; i < g_catalog.size() && i < std::size(g_string_slots); ++i) {
        const cfg::value_kind k =
            g_catalog[i].desc ? g_catalog[i].desc->kind : g_catalog[i].pdesc->kind;
        if (k == cfg::value_kind::number)
            take(i);
    }
}

/// Everything a control needs about a row's field, descriptor or not.
struct field_spec {
    cfg::value_kind kind = cfg::value_kind::boolean;
    double lo = 0.0;
    double hi = 0.0;
    const char* const* names = nullptr;
    unsigned name_count = 0;
    unsigned capacity = 0;
    cfg::reload_class reload = cfg::reload_class::live;
};

[[nodiscard]] field_spec spec_of(const row_ref& r) {
    if (r.desc)
        return {r.desc->kind, r.desc->lo, r.desc->hi, r.desc->names, r.desc->name_count,
                r.desc->capacity, r.desc->reload};
    return {r.pdesc->kind, r.pdesc->lo, r.pdesc->hi, r.pdesc->names, r.pdesc->name_count, 0,
            cfg::reload_class::live};
}

/// One step of a number key's spinner. Zed's `NumberField` steps an `f32` by a fixed
/// increment; the schema carries only the range, so the step is named per key where the
/// range alone would pick a poor one, else a 1-2-5 step near a fortieth of the range.
[[nodiscard]] double number_step(const row_ref& r) {
    const std::string_view key = r.desc ? std::string_view(r.desc->key)
                                        : std::string_view(r.pdesc->key);
    if (key == "master-ratio" || key == "damping-ratio" || key == "scroll-factor")
        return 0.05;
    if (key == "accel-speed")
        return 0.1;
    if (key == "ui-font-size")
        return 1.0;
    if (key == "stiffness")
        return 50.0;
    const field_spec spec = spec_of(r);
    const double raw = (spec.hi - spec.lo) / 40.0;
    if (!(raw > 0.0))
        return 1.0;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 5.0, 10.0})
        if (m * mag >= raw)
            return m * mag;
    return 10.0 * mag;
}

/// A number as its spinner shows it: the step's decimals, no exponent ("0.55", "800").
[[nodiscard]] std::string number_text(double v, double step) {
    int decimals = 0;
    for (double s = step; decimals < 4 && s < 0.999999; s *= 10.0)
        ++decimals;
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f", decimals, v);
    return text;
}

} // namespace

namespace settings {

const std::vector<row_ref>& catalog() {
    static const bool g_built = [] {
        build_catalog();
        return true;
    }();
    (void)g_built;
    return g_catalog;
}

unsigned string_slot(unsigned row) {
    return row < std::size(g_string_slots) ? g_string_slots[row] : session::k_no_row;
}

void set_active_session(session* s) { g_session = s; }

session* active_session() { return g_session; }

bool row_matches(const row_ref& r, std::string_view query) {
    if (query.empty())
        return true;
    std::string_view text = r.search;
    for (const char q : query) {
        if (q == ' ')
            continue;
        const auto at = text.find(q);
        if (at == std::string_view::npos)
            return false;
        text.remove_prefix(at + 1);
    }
    return true;
}

} // namespace settings

// ── session ────────────────────────────────────────────────────────────────────────────

namespace {

/// The value `row`'s descriptor points at in `c` (the pointer sections through their class
/// struct; the parser's own read/write contract: bool / int / double / char / uchar).
[[nodiscard]] void* field_of(cfg::config_snapshot& c, const row_ref& r) {
    if (r.desc)
        return r.desc->field(c);
    cfg::pointer_settings& p = r.pointer_section == 0   ? c.touchpad
                               : r.pointer_section == 1 ? c.mouse
                                                        : c.trackpoint;
    return r.pdesc->field(p);
}


/// Writes `text` to `path` the way a configuration file has to be written, and returns why
/// it did not when it did not (null on success).
///
/// Four things a plain `ofstream` gets wrong here:
///
/// * A symlinked `config.toml` (the usual dotfiles arrangement: `~/.config/lumen/config.toml`
///   → `~/dotfiles/lumen.toml`). Renaming over the path would replace the *link* with a
///   regular file, and the next `git status` in the dotfiles repository would show the file
///   deleted — the edit never reaching it. The link is resolved first, so the rename lands in
///   the directory that really holds the file.
/// * The file's mode. A temp file created with the default mode and renamed into place
///   silently resets a 0600 config (a file holding a lock command, a token) to 0644.
/// * The directory entry. Renaming is atomic for the file but not durable until the
///   directory itself is fsynced; a crash just after the edit otherwise leaves the old file.
/// * The failure. `rename` over a read-only file, a full disk and a missing parent all end at
///   the same boolean, and the pane then says "saved" for a write that did not take.
[[nodiscard]] const char* write_config_file(const char* path, std::string_view text) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path target{path};
    // Through a symlink: the file the link names is what a person edits.
    for (unsigned hops = 0; hops < 8; ++hops) {
        const fs::file_status st = fs::symlink_status(target, ec);
        if (ec || st.type() != fs::file_type::symlink)
            break;
        const fs::path to = fs::read_symlink(target, ec);
        if (ec)
            return "config.toml links somewhere unreadable";
        target = to.is_absolute() ? to : target.parent_path() / to;
    }
    // The first edit creates the user layer: its directory may not exist yet.
    if (!target.has_parent_path())
        return "config.toml has no directory";
    fs::create_directories(target.parent_path(), ec);
    if (ec)
        return "the configuration directory cannot be created";

    // The mode to keep: the file's own when it exists, else the umask's default.
    mode_t mode = 0644;
    struct stat before{};
    if (::stat(target.c_str(), &before) == 0)
        mode = before.st_mode & 07777;

    fs::path tmp = target;
    tmp += ".settings-tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0)
        return "the temporary file cannot be created";
    std::size_t off = 0;
    bool ok = true;
    while (off < text.size()) {
        const ssize_t n = ::write(fd, text.data() + off, text.size() - off);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ok = false;
            break;
        }
        off += static_cast<std::size_t>(n);
    }
    // The mode again explicitly: `open`'s argument is masked by the umask, and a stricter
    // umask would narrow a file this edit is only rewriting.
    if (ok && ::fchmod(fd, mode) != 0)
        ok = false;
    if (ok && ::fsync(fd) != 0)
        ok = false;
    ::close(fd);
    if (!ok) {
        ::unlink(tmp.c_str());
        return "the file cannot be written (permissions or disk space)";
    }
    if (::rename(tmp.c_str(), target.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return "the file cannot be replaced";
    }
    // The rename is durable once the directory is: without this a crash loses the edit.
    const int dir = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        ::fsync(dir);
        ::close(dir);
    }
    return nullptr;
}

} // namespace

namespace settings {

void session::load_strings() {
    for (unsigned& s : string_rows_)
        s = k_no_row;
    const std::vector<row_ref>& rows = catalog();
    for (unsigned i = 0; i < rows.size() && i < std::size(g_string_slots); ++i) {
        const unsigned slot = g_string_slots[i];
        if (slot == k_no_row || slot >= k_max_string_rows)
            continue;
        string_rows_[slot] = i;
        // A pointer section's row has no `key_desc` (its numbers have slots too).
        const field_spec spec = spec_of(rows[i]);
        const void* field = ::field_of(config_, rows[i]);
        if (spec.kind == cfg::value_kind::string) {
            const char* value = static_cast<const char*>(field);
            strings_[slot].set(value ? std::string_view(value) : std::string_view{});
        } else if (spec.kind == cfg::value_kind::integer) {
            char text[24];
            std::snprintf(text, sizeof(text), "%d", *static_cast<const int*>(field));
            strings_[slot].set(text);
        } else if (spec.kind == cfg::value_kind::number) {
            strings_[slot].set(
                number_text(*static_cast<const double*>(field), number_step(rows[i])));
        }
    }
    // The query is not reset here — the constructor clears it once.
}

/// The text slot of the integer row `row`, or k_no_row.
[[nodiscard]] unsigned int_slot(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size() || row >= std::size(g_string_slots) ||
        !rows[row].desc || rows[row].desc->kind != cfg::value_kind::integer)
        return session::k_no_row;
    return g_string_slots[row];
}

/// The text slot of the number row `row` (a pointer section's too), or k_no_row.
[[nodiscard]] unsigned number_slot(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size() || row >= std::size(g_string_slots) ||
        spec_of(rows[row]).kind != cfg::value_kind::number)
        return session::k_no_row;
    return g_string_slots[row];
}

void* session::field_of(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return nullptr;
    return ::field_of(config_, rows[row]);
}

void session::load_from_files() {
    namespace cfg = lx::config;
    const cfg::config_location where = cfg::locate_config();
    if (where.disabled)
        return; // LUMEN_CONFIG=0: the defaults, in memory only
    cfg::config_text text{};
    cfg::diagnostics d{};
    if (!cfg::read_config(where, text, d) || text.layers.empty())
        return; // an unreadable layer: the compositor refuses it too; show the defaults
    cfg::config_snapshot parsed{};
    if (!cfg::parse_config(text, parsed, d))
        return; // a syntax error on disk: the compositor keeps its previous config; the
                // pane shows the defaults until the file is valid
    config_ = parsed;
    load_strings();
    if (!where.user_file.path[0])
        return;
    std::snprintf(user_file_, sizeof(user_file_), "%s", where.user_file.path);
    user_file_disabled_ = false;
}

void session::reload_effective() {
    namespace cfg = lx::config;
    if (!forced_user_file_) {
        load_from_files();
        return;
    }
    // A test's temp file is the whole truth (load_from_files would locate the real
    // layers instead).
    const char* why = nullptr;
    bool missing = false;
    std::string content;
    cfg::config_text one{};
    cfg::diagnostics d{};
    cfg::config_snapshot parsed{};
    if (cfg::read_file(user_file_, content, why, missing) && !missing &&
        one.add_layer(user_file_, content) && cfg::parse_config(one, parsed, d)) {
        config_ = parsed;
        load_strings();
    }
}

bool session::write_key(unsigned row, const lx::config::edit_value& v) {
    namespace cfg = lx::config;
    if (user_file_disabled_)
        return false;
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return false;
    const row_ref& r = rows[row];
    const char* section = r.desc ? r.desc->section : k_pointer_section_names[r.pointer_section];
    const char* key = r.desc ? r.desc->key : r.pdesc->key;

    // The user layer's bytes (a missing file splices into empty text: the first edit
    // creates it).
    std::string text;
    {
        const char* why = nullptr;
        bool missing = false;
        std::string content;
        if (cfg::read_file(user_file_, content, why, missing) && !missing)
            text = std::move(content);
        else if (!missing)
            return false; // unreadable: the compositor refuses it too; nothing to splice
    }
    cfg::edit_report report{};
    const std::string edited = cfg::splice_key(text, section, key, v, report);
    if (report.status != cfg::edit_status::ok)
        return false;

    // Verify before the write: the edited layer must parse, without errors, and give the
    // value that was asked for (§4.3's "never write a file whose meaning was not
    // verified") — into a probe, not `config_`: a refusal leaves the rows showing the
    // effective configuration, lower layers included.
    {
        cfg::config_text one{};
        cfg::diagnostics d{};
        cfg::config_snapshot probe{};
        if (!one.add_layer(user_file_, edited) || !cfg::parse_config(one, probe, d) ||
            d.errors())
            return false;
        // The splice changed exactly the line it meant to (the value round-trips).
        void* f = ::field_of(probe, r);
        if (!f)
            return false;
        const field_spec spec = spec_of(r);
        switch (v.type) {
        case cfg::edit_value::kind::boolean:
            if (*static_cast<bool*>(f) != v.b)
                return false;
            break;
        case cfg::edit_value::kind::integer:
            if (*static_cast<int*>(f) != static_cast<int>(v.i))
                return false;
            break;
        case cfg::edit_value::kind::number:
            if (std::abs(*static_cast<double*>(f) - v.d) > 1e-9)
                return false;
            break;
        case cfg::edit_value::kind::word:
            if (spec.name_count &&
                *static_cast<unsigned char*>(f) >= spec.name_count)
                return false;
            break;
        case cfg::edit_value::kind::string:
            if (std::string_view(static_cast<const char*>(f)) != v.text)
                return false;
            break;
        case cfg::edit_value::kind::string_list:
            break;
        }
    }

    // Atomic write (output_config_store's pattern). Human-frequency edits of a ≤ 256 KiB
    // file: synchronous, on the UI thread. A failure is reported, not swallowed — a pane
    // that says "saved" over a write that did not take is worse than one that says why.
    if (const char* why = write_config_file(user_file_, edited)) {
        std::snprintf(error_, sizeof(error_), "%s", why);
        return false;
    }
    error_[0] = '\0';
    // The file is the truth now: the rows re-read the effective configuration.
    reload_effective();
    save_ = save_state::written;
    return true;
}

void session::repaint() {
    if (save_ != save_state::memory_only)
        save_ = save_state::memory_only;
    refresh();
}

void session::set_bool(unsigned row, bool v) {
    if (write_key(row, lx::config::edit_value::boolean(v))) {
        const std::vector<row_ref>& rows = catalog();
        if (panel_service_fn_ && row < rows.size() && rows[row].desc &&
            std::strcmp(rows[row].desc->section, "panel") == 0 &&
            std::strcmp(rows[row].desc->key, "enable") == 0)
            panel_service_fn_(v, panel_service_user_);
        return written();
    }
    if (void* f = field_of(row))
        *static_cast<bool*>(f) = v;
    repaint();
}

void session::set_int(unsigned row, int v) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const field_spec spec = spec_of(rows[row]);
    v = std::clamp(v, static_cast<int>(spec.lo), static_cast<int>(spec.hi));
    // The spinner's buffer takes the canonical text either way.
    const unsigned slot = int_slot(row);
    if (slot != k_no_row) {
        char text[24];
        std::snprintf(text, sizeof(text), "%d", v);
        (void)string_buffer(slot).assign(text);
    }
    if (write_key(row, lx::config::edit_value::integer(v)))
        return written();
    *static_cast<int*>(field_of(row)) = v;
    repaint();
}

void session::step_int(unsigned row, int delta) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    set_int(row, *static_cast<const int*>(rows[row].desc->field(config_)) + delta);
}

void session::commit_int(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const unsigned slot = int_slot(row);
    if (slot == k_no_row)
        return;
    const char* text = string_buffer(slot).storage.data();
    char* end = nullptr;
    const long parsed = text ? std::strtol(text, &end, 10) : 0L;
    if (!text || end == text || (end && *end != '\0')) {
        // Not a number: the field shows the snapshot's value again.
        set_int(row, *static_cast<const int*>(rows[row].desc->field(config_)));
        refresh();
        return;
    }
    set_int(row, static_cast<int>(std::clamp<long>(parsed, std::numeric_limits<int>::min(),
                                                   std::numeric_limits<int>::max())));
}

void session::set_number(unsigned row, double v) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const field_spec spec = spec_of(rows[row]);
    const double step = number_step(rows[row]);
    // On the step's grid (0.55 + 0.05 is 0.6000000000000001 otherwise), then in range.
    v = std::round(v / step) * step;
    v = std::clamp(v, spec.lo, spec.hi);
    const std::string text = number_text(v, step);
    v = std::strtod(text.c_str(), nullptr); // what the file will say is what we hold
    if (const unsigned slot = number_slot(row); slot != k_no_row)
        (void)string_buffer(slot).assign(text.c_str());
    if (write_key(row, lx::config::edit_value::number(v)))
        return written();
    *static_cast<double*>(field_of(row)) = v;
    repaint();
}

void session::step_number(unsigned row, int delta) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const double now = *static_cast<const double*>(::field_of(config_, rows[row]));
    set_number(row, now + delta * number_step(rows[row]));
}

void session::commit_number(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const unsigned slot = number_slot(row);
    if (slot == k_no_row)
        return;
    const char* text = string_buffer(slot).storage.data();
    char* end = nullptr;
    const double parsed = text ? std::strtod(text, &end) : 0.0;
    if (!text || end == text || (end && *end != '\0') || !std::isfinite(parsed)) {
        // Not a number: the field shows the snapshot's value again.
        set_number(row, *static_cast<const double*>(::field_of(config_, rows[row])));
        refresh();
        return;
    }
    set_number(row, parsed);
}

void session::set_enum(unsigned row, unsigned v) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const field_spec spec = spec_of(rows[row]);
    v = std::min(v, spec.name_count ? spec.name_count - 1u : 0u);
    const bool ui_row = rows[row].desc && std::strcmp(rows[row].desc->section, "ui") == 0;
    if (write_key(row, lx::config::edit_value::word(spec.names[v]))) {
        if (ui_row)
            apply_ui_live();
        return written();
    }
    *static_cast<unsigned char*>(field_of(row)) = static_cast<unsigned char>(v);
    repaint();
}

void session::commit_string(unsigned row) {
    const std::vector<row_ref>& rows = catalog();
    if (row >= rows.size())
        return;
    const field_spec spec = spec_of(rows[row]);
    const unsigned slot = string_slot(row);
    if (slot == k_no_row)
        return; // no buffer of its own (past the cap): nothing to commit
    string_field& f = slot_buffer(slot);
    // Empty is a value most string keys document (the system default, no locking, …);
    // where it is not, the edit is refused and the field refills with what runs now.
    if (f.storage[0] == '\0' && rows[row].desc &&
        std::strcmp(rows[row].desc->section, "background") == 0 &&
        std::strcmp(rows[row].desc->key, "spec") == 0) {
        const char* value =
            static_cast<const char*>(rows[row].desc->field(config_));
        f.set(value ? std::string_view(value) : std::string_view{});
        refresh();
        return;
    }
    if (write_key(row, lx::config::edit_value::string(f.storage))) {
        // The snapshot now carries the file's value; the input keeps typing in its buffer.
        if (rows[row].desc && std::strcmp(rows[row].desc->section, "ui") == 0)
            apply_ui_live();
        written();
        return;
    }
    std::snprintf(static_cast<char*>(field_of(row)), spec.capacity ? spec.capacity : 560, "%s",
                  f.storage);
    repaint();
}

std::vector<std::string> session::g_installed; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)

void session::apply_ui_live(bool theme_too) {
    const lx::config::ui_settings& ui = config_.ui;
    const std::string name =
        ui.theme[0]
            ? std::string(ui.theme)
            : std::string(ui.appearance == lx::config::ui_appearance::light ? "one-light"
                                                                            : "one-dark");
    if (name == live_theme_ && ui.appearance == live_appearance_ &&
        ui.density == live_density_)
        return;
    live_theme_ = name;
    live_appearance_ = ui.appearance;
    live_density_ = ui.density;
    if (theme_too) {
        if (name == "one-dark") {
            set_active_builtin_theme(lx::ui::appearance::dark);
        } else if (name == "one-light") {
            set_active_builtin_theme(lx::ui::appearance::light);
        } else if (auto loaded = lx::ui::load_theme_file(name.c_str())) {
            set_active_theme(std::move(loaded).value());
        }
        // A theme file that does not load: the row keeps its value and the app keeps the
        // previous theme (the file write already happened; the compositor and the shell
        // apply it on their side and report).
    }
    switch (ui.density) {
    case lx::config::ui_density_kind::compact: set_ui_density(lx::ui::density::compact); break;
    case lx::config::ui_density_kind::comfortable:
        set_ui_density(lx::ui::density::comfortable);
        break;
    case lx::config::ui_density_kind::regular:
    default: set_ui_density(lx::ui::density::standard); break;
    }
    refresh();
}

std::string session::user_theme_dir() {
    const char* home = std::getenv("XDG_CONFIG_HOME");
    const std::string base =
        home && home[0] ? home : [] {
            const char* h = std::getenv("HOME");
            return h && h[0] ? std::string(h) + "/.config" : std::string{};
        }();
    if (base.empty())
        return {};
    const std::filesystem::path dir = std::filesystem::path(base) / "lumen" / "themes";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.string();
}

const std::vector<std::string>& session::installed_themes() {
    if (g_installed.empty()) {
        g_installed.push_back("one-dark");
        g_installed.push_back("one-light");
        const std::string dir = user_theme_dir();
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            std::string name = entry.path().filename().string();
            if (name.size() > 8 && name.ends_with(".lxtheme"))
                g_installed.push_back(name.substr(0, name.size() - 8));
        }
    }
    return g_installed;
}

void session::import_theme(std::string_view json_path) {
    namespace fs = std::filesystem;
    const fs::path input{json_path};
    if (json_path.empty() || !fs::exists(input)) {
        import_status_ = "No such file.";
        refresh();
        return;
    }
    // The output name: the input's stem (my-theme.json → my-theme).
    std::string stem = input.stem().string();
    for (char& c : stem)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_'))
            c = '-';
    if (stem.empty()) {
        import_status_ = "The file name has no usable characters.";
        refresh();
        return;
    }
    const std::string out = user_theme_dir() + "/" + stem + ".lxtheme";
    const lx::ui::theme_compiler compiler{};
    const auto report = compiler.compile({input.c_str(), out.c_str(), nullptr});
    if (!report) {
        import_status_ = frame_format("That file is not a Zed theme family ({}).",
                                      report.get_error().message);
        refresh();
        return;
    }
    // Installed: refresh the list, load it live, write [ui].theme (the shell and the
    // applications that start later follow).
    g_installed.clear();
    (void)installed_themes();
    if (auto loaded = lx::ui::load_theme_file(out.c_str()))
        set_active_theme(std::move(loaded).value());
    import_status_ = frame_format("Compiled {} ({} fallbacks applied) — installed and active.",
                                  stem, report.value().fallbacks.size());
    // [ui].theme = the compiled file, through the same write path as a row edit.
    const std::vector<row_ref>& rows = catalog();
    for (unsigned i = 0; i < rows.size(); ++i) {
        if (rows[i].desc && std::strcmp(rows[i].desc->section, "ui") == 0 &&
            std::strcmp(rows[i].desc->key, "theme") == 0) {
            const unsigned slot = string_slot(i);
            if (slot != k_no_row)
                slot_buffer(slot).set(out);
            commit_string(i);
            break;
        }
    }
    refresh();
}

lx::config::combo session::binding_of_action(unsigned index) const {
    const std::span<const lx::config::action_info> all = lx::config::actions();
    if (index >= all.size())
        return {};
    lx::config::combo fallback{};
    for (const lx::config::binding& b : config_.bindings) {
        if (b.action != all[index].id)
            continue;
        if (b.layer != lx::config::k_no_layer)
            return b.keys; // the effective (user) one
        if (combo_empty(fallback))
            fallback = b.keys; // the first default
    }
    return fallback;
}

std::string_view session::binding_is_user(const lx::config::combo& c) const {
    for (const lx::config::binding& b : config_.bindings)
        if (b.keys == c && b.layer != lx::config::k_no_layer)
            return "from the user layer";
    return {};
}

bool session::user_layer_text(std::string& out) const {
    const char* why = nullptr;
    bool missing = false;
    std::string content;
    if (!lx::config::read_file(user_file_, content, why, missing))
        return missing; // a missing layer splices into empty text; an unreadable one fails
    if (!missing)
        out = std::move(content);
    return true;
}

bool session::commit_layer(const std::string& edited) {
    // Verify before the write: the edited layer must parse without errors (§4.3) — into a
    // probe; `config_` re-reads the layers after the write instead.
    {
        lx::config::config_text one{};
        lx::config::diagnostics d{};
        lx::config::config_snapshot probe{};
        if (!one.add_layer(user_file_, edited) ||
            !lx::config::parse_config(one, probe, d) || d.errors())
            return false;
    }
    if (const char* why = write_config_file(user_file_, edited)) {
        std::snprintf(error_, sizeof(error_), "%s", why);
        return false;
    }
    error_[0] = '\0';
    reload_effective();
    save_ = save_state::written;
    return true;
}

bool session::capture_binding_key(unsigned sym, unsigned mods, bool pressed, bool repeated) {
    namespace cfg = lx::config;
    if (!capturing_binding_ || editing_action_ == k_no_row)
        return false;
    if (repeated)
        return true;
    mods &= cfg::k_mods_all; // Caps/Num Lock never belong to a binding.
    unsigned modifier = 0;
    switch (sym) {
    case 0xffe1: case 0xffe2: modifier = cfg::mod_shift; break;
    case 0xffe3: case 0xffe4: modifier = cfg::mod_ctrl; break;
    case 0xffe9: case 0xffea: modifier = cfg::mod_alt; break;
    case 0xffeb: case 0xffec: modifier = cfg::mod_super; break;
    default: break;
    }
    cfg::combo combo{};
    if (modifier) {
        if (pressed) {
            if ((mods & ~modifier) == 0 && tap_keysym_ == 0) {
                tap_keysym_ = sym;
                tap_mod_ = modifier;
            } else {
                tap_keysym_ = tap_mod_ = 0;
            }
            return true;
        }
        // wl_keyboard.modifiers may follow the release, so the released bit can
        // still be set in this event. Other held modifiers disqualify a tap.
        if (tap_keysym_ != sym || (mods & ~modifier) != 0) {
            tap_keysym_ = tap_mod_ = 0;
            return true;
        }
        combo = {cfg::combo_kind::tap, tap_mod_, 0};
        tap_keysym_ = tap_mod_ = 0;
    } else {
        if (!pressed)
            return true;
        tap_keysym_ = tap_mod_ = 0;
        if (sym == cfg::keysym::escape && mods == 0) {
            cancel_edit_action();
            return true;
        }
        if (sym == cfg::keysym::backspace && mods == 0) {
            edit_.set({});
            error_[0] = '\0';
            refresh();
            return true;
        }
        // Lock/group selectors are state changes, never a configurable modifier tap.
        if (sym == 0 || sym == 0xffe5 || sym == 0xffe6 || sym == 0xff7f ||
            sym == 0xfe03 || sym == 0xff7e || (sym >= 0xfe01 && sym <= 0xfe13))
            return true;
        combo = {cfg::combo_kind::key, mods, sym};
    }
    char canon[64]{};
    cfg::format_combo(combo, canon, sizeof(canon));
    cfg::combo parsed{};
    const char* why = nullptr;
    if (!cfg::parse_combo(canon, parsed, why)) {
        std::snprintf(error_, sizeof(error_), "This key has no binding name");
    } else {
        cfg::format_combo(parsed, canon, sizeof(canon));
        edit_.set(canon);
        error_[0] = '\0';
        if (cfg::reserved(parsed))
            std::snprintf(error_, sizeof(error_), "%s is reserved by Lumen", canon);
    }
    // The editor's buffer holds the combo; nothing is applied until Apply writes it.
    refresh();
    return true;
}

void session::apply_edit_action() {
    stop_binding_capture();
    namespace cfg = lx::config;
    const std::span<const cfg::action_info> all = cfg::actions();
    if (editing_action_ >= all.size())
        return;
    const cfg::action_info& action = all[editing_action_];
    const std::string_view typed = edit_.buffer.view();

    // Empty: the action becomes unbound ("none" removes the default binding's line).
    cfg::combo combo{};
    char canon[64]{};
    if (!typed.empty()) {
        const char* why = nullptr;
        if (!cfg::parse_combo(typed, combo, why)) {
            std::snprintf(error_, sizeof(error_), "%s", why ? why : "not a combination");
            refresh();
            return;
        }
        if (cfg::reserved(combo)) {
            cfg::format_combo(combo, canon, sizeof(canon));
            std::snprintf(error_, sizeof(error_),
                          "%s is Lumen's own (the ways out of a stuck session)", canon);
            refresh();
            return;
        }
        if (action.pointer && combo.kind != cfg::combo_kind::button) {
            std::snprintf(error_, sizeof(error_), "%s needs a pointer button (…+BTN_LEFT)",
                          action.name);
            refresh();
            return;
        }
        if (!action.pointer && combo.kind == cfg::combo_kind::button) {
            std::snprintf(error_, sizeof(error_), "%s is keyboard-only", action.name);
            refresh();
            return;
        }
        cfg::format_combo(combo, canon, sizeof(canon));
    }

    // The target combo bound to a different action: a conflict (clear that one first).
    for (const cfg::binding& b : config_.bindings) {
        if (typed.empty() || !(b.keys == combo) || b.action == cfg::action_id::none)
            continue;
        const cfg::action_info* other = nullptr;
        for (const cfg::action_info& a : all)
            if (a.id == b.action)
                other = &a;
        if (other && other->id != action.id) {
            std::snprintf(error_, sizeof(error_), "%s is bound to %s — unbind it there first",
                          canon, other->name);
            refresh();
            return;
        }
    }

    if (user_file_disabled_) {
        std::snprintf(error_, sizeof(error_), "No writable config.toml — nothing changed");
        refresh();
        return;
    }
    std::string text;
    if (!user_layer_text(text)) {
        std::snprintf(error_, sizeof(error_), "config.toml cannot be read");
        refresh();
        return;
    }
    cfg::edit_report report{};
    if (typed.empty()) {
        // "none" on the action's current canonical combo removes the default binding.
        const cfg::combo previous = binding_of_action(editing_action_);
        char prev_canon[64];
        cfg::format_combo(previous, prev_canon, sizeof(prev_canon));
        const std::string prev_key = "\"" + std::string(prev_canon) + "\"";
        const std::string edited = cfg::splice_key(text, "bindings", prev_key,
                                                   cfg::edit_value::string("none"), report);
        if (report.status != cfg::edit_status::ok || !commit_layer(edited)) {
            std::snprintf(error_, sizeof(error_), "Writing the file failed");
            refresh();
            return;
        }
    } else {
        // The value: "action", or "action 1" for the index actions (their own argument
        // field is a later refinement; 1 is the workspace default).
        std::string value = action.name;
        if (action.arg == cfg::action_arg::index)
            value += " 1";
        const std::string key = "\"" + std::string(canon) + "\"";
        const std::string edited =
            cfg::splice_key(text, "bindings", key, cfg::edit_value::string(value), report);
        if (report.status != cfg::edit_status::ok || !commit_layer(edited)) {
            std::snprintf(error_, sizeof(error_), "Writing the file failed");
            refresh();
            return;
        }
    }
    written();
    error_[0] = '\0';
    editing_action_ = k_no_row;
    refresh();
}

void session::reset_binding(unsigned index) {
    const lx::config::combo current = binding_of_action(index);
    if (user_file_disabled_) {
        reset_note_ = "No writable config.toml.";
        refresh();
        return;
    }
    char canon[64];
    lx::config::format_combo(current, canon, sizeof(canon));
    const std::string key = "\"" + std::string(canon) + "\"";
    lx::config::edit_report report{};
    std::string text;
    if (!user_layer_text(text)) {
        reset_note_ = "config.toml cannot be read.";
        refresh();
        return;
    }
    const std::string edited = lx::config::remove_key(text, "bindings", key, report);
    if (report.line == 0) {
        reset_note_ = "Its binding is not from the user layer — nothing to reset.";
        refresh();
        return;
    }
    if (!commit_layer(edited)) {
        reset_note_ = "Writing the file failed.";
        refresh();
        return;
    }
    reset_note_.clear();
    written();
}

} // namespace settings

// ── value formatting ───────────────────────────────────────────────────────────────────

namespace {

[[nodiscard]] bool read_bool(const row_ref& r, const cfg::config_snapshot& c) {
    return *static_cast<const bool*>(field_of(const_cast<cfg::config_snapshot&>(c), r));
}

[[nodiscard]] int read_int(const row_ref& r, const cfg::config_snapshot& c) {
    return *static_cast<const int*>(field_of(const_cast<cfg::config_snapshot&>(c), r));
}

[[nodiscard]] double read_number(const row_ref& r, const cfg::config_snapshot& c) {
    return *static_cast<const double*>(field_of(const_cast<cfg::config_snapshot&>(c), r));
}

[[nodiscard]] unsigned read_enum(const row_ref& r, const cfg::config_snapshot& c) {
    return *static_cast<const unsigned char*>(field_of(const_cast<cfg::config_snapshot&>(c), r));
}

/// The value text a row's readout shows ("25 ms", "0.55").
[[nodiscard]] std::string value_text(const row_ref& r, const cfg::config_snapshot& c) {
    char buf[48];
    switch (r.desc ? r.desc->kind : r.pdesc->kind) {
    case cfg::value_kind::boolean:
        return read_bool(r, c) ? "on" : "off";
    case cfg::value_kind::integer: {
        const int v = read_int(r, c);
        std::snprintf(buf, sizeof(buf), "%d", v);
        break;
    }
    case cfg::value_kind::number: {
        const double v = read_number(r, c);
        std::snprintf(buf, sizeof(buf), "%.2g", v);
        break;
    }
    case cfg::value_kind::enumeration:
        return r.desc ? cfg::enum_word(r.desc->names, r.desc->name_count, read_enum(r, c))
                      : cfg::enum_word(r.pdesc->names, r.pdesc->name_count, read_enum(r, c));
    case cfg::value_kind::string:
        return static_cast<const char*>(field_of(const_cast<cfg::config_snapshot&>(c), r));
    case cfg::value_kind::string_list:
        return "[names]";
    default:
        return "";
    }
    return std::string(buf) + (r.unit && r.unit[0] ? std::string(" ") + r.unit : std::string());
}

/// The reload badge ("next login", "next time the switcher opens"), null for `live`.
[[nodiscard]] const char* reload_badge(const row_ref& r) {
    const cfg::reload_class reload = r.desc ? r.desc->reload : cfg::reload_class::live;
    if (reload == cfg::reload_class::start)
        return "at the next login";
    if (reload == cfg::reload_class::next_open)
        return "the next time the switcher opens";
    return nullptr;
}

// ── the row framework ──────────────────────────────────────────────────────────────────

/// A value control for `row`, wired to `s`. The lambdas capture the session and the row
/// index only (24-byte handler cap); they re-read the catalog for the ranges.
[[nodiscard]] lx::ui::child value_control(const row_ref& r, unsigned index, session* s) {
    const field_spec spec = spec_of(r);
    const lx::ui::element_key key = k_row_control_base + index;
    const cfg::config_snapshot& c = s->config();
    switch (spec.kind) {
    case cfg::value_kind::boolean: {
        lx::ui::child sw = toggle_switch(read_bool(r, c))
                              .on_toggle([s, index](int v) { s->set_bool(index, v != 0); })
                              .name(r.label)
                              .key(key);
        return st_box(st_h_flex().flex_none().justify_end(), control_paint{}, {&sw, 1u});
    }
    case cfg::value_kind::enumeration: {
        // Every selector is Zed's dropdown — the trigger hugs its content, the current
        // entry's check at the row's right edge (also the two- and three-word ones).
        const std::span<const char* const> words{spec.names, spec.name_count};
        const unsigned v = read_enum(r, c);
        lx::ui::child ctl =
            drop_down(words, static_cast<int>(v))
                .open(s->open_menu() == index)
                .on_open([s, index](int) { s->set_open_menu(index); })
                .on_dismiss([s](int) { s->set_open_menu(session::k_no_row); })
                .on_select([s, index](int i) {
                    s->set_enum(index, static_cast<unsigned>(i));
                    s->set_open_menu(session::k_no_row);
                })
                .name(r.label)
                .key(key);
        return st_box(st_h_flex().flex_none().justify_end(), control_paint{}, {&ctl, 1u});
    }
    case cfg::value_kind::integer:
    case cfg::value_kind::number: {
        // Every number is Zed's `NumberField` (− value +, the field editable): integers step
        // by one, fractional keys by `number_step` on the same spinner. A row past the
        // session's buffer cap (build_catalog warned) shows its value read-only.
        const bool integer = spec.kind == cfg::value_kind::integer;
        const unsigned slot = integer ? int_slot(index) : number_slot(index);
        if (slot == session::k_no_row) {
            lx::ui::child text = st_text(frame_format("{}", value_text(r, c)),
                                         st_text_px(k_text_small), tok::text_muted, false, true);
            return st_box(st_h_flex().flex_none().justify_end(),
                          control_paint::fixed({k_transparent, k_transparent}), {&text, 1});
        }
        if (integer) {
            lx::ui::child sp = spinner(s->string_buffer(slot), read_int(r, c))
                                   .range(static_cast<int>(spec.lo), static_cast<int>(spec.hi))
                                   .on_change([s, index](int d) { s->step_int(index, d); })
                                   .on_submit([s, index](int) { s->commit_int(index); })
                                   .name(r.label)
                                   .key(key);
            return st_box(st_h_flex().flex_none().justify_end(), control_paint{}, {&sp, 1u});
        }
        const double v = read_number(r, c);
        const double step = number_step(r);
        lx::ui::child sp =
            spinner(s->string_buffer(slot), 0)
                .display(frame_format("{}", number_text(v, step)), v <= spec.lo + step * 1e-6,
                         v >= spec.hi - step * 1e-6)
                .on_change([s, index](int d) { s->step_number(index, d); })
                .on_submit([s, index](int) { s->commit_number(index); })
                .name(r.label)
                .key(key);
        return st_box(st_h_flex().flex_none().justify_end(), control_paint{}, {&sp, 1u});
    }
    case cfg::value_kind::string: {
        const unsigned slot = string_slot(index);
        if (slot == session::k_no_row) {
            // Past the session's buffer cap (build_catalog warned): the value shows,
            // it does not edit.
            lx::ui::child text = st_text(frame_format("{}", value_text(r, c)),
                                         st_text_px(k_text_small), tok::text_muted, false, true);
            return st_box(st_h_flex().flex_none().justify_end(),
                          control_paint::fixed({k_transparent, k_transparent}),
                          {&text, 1});
        }
        const char* example =
            example_of(r.desc ? std::string_view(r.desc->section)
                              : std::string_view(k_pointer_section_names[r.pointer_section]),
                       r.desc ? std::string_view(r.desc->key) : std::string_view(r.pdesc->key));
        lx::ui::child field =
            text_input()
                .buffer(s->string_buffer(slot))
                .placeholder(example ? example : "")
                .max_bytes(spec.capacity ? spec.capacity - 1u : 559u)
                .on_change([s](int) { s->refresh(); })
                .on_submit([s, index](int) { s->commit_string(index); })
                .name(r.label)
                .tab_index(0)
                .layout(st_h_flex().w(st_px16(k_field_w)).h(st_px16(32.f)))
                .border(tok::border)
                .key(key);
        // Zed's `SettingsInputField`: `h_8().min_w_64()`, right-aligned in the row.
        return st_box(st_h_flex().flex_none().justify_end(), control_paint{}, {&field, 1});
    }
    case cfg::value_kind::string_list: {
        lx::ui::child list_text = st_text(frame_format("{}", value_text(r, c)),
                                          st_text_px(k_text_small), tok::text_muted, false, true);
        return st_box(st_h_flex().flex_none().justify_end(),
                      control_paint::fixed({k_transparent, k_transparent}),
                      {&list_text, 1u});
    }
    default:
        return nullptr;
    }
}

/// One setting row (Zed's `SettingsPageItem::SettingItem`): the label at `TextSize::Default`
/// over its description at `Small`, muted and wrapping, beside the value control. Zed's
/// row has no hover fill of its own — the controls carry the interaction — and its
/// vertical rhythm is `apply_padding`'s `pt_4().pb_4()`, the rows separated by a rule.
[[nodiscard]] lx::ui::child setting_row(const row_ref& r, unsigned index, session* s,
                                        bool last_in_section = false) {
    const char* badge = reload_badge(r);
    lx::ui::child texts[3]{};
    unsigned n = 0;
    texts[n++] = st_text(r.label, st_text_px(k_text_default), tok::text);
    if (r.description)
        texts[n++] = st_text(r.description, st_text_px(k_text_small), tok::text_muted, false,
                             false, true);
    if (badge)
        texts[n++] = st_text(badge, st_text_px(k_text_small), tok::text_muted, false, false,
                             true);
    // Zed's label column is `max_w_1_2`-ish: the description wraps well short of the
    // control instead of running under it.
    lx::ui::child label_block = st_box(
        st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
            .max_w(lx::layout::percent(66.f)),
        control_paint{}, {texts, n});
    lx::ui::child spacer =
        st_box(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f)),
               control_paint{}, {});
    lx::ui::child control_child = value_control(r, index, s);
    lx::ui::child kids[3] = {label_block, spacer, control_child};
    lx::ui::control_props row{};
    row.layout = st_h_flex().flex_none().w_full().items_center()
                     .pt(st_px16(k_row_pad))
                     .pb(st_px16(last_in_section ? k_section_end_pad : k_row_pad))
                     .gap(st_px16(16.f));
    row.paint = control_paint::fixed({k_transparent, k_transparent});
    row.role = lx::a11y::role::group;
    row.name = r.label;
    return control(row, {kids, 3u});
}

/// A section header (Zed's `SettingsSectionHeader`): the name at `LabelSize::Small`,
/// muted, in the buffer (mono) font, over a `BorderFaded` rule, `gap_1p5` between.
[[nodiscard]] lx::ui::child group_header(const char* name) {
    lx::ui::child rule = divider().color(lx::ui::divider_color::border_faded);
    lx::ui::child text = st_mono(name, st_text_px(k_text_small), tok::text_muted);
    lx::ui::child kids[2] = {text, rule};
    return st_box(st_v_flex().flex_none().w_full().gap(st_px16(6.f)), control_paint{},
                  {kids, 2u});
}

/// The Shortcuts pane (ADR-013 Phase E): every action with its effective binding, the
/// editor for one of them, resets. Bindings write `[bindings]` lines through the same
/// splice editor as every other key.
[[nodiscard]] lx::ui::child shortcuts_pane(session* s) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const std::span<const lx::config::action_info> all = lx::config::actions();
    // The tree's leaf click narrows the pane to one owner ("Shell" / "Compositor").
    const std::string_view focus = s->focus_group();
    const auto wanted = [&focus](const lx::config::action_info& a) {
        // `none` is the unbinding sentinel, not an action a key can be given: the row's
        // own editor unbinds (an empty field), so it has no row of its own.
        if (a.owner == lx::config::action_owner::none)
            return false;
        if (focus.empty())
            return true;
        return focus == (a.owner == lx::config::action_owner::shell ? "Shell" : "Compositor");
    };
    unsigned count = 0;
    unsigned groups = 0;
    lx::config::action_owner last_owner = lx::config::action_owner::none;
    for (const lx::config::action_info& a : all) {
        if (!wanted(a))
            continue;
        ++count;
        if (a.owner != last_owner) {
            ++groups;
            last_owner = a.owner;
        }
    }
    const bool editing = s->editing_action() != session::k_no_row;
    // One column per owner group (its header, rows and rules — see pane_content), then
    // the editor.
    const auto** kids = ctx ? ctx->alloc_children(groups + (editing ? 5 : 0) + 2) : nullptr;
    if (!kids)
        return nullptr;
    unsigned n = 0;
    const lx::ui::element** sec = nullptr;
    unsigned sn = 0;
    const auto close_section = [&] {
        if (sec && sn > 0)
            kids[n++] = st_column(sec, sn);
        sec = nullptr;
        sn = 0;
    };
    bool first_in_group = true;
    last_owner = lx::config::action_owner::none;
    for (unsigned i = 0; i < all.size(); ++i) {
        const lx::config::action_info& a = all[i];
        if (!wanted(a))
            continue;
        if (a.owner != last_owner) {
            close_section();
            sec = ctx->alloc_children(count * 2);
            if (!sec)
                return nullptr;
            sec[sn++] = group_header(a.owner == lx::config::action_owner::shell
                                         ? "Shell"
                                         : "Compositor");
            last_owner = a.owner;
            first_in_group = true;
        }
        // The label block: the summary over the action's name; the value: the keycaps and
        // the edit / reset affordances.
        lx::ui::child texts[2]{};
        unsigned tn = 0;
        // The schema's summaries are sentences ("start a terminal"); a row's label is
        // capitalised like every other label on the page.
        texts[tn++] = st_text(sentence_case(a.summary), st_text_px(k_text_default), tok::text);
        lx::ui::child name_line =
            st_mono(frame_format("{}{}", a.name, a.available ? "" : " (not in this build)"),
                    st_text_px(k_text_small), tok::text_muted);
        texts[tn++] = name_line;
        lx::ui::child label_block = st_box(
            st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
                .gap(st_px16(2.f)),
            control_paint{}, {texts, tn});
        // The binding: the canonical combo as a keycap hint, or "unbound".
        char canon[64]{};
        const lx::config::combo bound = s->binding_of_action(i);
        const bool has = !combo_empty(bound);
        if (has)
            lx::config::format_combo(bound, canon, sizeof(canon));
        // Zed shows a binding as a `KeyBinding`, spelled the Linux way: modifiers and key
        // joined by '-', a letter key upper-case ("Super-L"; the file says "Super+l"). The
        // text and the span of keystrokes live in the frame arena (they outlive the
        // describe).
        lx::ui::child combo_view{};
        const char** keys = frame_ptrs(1u);
        if (has && keys) {
            char* zed = const_cast<char*>(frame_format("{}", canon));
            const std::size_t len = std::strlen(zed);
            for (std::size_t c = 0; c < len; ++c)
                if (zed[c] == '+' && c + 1 < len)
                    zed[c] = '-';
            const char* key_name = std::strrchr(zed, '-');
            key_name = key_name ? key_name + 1 : zed;
            if (key_name[0] >= 'a' && key_name[0] <= 'z' && key_name[1] == '\0')
                const_cast<char*>(key_name)[0] = static_cast<char>(key_name[0] - 'a' + 'A');
            keys[0] = zed;
            combo_view = key_binding(std::span<const char* const>{keys, 1u});
        } else {
            combo_view = st_text("Unbound", st_text_px(k_text_small), tok::text_muted, false,
                                 true);
        }
        lx::ui::child combo_box = st_box(
            st_h_flex().flex_none().h(st_px16(28.f)).justify_end(), control_paint{},
            {&combo_view, 1u});
        // Zed's row affordance ("Configure"): an outlined-ghost button, `ButtonSize::Medium`.
        lx::ui::child edit_btn = button("Edit").style(lx::ui::button_style::outlined_ghost)
                                     .size(lx::ui::button_size::medium)
                                     .on_press([s, i](int) { s->begin_edit_action(i); })
                                     .name(frame_format("Edit {}", a.summary));
        lx::ui::child value_kids[2] = {combo_box, edit_btn};
        lx::ui::child value = st_box(st_h_flex().flex_none().gap(st_px16(8.f)),
                                     control_paint{}, {value_kids, 2u});
        lx::ui::child row_kids[2] = {label_block, value};
        // The group's last row ends the section (`pb_10`, no rule after it).
        unsigned next = i + 1;
        while (next < all.size() && !wanted(all[next]))
            ++next;
        const bool last_in_group = next >= all.size() || all[next].owner != a.owner;
        lx::ui::control_props row{};
        row.layout = st_h_flex().flex_none().w_full().items_center()
                         .pt(st_px16(k_row_pad))
                         .pb(st_px16(last_in_group ? k_section_end_pad : k_row_pad))
                         .gap(st_px16(16.f));
        row.paint = control_paint::fixed({k_transparent, k_transparent});
        row.role = lx::a11y::role::group;
        row.name = a.summary;
        if (!first_in_group)
            sec[sn++] = divider();
        first_in_group = false;
        sec[sn++] = control(row, {row_kids, 2u}, k_row_control_base + i);
    }
    close_section();

    // The editor for one action: a modal row (title, the combo field, the live error, the
    // buttons) at the top of the pane, under its own header.
    if (editing) {
        const unsigned idx = s->editing_action();
        const lx::config::action_info& a = all[idx];
        kids[n++] = group_header(frame_format("Edit: {}", a.summary));
        lx::ui::child field =
            text_input()
                .buffer(s->edit_buffer())
                .placeholder("Super+T — an empty field unbinds")
                .name(frame_format("Binding for {}", a.summary))
                .on_change([s](int) { s->refresh(); })
                .on_submit([s](int) { s->apply_edit_action(); })
                .layout(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
                            .h(st_px16(28.f)));
        lx::ui::child save = button("Save").style(lx::ui::button_style::filled)
                                 .on_press([s](int) { s->apply_edit_action(); })
                                 .name("Save binding");
        lx::ui::child cancel = button("Cancel").on_press([s](int) { s->cancel_edit_action(); });
        lx::ui::child field_box = st_box(
            st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f)),
            control_paint{}, {&field, 1u});
        lx::ui::child record = button(s->capturing_binding() ? "Stop recording" : "Record shortcut")
            .on_press([s](int) {
                if (s->capturing_binding())
                    s->stop_binding_capture();
                else
                    s->begin_binding_capture();
            });
        lx::ui::child row_kids[4] = {field_box, record, save, cancel};
        kids[n++] = st_box(st_h_flex().flex_none().w_full().gap(st_px16(8.f)),
                           control_paint::fixed({k_transparent, k_transparent}), {row_kids, 4u});
        if (s->capturing_binding())
            kids[n++] = st_text("Press a shortcut; Escape cancels, Backspace clears. Stop recording to type.",
                                st_text_px(12.f), tok::text_muted, false, true, true);
        const std::string_view err = s->edit_error();
        lx::ui::child error_line = st_text(
            err.empty() ? frame_format("The binding writes [bindings] in config.toml; {}",
                                       s->binding_is_user(s->binding_of_action(idx)).empty()
                                           ? "the default is active"
                                           : "your line is active")
                        : frame_format("{}", err),
            st_text_px(12.f), err.empty() ? tok::text_muted : tok::error, false, true);
        kids[n++] = st_box(st_v_flex().flex_none().w_full(),
                           control_paint::fixed({k_transparent, k_transparent}),
                           {&error_line, 1u});
    }
    return st_box(st_v_flex().w_full(), control_paint{}, {kids, n});
}

/// The Displays pane (ADR-013 Phase F): one group per head — the live state, the staged
/// edits (mode, scale, transform, position, adaptive sync, enabled), an Apply that asks
/// the compositor (which tests, applies and persists outputs.toml itself).
/// A setting row built by hand (the panes the schema does not drive — Displays): the same
/// anatomy as `setting_row`, a label over an optional description beside one control.
[[nodiscard]] lx::ui::child labeled_row(const char* label, const char* description,
                                        lx::ui::child control_child) {
    lx::ui::child texts[2]{};
    unsigned n = 0;
    texts[n++] = st_text(label, st_text_px(k_text_default), tok::text);
    if (description && description[0])
        texts[n++] = st_text(description, st_text_px(k_text_small), tok::text_muted, false,
                             false, true);
    lx::ui::child label_block = st_box(
        st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
            .max_w(lx::layout::percent(66.f)),
        control_paint{}, {texts, n});
    lx::ui::child spacer =
        st_box(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f)),
               control_paint{}, {});
    lx::ui::child value = st_box(st_h_flex().flex_none().justify_end(), control_paint{},
                                 {&control_child, 1u});
    lx::ui::child kids[3] = {label_block, spacer, value};
    lx::ui::control_props row{};
    row.layout = st_h_flex().flex_none().w_full().items_center()
                     .pt(st_px16(k_row_pad)).pb(st_px16(k_row_pad)).gap(st_px16(16.f));
    row.paint = control_paint::fixed({k_transparent, k_transparent});
    row.role = lx::a11y::role::group;
    row.name = label;
    return control(row, {kids, 3u});
}

[[nodiscard]] lx::ui::child displays_pane(session* s) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const std::vector<display_head>& heads = output_heads();
    if (!outputs_available()) {
        // An empty state in the page's own column (Zed's settings never centre a page).
        lx::ui::child none[2] = {
            st_text("No output management", st_text_px(k_text_default), tok::text),
            st_text("The compositor does not advertise zwlr_output_manager_v1 to this "
                    "client. Modes, scale and position stay where the session put them.",
                    st_text_px(k_text_small), tok::text_muted, false, false, true),
        };
        return st_box(st_v_flex().w_full().pt(st_px16(k_row_pad)), control_paint{},
                      {none, 2u});
    }
    // One column per head (as pane_content keeps one per section): the spacer, its
    // header, up to six rows ruled off from each other, and the buttons.
    constexpr unsigned k_per_head = 16;
    const auto** kids = ctx ? ctx->alloc_children(static_cast<unsigned>(heads.size()) + 2)
                            : nullptr;
    if (!kids)
        return nullptr;
    unsigned n = 0;
    for (unsigned i = 0; i < heads.size(); ++i) {
        const display_head& d = heads[i];
        const auto** hk = ctx->alloc_children(k_per_head);
        if (!hk)
            return nullptr;
        unsigned hn = 0;
        // The space a section's last row carries in the schema panes (`pb_10`).
        if (i > 0)
            hk[hn++] = st_box(st_v_flex().flex_none().w_full().h(st_px16(k_section_end_pad - k_row_pad)),
                               control_paint{}, {});
        hk[hn++] = group_header(
            frame_format("{} — {}{}", d.name, d.description, d.staged ? "  ●" : ""));
        const bool on = d.staged ? d.staged_enabled : d.enabled;
        lx::ui::child enabled = toggle_switch(on)
                                    .on_toggle([i](int v) { stage_enabled(i, v != 0); })
                                    .name(frame_format("{} enabled", d.name));
        hk[hn++] = labeled_row("Enabled", "Whether this output shows the desktop.", enabled);
        if (on) {
            // Mode: a dropdown over the head's modes, like every other selector.
            const auto& modes = d.modes;
            std::span<const char* const> words{};
            // The words point into the frame arena (built fresh per describe).
            const char** arena_words =
                frame_ptrs(std::max<unsigned>(static_cast<unsigned>(modes.size()), 1u));
            int current_mode = d.staged ? d.staged_mode : -1;
            if (arena_words) {
                for (unsigned m = 0; m < modes.size(); ++m) {
                    arena_words[m] = frame_format(
                        "{} × {} @ {:.2f} Hz{}", modes[m].w, modes[m].h,
                        static_cast<double>(modes[m].refresh_mhz) / 1000.0,
                        modes[m].preferred ? "  (preferred)" : "");
                    if (modes[m].current && !d.staged)
                        current_mode = static_cast<int>(m);
                }
                words = {arena_words, modes.size()};
            }
            // The mode list opens in the session's open-menu slot, a pane-specific key
            // beyond the catalog's range (0x4000 + head), as the transform's does.
            lx::ui::child mode_ctl =
                drop_down(words, current_mode)
                    .open(s->open_menu() == 0x4000u + i)
                    .on_open([s, i](int) { s->set_open_menu(0x4000u + i); })
                    .on_dismiss([s](int) { s->set_open_menu(session::k_no_row); })
                    .on_select([s, i](int v) {
                        stage_mode(i, v);
                        s->set_open_menu(session::k_no_row);
                    })
                    .name(frame_format("{} mode", d.name));
            hk[hn++] = divider();
            hk[hn++] = labeled_row("Resolution & refresh rate", nullptr, mode_ctl);
            // Scale.
            lx::ui::child scale =
                slider(static_cast<float>(d.staged ? d.staged_scale : d.scale), 0.25f, 4.f)
                    .steps(60)
                    .on_change([i](int idx) { stage_scale(i, 0.25 + idx * (4.0 - 0.25) / 60.0); })
                    .layout(st_h_flex().flex_none().w(st_px16(156.f)).h(st_px16(20.f)))
                    .name(frame_format("{} scale", d.name));
            lx::ui::child scale_label =
                st_text(frame_format("{:.2f}", d.staged ? d.staged_scale : d.scale),
                        st_text_px(k_text_small), tok::text_muted, false, true);
            lx::ui::child scale_kids[2] = {scale, scale_label};
            lx::ui::child scale_ctl = st_box(st_h_flex().flex_none().gap(st_px16(8.f)),
                                             control_paint{}, {scale_kids, 2u});
            hk[hn++] = divider();
            hk[hn++] = labeled_row("Scale", "The output's scale factor.", scale_ctl);
            // Transform.
            static const char* const k_transforms[8] = {"normal",      "90",          "180",
                                                        "270",         "flipped",     "flipped-90",
                                                        "flipped-180", "flipped-270"};
            const unsigned transform_now = [&] {
                const std::string_view t = d.staged && !d.staged_transform.empty()
                                               ? std::string_view(d.staged_transform)
                                               : std::string_view(d.transform);
                for (unsigned t2 = 0; t2 < 8; ++t2)
                    if (k_transforms[t2] == t)
                        return t2;
                return 0u;
            }();
            lx::ui::child transform =
                drop_down(std::span<const char* const>{k_transforms, 8},
                          static_cast<int>(transform_now))
                    .open(s->open_menu() == 0x4800u + i)
                    .on_open([s, i](int) { s->set_open_menu(0x4800u + i); })
                    .on_dismiss([s](int) { s->set_open_menu(session::k_no_row); })
                    .on_select([i](int v) {
                        static const char* const k[8] = {"normal",      "90",
                                                         "180",         "270",
                                                         "flipped",     "flipped-90",
                                                         "flipped-180", "flipped-270"};
                        stage_transform(i, k[v]);
                    })
                    .name(frame_format("{} transform", d.name));
            hk[hn++] = divider();
            hk[hn++] = labeled_row("Rotation", nullptr, transform);
            // Position (read here; the layout is dragged in a later phase) and VRR.
            lx::ui::child pos_label =
                st_mono(frame_format("{}, {}", d.staged_x, d.staged_y),
                        st_text_px(k_text_small), tok::text_muted);
            hk[hn++] = divider();
            hk[hn++] = labeled_row("Position", "The output's top-left corner in the layout.",
                                    pos_label);
            lx::ui::child adaptive =
                toggle_switch(d.staged ? d.staged_adaptive : d.adaptive_sync)
                    .on_toggle([i](int v) { stage_adaptive(i, v != 0); })
                    .name(frame_format("{} adaptive sync", d.name));
            hk[hn++] = divider();
            hk[hn++] = labeled_row("Adaptive sync", "Variable refresh rate (VRR).", adaptive);
        }
        if (d.staged) {
            lx::ui::child apply = button("Apply").style(lx::ui::button_style::filled)
                                      .size(lx::ui::button_size::medium)
                                      .on_press([i](int) { apply_head(i); })
                                      .name(frame_format("Apply {}", d.name));
            lx::ui::child discard = button("Discard").style(lx::ui::button_style::outlined_ghost)
                                        .size(lx::ui::button_size::medium)
                                        .on_press([i](int) { discard_staged(i); });
            lx::ui::child btns[2] = {discard, apply};
            hk[hn++] = st_box(
                st_h_flex().flex_none().w_full().justify_end().pt(st_px16(8.f)).gap(st_px16(8.f)),
                control_paint{}, {btns, 2u});
        }
        kids[n++] = st_box(st_v_flex().flex_none().w_full(), control_paint{}, {hk, hn});
    }
    if (!outputs_note().empty()) {
        lx::ui::child note_text = st_text(frame_format("{}", outputs_note()),
                                          st_text_px(k_text_small), tok::text_muted, false,
                                          false, true);
        kids[n++] = st_box(st_v_flex().flex_none().w_full().pt(st_px16(8.f)),
                           control_paint::fixed({k_transparent, k_transparent}),
                           {&note_text, 1u});
    }
    return st_box(st_v_flex().w_full(), control_paint{}, {kids, n});
}

/// Zed's files header (`render_files_header`), fixed above the scrolling page: the
/// settings file as a selected tinted-accent button left; "Edit in …" an outlined ghost
/// one right, its popover naming the user layer with a "Copy path" entry. When an edit
/// cannot reach the file, Zed's warning `Banner` follows it.
[[nodiscard]] lx::ui::child files_header(session* s) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const auto** kids = ctx ? ctx->alloc_children(2) : nullptr;
    if (!kids)
        return nullptr;
    unsigned n = 0;
    // `ButtonStyle::Tinted(TintColor::Accent)` with `toggle_state(true)` — Lumen has the
    // one user layer, so the one button.
    kids[n++] = button("User")
                    .tint(lx::ui::tint_color::accent)
                    .label_color(tok::text_accent)
                    .name("User settings");

    const bool path_open = s->open_menu() == k_path_menu;
    lx::ui::child file_btn = button("Edit in config.toml")
                                 .style(lx::ui::button_style::outlined_ghost)
                                 .on_press([s](int) { s->set_open_menu(k_path_menu); })
                                 .name("Edit in config.toml");
    std::array<menu_entry, 2> path_entries{};
    path_entries[0] = menu_header(frame_format(
        "{}", s->config_path().empty() ? std::string_view("no writable config.toml")
                                       : s->config_path()));
    path_entries[1] = menu_item("Copy path", [s](int) {
        const std::string_view p = s->config_path();
        if (!p.empty())
            lx::ui::clipboard::global().set_text(p.data());
        s->set_open_menu(session::k_no_row);
    });
    popover_builder pop = popover_menu(
        file_btn, std::span<const menu_entry>{path_entries.data(), path_entries.size()});
    pop.open(path_open);
    pop.on_dismiss([s](int) { s->set_open_menu(session::k_no_row); });
    lx::ui::child pop_child = pop;
    lx::ui::control_props file_wrap{};
    file_wrap.layout = lx::ui::style{}.flex_none().flex_col().items_end();
    kids[n++] = control(file_wrap, {&pop_child, 1u});
    lx::ui::child header_row = st_box(
        st_h_flex().flex_none().w_full().justify_between().items_center(),
        control_paint{}, {kids, n});
    if (s->state() != session::save_state::memory_only)
        return header_row;

    // Zed's `Banner::new().severity(Severity::Warning)`: the warning's tinted box, its
    // icon, a label over a small muted second line.
    const status_colors warn = status_tokens(status_kind::warning);
    lx::ui::child icon = icon_view(lx::ui::icon::triangle_alert,
                                   st_text_px(k_text_default), tok::warning);
    lx::ui::child lines[2] = {
        st_text("Changes are not being saved.", st_text_px(k_text_default), tok::text),
        st_text("There is no writable config.toml, so edits apply to this session only.",
                st_text_px(k_text_small), tok::text_muted, false, false, true),
    };
    lx::ui::child text_col = st_box(
        st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
            .gap(st_px16(2.f)),
        control_paint{}, {lines, 2u});
    lx::ui::child banner_kids[2] = {icon, text_col};
    lx::ui::child banner = st_box(
        st_h_flex().flex_none().w_full().items_start().gap(st_px16(8.f)).px(st_px16(8.f))
            .py(st_px16(6.f)),
        st_rounded(st_bordered(control_paint::fixed({paint(warn.background),
                                                     paint(warn.border)}),
                               1),
                   lx::ui::radius::md),
        {banner_kids, 2u}, k_banner_key);
    lx::ui::child stack[2] = {header_row, banner};
    return st_box(st_v_flex().flex_none().w_full().gap(st_px16(8.f)), control_paint{},
                  {stack, 2u});
}

/// The page's title, the list's first item: `Label::new(title).size(LabelSize::Large)
/// .mt_2().mb_3()` — the page's first section header follows it directly.
[[nodiscard]] lx::ui::child page_title(session* s, bool searching) {
    const char* title = searching ? "Search results"
                                  : k_pane_names[static_cast<unsigned>(s->current())].data();
    lx::ui::child text = st_text(title, st_text_px(k_text_title), tok::text);
    return st_box(st_v_flex().flex_none().w_full().pt(st_px16(8.f)).pb(st_px16(12.f)),
                  control_paint{}, {&text, 1u});
}

// ── the About page ──────────────────────────────────────────────────────────────────

struct about_row_props {
    lx::ui::control_props control;
    const char* value;
};

/// The visual cells are text, but the accessibility row presents their name and
/// value together. Copy the value before the next snapshot or frame can replace it.
class about_row_node final : public lx::ui::control_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "settings_about_row"; }

    bool apply(const about_row_props& p) {
        value_.assign(p.value);
        return control_node::apply(p.control);
    }

    [[nodiscard]] lx::a11y::node accessibility_node() const override {
        lx::a11y::node a = control_node::accessibility_node();
        a.value = value_.c_str();
        return a;
    }

private:
    std::string value_;
};

struct about_item {
    const char* label;
    const char* value;
};

[[nodiscard]] lx::ui::child about_row(const about_item& entry, bool header = false) {
    const float font_size = st_text_px(header ? k_text_small : k_text_default);
    const char* value = entry.value[0] ? entry.value : "Unknown";
    lx::ui::child label_text = st_text(entry.label, font_size, tok::text_muted, header, true, true);
    lx::ui::child value_text =
        st_text(value, font_size, header ? tok::text_muted : tok::text, header, true, true);
    // Every table uses the same label width and gap. The value consumes the rest;
    // a zero min width lets it wrap rather than forcing the row wider than the page.
    lx::ui::child cells[] = {
        st_box(st_v_flex().flex_none().w(st_px16(144.f)), {}, {&label_text, 1u}),
        st_box(st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f)), {},
               {&value_text, 1u}),
    };
    lx::ui::control_props p{};
    p.layout = st_h_flex()
                   .flex_none()
                   .w_full()
                   .items_start()
                   .gap(st_px16(16.f))
                   .px(st_px16(8.f))
                   .py(st_px16(6.f));
    if (header) {
        p.paint = control_paint::fixed({paint(tok::surface_background), k_transparent});
        return control(p, cells);
    }
    p.paint = control_paint::fixed({k_transparent, paint(tok::border_variant)});
    p.paint.border_widths[2] = 1;
    p.role = lx::a11y::role::list_item;
    p.name = entry.label;
    return lx::ui::with_children(lx::ui::describe<about_row_node, about_row_props>({p, value}),
                                 cells);
}

[[nodiscard]] lx::ui::child about_heading(const char* title, float size, tok color) {
    lx::ui::child text = st_text(title, st_text_px(size), color, true, false, true);
    lx::ui::control_props p{};
    p.layout = st_v_flex().flex_none().w_full().pb(st_px16(4.f));
    p.role = lx::a11y::role::heading;
    p.name = title;
    return control(p, {&text, 1u});
}

[[nodiscard]] lx::ui::child about_table(const char* title, std::span<const about_item> entries) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const auto** rows =
        ctx ? ctx->alloc_children(static_cast<unsigned>(entries.size()) + 2) : nullptr;
    if (!rows)
        return nullptr;
    unsigned n = 0;
    rows[n++] = about_heading(title, k_text_default, tok::text);
    rows[n++] = about_row({"Item", "Value"}, true);
    for (const about_item& e : entries)
        rows[n++] = about_row(e);
    lx::ui::control_props p{};
    p.layout = st_v_flex().flex_none().w_full();
    p.role = lx::a11y::role::list;
    p.name = title;
    return control(p, {rows, n});
}

[[nodiscard]] lx::ui::child about_note(const char* name, const char* value) {
    lx::ui::child text =
        st_text(value, st_text_px(k_text_small), tok::text_muted, false, false, true);
    lx::ui::control_props p{};
    p.layout = st_v_flex().flex_none().w_full();
    p.role = lx::a11y::role::status_bar;
    p.name = name;
    return lx::ui::with_children(lx::ui::describe<about_row_node, about_row_props>({p, value}),
                                 {&text, 1u});
}

[[nodiscard]] const char* about_status(about_state state) {
    switch (state) {
    case about_state::loading:
        return "Loading compositor information…";
    case about_state::live:
        return "Compositor information is live.";
    case about_state::partial:
        return "Some compositor information is unavailable.";
    case about_state::unavailable:
        return "Compositor information is unavailable.";
    case about_state::stale:
        return "Showing last known compositor information.";
    }
    return "Compositor information is unavailable.";
}

[[nodiscard]] const char* about_yes_no(std::optional<bool> value) {
    return value ? (*value ? "Yes" : "No") : "Unknown";
}

[[nodiscard]] const char* about_enabled(std::optional<bool> value) {
    return value ? (*value ? "Enabled" : "Disabled") : "Unknown";
}

[[nodiscard]] lx::ui::child about_outputs(const std::optional<std::vector<about_output>>& outputs) {
    lx::ui::child title = about_heading("Outputs", k_text_default, tok::text);
    if (!outputs || outputs->empty()) {
        lx::ui::child kids[] = {
            title,
            about_note("Outputs",
                       outputs ? "No active outputs." : "Output information is unavailable."),
        };
        return st_box(st_v_flex().flex_none().w_full(), {}, kids);
    }
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    const auto** tables =
        ctx ? ctx->alloc_children(static_cast<unsigned>(outputs->size())) : nullptr;
    if (!tables)
        return nullptr;
    unsigned n = 0;
    for (const about_output& o : *outputs) {
        const about_item entries[] = {
            {"Mode", o.mode.c_str()},
            {"Refresh rate", o.refresh.c_str()},
            {"Scale", o.scale.c_str()},
            {"Render scale", o.render_scale.c_str()},
            {"Transform", o.transform.c_str()},
            {"VRR capable", about_yes_no(o.vrr_capable)},
            {"Adaptive sync", about_enabled(o.adaptive_sync)},
        };
        tables[n++] = about_table(o.name.empty() ? "Unnamed output" : o.name.c_str(), entries);
    }
    lx::ui::child kids[] = {title, st_column(tables, n)};
    return st_box(st_v_flex().flex_none().w_full(), {}, kids);
}

[[nodiscard]] lx::ui::child about_content(const about_snapshot& a) {
    const about_item system[] = {
        {"Operating system", a.system.os.c_str()},
        {"Kernel", a.system.kernel.c_str()},
        {"Architecture", a.system.architecture.c_str()},
        {"Processor", a.system.cpu.c_str()},
        {"Memory", a.system.memory.c_str()},
    };
    const about_item compositor[] = {
        {"Lumen version", a.version.c_str()},
        {"Backend", a.backend.c_str()},
        {"Acceleration", a.acceleration.c_str()},
        {"Config generation", a.config_generation ? frame_format("{}", *a.config_generation) : ""},
        {"Animations", about_enabled(a.animations_enabled)},
        {"Panel", about_enabled(a.panel_enabled)},
        {"Panel blur", about_enabled(a.panel_blur_enabled)},
    };
    const about_item graphics[] = {
        {"Renderer", a.renderer.c_str()},
        {"Graphics API", a.graphics_api.c_str()},
        {"API version", a.api_version.c_str()},
        {"Userspace driver", a.userspace_driver.c_str()},
        {"Driver version", a.driver_version.c_str()},
        {"Kernel driver", a.kernel_driver.c_str()},
    };
    const about_item capabilities[] = {
        {"DMA-BUF", about_yes_no(a.dmabuf_available)},
        {"Explicit sync", about_yes_no(a.explicit_sync_available)},
        {"Capture", about_yes_no(a.capture_available)},
        {"Blur", about_yes_no(a.blur_available)},
    };
    lx::ui::child title_kids[] = {
        about_heading("About", k_text_title, tok::text),
        about_note("Compositor status", about_status(a.state)),
    };
    lx::ui::child kids[] = {
        st_box(st_v_flex().flex_none().w_full(), {}, title_kids),
        about_table("System", system),
        about_table("Compositor", compositor),
        about_table("Graphics", graphics),
        about_table("Capabilities", capabilities),
        about_outputs(a.outputs),
    };
    return st_box(st_v_flex().flex_none().w_full().gap(st_px16(16.f)), {}, kids);
}

/// A single tab stop for the read-only page. Focus stays visible when the content
/// scrolls; reading rows does not require tabbing through non-interactive values.
class about_viewport_node final : public lx::ui::control_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "settings_about_viewport"; }

    bool on_focus_key(lx::ui::key_event event, lx::ui::focus_manager& focus) override {
        lx::ui::ui_node* inner = child_at(0);
        lx::ui::scroll_target* scroll = inner ? inner->as_scroll_target() : nullptr;
        if (!event.pressed || !scroll ||
            (event.modifiers & (lx::ui::k_mod_ctrl | lx::ui::k_mod_alt | lx::ui::k_mod_super)))
            return control_node::on_focus_key(event, focus);
        const lx::ui::scroll_metrics m = scroll->scroll_metrics_along(1);
        const float step = 32.f * st_rem() / 16.f;
        const float page = std::max(m.viewport - step, step);
        float offset = m.offset;
        switch (event.key) {
        case lx::ui::key::up:
            offset -= step;
            break;
        case lx::ui::key::down:
            offset += step;
            break;
        case lx::ui::key::page_up:
            offset -= page;
            break;
        case lx::ui::key::page_down:
            offset += page;
            break;
        case lx::ui::key::home:
            offset = 0.f;
            break;
        case lx::ui::key::end:
            offset = m.content;
            break;
        default:
            return control_node::on_focus_key(event, focus);
        }
        scroll->scroll_to(1, offset);
        return true;
    }
};

[[nodiscard]] lx::ui::child about_viewport(const about_snapshot& a) {
    lx::ui::child content = about_content(a);
    lx::ui::child scroll =
        scroll_area(st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_h(lx::layout::px(0.f)).w_full(),
                    {&content, 1u}, lx::ui::scroll_axes::vertical,
                    st_v_flex().w_full().px(st_px16(k_content_px)).pb(st_px16(k_content_px)));
    lx::ui::control_props p{};
    p.layout = st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_h(lx::layout::px(0.f)).w_full();
    p.role = lx::a11y::role::group;
    p.name = "About information";
    p.focusable = true;
    p.focus_ring = true;
    return lx::ui::with_children(lx::ui::describe<about_viewport_node, lx::ui::control_props>(p),
                                 {&scroll, 1u});
}

[[nodiscard]] bool about_matches(std::string_view query) {
    const auto match = [&](std::string_view text) {
        for (char c : query) {
            if (c == ' ')
                continue;
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c + ('a' - 'A'));
            const auto i = text.find(c);
            if (i == std::string_view::npos)
                return false;
            text.remove_prefix(i + 1);
        }
        return true;
    };
    return !query.empty() && (match("about") || match("system information"));
}

/// The content column: the pane's rows grouped by their group header, or the search
/// results across all panes.
[[nodiscard]] lx::ui::child pane_content(session* s) {
    const std::vector<row_ref>& rows = catalog();
    const std::string_view query = s->query();
    const bool searching = !query.empty();
    const bool find_about = about_matches(query);
    // The tree's leaf click narrows the pane to one of its groups.
    const std::string_view focus = s->focus_group();
    const auto shown = [&](unsigned i) {
        if (searching)
            return row_matches(rows[i], query);
        if (rows[i].owner != s->current())
            return false;
        return focus.empty() || std::strcmp(rows[i].group, focus.data()) == 0;
    };

    // Count first (fixed arrays come from the frame arena).
    unsigned count = 0;
    unsigned groups = 0;
    const char* last_group = nullptr;
    for (unsigned i = 0; i < rows.size(); ++i) {
        if (!shown(i))
            continue;
        ++count;
        const char* g = searching ? k_pane_names[static_cast<unsigned>(rows[i].owner)].data()
                                  : rows[i].group;
        if (g != last_group) {
            ++groups;
            last_group = g;
        }
    }
    if (!searching && s->current() == pane_id::shortcuts) {
        lx::ui::child body = shortcuts_pane(s);
        lx::ui::child head = page_title(s, searching);
        lx::ui::child kids[2] = {head, body};
        return st_box(st_v_flex().w_full(), control_paint{}, {kids, 2u});
    }
    if (!searching && s->current() == pane_id::displays) {
        lx::ui::child body = displays_pane(s);
        lx::ui::child head = page_title(s, searching);
        lx::ui::child kids[2] = {head, body};
        return st_box(st_v_flex().w_full(), control_paint{}, {kids, 2u});
    }
    const bool import_row = !searching && s->current() == pane_id::appearance;
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    // The title, one column per section, the panes' extras.
    const auto** kids = ctx ? ctx->alloc_children(groups + 12 + (import_row ? 3 : 0)) : nullptr;
    (void)count;
    (void)last_group;
    if (!kids)
        return nullptr;
    unsigned n = 0;
    kids[n++] = page_title(s, searching);
    if (find_about) {
        lx::ui::child result =
            button("About").style(lx::ui::button_style::outlined_ghost).on_press([s](int) {
                s->open_about();
            });
        lx::ui::child description =
            st_text("System and compositor information", st_text_px(k_text_small), tok::text_muted);
        lx::ui::child match[] = {result, description};
        kids[n++] = st_box(st_h_flex().flex_none().gap(st_px16(8.f)).pb(st_px16(12.f)), {}, match);
    }

    // The section a shown row belongs to: its pane while searching, else its group.
    const auto section_of = [&](unsigned i) -> const void* {
        return searching ? static_cast<const void*>(&k_pane_names[static_cast<unsigned>(
                               rows[i].owner)])
                         : static_cast<const void*>(rows[i].group);
    };
    // Each section is its own column: its header, then its rows, each ruled off from the
    // next (Zed's `bottom_border`), the last one carrying `pb_10` instead. A column per
    // section also keeps every node under `ui_node::k_max_children` — a pane's rows and
    // their rules together pass it, and the children past it are dropped.
    for (unsigned i = 0; i < rows.size();) {
        if (!shown(i)) {
            ++i;
            continue;
        }
        const void* section = section_of(i);
        unsigned in_section = 0;
        unsigned end = i;
        for (unsigned j = i; j < rows.size(); ++j) {
            if (!shown(j))
                continue;
            if (section_of(j) != section)
                break;
            ++in_section;
            end = j + 1;
        }
        const auto** sec = ctx->alloc_children(in_section * 2);
        if (!sec)
            return nullptr;
        unsigned sn = 0;
        sec[sn++] = group_header(
            searching ? frame_format("{}", k_pane_names[static_cast<unsigned>(rows[i].owner)])
                      : rows[i].group);
        unsigned seen = 0;
        for (unsigned j = i; j < end; ++j) {
            if (!shown(j))
                continue;
            const bool last_in_section = ++seen == in_section;
            sec[sn++] = setting_row(rows[j], j, s, last_in_section);
            if (!last_in_section)
                sec[sn++] = divider();
        }
        kids[n++] = st_column(sec, sn);
        i = end;
    }
    // The Input pane's live device list (the compositor knows libinput's names; the
    // per-device overrides below match them exactly).
    if (!searching && s->current() == pane_id::input && !s->health().devices_line.empty()) {
        kids[n++] = group_header("Devices");
        lx::ui::child devices_text = st_text(frame_format("{}", s->health().devices_line),
                                             st_text_px(12.f), tok::text_muted, false, true);
        kids[n++] = st_box(st_v_flex().flex_none().w_full().pt(st_px16(4.f)),
                           control_paint::fixed({k_transparent, k_transparent}),
                           {&devices_text, 1u});
    }
    // The Session pane's live reads (ADR-013 Phase G): the compositor's version and
    // health, polled over the control socket, with the state it came from.
    const bool session_card = !searching && s->current() == pane_id::session;
    if (session_card) {
        const health_snapshot& h = s->health();
        kids[n++] = group_header("Compositor");
        std::string lines;
        if (h.ok) {
            lines = h.version_line + "\n" + h.level_line;
            if (!h.parts_line.empty())
                lines += "\n" + h.parts_line;
            if (!h.memory_line.empty())
                lines += "\n" + h.memory_line;
            if (!h.config_line.empty())
                lines += "\n" + h.config_line;
        } else if (h.attempted) {
            lines = "Compositor unreachable: " + h.note;
        } else {
            lines = "Polling the compositor…";
        }
        lx::ui::child card = st_text(frame_format("{}", lines), st_text_px(12.f),
                                     h.ok ? tok::text : tok::text_muted, false, true);
        kids[n++] = st_box(st_v_flex().flex_none().w_full().gap(st_px16(2.f))
                               .pt(st_px16(4.f)),
                           control_paint::fixed({k_transparent, k_transparent}),
                           {&card, 1u});
    }
    // The Appearance pane's Zed-theme import (ADR-013 §4.7): the path, the button, the
    // status — the whole app is the preview of the theme it installs.
    if (import_row) {
        kids[n++] = group_header("Zed theme import");
        lx::ui::child field =
            text_input()
                .buffer(s->import_buffer())
                .placeholder("/path/to/theme.json")
                .name("Zed theme JSON path")
                .on_change([s](int) { s->refresh(); })
                .layout(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
                            .h(st_px16(28.f)));
        lx::ui::child field_box =
            st_box(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f)),
                   control_paint{}, {&field, 1u});
        lx::ui::child import_btn = button("Import")
                                       .style(lx::ui::button_style::filled)
                                       .on_press([s](int) {
                                           const char* p =
                                               s->import_buffer().storage.data();
                                           s->import_theme(p ? std::string_view(p)
                                                               : std::string_view{});
                                       })
                                       .name("Import theme");
        lx::ui::child row_kids[2] = {field_box, import_btn};
        kids[n++] = st_box(st_h_flex().flex_none().w_full().gap(st_px16(8.f)),
                           control_paint::fixed({k_transparent, k_transparent}), {row_kids, 2u});
        lx::ui::child status_text =
            st_text(frame_format("{}", s->import_status()), st_text_px(12.f), tok::text_muted,
                    false, true);
        kids[n++] = st_box(st_v_flex().flex_none().w_full(),
                           control_paint::fixed({k_transparent, k_transparent}),
                           {&status_text, 1u});
    }
    // The header always leads (n ≥ 1); a pane the schema routes nothing to shows it alone.
    return st_box(st_v_flex().w_full(), control_paint{}, {kids, n});
}

// ── the window shell ───────────────────────────────────────────────────────────────────

/// The groups the sidebar tree lists under `p`: the catalog's distinct group names in
/// catalog order (the leaf rows navigate). The panes the catalog does not route get one
/// leaf per natural section.
[[nodiscard]] unsigned pane_groups(pane_id p, const char** out, unsigned cap) {
    unsigned n = 0;
    const char* last = nullptr;
    for (const row_ref& r : catalog()) {
        if (r.owner != p)
            continue;
        if (last && std::strcmp(last, r.group) == 0)
            continue;
        last = r.group;
        if (n < cap)
            out[n++] = r.group;
    }
    if (n == 0) {
        if (p == pane_id::shortcuts && cap >= 2) {
            out[n++] = "Shell";
            out[n++] = "Compositor";
        } else if (p == pane_id::displays && cap >= 1) {
            out[n++] = "Outputs";
        }
    }
    return n;
}

/// One entry of Zed's settings navigation (`TreeViewItem`): 28 px, `pl_0p5 pr_1 gap_2`,
/// rounded, a transparent 1 px border; selected, the border at 40 % `border` over
/// `element_active` at 50 %; hovered, `element_hover`. A root carries a `Disclosure`
/// (a 22 px square, its chevron `IconSize::Small`, muted); a child the indentation line
/// (22 px wide, a 1 px rule of `border` at 50 % down its middle). The label is
/// `TextSize::Default`, muted unless selected.
[[nodiscard]] lx::ui::child nav_item(const char* label, bool root, bool expanded, bool selected,
                                     lx::ui::handler on_activate, const char* a11y_name,
                                     lx::ui::element_key key,
                                     std::optional<lx::ui::icon> standalone = {}) {
    lx::ui::child lead{};
    if (standalone) {
        lx::ui::child icon = icon_view(*standalone, st_text_px(14.f), tok::icon_muted);
        lead = st_box(st_h_flex().flex_none().w(st_px16(22.f)).h(st_px16(22.f)).justify_center(),
                      control_paint{}, {&icon, 1u});
    } else if (root) {
        lx::ui::child chev = icon_view(
            expanded ? lx::ui::icon::chevron_down : lx::ui::icon::chevron_right,
            st_text_px(12.f), tok::icon_muted);
        lead = st_box(st_h_flex().flex_none().w(st_px16(22.f)).h(st_px16(22.f))
                          .justify_center(),
                      control_paint{}, {&chev, 1u});
    } else {
        lx::ui::child line = st_box(
            st_v_flex().flex_none().w(lx::layout::px(1.f)).h(st_px16(28.f)),
            control_paint::fixed({paint(tok::border, 0.5f), k_transparent}), {});
        lead = st_box(st_h_flex().flex_none().w(st_px16(22.f)).h(st_px16(28.f))
                          .justify_center(),
                      control_paint{}, {&line, 1u});
    }
    lx::ui::child text = st_text(label, st_text_px(k_text_default),
                                 selected ? tok::text : tok::text_muted);
    lx::ui::child pair[2] = {lead, text};
    lx::ui::control_props item{};
    item.layout = st_h_flex().flex_none().w_full().h(st_px16(28.f)).pl(st_px16(2.f))
                      .pr(st_px16(4.f)).gap(st_px16(8.f));
    lx::ui::control_paint p{};
    const lx::ui::paint_color rest_bg =
        selected ? paint(tok::element_active, 0.5f) : k_transparent;
    const lx::ui::paint_color border = selected ? paint(tok::border, 0.4f) : k_transparent;
    p.rest = {rest_bg, border};
    p.hover = {selected ? rest_bg : paint(tok::element_hover), border};
    p.active = {paint(tok::element_active, 0.5f), border};
    item.paint = st_rounded(st_bordered(p, 1), lx::ui::radius::sm);
    item.on_activate = on_activate;
    item.role = lx::a11y::role::button;
    item.name = a11y_name;
    item.a11y_state = root && !standalone
                          ? (expanded ? st_a11y(lx::a11y::state_flag::expanded) : 0u)
                          : (selected ? st_a11y(lx::a11y::state_flag::selected) : 0u);
    item.interactive = true;
    item.focusable = true;
    item.selected = selected;
    item.focus_ring = true;
    return control(item, {pair, 2u}, key);
}

/// Where the focus is: inside the navigation (the sidebar), or not.
[[nodiscard]] bool focus_in_nav(session* s) {
    if (!s || !s->root)
        return false;
    for (const lx::ui::ui_node* n = s->root->focus().focused(); n; n = n->parent())
        if (n->key() == k_rail_key)
            return true;
    return false;
}

/// The left sidebar (Zed's settings navigation): `w(SIDEBAR_WIDTH) p_2p5`, the panel
/// background, a `border` rule on its right; the search field over the tree; and the
/// footer, a `border_variant` rule over the `ToggleFocusNav` keybinding hint.
[[nodiscard]] lx::ui::child sidebar(session* s) {
    lx::ui::build_context* ctx = lx::ui::build_context::current();
    // A pane row plus its groups (the leaf cap `pane_groups` writes: 12) — the worst case
    // every pane expanded at once.
    const auto** rows = ctx ? ctx->alloc_children(k_pane_count * (1 + 12)) : nullptr;
    if (!rows)
        return nullptr;
    unsigned n = 0;
    const std::string_view focus = s->focus_group();
    for (unsigned i = 0; i < k_pane_count; ++i) {
        const pane_id p = static_cast<pane_id>(i);
        const bool active = s->current() == p;
        if (p == pane_id::about) {
            rows[n++] = nav_item(
                k_pane_names[i].data(), true, false, s->about_visible(),
                [s](int) { s->open_about(); }, k_pane_names[i].data(), k_nav_key_base + i,
                k_pane_icons[i]);
            continue;
        }
        const bool open = s->expanded(p);
        // The open page's root is the selected entry until one of its sections is.
        rows[n++] = nav_item(
            k_pane_names[i].data(), true, open, active && focus.empty(),
            [s, p](int) {
                if (s->current() == p && s->focus_group().empty())
                    s->toggle_expanded(p);
                else
                    s->set_current(p);
            },
            k_pane_names[i].data(), k_nav_key_base + i);
        if (!open)
            continue;
        const char* groups[12];
        const unsigned gn = pane_groups(p, groups, 12);
        for (unsigned gi = 0; gi < gn; ++gi) {
            const char* g = groups[gi];
            rows[n++] = nav_item(g, false, false, active && focus == std::string_view(g),
                                 [s, p, g](int) { s->open_group(p, g); },
                                 frame_format("{} — {}", k_pane_names[i], g), 0);
        }
    }

    // Zed's `render_search`: `h_7 py_1 pl_1p5 pr_0p5 gap_1p5 mb_3`, rounded, the editor
    // background inside a `border` rule, the magnifying glass muted at its default size.
    lx::ui::child search_icon =
        icon_view(lx::ui::icon::search, st_text_px(16.f), tok::icon_muted);
    lx::ui::child field =
        text_input()
            .buffer(s->query_buffer())
            .framed(false)
            .placeholder("Search settings...")
            .name("Search settings")
            .on_change([s](int) { s->refresh(); })
            .on_submit([s](int) { s->refresh(); })
            .layout(st_h_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
                        .h(st_px16(20.f)))
            .key(k_search_key);
    // Zed's clear button, there only while there is a query. A submit carrying "" clears
    // too: a click has no focus (the field's change is what re-describes), a typed query
    // needs Enter before the clear button exists to click.
    const std::string_view query{s->query_buffer().storage.data() ? s->query_buffer().storage.data()
                                                                  : "",
                                 s->query_buffer().size};
    lx::ui::child clear_btn{};
    if (!query.empty())
        clear_btn = icon_button(lx::ui::icon::x)
                        .style(lx::ui::button_style::subtle)
                        .icon_size(lx::ui::icon_size::small)
                        .icon_color(tok::icon_muted)
                        .on_press([s](int) {
                            (void)s->query_buffer().assign("");
                            s->refresh();
                        })
                        .name("Clear");
    lx::ui::child search_kids[3] = {search_icon, field, clear_btn};
    const unsigned search_n = query.empty() ? 2u : 3u;
    lx::ui::control_props search_bar{};
    search_bar.layout = st_h_flex().flex_none().w_full().h(st_px16(28.f)).py(st_px16(4.f))
                            .pl(st_px16(6.f)).pr(st_px16(2.f)).gap(st_px16(6.f))
                            .mb(st_px16(12.f));
    search_bar.paint = st_rounded(
        st_bordered(control_paint::fixed({paint(tok::editor_background), paint(tok::border)}),
                    1),
        lx::ui::radius::sm);
    search_bar.role = lx::a11y::role::toolbar;
    search_bar.name = "Search";
    lx::ui::child search_child = control(search_bar, {search_kids, search_n});

    lx::ui::child tree_rows =
        st_box(st_v_flex().flex_none().w_full(), control_paint{}, {rows, n});
    lx::ui::child tree = scroll_area(
        st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_h(lx::layout::px(0.f)).w_full(),
        {&tree_rows, 1u}, lx::ui::scroll_axes::vertical, st_v_flex().w_full());

    // The footer: `h_8 p_2 pb_0p5`, a `border_variant` rule on top, the hint for the
    // action that moves the focus between the navigation and the page.
    static constexpr const char* k_toggle_keys[1] = {"Ctrl-Shift-E"};
    lx::ui::child hint = key_binding_hint(std::span<const char* const>{k_toggle_keys, 1u},
                                          tok::surface_background)
                             .suffix(focus_in_nav(s) ? "Focus Content" : "Focus Navbar");
    lx::ui::control_props foot{};
    foot.layout = st_h_flex().flex_none().w_full().h(st_px16(32.f)).p(st_px16(8.f))
                      .pb(st_px16(2.f));
    lx::ui::control_paint foot_paint =
        control_paint::fixed({k_transparent, paint(tok::border_variant)});
    foot_paint.border_widths[0] = 1; // the top edge only
    foot.paint = foot_paint;
    lx::ui::child footer = control(foot, {&hint, 1u});

    lx::ui::child col[3] = {search_child, tree, footer};
    lx::ui::control_props rail_props{};
    rail_props.layout = st_v_flex().flex_none().w(st_px16(k_rail_w)).h_full().p(st_px16(10.f));
    lx::ui::control_paint rail_paint =
        control_paint::fixed({paint(tok::panel_background), paint(tok::border)});
    rail_paint.border_widths[1] = 1; // the right edge only
    rail_props.paint = rail_paint;
    rail_props.role = lx::a11y::role::list;
    rail_props.name = "Panes";
    return control(rail_props, {col, 3u}, k_rail_key);
}

/// Zed's `ToggleFocusNav` (Ctrl-Shift-E): from the navigation to the page's first
/// focusable control, or from anywhere else to the open page's navigation entry.
bool toggle_focus_nav(lx::ui::key_event e, lx::ui::focus_manager& focus) {
    const unsigned needed = lx::ui::k_mod_ctrl | lx::ui::k_mod_shift;
    const bool is_e = e.keycode == 18 /* evdev KEY_E */ || e.codepoint == U'e' ||
                      e.codepoint == U'E' || e.codepoint == 0x05;
    if (!e.pressed || (e.modifiers & needed) != needed || !is_e || !g_session ||
        !g_session->root)
        return false;
    lx::ui::ui_node* tree = g_session->root->tree();
    const std::function<lx::ui::ui_node*(lx::ui::ui_node*, lx::ui::element_key)> by_key =
        [&](lx::ui::ui_node* n, lx::ui::element_key k) -> lx::ui::ui_node* {
        if (!n)
            return nullptr;
        if (n->key() == k)
            return n;
        for (unsigned c = 0; c < n->child_count(); ++c)
            if (lx::ui::ui_node* hit = by_key(n->child_at(c), k))
                return hit;
        return nullptr;
    };
    const std::function<lx::ui::ui_node*(lx::ui::ui_node*)> first_focusable =
        [&](lx::ui::ui_node* n) -> lx::ui::ui_node* {
        if (!n)
            return nullptr;
        if (n->has_flag(lx::ui::node_flag::focusable) &&
            !n->has_flag(lx::ui::node_flag::disabled))
            return n;
        for (unsigned c = 0; c < n->child_count(); ++c)
            if (lx::ui::ui_node* hit = first_focusable(n->child_at(c)))
                return hit;
        return nullptr;
    };
    lx::ui::ui_node* target =
        focus_in_nav(g_session)
            ? first_focusable(by_key(tree, k_page_key))
            : by_key(tree, k_nav_key_base + static_cast<unsigned>(g_session->current()));
    if (!target || !focus.focus(*target, lx::ui::focus_cause::keyboard))
        return false;
    g_session->refresh(); // the footer's hint names the other direction now
    return true;
}

/// The window's root: the row the describe returns, which owns `ToggleFocusNav` — the
/// keys no focused control took reach it (`on_focus_key` up the focus chain, or `on_key`
/// when nothing has the focus).
struct settings_window_props {
    lx::ui::control_props control{};
};

class settings_window_node final : public lx::ui::control_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "settings_window"; }

    bool apply(const settings_window_props& p) { return control_node::apply(p.control); }

    bool on_focus_key(lx::ui::key_event event, lx::ui::focus_manager& focus) override {
        if (toggle_focus_nav(event, focus))
            return true;
        return control_node::on_focus_key(event, focus);
    }
    bool on_key(lx::ui::key_event event) override {
        if (g_session && g_session->root && toggle_focus_nav(event, g_session->root->focus()))
            return true;
        return control_node::on_key(event);
    }
};

} // namespace

namespace settings {

lx::ui::child describe(lx::ui::build_context&) {
    static session g_fallback; // tests without a session of their own
    session* s = g_session ? g_session : &g_fallback;
    (void)catalog();

    lx::ui::child sidebar_child = sidebar(s);
    // Zed's page: the editor background, `pt_6 gap_4`; the files header fixed at the top
    // (`px_8`), the page's items scrolling under it, each `px_8` in from both edges.
    lx::ui::child page_kids[2];
    unsigned n = 0;
    if (s->about_visible()) {
        page_kids[n++] = about_viewport(s->about());
    } else {
        lx::ui::child header = files_header(s);
        page_kids[n++] = st_box(st_v_flex().flex_none().w_full().px(st_px16(k_content_px)),
                                control_paint{}, {&header, 1u});
        lx::ui::child content = pane_content(s);
        page_kids[n++] = scroll_area(
            st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_h(lx::layout::px(0.f)).w_full(),
            {&content, 1u}, lx::ui::scroll_axes::vertical,
            st_v_flex().w_full().px(st_px16(k_content_px)).pb(st_px16(k_content_px)));
    }
    lx::ui::control_props page{};
    page.layout = st_v_flex().flex_grow(1.f).flex_shrink(1.f).min_w(lx::layout::px(0.f))
                      .h_full().pt(st_px16(24.f)).gap(st_px16(16.f));
    page.paint = control_paint::fixed({paint(tok::editor_background), k_transparent});
    page.role = lx::a11y::role::group;
    page.name = "Settings page";
    lx::ui::child page_child = control(page, {page_kids, n}, k_page_key);

    lx::ui::child body_kids[2] = {sidebar_child, page_child};
    settings_window_props root{};
    root.control.layout = st_h_flex().items_stretch().size_full();
    root.control.paint = control_paint::fixed({paint(tok::editor_background), k_transparent});
    return lx::ui::with_children(
        lx::ui::describe<settings_window_node, settings_window_props>(root, k_content_key),
        {body_kids, 2u});
}

} // namespace settings

