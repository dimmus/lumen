module;

// lumen-shell's desktop services (design-session-and-wm Part N): the user bus started
// once the shell's first own surface has drawn, the org.freedesktop.Notifications server
// (the model and its state kept across a shell restart), and the io.lumen.Shell object
// the panel drives the shell through (ADR-014 §5.2, §5.3). The strip's widgets — the
// tray cells, the notification indicator, their menus and tooltips — are lumen-panel's
// (ADR-014 §5.1, phase 4): the shell exports the model's state over the link instead,
// and the panel refetches on Changed.

#include <stdint.h>
#include <time.h>
#include <unistd.h>

module lx.shell;

import std;
import lx.foundation;
import lx.trace;
import lx.config;
import lx.wayland.client;

namespace {

constexpr lx::trace::category log_notify{"shell.notify"};
constexpr lx::trace::category log_link{"shell.dbus"};
constexpr const char* k_notifications_name = "org.freedesktop.Notifications";

} // namespace


bool lx::shell::shell_app::notifications_owned() const {
    return desktop_started_ && note_server_.attached() && bus_.owns(k_notifications_name);
}

void lx::shell::shell_app::save_state() {
    if (!state_path_.empty() && !save_shell_state(state_path_.c_str(), state_))
        log_notify.debug("cannot write {}", state_path_);
}

void lx::shell::shell_app::start_desktop_services() {
    if (desktop_started_)
        return;
    desktop_started_ = true;
    // What a previous shell left: the next notification id (ids are never handed out twice
    // in a session, S.7) and do-not-disturb.
    state_path_ = shell_state_path();
    state_ = load_shell_state(state_path_.c_str());
    notes_.set_next_id(state_.next_id);
    notes_.set_dnd(state_.dnd, now_ns());
    notes_.set_sink({.closed =
                         [](unsigned id, close_reason r, void* user) {
                             static_cast<shell_app*>(user)->note_server_.emit_closed(id, r);
                         },
                     .reserve =
                         [](unsigned next, void* user) {
                             auto& a = *static_cast<shell_app*>(user);
                             a.state_.next_id = next;
                             a.save_state();
                         },
                     .user = this});
    if (file_config_)
        apply_notify_config(*file_config_);
    else
        apply_notify_config(lx::config::default_config());
    // The launcher menu is an xdg_popup of the launcher's layer surface on the shell's
    // lx.ui.host context (P5-8). It shows no icons (the tray menus that did died with the
    // strip), so no resolver.
    menu_.init({.ui = ui_host_.started() ? &ui_host_ : nullptr}, nullptr, this);
    // The GPUs (switcheroo-control on the system bus with more than one), whatever the user
    // bus does.
    apps_.probe_gpus();
    if (!bus_.open())
        return;
    // Launches go over the same connection (one fd in the poll set).
    apps_.set_shared_bus(bus_.bus());
    bus_.add_lost_handler(
        [](void* user) {
            auto& a = *static_cast<shell_app*>(user);
            a.menu_.close();
            a.apps_.bus_lost();
            a.note_server_.detach();
            a.dbus_shell_.detach();
        },
        this);
    // The panel's end of the launcher link (ADR-014 §5.3), on this same connection — it
    // opened once the shell's first own surface drew (N1), so the ordering holds here.
    if (dbus_shell_.attach(
            bus_.bus(),
            {.toggle_launcher =
                 [](void* user) { static_cast<shell_app*>(user)->toggle_launcher(); },
             .launcher_open =
                 [](void* user) { return static_cast<shell_app*>(user)->launcher_.is_open(); },
             .pointer_output =
                 [](char* out, unsigned cap, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     *std::format_to_n(out, cap - 1, "{}", a.dbus_pointer_output_).out = '\0';
                 },
             .set_pointer_output =
                 [](const char* output, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     *std::format_to_n(a.dbus_pointer_output_, sizeof(a.dbus_pointer_output_) - 1,
                                       "{}", output ? output : "")
                          .out = '\0';
                     if (log_link.enabled(lx::trace::level::debug))
                         log_link.debug("pointer output: {}", a.dbus_pointer_output_);
                 },
             // The bell's members (ADR-014 §5.2): the model answers, live.
             .notify_state =
                 [](shell_notify_state* out, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     out->owned = a.notifications_owned();
                     out->dnd = a.notes_.dnd();
                     out->unread = a.notes_.unread();
                 },
             .notify_history =
                 [](shell_notify_entry* out, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     const notification* hist[k_notify_history_max];
                     const unsigned n = a.notes_.history(hist, k_notify_history_max);
                     const long long now_mono = a.now_ns();
                     const std::time_t wall = std::time(nullptr);
                     for (unsigned i = 0; i < n; ++i) {
                         const notification& note = *hist[i];
                         shell_notify_entry& e = out[i];
                         e.id = note.id;
                         // When it came: the wall clock now, less how long ago (monotonic)
                         // — the history menu's clock (open_history).
                         e.at = wall - (now_mono - note.arrived_ns) / 1'000'000'000LL;
                         copy_bounded(e.application, sizeof(e.application), note.req.app_name);
                         copy_bounded(e.summary, sizeof(e.summary),
                                      note.req.summary.empty()
                                          ? markup_to_plain(note.req.body)
                                          : std::string_view{note.req.summary});
                         bool any = false;
                         for (const notify_action& act : note.req.actions)
                             any = any || a.notes_.can_invoke(note.id, act.key);
                         e.has_actions = any;
                     }
                     return n;
                 },
             .set_dnd =
                 [](bool on, void* user) {
                     static_cast<shell_app*>(user)->set_dnd(on, "the panel link");
                 },
             .clear_history =
                 [](void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     a.notes_.clear_history(a.now_ns());
                 },
             .forget =
                 [](unsigned id, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     (void)a.notes_.forget(id, a.now_ns());
                 },
             .invoke =
                 [](unsigned id, const char* key, const char* token, void* user) {
                     auto& a = *static_cast<shell_app*>(user);
                     if (!a.notes_.begin_invoke(
                             id, key ? std::string_view{key} : std::string_view{}, a.now_ns()))
                         return false;
                     // The link's ActivationToken(id, token) relay first — the caller's token,
                     // minted on its click; then the org.freedesktop.Notifications pair — the
                     // token, ActionInvoked, and the model's finish — the order of
                     // notification_server::action_invoked, as every invocation runs it.
                     a.dbus_shell_.activation_token(id, token);
                     a.note_server_.action_invoked(id, key, token, a.now_ns());
                     return true;
                 },
             .user = this}))
        log_link.info("io.lumen.Shell at {} on {}", k_shell_path, bus_.unique_name());
    if (note_server_.attach(bus_.bus(), notes_))
        (void)bus_.request_name(k_notifications_name, nullptr, nullptr);
    // The notification server and its name: unconditional — the server remains the
    // shell's (ADR-014 §5.2); the strip's tray is lumen-panel's.
    log_notify.info("notifications on the user bus as {} (next id {}, "
                    "do not disturb {})",
                    bus_.unique_name(), notes_.next_id(), notes_.dnd_manual() ? "on" : "off");
}

