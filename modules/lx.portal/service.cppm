module;

// xdg-desktop-portal-lumen (design-app-compat-capture Part E): the portal backend a Lumen
// session uses for org.freedesktop.impl.portal.Screenshot (version 3: Screenshot with the
// Screen, Window and Area targets, PickColor), org.freedesktop.impl.portal.Settings
// (org.freedesktop.appearance color-scheme and contrast from [ui] appearance, re-read when
// the configuration changes on disk, the flip emitted as SettingChanged), and the source
// chooser xdg-desktop-portal-wlr runs for ScreenCast (`--choose`, dmenu protocol).
//
// D-Bus (sd-bus, user bus): bus name org.freedesktop.impl.portal.desktop.lumen, object
// /org/freedesktop/portal/desktop. Each call gets the frontend's Request object at its
// `handle` path (org.freedesktop.impl.portal.Request.Close cancels it, answering response
// 2). One request at a time — a second while one is interactive is answered 2 at once.
//
//   Screenshot, non-interactive (Screen or no target): every output captured, composed in
//     layout space at the largest scale, saved privately to $XDG_RUNTIME_DIR/lumen-portal/.
//   Screenshot, interactive or Area: the overlay over the frozen frame (drag an area, click
//     a screen, Enter for all, Escape → response 1); saved to $XDG_PICTURES_DIR/Screenshots.
//   Screenshot, Window: the window list; the chosen window is captured on its own (covered
//     or not), at its own scale.
//   PickColor: the overlay; the colour under the click, (r, g, b) in [0, 1] sRGB.
//
// Permission stays the frontend's (it asks the Access dialog for a non-interactive
// screenshot of an app without the permission); a locked session has no capture at all
// (the compositor stops the sessions) and the request answers 2.
//
// Single-threaded: one poll over the bus, a signalfd, the configuration watch (Settings)
// and — only while a request runs — its Wayland connection. Idle, the process sleeps in
// poll with no timeout.

// Bodies of `:service`. See service.cppm for the model.

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>

#include <poll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#ifdef LUMEN_PORTAL_DBUS
#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>
#endif

export module lx.portal:service;

import std;

import lx.foundation;
import lx.runtime;
import lx.trace;
import :compose;
import :chooser;
import :desktop;
import :files;
import :overlay;
import :png;
import :settings;
export namespace lx::portal {

inline constexpr const char* k_bus_name = "org.freedesktop.impl.portal.desktop.lumen";
inline constexpr const char* k_object_path = "/org/freedesktop/portal/desktop";
inline constexpr unsigned k_screenshot_version = 3;
/// Screen | Window | Area (no Active Window: nothing outside the shell knows which one is).
inline constexpr unsigned k_screenshot_targets = 1u | 2u | 4u;

struct service_options {
    /// Take the bus name over from a running instance (`-r`).
    bool replace = false;
};

/// Runs the backend until SIGINT/SIGTERM or the bus name is lost; the exit status.
[[nodiscard]] int run_service(const service_options& options);

/// `--choose`: shows `input` (xdpw's dmenu lines) and sets `chosen` to the chosen line.
/// 0 when one was chosen, 1 when declined, 2 when the chooser could not be shown.
[[nodiscard]] int run_chooser(std::string_view input, std::string& chosen);

} // namespace lx::portal

namespace lx::portal {

namespace {

constexpr lx::trace::category log_portal{"portal"};
constexpr int k_capture_timeout_ms = 3000;
constexpr long k_private_max_age_s = 3600;

double now_ms() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) * 1e3 + static_cast<double>(ts.tv_nsec) / 1e6;
}

