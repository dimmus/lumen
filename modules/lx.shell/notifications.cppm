module;

// Notifications (design-session-and-wm N.2–N.4): the model of lumen-shell's
// org.freedesktop.Notifications server — pure (no D-Bus, no Wayland), unit-tested in
// tests/test_notifications.cpp — plus the body-markup subset and the image-data decoder.
//
// Spec 1.2 (specifications.freedesktop.org/notification-spec): ids are never 0 and not
// reused within a session (the counter survives a shell restart, S.7); `replaces_id` of an
// open notification replaces it in place (same id, same place, its timer restarted, no new
// popup); an unknown one makes a new notification. Expiry: -1 → the configured timeout by
// urgency (`timeout`, `timeout-low`, `critical-timeout`; 0 = never), 0 → never, > 0 → that
// many ms. Close reasons: 1 expired, 2 dismissed by the user (close button, a click without a
// default action, an action invoked, `notifications.dismiss`), 3 CloseNotification, 4 other.
//
// Where a notification goes:
//   popup stack   newest first; the newest `max-visible` are shown, the rest wait ("+n more")
//                 with their timers not running. Timers run only while shown, pause while
//                 the pointer is over the stack and while the session is locked.
//   history       expired notifications (closed — a `resident` one stays open), those that
//                 never popped up (do-not-disturb, more than `max-visible` arriving while
//                 locked), bounded by `history` (oldest out; still open ones then close with
//                 reason 1). `transient` ones never enter it.
// Do-not-disturb (manual, or automatic while the screen is captured): low and normal go
// straight to the history, open; critical ones still pop up (KDE's rule). While locked new
// ones queue; at unlock the newest `max-visible` of those pop up and older ones go to the
// history. A client sending more than 20 per second has the excess merged into its newest
// open notification (replaced), warned once.
//
// Shell thread only. Allocates per notification (strings, the decoded image), never per
// frame; bounded by the history size plus the open ones (at most k_max_open).

import lx.foundation;
import lx.shell.shared;
import lx.text;

// The notification model and image-data decoding (`:notifications`). The body markup is
// lx.shell.shared:body_markup's (the panel's tray parses the same subset, ADR-014 §5.1). See
// the partition.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

export module lx.shell:notifications;

import std;

