module;

// The compositor's configuration (design-session-and-wm C.4, C.5): the snapshot in use, the
// bytes it came from (what the shell is handed), the diagnostics of the latest generation,
// the watch, and what changed between two snapshots — so a reload applies only what moved.
// Also the conversions from the file's terms to the subsystems' (the binding table, a
// device's libinput settings, the keymap's names). Executing a change is the compositor's
// (compositor_impl.cppm): this partition knows no compositor internals. UI affinity. The bodies
// are at the end of this unit.

export module lx.compositor:config_apply;

import std;
import lx.config;
import lx.input;
import :keybindings;

export namespace lx::compositor {

/// What a reload changed (`diff_config`).
enum config_change : unsigned {
    cfg_keymap = 1u << 0,   ///< layout, variant, options, model, rules
    cfg_repeat = 1u << 1,   ///< repeat-rate, repeat-delay
    cfg_pointer = 1u << 2,  ///< the pointer sections and devices
    cfg_cursor = 1u << 3,   ///< cursor theme, size
    cfg_focus = 1u << 4,    ///< [focus]
    cfg_bindings = 1u << 5, ///< [bindings], general.default-bindings, idle.lock-command
    cfg_shell = 1u << 6,    ///< a key the shell applies
    cfg_windows = 1u << 7,  ///< [windows], [tiling], [animations]
    cfg_workspaces = 1u << 8,
    cfg_outputs = 1u << 9, ///< [[output]]
    cfg_ui = 1u << 10,     ///< [ui], including the server-side decoration palette
};

[[nodiscard]] unsigned diff_config(const lx::config::config_snapshot& a,
                                   const lx::config::config_snapshot& b);

class config_state {
public:
    enum class outcome : unsigned char {
        /// The files did not change (and the reload was not forced): no new generation.
        unchanged,
        /// A syntax error (or a file that cannot be read): the snapshot in use stays.
        rejected,
        /// A new snapshot is in use.
        accepted,
    };
    struct result {
        outcome what = outcome::unchanged;
        /// `config_change` bits (accepted only).
        unsigned changes = 0;
        /// The accepted bytes differ from the previous accepted bytes.
        bool bytes_changed = false;
    };

    config_state();
    ~config_state();
    config_state(const config_state&) = delete;
    config_state& operator=(const config_state&) = delete;

    /// Locates the layers and starts watching them. `env` for tests.
    void init(lx::config::env_lookup env = nullptr);
    /// Reads and parses every layer. `force`: a new generation even when no byte changed
    /// (`lumen-ctl reload`, SIGHUP).
    [[nodiscard]] result reload(bool force);

    [[nodiscard]] const lx::config::config_snapshot& current() const { return *current_; }
    [[nodiscard]] const lx::config::config_text& accepted_text() const { return accepted_; }
    /// The latest generation's diagnostics (apply-time ones are added by the compositor).
    [[nodiscard]] lx::config::diagnostics& diagnostics() { return diag_; }
    [[nodiscard]] const lx::config::diagnostics& diagnostics() const { return diag_; }
    /// The file a diagnostic's layer names (of the bytes read last, accepted or not).
    [[nodiscard]] const char* path_of(unsigned layer) const;
    [[nodiscard]] unsigned generation() const { return generation_; }
    /// The latest generation was accepted.
    [[nodiscard]] bool accepted_last() const { return accepted_last_; }
    [[nodiscard]] const lx::config::config_location& location() const { return location_; }
    [[nodiscard]] lx::config::config_watch& watch() { return watch_; }
    /// What the current generation read: "~/.config/lumen/config.toml" (or the explicit file),
    /// a system layer when the user has no file, "built-in defaults (no …)" when nothing was
    /// read, "(none: LUMEN_CONFIG=0)" when disabled.
    [[nodiscard]] const char* describe_source() const;

private:
    lx::config::config_location location_{};
    lx::config::config_watch watch_{};
    std::unique_ptr<lx::config::config_snapshot> current_;
    lx::config::config_text accepted_{};
    lx::config::config_text read_{};
    lx::config::diagnostics diag_{};
    unsigned generation_ = 0;
    bool accepted_last_ = true;
    bool loaded_ = false;
    char source_[520]{};
    char defaults_[560]{};
};

/// The table the key matcher uses: every binding of `c`, minus `shell.lock` when no lock
/// command is configured (the key then keeps reaching applications, as without a locker).
void binding_table(const lx::config::config_snapshot& c,
                   std::inplace_vector<binding_entry, keybindings::k_max_bindings>& out);

/// libinput settings for a device of class `kind` named `name`.
[[nodiscard]] lx::input::pointer_config pointer_config_of(const lx::config::config_snapshot& c,
                                                          const char* name,
                                                          lx::input::device_class kind);

/// The keymap names (null for "the system default"); pointers into `k`.
[[nodiscard]] lx::input::keymap_config keymap_config_of(const lx::config::keyboard_settings& k);

/// The interface theme applications start with ([ui], ADR-013 §4.7): the configured name or
/// `.lxtheme` path as written, or — when none is configured — the built-in the appearance
/// selects ("one-light" / "one-dark"). This is what the compositor exports as `LUMEN_THEME`
/// (at start-up and again when a reload changed it), so an application that starts later
/// comes up in the configured look; `start_theme_job` resolves the same way.
[[nodiscard]] std::string_view resolved_ui_theme(const lx::config::ui_settings& ui);

/// The bookkeeping of the session-environment re-exports (ADR-013 §4.7). The user bus
/// carries one export at a time (`lx.session user_environment`), so a re-export that finds
/// another in flight is *owed* (`owe`) and leaves when that one's reply arrives (`drain` —
/// cursor first: a reload exports `[cursor]` before it reaches `[ui]`; a `drain` send that
/// finds the bus busy again simply owes itself back). The resolved `LUMEN_THEME` last sent
/// is remembered so only a changed value re-exports (`[ui]` density and font-size edits do
/// not churn the bus). `drop` is teardown: an export whose reply never came must not
/// re-export into an environment `unset_now` is clearing.
class env_reexports {
public:
    /// Which re-export a busy bus held back.
    enum class which : unsigned char { cursor, theme };