/// Saves `img` as a new PNG and returns its path (empty on failure, logged).
std::string save_screenshot(const image& img, bool interactive) {
    std::string dir;
    std::string stem;
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_r(&t, &local);
    if (interactive) {
        dir = pictures_dir(std::getenv("HOME"), std::getenv("XDG_CONFIG_HOME"), std::getenv("XDG_PICTURES_DIR")) +
              "/Screenshots";
        stem = screenshot_stem(local);
        if (auto r = make_dirs(dir, 0755); !r.ok()) {
            log_portal.error(r.get_error());
            return {};
        }
    } else {
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        if (!runtime || runtime[0] != '/') {
            log_portal.error("XDG_RUNTIME_DIR is not set: nowhere private to save to");
            return {};
        }
        dir = std::string(runtime) + "/lumen-portal";
        if (auto r = make_dirs(dir, 0700); !r.ok()) {
            log_portal.error(r.get_error());
            return {};
        }
        (void)prune_older(dir, "Screenshot-", k_private_max_age_s);
        char buf[64];
        std::strftime(buf, sizeof buf, "Screenshot-%Y%m%d-%H%M%S", &local);
        stem = buf;
    }
    std::string path;
    lx::result<int> fd = create_unique(dir, stem, !interactive, path);
    if (!fd.ok()) {
        log_portal.error(fd.get_error());
        return {};
    }
    const lx::result<void> wrote = write_png(fd.value(), img);
    const bool closed = ::close(fd.value()) == 0;
    if (!wrote.ok() || !closed) {
        ::unlink(path.c_str());
        if (!wrote.ok())
            log_portal.error(wrote.get_error());
        return {};
    }
    return path;
}

/// Whether the user's seat session is locked (logind's LockedHint, which Lumen's compositor
/// sets with ext-session-lock): the portal then captures nothing and answers 2 — the
/// compositor would only deliver the black lock curtain, and a black "screenshot" helps no
/// one. The session is seat0's active one when it is this user's (the portal itself runs
/// as a user service, outside it), else logind's display session of the user.
bool seat_session_locked() {
#ifdef LUMEN_PORTAL_DBUS
    char* session = nullptr;
    uid_t uid = 0;
    if (sd_seat_get_active("seat0", &session, &uid) < 0 || uid != getuid()) {
        std::free(session);
        session = nullptr;
        if (sd_uid_get_display(getuid(), &session) < 0 || !session)
            return false;
    }
    sd_bus* sys = nullptr;
    char* path = nullptr;
    int locked = 0;
    if (sd_bus_open_system(&sys) >= 0 &&
        sd_bus_path_encode("/org/freedesktop/login1/session", session, &path) >= 0) {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        if (sd_bus_get_property_trivial(sys, "org.freedesktop.login1", path, "org.freedesktop.login1.Session",
                                        "LockedHint", &err, 'b', &locked) < 0)
            locked = 0;
        sd_bus_error_free(&err);
    }
    std::free(path);
    std::free(session);
    if (sys)
        sd_bus_flush_close_unref(sys);
    return locked != 0;
#else
    return false;
#endif
}

} // namespace

#if defined(LUMEN_PORTAL_DBUS) && defined(LUMEN_PORTAL_WAYLAND)

namespace {

struct request_state {
    enum class kind : unsigned char { screenshot, pick };
    kind what = kind::screenshot;
    sd_bus_message* call = nullptr; // the method call, answered when the request ends
    sd_bus_slot* slot = nullptr;    // the Request object at `handle`
    std::string handle;
    std::string app_id;
    bool interactive = false;
    bool closed = false; // Request.Close arrived: answered 2 outside the callback
    unsigned target = 0;
    double started_ms = 0;
    std::unique_ptr<desktop> wl;
    std::vector<output_shot> shots;
    std::vector<std::string> window_ids;
    std::unique_ptr<overlay> ov;
};

class service {
public:
    explicit service(const service_options& o) : options_{o} {}
    ~service();
    [[nodiscard]] int run();

    // sd-bus callbacks (the vtables below refer to them).
    static int on_screenshot(sd_bus_message* m, void* user, sd_bus_error* err);
    static int on_pick_color(sd_bus_message* m, void* user, sd_bus_error* err);
    static int on_close(sd_bus_message* m, void* user, sd_bus_error* err);
    static int on_name_lost(sd_bus_message* m, void* user, sd_bus_error* err);
    static int on_read_all(sd_bus_message* m, void* user, sd_bus_error* err);
    static int on_read(sd_bus_message* m, void* user, sd_bus_error* err);
    static int get_version(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
                           sd_bus_error*);
    static int get_targets(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
                           sd_bus_error*);
    static int get_settings_version(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply,
                                    void*, sd_bus_error*);

private:
    int accept(sd_bus_message* m, request_state::kind what);
    void start();
    void after_events();
    void complete_overlay();
    void answer(unsigned response, const std::string& uri = {}, const std::uint32_t* colour = nullptr);
    void save_and_answer(const image& img, const char* what);
    void emit_setting_changed(const char* key, unsigned value);