import lx.trace;
export namespace lx::shell {

// ── Body markup: lx.shell.shared:body_markup's (the panel's tray parses the same subset,
// ADR-014 §5.1 — re-exported through this module's facade, so no importer changes) ──

// ── Images ──

/// A square premultiplied ARGB8888 image (the source fitted inside, centred).
struct notify_image {
    int size = 0;
    std::vector<std::uint32_t> pixels;
};

/// Why `decode_image_data` refused.
enum class image_data_error : unsigned char {
    none,
    /// Width, height or rowstride ≤ 0, or larger than 4096.
    bad_size,
    /// Not 8 bits per sample, or channels ≠ 3 + has_alpha.
    bad_format,
    /// Fewer bytes than the rows need.
    short_data,
};
[[nodiscard]] const char* image_data_error_text(image_data_error e);
/// The `image-data` hint (iiibiiay: width, height, rowstride, has_alpha, bits_per_sample,
/// channels, data; RGB or RGBA, straight alpha) fitted into a square of at most `max_size`
/// pixels (box-filtered when larger: a 512×512 photo is not kept at full size).
[[nodiscard]] image_data_error decode_image_data(int width, int height, int rowstride,
                                                 bool has_alpha, int bits_per_sample,
                                                 int channels, std::span<const std::uint8_t> data,
                                                 int max_size, notify_image& out);

// ── The model ──

enum class notify_urgency : unsigned char { low = 0, normal = 1, critical = 2 };
enum class close_reason : unsigned { expired = 1, dismissed = 2, closed = 3, undefined = 4 };

struct notify_action {
    std::string key;
    std::string label;
};

/// One Notify call, its hints read.
struct notify_request {
    /// The caller's unique bus name ("" in tests).
    std::string sender;
    std::string app_name;
    std::string app_icon;
    std::string summary;
    std::string body;
    unsigned replaces_id = 0;
    std::vector<notify_action> actions;
    notify_urgency urgency = notify_urgency::normal;
    std::string category;
    std::string desktop_entry;
    /// image-path / image_path (a file:// URI, an absolute path or an icon name).
    std::string image_path;
    /// image-data / image_data / icon_data, decoded (size 0: none).
    notify_image image{};
    bool resident = false;
    bool transient = false;
    /// ms; -1 the server's default.
    int expire_timeout = -1;
};

/// The [notifications] settings the model uses.
struct notify_settings {
    unsigned timeout_ms = 5000;
    unsigned timeout_low_ms = 3000;
    /// 0: critical ones stay until dismissed.
    unsigned critical_timeout_ms = 0;
    unsigned max_visible = 3;
    unsigned history = 50;
    bool dnd_while_sharing = true;
    /// More than this many per second from one sender are merged.
    unsigned rate_limit = 20;
};

struct notification {
    unsigned id = 0;
    notify_request req{};
    rich_text body{};
    /// Changes with every replacement (the view repaints a card whose rev changed).
    unsigned rev = 0;
    long long arrived_ns = 0;
    /// The whole timeout (ns); 0 = never expires.
    long long timeout_ns = 0;
    /// Left of it while not running; the deadline while running.
    long long remaining_ns = 0;
    long long deadline_ns = 0;
    bool running = false;
    /// NotificationClosed has not been sent.
    bool open = true;
    bool in_popup = false;
    bool in_history = false;
    /// Displayed as a popup at least once: closing one of those is seeing it, so it does
    /// not count towards the bell's unread badge — only one that closed unseen (arrived
    /// under do-not-disturb) does.
    bool seen = false;
    /// Arrived while locked (decided at unlock).
    bool queued_locked = false;
    /// An action is being invoked (the activation token is on its way): hidden, still open.
    bool invoking = false;
    /// Its sender left the bus: no action can be invoked any more.
    bool sender_gone = false;
};

/// What the model tells its owner (the D-Bus server: the signals).
struct notify_sink {
    void (*closed)(unsigned id, close_reason reason, void* user) = nullptr;
    /// A new id block began (persist "next id ≥ `next`", S.7).
    void (*reserve)(unsigned next, void* user) = nullptr;
    void* user = nullptr;
};

class notification_center {
public:
    static constexpr unsigned k_max_open = 256;
    /// Ids are persisted in blocks: one write per this many notifications.
    static constexpr unsigned k_id_block = 64;

    void set_sink(notify_sink s) { sink_ = s; }
    void configure(const notify_settings& s, long long now);
    [[nodiscard]] const notify_settings& settings() const { return settings_; }
    /// Ids continue from here (a restarted shell: the persisted block's end).
    void set_next_id(unsigned next);
    [[nodiscard]] unsigned next_id() const { return next_id_; }

    /// Notify: the id (never 0). `merged` tells the rate limit replaced another.
    unsigned notify(notify_request req, long long now, bool* merged = nullptr);
    /// CloseNotification: false when `id` is not open (the D-Bus error then).
    bool close(unsigned id, close_reason reason, long long now);
    /// The user dismissed it (close button, a click without default action): reason 2.
    bool dismiss(unsigned id, long long now) { return close(id, close_reason::dismissed, now); }
    /// The newest shown notification / every popup (notifications.dismiss[-all]).
    bool dismiss_newest(long long now);
    unsigned dismiss_all(long long now);
    /// Clears the history (open ones there close with reason 2).
    void clear_history(long long now);
    /// Removes one entry from the history (closing it with 2 when open).
    bool forget(unsigned id, long long now);

    /// An action was clicked: hidden at once, still open until `finish_invoke` (the D-Bus
    /// layer sends ActivationToken and ActionInvoked in between). False when it cannot be
    /// invoked (not open, its sender gone, no such action; "default" needs a default
    /// action).
    bool begin_invoke(unsigned id, std::string_view key, long long now);
    /// After ActionInvoked: closed with reason 2, unless resident (then kept, open, in the
    /// history).
    void finish_invoke(unsigned id, long long now);
    /// Whether `id` has the action `key` and can be invoked now.
    [[nodiscard]] bool can_invoke(unsigned id, std::string_view key) const;

