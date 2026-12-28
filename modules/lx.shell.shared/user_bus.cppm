module;

// lumen-shell's one connection to the user bus (design-session-and-wm N.1).
//
// Opened once the first panel frame is on screen (it never delays the panel) and kept for
// the shell's life: the notification server (org.freedesktop.Notifications), the tray's
// StatusNotifierWatcher and host, and the application launcher's systemd calls all share
// it. Its fd is one more entry of the shell's ppoll set; the bus's own timeout (a call's
// reply deadline) lowers the poll timeout, and nothing else wakes it — no periodic matches,
// no polling: an idle desktop leaves the fd asleep.
//
// Well-known names are requested asynchronously with SD_BUS_NAME_QUEUE and without
// replacement: when another notification daemon (mako, dunst) or another watcher owns one,
// the shell waits in the bus's queue and gets it when that owner exits (NameAcquired).
//
// No sd-bus type crosses this interface (`void*`); the shell thread only.

import lx.foundation;

// lumen-shell's user-bus connection (`:user_bus`). See the partition.

#include <errno.h>
#include <poll.h>
#include <time.h>

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#endif

export module lx.shell.shared:user_bus;

import std;

import lx.trace;
export namespace lx::shell {

class user_bus {
public:
    /// What a queued name request ended in, or how it changed later.
    enum class name_state : unsigned char { requested, owned, queued, lost, failed };
    using name_fn = void (*)(const char* name, name_state state, void* user);
    /// The connection broke: every slot of it is gone (observers drop theirs).
    using lost_fn = void (*)(void* user);

    static constexpr unsigned k_max_names = 6;
    static constexpr unsigned k_max_lost = 4;

    user_bus() = default;
    ~user_bus();
    user_bus(const user_bus&) = delete;
    user_bus& operator=(const user_bus&) = delete;

    /// Connects to $DBUS_SESSION_BUS_ADDRESS (or $XDG_RUNTIME_DIR/bus). False without one
    /// (logged once); the shell then runs without notifications and the tray.
    [[nodiscard]] bool open();
    /// An existing connection (tests: one end of a socketpair). Takes a reference.
    void adopt(void* sd_bus);
    void close();
    [[nodiscard]] bool is_open() const { return bus_ != nullptr; }
    /// sd_bus*, or null.
    [[nodiscard]] void* bus() const { return bus_; }
    /// Our unique name (":1.42"), or "".
    [[nodiscard]] const char* unique_name() const;

    /// For the poll set: the fd (-1 when closed) and the events it waits for.
    [[nodiscard]] int fd() const;
    [[nodiscard]] short events() const;
    /// Milliseconds until the bus has a deadline (a call's reply), or -1.
    [[nodiscard]] int timeout_ms() const;
    /// Processes everything queued (call after poll, whatever the fd said: a deadline may
    /// be due). A broken connection is closed and the lost handlers run.
    void process();

    /// Requests `name` (queued, no replacement); `fn` hears the outcome and every later
    /// change (owned on NameAcquired, lost on NameLost). False when closed or full.
    bool request_name(const char* name, name_fn fn, void* user);
    /// Releases a name requested here (fire and forget).
    void release_name(const char* name);
    /// Whether `name` is ours right now.
    [[nodiscard]] bool owns(const char* name) const;
    void add_lost_handler(lost_fn fn, void* user);

    struct events;

private:
    friend struct events;
    struct name_slot {
        char name[96]{};
        name_state state = name_state::requested;
        name_fn fn = nullptr;
        void* user = nullptr;
        void* call = nullptr; // sd_bus_slot* of RequestName
        bool used = false;
    };
    void lost();

    void* bus_ = nullptr;       // sd_bus*
    void* acquired_ = nullptr;  // sd_bus_slot*: NameAcquired
    void* name_lost_ = nullptr; // sd_bus_slot*: NameLost
    name_slot names_[k_max_names]{};
    struct lost_entry {
        lost_fn fn = nullptr;
        void* user = nullptr;
    };
    lost_entry lost_[k_max_lost]{};
    bool told_unavailable_ = false;
};

} // namespace lx::shell

namespace {

constexpr lx::trace::category log_bus{"shell.bus"};

} // namespace

#ifdef LUMEN_HAS_LOGIND

struct lx::shell::user_bus::events {
    static user_bus& self(void* data) { return *static_cast<user_bus*>(data); }