    service_options options_;
    sd_bus* bus_ = nullptr;
    sd_bus_slot* object_slot_ = nullptr;
    sd_bus_slot* settings_slot_ = nullptr;
    sd_bus_slot* match_slot_ = nullptr;
    std::unique_ptr<request_state> req_;
    /// The Settings values: [ui] appearance mapped to the portal's color-scheme/contrast,
    /// watched and re-read when the configuration changes on disk.
    settings_state settings_;
    bool quit_ = false;
};

const sd_bus_vtable k_screenshot_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Screenshot", "ossa{sv}", "ua{sv}", service::on_screenshot, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("PickColor", "ossa{sv}", "ua{sv}", service::on_pick_color, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("version", "u", service::get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AvailableTargets", "u", service::get_targets, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};

const sd_bus_vtable k_request_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Close", "", "", service::on_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

/// org.freedesktop.impl.portal.Settings, at the same object path as the Screenshot one:
/// ReadAll's filter and Read's lookups are the pure halves in :settings; SettingChanged is
/// emitted by the loop when the watched configuration flips what is served.
const sd_bus_vtable k_settings_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ReadAll", "as", "a{sa{sv}}", service::on_read_all, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Read", "ss", "v", service::on_read, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("SettingChanged", "ssv", 0),
    SD_BUS_PROPERTY("version", "u", service::get_settings_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};

} // namespace

service::~service() {
    if (req_) {
        if (req_->call)
            sd_bus_message_unref(req_->call);
        if (req_->slot)
            sd_bus_slot_unref(req_->slot);
    }
    if (match_slot_)
        sd_bus_slot_unref(match_slot_);
    if (settings_slot_)
        sd_bus_slot_unref(settings_slot_);
    if (object_slot_)
        sd_bus_slot_unref(object_slot_);
    if (bus_) {
        sd_bus_flush(bus_);
        sd_bus_unref(bus_);
    }
}

int service::get_version(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
                         sd_bus_error*) {
    return sd_bus_message_append(reply, "u", k_screenshot_version);
}

int service::get_targets(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
                         sd_bus_error*) {
    return sd_bus_message_append(reply, "u", k_screenshot_targets);
}

int service::get_settings_version(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply,
                                  void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "u", 1u);
}

int service::on_name_lost(sd_bus_message* m, void* user, sd_bus_error*) {
    const char* name = nullptr;
    if (sd_bus_message_read(m, "s", &name) >= 0 && name && std::strcmp(name, k_bus_name) == 0) {
        log_portal.info("bus name taken over by another instance; exiting");
        static_cast<service*>(user)->quit_ = true;
    }
    return 0;
}

int service::accept(sd_bus_message* m, request_state::kind what) {
    const char* handle = nullptr;
    const char* app_id = nullptr;
    const char* parent = nullptr;
    int r = sd_bus_message_read(m, "oss", &handle, &app_id, &parent);
    if (r < 0)
        return r;
    bool interactive = false;
    unsigned target = 0;
    if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0)
        return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char* key = nullptr;
        if ((r = sd_bus_message_read(m, "s", &key)) < 0)
            return r;
        if (std::strcmp(key, "interactive") == 0 && sd_bus_message_verify_type(m, 'v', "b") > 0) {
            int b = 0;
            if ((r = sd_bus_message_read(m, "v", "b", &b)) < 0)
                return r;
            interactive = b != 0;
        } else if (std::strcmp(key, "target") == 0 && sd_bus_message_verify_type(m, 'v', "u") > 0) {
            uint32_t u = 0;
            if ((r = sd_bus_message_read(m, "v", "u", &u)) < 0)
                return r;
            target = u;
        } else if ((r = sd_bus_message_skip(m, "v")) < 0) {
            return r;
        }
        if ((r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    if (r < 0)
        return r;
    sd_bus_message_exit_container(m);

    if (req_) {
        log_portal.warn("{} from '{}' while another request runs: answered 2",
                        what == request_state::kind::pick ? "PickColor" : "Screenshot", app_id);
        return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);
    }
    auto req = std::make_unique<request_state>();
    req->what = what;
    req->handle = handle;
    req->app_id = app_id;
    req->interactive = interactive;
    req->target = target;
    req->started_ms = now_ms();
    req->call = sd_bus_message_ref(m);
    r = sd_bus_add_object_vtable(bus_, &req->slot, handle, "org.freedesktop.impl.portal.Request", k_request_vtable,
                                 this);
    if (r < 0) {
        sd_bus_message_unref(req->call);
        return r;
    }
    log_portal.info("{} app='{}' interactive={} target={}",
                    what == request_state::kind::pick ? "PickColor" : "Screenshot", app_id,
                    interactive ? 1 : 0, target);
    req_ = std::move(req);
    start();
    return 1; // answered later (or already, by start)
}