    /// Expires what is due; true when anything changed.
    bool expire(long long now);
    /// The next deadline (0: none).
    [[nodiscard]] long long next_deadline() const;

    /// The pointer is over the popup stack: every shown timer pauses.
    void set_hover(bool on, long long now);
    void set_locked(bool locked, long long now);
    [[nodiscard]] bool locked() const { return locked_; }
    void set_dnd(bool on, long long now);
    /// The screen is being captured (zlm capture_state): do-not-disturb when configured.
    void set_capturing(bool on, long long now);
    [[nodiscard]] bool dnd() const { return dnd_ || (capturing_ && settings_.dnd_while_sharing); }
    [[nodiscard]] bool dnd_manual() const { return dnd_; }

    /// A sender left the bus: its notifications' actions are not invokable any more.
    void sender_gone(std::string_view sender);
    /// Whether any open notification of `sender` has actions (its bus name is worth
    /// watching).
    [[nodiscard]] bool sender_has_actions(std::string_view sender) const;

    // ── What is shown ──
    /// The shown popups, newest first (at most max-visible; none while locked).
    [[nodiscard]] unsigned shown(const notification** out, unsigned cap) const;
    /// Popups waiting beyond the shown ones.
    [[nodiscard]] unsigned waiting() const;
    /// The history, newest first.
    [[nodiscard]] unsigned history(const notification** out, unsigned cap) const;
    [[nodiscard]] const notification* find(unsigned id) const;
    /// Entries in the history the user has not looked at (the panel's count).
    [[nodiscard]] unsigned unread() const { return unread_; }
    void mark_read() {
        if (unread_) {
            unread_ = 0;
            ++rev_;
        }
    }
    /// Any shown popup is critical (the view goes to the overlay layer).
    [[nodiscard]] bool critical_shown() const;
    /// Changes whenever anything shown (popups, history, the count, do-not-disturb) changed.
    [[nodiscard]] unsigned rev() const { return rev_; }
    [[nodiscard]] unsigned open_count() const;

private:
    notification* get(unsigned id);
    void add_to_history(notification& n, long long now);
    void close_entry(notification& n, close_reason reason);
    void drop_unused();
    /// Starts the timers of the shown popups, pauses the others.
    void update_running(long long now);
    long long timeout_for(const notify_request& r) const;
    unsigned allocate_id();

    notify_settings settings_{};
    notify_sink sink_{};
    /// Oldest first.
    std::vector<std::unique_ptr<notification>> entries_;
    unsigned next_id_ = 1;
    unsigned reserved_until_ = 0;
    unsigned rev_ = 1;
    unsigned unread_ = 0;
    bool hover_ = false;
    bool locked_ = false;
    bool dnd_ = false;
    bool capturing_ = false;
    struct rate {
        std::string sender;
        long long window_ns = 0;
        unsigned count = 0;
        bool warned = false;
        unsigned long long used = 0;
    };
    rate rates_[8]{};
    unsigned long long rate_clock_ = 0;
};

/// The persisted state (S.7): `$XDG_RUNTIME_DIR/lumen/shell-state`, two lines
/// ("next-id N", "dnd 0|1"). Missing or unreadable: {1, false}.
struct shell_state {
    unsigned next_id = 1;
    bool dnd = false;
};
[[nodiscard]] shell_state load_shell_state(const char* path);
/// Written atomically (a temporary renamed over it); false on failure.
bool save_shell_state(const char* path, const shell_state& s);
/// The path: $LUMEN_SHELL_STATE (0: none), else $XDG_RUNTIME_DIR/lumen/shell-state ("" without
/// XDG_RUNTIME_DIR).
[[nodiscard]] std::string shell_state_path();

// ── The D-Bus server (notify_bus.cpp) ──

/// org.freedesktop.Notifications at /org/freedesktop/Notifications on a bus connection
/// (`:user_bus`'s, or a socketpair's in tests), driving a `notification_center`.
/// GetCapabilities: actions, body, body-markup, body-hyperlinks, icon-static, persistence
/// (no body-images: an <img> shows its alt text; no sound). GetServerInformation: Lumen,
/// Lumen, the version, 1.2.
class notification_server {
public:
    notification_server() = default;
    ~notification_server();
    notification_server(const notification_server&) = delete;
    notification_server& operator=(const notification_server&) = delete;