    static name_slot* slot_of(user_bus& b, const char* name) {
        for (auto& s : b.names_)
            if (s.used && name && std::strcmp(s.name, name) == 0)
                return &s;
        return nullptr;
    }

    static void set_state(name_slot& s, name_state st) {
        if (s.state == st)
            return;
        s.state = st;
        log_bus.log(st == name_state::failed ? lx::trace::level::warn : lx::trace::level::info,
                    "bus name {}: {}", s.name,
                    st == name_state::owned ? "owned"
                    : st == name_state::queued
                        ? "queued (another owner has it; taken when it exits)"
                    : st == name_state::lost ? "lost"
                                             : "request failed");
        if (s.fn)
            s.fn(s.name, st, s.user);
    }

    static int requested(sd_bus_message* m, void* data, sd_bus_error*) {
        auto* s = static_cast<name_slot*>(data);
        s->call = sd_bus_slot_unref(static_cast<sd_bus_slot*>(s->call));
        if (sd_bus_message_is_method_error(m, nullptr)) {
            const sd_bus_error* e = sd_bus_message_get_error(m);
            log_bus.warn("RequestName {}: {}", s->name, e && e->message ? e->message : "error");
            set_state(*s, name_state::failed);
            return 0;
        }
        std::uint32_t r = 0;
        if (sd_bus_message_read(m, "u", &r) < 0)
            r = 0;
        // 1 primary owner, 2 in queue, 3 exists (not queued), 4 already the owner.
        set_state(*s, r == 1 || r == 4 ? name_state::owned
                      : r == 2         ? name_state::queued
                                       : name_state::failed);
        return 0;
    }

    static int acquired(sd_bus_message* m, void* data, sd_bus_error*) {
        const char* name = nullptr;
        if (sd_bus_message_read(m, "s", &name) < 0)
            return 0;
        if (name_slot* s = slot_of(self(data), name))
            set_state(*s, name_state::owned);
        return 0;
    }

    static int name_lost(sd_bus_message* m, void* data, sd_bus_error*) {
        const char* name = nullptr;
        if (sd_bus_message_read(m, "s", &name) < 0)
            return 0;
        if (name_slot* s = slot_of(self(data), name))
            set_state(*s, name_state::lost);
        return 0;
    }
};

lx::shell::user_bus::~user_bus() { close(); }

bool lx::shell::user_bus::open() {
    if (bus_)
        return true;
    sd_bus* bus = nullptr;
    const int r = sd_bus_open_user_with_description(&bus, "lumen-shell");
    if (r < 0) {
        if (!told_unavailable_) {
            told_unavailable_ = true;
            log_bus.warn("no user bus ({}): no notifications, no tray", std::strerror(-r));
        }
        return false;
    }
    adopt(bus);
    sd_bus_unref(bus);
    return true;
}

void lx::shell::user_bus::adopt(void* b) {
    close();
    auto* bus = sd_bus_ref(static_cast<sd_bus*>(b));
    bus_ = bus;
    sd_bus_slot* slot = nullptr;
    // Unicast from the bus driver: our names' NameAcquired / NameLost.
    if (sd_bus_match_signal_async(bus, &slot, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                  "org.freedesktop.DBus", "NameAcquired", events::acquired,
                                  nullptr, this) >= 0)
        acquired_ = slot;
    slot = nullptr;
    if (sd_bus_match_signal_async(bus, &slot, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                  "org.freedesktop.DBus", "NameLost", events::name_lost, nullptr,
                                  this) >= 0)
        name_lost_ = slot;
}

void lx::shell::user_bus::close() {
    if (!bus_)
        return;
    for (auto& s : names_) {
        if (s.call)
            sd_bus_slot_unref(static_cast<sd_bus_slot*>(s.call));
        s = {};
    }
    acquired_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(acquired_));
    name_lost_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(name_lost_));
    bus_ = sd_bus_flush_close_unref(static_cast<sd_bus*>(bus_));
}

const char* lx::shell::user_bus::unique_name() const {
    const char* u = nullptr;
    if (bus_ && sd_bus_get_unique_name(static_cast<sd_bus*>(bus_), &u) >= 0 && u)
        return u;
    return "";
}

int lx::shell::user_bus::fd() const {
    return bus_ ? sd_bus_get_fd(static_cast<sd_bus*>(bus_)) : -1;
}