int service::on_screenshot(sd_bus_message* m, void* user, sd_bus_error*) {
    return static_cast<service*>(user)->accept(m, request_state::kind::screenshot);
}

int service::on_pick_color(sd_bus_message* m, void* user, sd_bus_error*) {
    return static_cast<service*>(user)->accept(m, request_state::kind::pick);
}

int service::on_close(sd_bus_message* m, void* user, sd_bus_error*) {
    auto& s = *static_cast<service*>(user);
    if (s.req_ && s.req_->handle == sd_bus_message_get_path(m)) {
        log_portal.info("request closed by the caller");
        s.req_->closed = true;
    }
    return sd_bus_reply_method_return(m, "");
}

int service::on_read_all(sd_bus_message* m, void* user, sd_bus_error*) {
    auto& s = *static_cast<service*>(user);
    std::vector<std::string> namespaces;
    const char* ns = nullptr;
    int r = sd_bus_message_enter_container(m, 'a', "s");
    if (r < 0)
        return r;
    while ((r = sd_bus_message_read(m, "s", &ns)) > 0)
        namespaces.emplace_back(ns);
    if (r < 0)
        return r;
    if ((r = sd_bus_message_exit_container(m)) < 0)
        return r;
    const appearance_values v = s.settings_.values();
    sd_bus_message* reply = nullptr;
    if ((r = sd_bus_message_new_method_return(m, &reply)) < 0)
        return r;
    // The only owner of the reply is this handler (sd_bus_send consumes it on success),
    // so every early return below unrefs it: an append failure otherwise leaks the ref.
    if ((r = sd_bus_message_open_container(reply, 'a', "{sa{sv}}")) < 0) {
        sd_bus_message_unref(reply);
        return r;
    }
    if (namespace_matches(k_appearance_namespace, namespaces)) {
        if ((r = sd_bus_message_open_container(reply, 'e', "sa{sv}")) < 0 ||
            (r = sd_bus_message_append(reply, "s", k_appearance_namespace)) < 0 ||
            (r = sd_bus_message_open_container(reply, 'a', "{sv}")) < 0) {
            sd_bus_message_unref(reply);
            return r;
        }
        const struct {
            const char* key;
            unsigned value;
        } served[] = {{"color-scheme", v.color_scheme}, {"contrast", v.contrast}};
        for (const auto& kv : served) {
            if ((r = sd_bus_message_open_container(reply, 'e', "sv")) < 0 ||
                (r = sd_bus_message_append(reply, "s", kv.key)) < 0 ||
                (r = sd_bus_message_append(reply, "v", "u", kv.value)) < 0 ||
                (r = sd_bus_message_close_container(reply)) < 0) {
                sd_bus_message_unref(reply);
                return r;
            }
        }
        if ((r = sd_bus_message_close_container(reply)) < 0 || // a{sv}
            (r = sd_bus_message_close_container(reply)) < 0) { // {sa{sv}}
            sd_bus_message_unref(reply);
            return r;
        }
    }
    if ((r = sd_bus_message_close_container(reply)) < 0) { // a{sa{sv}}
        sd_bus_message_unref(reply);
        return r;
    }
    return sd_bus_send(nullptr, reply, nullptr);
}