    /// Exports the object on `bus` (sd_bus*). The name is the owner's to request.
    [[nodiscard]] bool attach(void* bus, notification_center& center);
    void detach();
    [[nodiscard]] bool attached() const { return slot_ != nullptr; }

    /// After the activation token for an invoked action: ActivationToken (when `token`) then
    /// ActionInvoked, then the model's finish (closed with 2 unless resident).
    void action_invoked(unsigned id, const char* key, const char* token, long long now);
    /// The model's sink: NotificationClosed.
    void emit_closed(unsigned id, close_reason reason);
    /// The clock the server stamps calls with (tests: a fixed one).
    void set_clock(long long (*now)()) { now_ = now; }
    /// A Notify, CloseNotification or a sender change happened since the last call.
    [[nodiscard]] bool take_changed() {
        const bool c = changed_;
        changed_ = false;
        return c;
    }
    /// Senders watched for disconnection (open notifications with actions): at most 32.
    [[nodiscard]] unsigned watched_senders() const;

    struct events;

private:
    friend struct events;
    void watch_sender(const std::string& sender);
    void unwatch_idle_senders();

    void* bus_ = nullptr;  // sd_bus*
    void* slot_ = nullptr; // sd_bus_slot* of the vtable
    notification_center* center_ = nullptr;
    long long (*now_)() = nullptr;
    bool changed_ = false;
    struct sender_watch {
        notification_server* owner = nullptr;
        std::string name;
        void* slot = nullptr; // sd_bus_slot*: NameOwnerChanged arg0 = name
    };
    std::vector<std::unique_ptr<sender_watch>> senders_;
};

} // namespace lx::shell

namespace {

constexpr lx::trace::category log_notify{"shell.notify"};
[[nodiscard]] long long ms_ns(unsigned ms) { return static_cast<long long>(ms) * 1'000'000LL; }

} // namespace

// ── Images ───────────────────────────────────────────────────────────────────

const char* lx::shell::image_data_error_text(image_data_error e) {
    switch (e) {
    case image_data_error::none: return "ok";
    case image_data_error::bad_size: return "bad width, height or rowstride";
    case image_data_error::bad_format: return "not 8-bit RGB or RGBA";
    case image_data_error::short_data: return "fewer bytes than the rows need";
    }
    return "?";
}

lx::shell::image_data_error lx::shell::decode_image_data(int width, int height, int rowstride,
                                                         bool has_alpha, int bits_per_sample,
                                                         int channels,
                                                         std::span<const std::uint8_t> data,
                                                         int max_size, notify_image& out) {
    out = {};
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096 || rowstride <= 0)
        return image_data_error::bad_size;
    if (bits_per_sample != 8 || channels != (has_alpha ? 4 : 3))
        return image_data_error::bad_format;
    if (static_cast<long long>(rowstride) < static_cast<long long>(width) * channels)
        return image_data_error::bad_size;
    // The last row need not be padded to the stride.
    const std::size_t need = static_cast<std::size_t>(rowstride) * static_cast<std::size_t>(height - 1) +
                             static_cast<std::size_t>(width) * static_cast<std::size_t>(channels);
    if (data.size() < need)
        return image_data_error::short_data;
    std::vector<std::uint32_t> argb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = data.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rowstride);
        for (int x = 0; x < width; ++x) {
            const std::uint8_t* p = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(channels);
            const unsigned a = has_alpha ? p[3] : 255u;
            const unsigned r = (p[0] * a + 127u) / 255u;
            const unsigned g = (p[1] * a + 127u) / 255u;
            const unsigned b = (p[2] * a + 127u) / 255u;
            argb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
                (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    const int longest = width > height ? width : height;
    out.size = longest < max_size ? longest : (max_size > 0 ? max_size : longest);
    fit_square(argb.data(), width, height, out.size, out.pixels);
    return image_data_error::none;
}

// ── The model ────────────────────────────────────────────────────────────────

void lx::shell::notification_center::configure(const notify_settings& s, long long now) {
    const bool dnd_before = dnd();
    settings_ = s;
    if (settings_.max_visible == 0)
        settings_.max_visible = 1;
    // A smaller history drops its oldest now.
    unsigned n = 0;
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it)
        if ((*it)->in_history && ++n > settings_.history) {
            (*it)->in_history = false;
            close_entry(**it, close_reason::expired);
        }
    drop_unused();
    update_running(now);
    if (dnd_before != dnd())
        ++rev_;
    ++rev_;
}