    /// This re-export cannot leave now (another one is in flight): send it on the reply.
    void owe(which w);
    /// An export's reply arrived, so the bus is free: send what was held back, in the order
    /// the reload produced it. `send` runs one re-export; it may call `owe` again (an export
    /// it started first is now the one in flight).
    template <typename Send>
    void drain(Send&& send) {
        if (owed_ & k_cursor) {
            owed_ &= ~k_cursor;
            send(which::cursor);
        }
        if (owed_ & k_theme) {
            owed_ &= ~k_theme;
            send(which::theme);
        }
    }
    /// Teardown (`end_session`): owed re-exports are dropped — a retry from inside
    /// `unset_now`'s flush would only re-set what it is unsetting — and the remembered
    /// theme value leaves with the session (the environment is being unset anyway).
    void drop();

    /// Would this resolved theme value reach the user manager as a re-export? Only a
    /// changed value does — what start-up exported counts as sent.
    [[nodiscard]] bool theme_changed(std::string_view resolved) const;
    /// The export left (start-up's batch, or a re-export that was sent): `resolved` is the
    /// value the user manager now carries.
    void theme_sent(std::string_view resolved);
    /// The export did not reach the manager (refused, timed out, or never sent): the next
    /// reload re-sends even the same value, so it must not count as carried.
    void theme_forget();

private:
    static constexpr unsigned k_cursor = 1u << static_cast<unsigned>(which::cursor);
    static constexpr unsigned k_theme = 1u << static_cast<unsigned>(which::theme);
    unsigned owed_ = 0;
    char theme_[96]{}; // the resolved value last sent ("" = none the manager carries)
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

namespace cfg = lx::config;

bool same_pointer(const cfg::pointer_settings& a, const cfg::pointer_settings& b) {
    return a.tap == b.tap && a.tap_button_map == b.tap_button_map && a.drag == b.drag &&
           a.drag_lock == b.drag_lock && a.three_finger_drag == b.three_finger_drag &&
           a.natural_scroll == b.natural_scroll && a.scroll == b.scroll && a.click == b.click &&
           a.accel == b.accel && a.accel_speed == b.accel_speed && a.left_handed == b.left_handed &&
           a.disable_while_typing == b.disable_while_typing &&
           a.middle_emulation == b.middle_emulation && a.scroll_factor == b.scroll_factor &&
           a.set == b.set;
}

bool same_bindings(const cfg::config_snapshot& a, const cfg::config_snapshot& b) {
    if (a.bindings.size() != b.bindings.size())
        return false;
    for (std::size_t i = 0; i < a.bindings.size(); ++i) {
        const auto& x = a.bindings[i];
        const auto& y = b.bindings[i];
        if (!(x.keys == y.keys) || x.action != y.action || x.argument != y.argument ||
            x.options != y.options)
            return false;
    }
    return true;
}

} // namespace

unsigned diff_config(const cfg::config_snapshot& a, const cfg::config_snapshot& b) {
    unsigned c = 0;
    const auto& ka = a.keyboard;
    const auto& kb = b.keyboard;
    if (std::strcmp(ka.layout, kb.layout) || std::strcmp(ka.variant, kb.variant) ||
        std::strcmp(ka.options, kb.options) || std::strcmp(ka.model, kb.model) ||
        std::strcmp(ka.rules, kb.rules))
        c |= cfg_keymap;
    if (ka.repeat_rate != kb.repeat_rate || ka.repeat_delay != kb.repeat_delay)
        c |= cfg_repeat;
    bool pointer = !same_pointer(a.touchpad, b.touchpad) || !same_pointer(a.mouse, b.mouse) ||
                   !same_pointer(a.trackpoint, b.trackpoint) ||
                   a.devices.size() != b.devices.size();
    for (std::size_t i = 0; !pointer && i < a.devices.size(); ++i)
        pointer = std::strcmp(a.devices[i].name, b.devices[i].name) != 0 ||
                  !same_pointer(a.devices[i].settings, b.devices[i].settings);
    if (pointer)
        c |= cfg_pointer;
    if (std::strcmp(a.cursor.theme, b.cursor.theme) || a.cursor.size != b.cursor.size ||
        a.cursor.idle_hide_ms != b.cursor.idle_hide_ms || a.cursor.idle_glow != b.cursor.idle_glow)
        c |= cfg_cursor;
    if (a.focus.mode != b.focus.mode || a.focus.raise_on_click != b.focus.raise_on_click ||
        a.focus.raise_on_sloppy != b.focus.raise_on_sloppy)
        c |= cfg_focus;
    if (!same_bindings(a, b) || a.default_bindings != b.default_bindings ||
        (a.idle.lock_command[0] != 0) != (b.idle.lock_command[0] != 0))
        c |= cfg_bindings;
    if (std::memcmp(&a.windows, &b.windows, sizeof(a.windows)) != 0 ||
        a.tiling.layout != b.tiling.layout || a.tiling.master_ratio != b.tiling.master_ratio ||
        a.tiling.master_count != b.tiling.master_count || a.tiling.gaps != b.tiling.gaps ||
        a.animations.enabled != b.animations.enabled ||
        a.animations.stiffness != b.animations.stiffness ||
        a.animations.damping_ratio != b.animations.damping_ratio)
        c |= cfg_windows;
    if (a.workspaces.mode != b.workspaces.mode || a.workspaces.count != b.workspaces.count ||
        a.workspaces.name_count != b.workspaces.name_count ||
        std::memcmp(a.workspaces.names, b.workspaces.names, sizeof(a.workspaces.names)) != 0 ||
        a.workspaces.switch_on_activate != b.workspaces.switch_on_activate ||
        a.workspaces.move_follows != b.workspaces.move_follows)
        c |= cfg_workspaces;
    bool outputs = a.outputs.size() != b.outputs.size();
    for (std::size_t i = 0; !outputs && i < a.outputs.size(); ++i)
        outputs = std::strcmp(a.outputs[i].name, b.outputs[i].name) != 0 ||
                  a.outputs[i].render_scale != b.outputs[i].render_scale;
    if (outputs)
        c |= cfg_outputs;
    if (std::strcmp(a.ui.theme, b.ui.theme) || a.ui.appearance != b.ui.appearance ||
        a.ui.density != b.ui.density || a.ui.ui_font_size != b.ui.ui_font_size)
        c |= cfg_ui;
    if (a.idle.policy != b.idle.policy || a.idle.blank_after != b.idle.blank_after ||
        a.idle.blank_locked_after != b.idle.blank_locked_after ||
        std::strcmp(a.idle.lock_command, b.idle.lock_command) ||
        a.idle.lock_on_blank != b.idle.lock_on_blank ||
        std::strcmp(a.background.spec, b.background.spec) ||
        std::memcmp(&a.switcher, &b.switcher, sizeof(a.switcher)) != 0 ||
        std::memcmp(&a.notifications, &b.notifications, sizeof(a.notifications)) != 0)
        c |= cfg_shell;
    return c;
}

std::string_view resolved_ui_theme(const cfg::ui_settings& ui) {
    const std::string_view name{ui.theme};
    if (name.empty())
        return ui.appearance == cfg::ui_appearance::light ? "one-light" : "one-dark";
    return name;
}

void env_reexports::owe(which w) { owed_ |= 1u << static_cast<unsigned>(w); }

void env_reexports::drop() {
    owed_ = 0;
    theme_[0] = '\0';
}

bool env_reexports::theme_changed(std::string_view resolved) const {
    return resolved != std::string_view{theme_};
}

void env_reexports::theme_sent(std::string_view resolved) {
    *std::format_to_n(theme_, sizeof(theme_) - 1, "{}", resolved).out = '\0';
}

void env_reexports::theme_forget() { theme_[0] = '\0'; }

config_state::config_state() : current_{std::make_unique<cfg::config_snapshot>(cfg::default_config())} {}
config_state::~config_state() = default;

void config_state::init(cfg::env_lookup env) {
    location_ = cfg::locate_config(env);
    if (location_.disabled)
        *std::format_to_n(source_, sizeof(source_) - 1, "(none: LUMEN_CONFIG=0)").out = '\0';
    else if (const char* home = std::getenv("HOME");
             home && *home && std::strncmp(location_.user_file.path, home, std::strlen(home)) == 0 &&
             location_.user_file.path[std::strlen(home)] == '/')
        *std::format_to_n(source_, sizeof(source_) - 1, "~{}",
                          location_.user_file.path + std::strlen(home)).out = '\0';
    else
        *std::format_to_n(source_, sizeof(source_) - 1, "{}", location_.user_file.path).out = '\0';
    if (!location_.disabled)
        *std::format_to_n(defaults_, sizeof(defaults_) - 1, "built-in defaults (no {})",
                          source_).out = '\0';
    (void)watch_.open(location_);
}

const char* config_state::describe_source() const {
    // What this generation actually read: the user's file, another layer (a system file
    // with no user file), or nothing at all, which is the compiled-in defaults.
    if (location_.disabled)
        return source_;
    if (read_.layers.empty())
        return defaults_;
    for (const auto& l : read_.layers)
        if (std::strcmp(l.path, location_.user_file.path) == 0)
            return source_;
    return read_.layers.back().path;
}

const char* config_state::path_of(unsigned layer) const { return read_.path_of(layer); }

config_state::result config_state::reload(bool force) {
    result r{};
    cfg::config_text text{};
    cfg::diagnostics diag{};
    const bool readable = cfg::read_config(location_, text, diag);
    if (loaded_ && !force && readable && text.bytes == read_.bytes)
        return r; // nothing changed on disk (an editor's backup file, a touch)
    loaded_ = true;
    ++generation_;
    read_ = std::move(text);
    if (!readable) {
        diag_ = diag;
        accepted_last_ = false;
        r.what = outcome::rejected;
        return r;
    }
    auto next = std::make_unique<cfg::config_snapshot>(*current_);
    if (!cfg::parse_config(read_, *next, diag, current_.get())) {
        diag_ = diag;
        accepted_last_ = false;
        r.what = outcome::rejected;
        return r;
    }
    diag_ = diag;
    accepted_last_ = true;
    r.what = outcome::accepted;
    r.changes = diff_config(*current_, *next);
    r.bytes_changed = read_.bytes != accepted_.bytes;
    accepted_ = read_;
    current_ = std::move(next);
    return r;
}

void binding_table(const cfg::config_snapshot& c,
                   std::inplace_vector<binding_entry, keybindings::k_max_bindings>& out) {
    out.clear();
    const bool can_lock = c.idle.lock_command[0] != 0;
    for (const cfg::binding& b : c.bindings) {
        if (b.action == cfg::action_id::shell_lock && !can_lock)
            continue;
        if (b.action == cfg::action_id::none || !cfg::action(b.action).available)
            continue;
        if (out.size() == out.capacity())
            break;
        out.push_back({b.keys, b.action, b.argument, b.options});
    }
}

lx::input::pointer_config pointer_config_of(const cfg::config_snapshot& c, const char* name,
                                            lx::input::device_class kind) {
    const unsigned k = kind == lx::input::device_class::touchpad     ? 0u
                       : kind == lx::input::device_class::trackpoint ? 2u
                                                                     : 1u;
    const cfg::pointer_settings s = cfg::device_settings(c, k, name ? name : "");
    lx::input::pointer_config p{};
    p.tap = s.tap;
    p.tap_button_map = static_cast<unsigned>(s.tap_button_map);
    p.drag = s.drag;
    p.drag_lock = s.drag_lock;
    p.three_finger_drag = s.three_finger_drag;
    p.natural_scroll = s.natural_scroll;
    p.scroll_method = static_cast<unsigned>(s.scroll);
    p.click_method = static_cast<unsigned>(s.click);
    p.accel_profile = static_cast<unsigned>(s.accel);
    p.accel_speed = s.accel_speed;
    p.left_handed = s.left_handed;
    p.disable_while_typing = s.disable_while_typing;
    p.middle_emulation = s.middle_emulation;
    p.scroll_factor = s.scroll_factor;
    return p;
}

lx::input::keymap_config keymap_config_of(const cfg::keyboard_settings& k) {
    lx::input::keymap_config m{};
    m.rules = k.rules[0] ? k.rules : nullptr;
    m.model = k.model[0] ? k.model : nullptr;
    m.layout = k.layout[0] ? k.layout : nullptr;
    m.variant = k.variant[0] ? k.variant : nullptr;
    m.options = k.options[0] ? k.options : nullptr;
    return m;
}

} // namespace lx::compositor