int service::on_read(sd_bus_message* m, void* user, sd_bus_error* err) {
    auto& s = *static_cast<service*>(user);
    const char* ns = nullptr;
    const char* key = nullptr;
    int r = sd_bus_message_read(m, "ss", &ns, &key);
    if (r < 0)
        return r;
    if (std::strcmp(ns, k_appearance_namespace) == 0) {
        const appearance_values v = s.settings_.values();
        if (std::strcmp(key, "color-scheme") == 0)
            return sd_bus_reply_method_return(m, "v", "u", v.color_scheme);
        if (std::strcmp(key, "contrast") == 0)
            return sd_bus_reply_method_return(m, "v", "u", v.contrast);
    }
    // accent-color and reduced-motion land here too: unserved by design, the portal's
    // documented answer for anything unknown (what gtk's backend returns).
    return sd_bus_error_set(err, "org.freedesktop.portal.Error.NotFound", "Requested setting not found");
}

void service::answer(unsigned response, const std::string& uri, const std::uint32_t* colour) {
    if (!req_)
        return;
    sd_bus_message* call = req_->call;
    int r = 0;
    if (response == 0 && !uri.empty()) {
        r = sd_bus_reply_method_return(call, "ua{sv}", 0u, 1, "uri", "s", uri.c_str());
    } else if (response == 0 && colour) {
        const double red = ((*colour >> 16) & 0xFFu) / 255.0;
        const double green = ((*colour >> 8) & 0xFFu) / 255.0;
        const double blue = (*colour & 0xFFu) / 255.0;
        r = sd_bus_reply_method_return(call, "ua{sv}", 0u, 1, "color", "(ddd)", red, green, blue);
    } else {
        r = sd_bus_reply_method_return(call, "ua{sv}", response == 0 ? 2u : response, 0);
    }
    if (r < 0)
        log_portal.warn("could not answer the request: {}", std::strerror(-r));
    log_portal.info("request answered {} in {:.0f} ms{}{}", response, now_ms() - req_->started_ms,
                    uri.empty() ? "" : " uri=", uri.c_str());
    sd_bus_message_unref(call);
    sd_bus_slot_unref(req_->slot);
    // The overlay before the connection it draws on.
    req_->ov.reset();
    req_->wl.reset();
    req_.reset();
}

void service::save_and_answer(const image& img, const char* what) {
    if (img.empty()) {
        answer(2);
        return;
    }
    const double t0 = now_ms();
    const std::string path = save_screenshot(img, req_->interactive || req_->target == 2u || req_->target == 4u);
    if (path.empty()) {
        answer(2);
        return;
    }
    log_portal.info("screenshot ({}) {}x{} written to {} in {:.0f} ms", what, img.width, img.height,
                    path.c_str(), now_ms() - t0);
    answer(0, file_uri(path));
}

void service::start() {
    request_state& q = *req_;
    if (seat_session_locked()) {
        log_portal.info("the session is locked: nothing is captured");
        answer(2);
        return;
    }
    lx::result<std::unique_ptr<desktop>> wl = desktop::connect();
    if (!wl.ok()) {
        log_portal.error(wl.get_error());
        answer(2);
        return;
    }
    q.wl = std::move(wl.value());
    const bool window_target = q.what == request_state::kind::screenshot && q.target == 2u;
    if (window_target) {
        // The user chooses a window; it is captured on its own once chosen.
        std::vector<chooser_entry> entries;
        for (const auto& t : q.wl->toplevels()) {
            if (t->closed || t->identifier.empty())
                continue;
            chooser_entry e;
            e.type = chooser_entry::kind::window;
            e.title = t->title.empty() ? (t->app_id.empty() ? "Untitled window" : t->app_id) : t->title;
            e.detail = t->app_id;
            e.line = t->identifier;
            q.window_ids.push_back(t->identifier);
            entries.push_back(std::move(e));
        }
        if (entries.empty()) {
            log_portal.warn("window screenshot: no window to choose from");
            answer(2);
            return;
        }
        q.ov = std::make_unique<overlay>(*q.wl);
        if (auto r = q.ov->start_choose(std::move(entries), "Take a screenshot of a window"); !r.ok()) {
            log_portal.error(r.get_error());
            answer(2);
        }
        return;
    }
    lx::result<std::vector<output_shot>> shots = q.wl->capture_outputs(false, k_capture_timeout_ms);
    if (!shots.ok()) {
        log_portal.error(shots.get_error());
        answer(2);
        return;
    }
    q.shots = std::move(shots.value());
    if (q.what == request_state::kind::screenshot && !q.interactive && (q.target == 0u || q.target == 1u)) {
        const lx::rect2i all = layout_bounds(q.shots);
        save_and_answer(compose(q.shots, all, compose_scale(q.shots, all)), "all outputs");
        return;
    }
    q.ov = std::make_unique<overlay>(*q.wl);
    const lx::result<void> started =
        q.what == request_state::kind::pick ? q.ov->start_pick(q.shots) : q.ov->start_select(q.shots);
    if (!started.ok()) {
        log_portal.error(started.get_error());
        answer(2);
    }
}