void lx::shell::notification_center::set_next_id(unsigned next) {
    next_id_ = next ? next : 1;
    reserved_until_ = next_id_;
}

unsigned lx::shell::notification_center::allocate_id() {
    const unsigned id = next_id_++;
    if (next_id_ == 0)
        next_id_ = 1;
    if (id >= reserved_until_ || reserved_until_ - id > k_id_block) {
        reserved_until_ = id + k_id_block;
        if (reserved_until_ < id)
            reserved_until_ = 0xFFFFFFFFu;
        if (sink_.reserve)
            sink_.reserve(reserved_until_, sink_.user);
    }
    return id;
}

long long lx::shell::notification_center::timeout_for(const notify_request& r) const {
    if (r.expire_timeout == 0)
        return 0;
    if (r.expire_timeout > 0)
        return static_cast<long long>(r.expire_timeout) * 1'000'000LL;
    switch (r.urgency) {
    case notify_urgency::low: return ms_ns(settings_.timeout_low_ms);
    case notify_urgency::critical: return ms_ns(settings_.critical_timeout_ms);
    case notify_urgency::normal: break;
    }
    return ms_ns(settings_.timeout_ms);
}

lx::shell::notification* lx::shell::notification_center::get(unsigned id) {
    for (auto& e : entries_)
        if (e->id == id)
            return e.get();
    return nullptr;
}

const lx::shell::notification* lx::shell::notification_center::find(unsigned id) const {
    for (const auto& e : entries_)
        if (e->id == id)
            return e.get();
    return nullptr;
}

unsigned lx::shell::notification_center::open_count() const {
    unsigned n = 0;
    for (const auto& e : entries_)
        n += e->open ? 1u : 0u;
    return n;
}

void lx::shell::notification_center::close_entry(notification& n, close_reason reason) {
    if (!n.open)
        return;
    n.open = false;
    n.running = false;
    if (sink_.closed)
        sink_.closed(n.id, reason, sink_.user);
}

void lx::shell::notification_center::drop_unused() {
    std::erase_if(entries_, [](const std::unique_ptr<notification>& e) {
        return !e->open && !e->in_popup && !e->in_history && !e->invoking;
    });
}

void lx::shell::notification_center::add_to_history(notification& n, long long) {
    if (n.req.transient) {
        n.in_history = false;
        return;
    }
    if (!n.in_history) {
        n.in_history = true;
        if (!n.seen)
            ++unread_;
    }
    // Bounded: the oldest go (an open one closes as expired).
    unsigned count = 0;
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        notification& e = **it;
        if (!e.in_history)
            continue;
        if (++count <= settings_.history)
            continue;
        e.in_history = false;
        if (!e.in_popup)
            close_entry(e, close_reason::expired);
        if (unread_ > settings_.history)
            unread_ = settings_.history;
    }
}