short lx::shell::user_bus::events() const {
    if (!bus_)
        return 0;
    const int e = sd_bus_get_events(static_cast<sd_bus*>(bus_));
    return e > 0 ? static_cast<short>(e) : static_cast<short>(POLLIN);
}

int lx::shell::user_bus::timeout_ms() const {
    if (!bus_)
        return -1;
    std::uint64_t until = 0;
    if (sd_bus_get_timeout(static_cast<sd_bus*>(bus_), &until) < 0 || until == UINT64_MAX)
        return -1;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const std::uint64_t now_us = static_cast<std::uint64_t>(now.tv_sec) * 1000000u +
                                 static_cast<std::uint64_t>(now.tv_nsec) / 1000u;
    const std::uint64_t ms = until > now_us ? (until - now_us + 999u) / 1000u : 0u;
    return ms > 600000u ? 600000 : static_cast<int>(ms);
}

void lx::shell::user_bus::process() {
    if (!bus_)
        return;
    auto* bus = static_cast<sd_bus*>(bus_);
    for (int guard = 0; guard < 256; ++guard) {
        const int r = sd_bus_process(bus, nullptr);
        if (r == 0)
            return;
        if (r < 0) {
            log_bus.warn("user bus connection lost: {}", std::strerror(-r));
            lost();
            return;
        }
    }
}

void lx::shell::user_bus::lost() {
    // Observers first (their slots still reference the bus), then the connection.
    for (const auto& l : lost_)
        if (l.fn)
            l.fn(l.user);
    close();
}

bool lx::shell::user_bus::request_name(const char* name, name_fn fn, void* user) {
    if (!bus_ || !name)
        return false;
    name_slot* s = nullptr;
    for (auto& c : names_)
        if (!c.used) {
            s = &c;
            break;
        }
    if (!s)
        return false;
    *s = {};
    *std::format_to_n(s->name, sizeof(s->name) - 1, "{}", name).out = '\0';
    s->fn = fn;
    s->user = user;
    s->used = true;
    sd_bus_slot* call = nullptr;
    const int r = sd_bus_request_name_async(static_cast<sd_bus*>(bus_), &call, name,
                                            SD_BUS_NAME_QUEUE, events::requested, s);
    if (r < 0) {
        log_bus.warn("RequestName {}: {}", name, std::strerror(-r));
        *s = {};
        return false;
    }
    s->call = call;
    return true;
}

void lx::shell::user_bus::release_name(const char* name) {
    for (auto& s : names_) {
        if (!s.used || std::strcmp(s.name, name) != 0)
            continue;
        if (s.call)
            sd_bus_slot_unref(static_cast<sd_bus_slot*>(s.call));
        if (bus_)
            (void)sd_bus_release_name_async(static_cast<sd_bus*>(bus_), nullptr, s.name, nullptr,
                                            nullptr);
        s = {};
    }
}

bool lx::shell::user_bus::owns(const char* name) const {
    for (const auto& s : names_)
        if (s.used && std::strcmp(s.name, name) == 0)
            return s.state == name_state::owned;
    return false;
}

void lx::shell::user_bus::add_lost_handler(lost_fn fn, void* user) {
    for (auto& l : lost_)
        if (!l.fn) {
            l = {fn, user};
            return;
        }
}

#else // !LUMEN_HAS_LOGIND

struct lx::shell::user_bus::events {};
lx::shell::user_bus::~user_bus() = default;
bool lx::shell::user_bus::open() {
    if (!told_unavailable_) {
        told_unavailable_ = true;
        log_bus.error(lx::not_implemented("lx::shell::user_bus::open"));
    }
    return false;
}
void lx::shell::user_bus::adopt(void*) {}
void lx::shell::user_bus::close() {}
const char* lx::shell::user_bus::unique_name() const { return ""; }
int lx::shell::user_bus::fd() const { return -1; }
short lx::shell::user_bus::events() const { return 0; }
int lx::shell::user_bus::timeout_ms() const { return -1; }
void lx::shell::user_bus::process() {}
void lx::shell::user_bus::lost() {}
bool lx::shell::user_bus::request_name(const char*, name_fn, void*) { return false; }
void lx::shell::user_bus::release_name(const char*) {}
bool lx::shell::user_bus::owns(const char*) const { return false; }
void lx::shell::user_bus::add_lost_handler(lost_fn, void*) {}

#endif