void service::complete_overlay() {
    request_state& q = *req_;
    const overlay_result res = q.ov->result();
    switch (res.what) {
    case overlay_result::kind::pending: return;
    case overlay_result::kind::cancelled: answer(1); return;
    case overlay_result::kind::failed:
        log_portal.warn("overlay failed: {}", res.reason);
        answer(2);
        return;
    case overlay_result::kind::colour: {
        const std::uint32_t c = res.colour;
        log_portal.info("colour picked #{:06X}", c & 0xFFFFFFu);
        answer(0, {}, &c);
        return;
    }
    case overlay_result::kind::choice: {
        if (res.choice < 0 || res.choice >= static_cast<int>(q.window_ids.size())) {
            answer(2);
            return;
        }
        const std::string id = q.window_ids[static_cast<std::size_t>(res.choice)];
        // The list goes before the capture, so the window is not shot under it (a window
        // capture never includes other surfaces anyway).
        q.ov.reset();
        lx::result<image> img = q.wl->capture_toplevel(id, false, k_capture_timeout_ms);
        if (!img.ok()) {
            log_portal.error(img.get_error());
            answer(2);
            return;
        }
        save_and_answer(img.value(), "window");
        return;
    }
    case overlay_result::kind::all: {
        const lx::rect2i all = layout_bounds(q.shots);
        save_and_answer(compose(q.shots, all, compose_scale(q.shots, all)), "all outputs");
        return;
    }
    case overlay_result::kind::output: {
        const output_shot& s = q.shots[static_cast<std::size_t>(res.output)];
        save_and_answer(compose(q.shots, s.logical, shot_scale(s)), "output");
        return;
    }
    case overlay_result::kind::area:
        save_and_answer(compose(q.shots, res.area, compose_scale(q.shots, res.area)), "area");
        return;
    }
}

void service::emit_setting_changed(const char* key, unsigned value) {
    const int r = sd_bus_emit_signal(bus_, k_object_path, "org.freedesktop.impl.portal.Settings",
                                     "SettingChanged", "ssv", k_appearance_namespace, key, "u", value);
    if (r < 0)
        log_portal.warn("could not emit SettingChanged: {}", std::strerror(-r));
}

void service::after_events() {
    if (req_ && req_->closed) {
        answer(2);
        return;
    }
    if (!req_ || !req_->wl)
        return;
    if (req_->wl->broken()) {
        log_portal.warn("the Wayland connection broke during a request");
        answer(2);
        return;
    }
    if (!req_->ov)
        return;
    req_->ov->update();
    if (req_->ov->done())
        complete_overlay();
}