void lx::shell::notification_center::update_running(long long now) {
    unsigned shown_n = 0;
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        notification& e = **it;
        bool run = false;
        if (e.in_popup && !e.invoking && !locked_) {
            // The first max-visible of the popup entries are the ones on screen — seeing
            // one there is what keeps it out of the unread count when it later closes.
            if (shown_n < settings_.max_visible)
                e.seen = true;
            run = shown_n < settings_.max_visible && !hover_ && e.timeout_ns > 0;
            ++shown_n;
        }
        if (run && !e.running) {
            e.deadline_ns = now + (e.remaining_ns > 0 ? e.remaining_ns : 0);
            e.running = true;
        } else if (!run && e.running) {
            e.remaining_ns = e.deadline_ns > now ? e.deadline_ns - now : 0;
            e.running = false;
        }
    }
}

unsigned lx::shell::notification_center::notify(notify_request req, long long now, bool* merged) {
    if (merged)
        *merged = false;
    // The rate limit: past `rate_limit` in one second, a sender's new notifications replace
    // its newest open one.
    if (!req.sender.empty() && req.replaces_id == 0 && settings_.rate_limit > 0) {
        rate* r = nullptr;
        for (auto& c : rates_)
            if (c.sender == req.sender)
                r = &c;
        if (!r) {
            r = &rates_[0];
            for (auto& c : rates_)
                if (c.used < r->used)
                    r = &c;
            *r = rate{};
            r->sender = req.sender;
        }
        r->used = ++rate_clock_;
        if (now - r->window_ns >= 1'000'000'000LL) {
            r->window_ns = now;
            r->count = 0;
        }
        if (++r->count > settings_.rate_limit) {
            for (auto it = entries_.rbegin(); it != entries_.rend(); ++it)
                if ((*it)->open && !(*it)->invoking && (*it)->req.sender == req.sender) {
                    req.replaces_id = (*it)->id;
                    if (merged)
                        *merged = true;
                    if (!r->warned) {
                        r->warned = true;
                        log_notify.warn(
                            "notify: {} sends more than {} notifications a second; the excess "
                            "replaces its newest",
                            req.sender, settings_.rate_limit);
                    }
                    break;
                }
        }
    }
    if (req.replaces_id) {
        if (notification* n = get(req.replaces_id); n && n->open && !n->invoking) {
            // In place: the same id and position, the content and the timer anew.
            n->req = std::move(req);
            n->req.replaces_id = 0;
            parse_body_markup(n->req.body, n->body);
            n->timeout_ns = timeout_for(n->req);
            n->remaining_ns = n->timeout_ns;
            n->running = false;
            n->sender_gone = false;
            ++n->rev;
            ++rev_;
            update_running(now);
            return n->id;
        }
    }
    // Bounded: past k_max_open the oldest open one closes.
    if (open_count() >= k_max_open)
        for (auto& e : entries_)
            if (e->open && !e->invoking) {
                e->in_popup = false;
                e->in_history = false;
                close_entry(*e, close_reason::expired);
                break;
            }
    drop_unused();
    auto n = std::make_unique<notification>();
    n->id = allocate_id();
    n->req = std::move(req);
    n->req.replaces_id = 0;
    parse_body_markup(n->req.body, n->body);
    n->arrived_ns = now;
    n->timeout_ns = timeout_for(n->req);
    n->remaining_ns = n->timeout_ns;
    n->rev = 1;
    const unsigned id = n->id;
    notification& ref = *n;
    entries_.push_back(std::move(n));
    if (locked_) {
        ref.in_popup = true;
        ref.queued_locked = true;
    } else if (dnd() && ref.req.urgency != notify_urgency::critical) {
        add_to_history(ref, now);
        if (!ref.in_history) // transient, or no history: nothing to keep it for
            close_entry(ref, close_reason::expired);
    } else {
        ref.in_popup = true;
    }
    drop_unused();
    ++rev_;
    update_running(now);
    return id;
}

bool lx::shell::notification_center::close(unsigned id, close_reason reason, long long now) {
    notification* n = get(id);
    if (!n || !n->open)
        return false;
    n->in_popup = false;
    n->in_history = false;
    n->invoking = false;
    close_entry(*n, reason);
    drop_unused();
    ++rev_;
    update_running(now);
    return true;
}