void lx::shell::shell_app::stop_desktop_services() {
    if (!desktop_started_)
        return;
    menu_.close();
    // Notifications still open are lost with the shell (no NotificationClosed: the spec
    // allows it; a restarted shell does not know them).
    note_server_.detach();
    dbus_shell_.detach();
    bus_.close();
    desktop_started_ = false;
}

void lx::shell::shell_app::apply_notify_config(const lx::config::config_snapshot& c) {
    const auto& n = c.notifications;
    notify_settings s{};
    s.timeout_ms = static_cast<unsigned>(n.timeout) * 1000u;
    s.timeout_low_ms = static_cast<unsigned>(n.timeout_low) * 1000u;
    s.critical_timeout_ms = static_cast<unsigned>(n.critical_timeout) * 1000u;
    s.max_visible = static_cast<unsigned>(n.max_visible);
    s.history = static_cast<unsigned>(n.history);
    s.dnd_while_sharing = n.dnd_while_sharing;
    notes_.configure(s, now_ns());
    // The popups' anchor ([notifications] position): the panel draws them — it reads the
    // section itself; the model here only needs the timers and the history's size.
}

void lx::shell::shell_app::desktop_after_dispatch() {
    if (!desktop_started_)
        return;
    const long long now = now_ns();
    // Do-not-disturb while the screen is captured (KDE's screen-sharing rule).
    notes_.set_capturing(bridge_.capture_active(), now);
    if (notes_.expire(now) || deadline_[t_notify] != notes_.next_deadline())
        set_timer(t_notify, notes_.next_deadline());
    menu_.after_dispatch();
    const bool dnd = notes_.dnd();
    if (dnd != dnd_seen_) {
        dnd_seen_ = dnd;
        log_notify.info("notifications: do not disturb {}{}", dnd ? "on" : "off",
                        dnd && !notes_.dnd_manual() ? " (screen captured)" : "");
    }
    if (notes_.rev() != notes_rev_seen_) {
        // The bell's state moved (history, the unread count, do-not-disturb): the panel
        // refetches on it (io.lumen.Shell Changed, ADR-014 §5.2) — once per move, the
        // refetch answers with the live state.
        dbus_shell_.changed();
        notes_rev_seen_ = notes_.rev();
    }
}