int service::run() {
    // The overlay builds an lx.ui tree on an lx.ui.host context, and the engine asserts UI
    // affinity in debug builds (`assert_affinity` aborts) — this D-Bus thread *is* the one
    // that runs the overlay's frames, so it is the UI thread of this process. Without the
    // claim, every interactive Screenshot in a debug build aborted inside `surface::create`.
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    int r = sd_bus_open_user(&bus_);
    if (r < 0) {
        log_portal.error("cannot connect to the session bus: {}", std::strerror(-r));
        return 1;
    }
    r = sd_bus_add_object_vtable(bus_, &object_slot_, k_object_path, "org.freedesktop.impl.portal.Screenshot",
                                 k_screenshot_vtable, this);
    if (r < 0) {
        log_portal.error("cannot export the Screenshot object: {}", std::strerror(-r));
        return 1;
    }
    r = sd_bus_add_object_vtable(bus_, &settings_slot_, k_object_path, "org.freedesktop.impl.portal.Settings",
                                 k_settings_vtable, this);
    if (r < 0) {
        log_portal.error("cannot export the Settings object: {}", std::strerror(-r));
        return 1;
    }
    r = sd_bus_match_signal(bus_, &match_slot_, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                            "org.freedesktop.DBus", "NameLost", on_name_lost, this);
    if (r < 0)
        log_portal.warn("cannot watch for losing the bus name: {}", std::strerror(-r));
    const uint64_t flags = SD_BUS_NAME_ALLOW_REPLACEMENT | (options_.replace ? SD_BUS_NAME_REPLACE_EXISTING : 0);
    r = sd_bus_request_name(bus_, k_bus_name, flags);
    if (r < 0) {
        log_portal.error("cannot own {}: {}{}", k_bus_name, std::strerror(-r),
                         options_.replace ? "" : " (another instance? -r replaces it)");
        return 1;
    }
    log_portal.info("serving {} (Screenshot v{}, targets 0x{:x}) on display {}", k_bus_name,
                    k_screenshot_version, k_screenshot_targets,
                    std::getenv("WAYLAND_DISPLAY") ? std::getenv("WAYLAND_DISPLAY") : "(unset)");
    log_portal.info("settings: {} color-scheme={} contrast={} (watched: {})", k_appearance_namespace,
                    settings_.values().color_scheme, settings_.values().contrast,
                    settings_.fd() >= 0 ? 1 : 0);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    const int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    signal(SIGPIPE, SIG_IGN);

    int status = 0;
    while (!quit_) {
        for (;;) {
            r = sd_bus_process(bus_, nullptr);
            if (r < 0) {
                log_portal.error("D-Bus processing failed: {}", std::strerror(-r));
                quit_ = true;
                status = 1;
                break;
            }
            if (r == 0)
                break;
        }
        if (quit_)
            break;
        after_events();
        pollfd fds[5]{};
        nfds_t n = 0;
        fds[n++] = {sd_bus_get_fd(bus_), static_cast<short>(sd_bus_get_events(bus_)), 0};
        fds[n++] = {sfd, POLLIN, 0};
        bool with_wl = false;
        if (req_ && req_->wl && req_->wl->prepare()) {
            fds[n++] = {req_->wl->fd(), POLLIN, 0};
            with_wl = true;
        } else if (req_ && req_->wl) {
            after_events(); // broken: answers 2
            continue;
        }
        // The overlay's ui connection (its surfaces' frames and input): flushed here, its
        // fd polled beside the raw one.
        bool with_ui = false;
        if (req_ && req_->ov) {
            if (!req_->ov->pump_ui()) {
                after_events();
                continue;
            }
            const int ufd = req_->ov->ui_fd();
            if (ufd >= 0) {
                fds[n++] = {ufd, POLLIN, 0};
                with_ui = true;
            }
            // What pump_ui just dispatched (a configure, a frame callback) may need a
            // frame before the sleep — and the frame's commit a flush after that: with
            // nothing else waking the poll, both are the difference between an overlay
            // and a deadlock.
            after_events();
            // after_events may have completed the request (a key the dispatch above
            // delivered: Enter, Esc) and with it answered — destroying the overlay and
            // resetting req_. Re-checked: this used to dereference the null req_ (a
            // SIGSEGV at exactly this point, coredump 2575731), which dropped the bus
            // name mid-run and let a stale D-Bus-activated backend take the interface.
            if (req_ && req_->ov)
                (void)req_->ov->pump_ui();
        }
        // The configuration watch (Settings): last, so the request fds keep their indices
        // above; its own index depends on which of them are armed.
        nfds_t cfg_idx = 0;
        bool with_cfg = false;
        if (const int cfd = settings_.fd(); cfd >= 0) {
            cfg_idx = n;
            fds[n++] = {cfd, POLLIN, 0};
            with_cfg = true;
        }
        uint64_t usec = UINT64_MAX;
        int timeout = -1;
        if (sd_bus_get_timeout(bus_, &usec) >= 0 && usec != UINT64_MAX) {
            timespec ts{};
            clock_gettime(CLOCK_MONOTONIC, &ts);
            const uint64_t now = static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
            timeout = usec > now ? static_cast<int>((usec - now + 999) / 1000) : 0;
        }
        if (poll(fds, n, timeout) < 0 && errno != EINTR) {
            status = 1;
            break;
        }
        if (fds[1].revents & POLLIN) {
            signalfd_siginfo si{};
            if (read(sfd, &si, sizeof si) > 0) {
                log_portal.info("signal {}: exiting", si.ssi_signo);
                quit_ = true;
            }
        }
        if (with_wl && req_ && req_->wl && (fds[2].revents & (POLLIN | POLLHUP | POLLERR))) {
            (void)req_->wl->dispatch_readable();
            after_events();
        }
        if (with_ui && req_ && req_->ov && (fds[3].revents & (POLLIN | POLLHUP | POLLERR))) {
            (void)req_->ov->pump_ui();
            after_events();
        }
        if (with_cfg && (fds[cfg_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            // Re-read the layers and compare: SettingChanged goes out only for what the
            // served values actually flipped.
            const appearance_flip f = settings_.poll_changed();
            const appearance_values v = settings_.values();
            if (f.color_scheme)
                emit_setting_changed("color-scheme", v.color_scheme);
            if (f.contrast)
                emit_setting_changed("contrast", v.contrast);
        }
    }
    if (req_)
        answer(2);
    if (sfd >= 0)
        close(sfd);
    return status;
}


int run_service(const service_options& options) {
    service s{options};
    return s.run();
}

#else

int run_service(const service_options&) {
    log_portal.error(lx::not_implemented("lx::portal::run_service"));
    return 2;
}

#endif

int run_chooser(std::string_view input, std::string& chosen) {
    // The chooser's list is an lx.ui overlay on an lx.ui.host context: this thread drives it,
    // so it holds UI affinity (the engine asserts it, and a debug build aborts without it).
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    std::vector<chooser_entry> entries = parse_chooser_input(input);
    if (seat_session_locked()) {
        // The list would sit under the lock screen; nothing is shared while locked.
        log_portal.info("chooser: the session is locked: declined");
        return 1;
    }
    if (entries.empty()) {
        log_portal.warn("chooser: nothing to choose from");
        return 1;
    }
    lx::result<std::unique_ptr<desktop>> wl = desktop::connect();
    if (!wl.ok()) {
        log_portal.error(wl.get_error());
        return 2;
    }
    std::unique_ptr<desktop> d = std::move(wl.value());
    // What a person recognises: a window's application rather than its identifier, an
    // output's description only when it says more than its name.
    for (chooser_entry& e : entries) {
        if (e.type == chooser_entry::kind::window) {
            std::string app;
            for (const auto& t : d->toplevels())
                if (!t->closed && t->identifier == e.detail)
                    app = t->app_id;
            e.detail = app;
        } else if (e.type == chooser_entry::kind::monitor && e.detail == e.title) {
            e.detail.clear();
        }
    }
    overlay_result res;
    {
        overlay ov{*d};
        if (auto r = ov.start_choose(entries, "Choose what to share"); !r.ok()) {
            log_portal.error(r.get_error());
            return 2;
        }
        while (!ov.done()) {
            ov.update();
            if (!ov.pump(-1)) {
                log_portal.warn("chooser: the Wayland connection broke");
                return 2;
            }
        }
        res = ov.result();
    }
    if (res.what != overlay_result::kind::choice || res.choice < 0 ||
        res.choice >= static_cast<int>(entries.size())) {
        log_portal.info("chooser: declined");
        return res.what == overlay_result::kind::failed ? 2 : 1;
    }
    chosen = entries[static_cast<std::size_t>(res.choice)].line;
    log_portal.info("chooser: chose '{}'", chosen.c_str());
    return 0;
}

} // namespace lx::portal