bool lx::shell::notification_center::dismiss_newest(long long now) {
    const notification* s[1];
    if (shown(s, 1) == 0)
        return false;
    return dismiss(s[0]->id, now);
}

unsigned lx::shell::notification_center::dismiss_all(long long now) {
    unsigned n = 0;
    for (auto& e : entries_)
        if (e->in_popup && e->open && !e->invoking) {
            e->in_popup = false;
            e->in_history = false;
            close_entry(*e, close_reason::dismissed);
            ++n;
        }
    drop_unused();
    ++rev_;
    update_running(now);
    return n;
}

void lx::shell::notification_center::clear_history(long long now) {
    for (auto& e : entries_)
        if (e->in_history) {
            e->in_history = false;
            if (!e->in_popup && !e->invoking)
                close_entry(*e, close_reason::dismissed);
        }
    unread_ = 0;
    drop_unused();
    ++rev_;
    update_running(now);
}

bool lx::shell::notification_center::forget(unsigned id, long long now) {
    notification* n = get(id);
    if (!n || !n->in_history)
        return false;
    n->in_history = false;
    if (!n->in_popup && !n->invoking)
        close_entry(*n, close_reason::dismissed);
    drop_unused();
    ++rev_;
    update_running(now);
    return true;
}

bool lx::shell::notification_center::can_invoke(unsigned id, std::string_view key) const {
    const notification* n = find(id);
    if (!n || !n->open || n->sender_gone || n->invoking)
        return false;
    for (const notify_action& a : n->req.actions)
        if (a.key == key)
            return true;
    return false;
}

bool lx::shell::notification_center::begin_invoke(unsigned id, std::string_view key, long long now) {
    if (!can_invoke(id, key))
        return false;
    notification* n = get(id);
    n->invoking = true;
    n->in_popup = false;
    n->running = false;
    ++rev_;
    update_running(now);
    return true;
}

void lx::shell::notification_center::finish_invoke(unsigned id, long long now) {
    notification* n = get(id);
    if (!n)
        return;
    n->invoking = false;
    if (n->open && n->req.resident) {
        // "Resident": kept until the user or the sender removes it.
        add_to_history(*n, now);
    } else {
        n->in_history = false;
        close_entry(*n, close_reason::dismissed);
    }
    drop_unused();
    ++rev_;
    update_running(now);
}

bool lx::shell::notification_center::expire(long long now) {
    bool changed = false;
    for (auto& e : entries_) {
        if (!e->running || e->deadline_ns > now)
            continue;
        e->running = false;
        e->remaining_ns = 0;
        e->in_popup = false;
        add_to_history(*e, now);
        if (!e->req.resident || !e->in_history)
            close_entry(*e, close_reason::expired);
        changed = true;
    }
    if (changed) {
        drop_unused();
        ++rev_;
        update_running(now);
    }
    return changed;
}

long long lx::shell::notification_center::next_deadline() const {
    long long d = 0;
    for (const auto& e : entries_)
        if (e->running && (!d || e->deadline_ns < d))
            d = e->deadline_ns;
    return d;
}

void lx::shell::notification_center::set_hover(bool on, long long now) {
    if (hover_ == on)
        return;
    hover_ = on;
    update_running(now);
}

void lx::shell::notification_center::set_locked(bool locked, long long now) {
    if (locked_ == locked)
        return;
    locked_ = locked;
    if (!locked) {
        // The newest max-visible of what came while locked pop up; older ones go to the
        // history, unseen (open).
        unsigned kept = 0;
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            notification& e = **it;
            if (!e.queued_locked)
                continue;
            e.queued_locked = false;
            if (!e.in_popup)
                continue;
            if (kept < settings_.max_visible) {
                ++kept;
                continue;
            }
            e.in_popup = false;
            add_to_history(e, now);
            if (!e.in_history)
                close_entry(e, close_reason::expired);
        }
        drop_unused();
    }
    ++rev_;
    update_running(now);
}