// ── Notifications ────────────────────────────────────────────────────────────

void lx::shell::shell_app::post_internal(const char* summary, const char* body,
                                         notify_urgency urgency, unsigned& slot) {
    notify_request r{};
    r.app_name = "Lumen";
    r.app_icon = urgency == notify_urgency::critical ? "dialog-error" : "dialog-warning";
    r.summary = summary ? summary : "";
    // Shown as text: the markup characters escaped.
    for (const char* p = body ? body : ""; *p; ++p) {
        if (*p == '<')
            r.body += "&lt;";
        else if (*p == '>')
            r.body += "&gt;";
        else if (*p == '&')
            r.body += "&amp;";
        else
            r.body += *p;
    }
    r.urgency = urgency;
    r.replaces_id = slot;
    // Until dismissed: a configuration problem is worth reading.
    r.expire_timeout = 0;
    const unsigned replaced = slot;
    slot = notes_.notify(std::move(r), now_ns());
    log_notify.info("notify id={}{} app=\"Lumen\" (the shell's own) summary=\"{}\"", slot,
                    replaced == slot ? " (replaced)" : "", summary ? summary : "");
}

void lx::shell::shell_app::set_dnd(bool on, const char* why) {
    notes_.set_dnd(on, now_ns());
    state_.dnd = on;
    save_state();
    log_notify.info("notifications: do not disturb {} ({})", on ? "set" : "cleared", why);
}

void lx::shell::shell_app::toggle_dnd(const char* why) {
    set_dnd(!notes_.dnd_manual(), why);
}

void lx::shell::shell_app::on_menu_activate(int id) {
    switch (menu_kind_) {
    case menu_kind::launcher: {
        const unsigned entry = launcher_menu_entry_;
        const bool current = launcher_menu_gen_ == catalog_.generation();
        // The menu goes before the launcher it hangs from (`launch_entry` closes it).
        menu_.close();
        if (id == 1 && current && launcher_.is_open())
            launch_entry(entry,
                         last_press_serial_ > last_key_serial_ ? last_press_serial_
                                                               : last_key_serial_,
                         true);
        return;
    }
    case menu_kind::none: return;
    }
}

void lx::shell::shell_app::open_launcher_menu(unsigned entry, lx::rect2i anchor, unsigned serial) {
    const desktop_entry* e = catalog_.entry(entry);
    if (!e || !launcher_.popup_parent().valid() || !apps_.offload_available())
        return; // one GPU: nothing to choose, no menu
    std::vector<menu_entry> items;
    menu_entry gpu{};
    // GNOME Shell's wording: the item names the GPU the entry would not get by default.
    gpu.label = e->prefers_non_default_gpu ? "Launch using _Integrated Graphics Card"
                                           : "Launch using _Discrete Graphics Card";
    gpu.id = 1;
    items.push_back(std::move(gpu));
    // Another menu's close handler runs before this one is marked as current.
    menu_.close();
    menu_kind_ = menu_kind::launcher;
    launcher_menu_entry_ = entry;
    launcher_menu_gen_ = catalog_.generation();
    if (!menu_.open(
            launcher_.popup_parent(), anchor, std::move(items), serial,
            [](int id, void* user) { static_cast<shell_app*>(user)->on_menu_activate(id); },
            [](void* user) { static_cast<shell_app*>(user)->on_menu_closed(); }, nullptr, this,
            "launcher"))
        menu_kind_ = menu_kind::none;
}

void lx::shell::shell_app::on_menu_closed() {
    const bool launcher = menu_kind_ == menu_kind::launcher;
    menu_kind_ = menu_kind::none;
    if (launcher)
        launcher_menu_closed();
}