void lx::shell::notification_center::set_dnd(bool on, long long) {
    if (dnd_ == on)
        return;
    dnd_ = on;
    ++rev_;
}

void lx::shell::notification_center::set_capturing(bool on, long long) {
    if (capturing_ == on)
        return;
    const bool before = dnd();
    capturing_ = on;
    if (before != dnd())
        ++rev_;
}

void lx::shell::notification_center::sender_gone(std::string_view sender) {
    if (sender.empty())
        return;
    bool any = false;
    for (auto& e : entries_)
        if (e->open && e->req.sender == sender && !e->sender_gone) {
            e->sender_gone = true;
            any = true;
        }
    if (any)
        ++rev_;
}

bool lx::shell::notification_center::sender_has_actions(std::string_view sender) const {
    for (const auto& e : entries_)
        if (e->open && !e->sender_gone && e->req.sender == sender && !e->req.actions.empty())
            return true;
    return false;
}

unsigned lx::shell::notification_center::shown(const notification** out, unsigned cap) const {
    if (locked_)
        return 0;
    unsigned n = 0;
    for (auto it = entries_.rbegin(); it != entries_.rend() && n < cap && n < settings_.max_visible;
         ++it)
        if ((*it)->in_popup && !(*it)->invoking)
            out[n++] = it->get();
    return n;
}

unsigned lx::shell::notification_center::waiting() const {
    if (locked_)
        return 0;
    unsigned n = 0;
    for (const auto& e : entries_)
        n += e->in_popup && !e->invoking ? 1u : 0u;
    return n > settings_.max_visible ? n - settings_.max_visible : 0u;
}

unsigned lx::shell::notification_center::history(const notification** out, unsigned cap) const {
    unsigned n = 0;
    for (auto it = entries_.rbegin(); it != entries_.rend() && n < cap; ++it)
        if ((*it)->in_history)
            out[n++] = it->get();
    return n;
}

bool lx::shell::notification_center::critical_shown() const {
    const notification* s[16];
    const unsigned n = shown(s, 16);
    for (unsigned i = 0; i < n; ++i)
        if (s[i]->req.urgency == notify_urgency::critical)
            return true;
    return false;
}

// ── Persisted state ──────────────────────────────────────────────────────────

std::string lx::shell::shell_state_path() {
    // LUMEN_SHELL_STATE: another file (tests), or 0 for none.
    if (const char* over = std::getenv("LUMEN_SHELL_STATE"); over && *over)
        return std::string_view{over} == "0" ? std::string{} : std::string{over};
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    if (!rt || !*rt)
        return {};
    return std::string{rt} + "/lumen/shell-state";
}

lx::shell::shell_state lx::shell::load_shell_state(const char* path) {
    shell_state s{};
    if (!path || !*path)
        return s;
    FILE* f = std::fopen(path, "re");
    if (!f)
        return s;
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned v = 0;
        if (std::sscanf(line, "next-id %u", &v) == 1 && v > 0)
            s.next_id = v;
        else if (std::sscanf(line, "dnd %u", &v) == 1)
            s.dnd = v != 0;
    }
    std::fclose(f);
    return s;
}

bool lx::shell::save_shell_state(const char* path, const shell_state& s) {
    if (!path || !*path)
        return false;
    std::string dir{path};
    if (const std::size_t slash = dir.rfind('/'); slash != std::string::npos) {
        dir.resize(slash);
        (void)::mkdir(dir.c_str(), 0700);
    }
    const std::string tmp = std::string{path} + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    char buf[64];
    const auto seg = std::format_to_n(buf, sizeof(buf) - 1, "next-id {}\ndnd {}\n", s.next_id,
                                      s.dnd ? 1u : 0u);
    *seg.out = '\0';
    const bool ok = seg.size > 0 && ::write(fd, buf, seg.size) == seg.size;
    ::close(fd);
    if (!ok || std::rename(tmp.c_str(), path) != 0) {
        (void)::unlink(tmp.c_str());
        return false;
    }
    return true;
}
