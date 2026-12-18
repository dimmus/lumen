// The panel's tray (:tray, ADR-014 §5.1 — the whole tray_service moved from the shell, the
// watcher and host names becoming lumen-panel's in opt-in sessions): the pure parts in
// lx::panel (registration strings in both forms, the watcher's registry — dedup, an owner
// leaving, the 32-item cap —, IconPixmap conversion, dbusmenu entries), a GetLayout reply
// parsed over a socketpair, the exported watcher's methods, properties and signals with the
// names requested from a stub bus driver (RequestName answered primary → the panel owns
// org.kde.StatusNotifierWatcher), the host reading an item's properties (GetAll answered by
// the other end), a menu Event sent with no reply expected (to a menu app that never
// answers: no reply slot parked) — and the owner-change cases §5.1 pins: queued behind
// another watcher (host-only, its items followed), a new owner re-registering the host and
// re-reading the listing, and the takeover, where the item re-registers (as it does today
// when the shell restarts) and lands exactly once.
//
// Harness: the same socketpair arrangement as test_panel_bell's — the panel end holds the
// user_bus and the tray_service, the other end is "the world": the bus driver (RequestName/
// ReleaseName answered by a flag), the other watcher (its listing and host registrations)
// and the StatusNotifierItem. The world's emissions carry a per-message sender stamp
// (sd_bus_message_set_sender — on a direct connection nothing stamps senders), so the
// service's matches fire: the driver's NameOwnerChanged as org.freedesktop.DBus, the other
// watcher's signals as org.kde.StatusNotifierWatcher. Every panel-side path is asynchronous
// (request_name_async, call_method_async), so one thread interleaves: drain the world,
// process the bus, after_dispatch.
//
// No loop source lands with the partition itself (the service's fd joins panel_app run()'s
// sweep when the strip's tray cells land); the stimulus direction above — the bus's
// messages driving the service without any timer — is this file's pin, as the TODO
// wake-discipline family requires for whatever loop wiring follows.
#include "lumen_test.hpp"

#ifdef LUMEN_HAS_LOGIND
#include <sys/socket.h>

#include <systemd/sd-bus.h>
#endif

import std;
import lx.foundation;
import lx.runtime;
import lx.shell.panel;
import lx.shell.shared;

namespace {

using namespace lx::panel;
using lx::shell::k_menu_min_w;
using lx::shell::k_menu_pad;
using lx::shell::k_menu_row_h;
using lx::shell::k_menu_separator_h;
using lx::shell::layout_menu;
using lx::shell::menu_label;
using lx::shell::menu_rows;

} // namespace

LUMEN_TEST(service_strings) {
    std::string bus, path;
    LUMEN_CHECK(parse_sni_service("org.kde.StatusNotifierItem-12-1", ":1.5", bus, path));
    LUMEN_CHECK(bus == "org.kde.StatusNotifierItem-12-1" && path == "/StatusNotifierItem");
    // libappindicator registers its object path: the item is the caller's.
    LUMEN_CHECK(parse_sni_service("/org/ayatana/NotificationItem/x", ":1.5", bus, path));
    LUMEN_CHECK(bus == ":1.5" && path == "/org/ayatana/NotificationItem/x");
    LUMEN_CHECK(!parse_sni_service("/org/x", "", bus, path));
    // The watcher's own listing form ("bus/path").
    LUMEN_CHECK(parse_sni_service(":1.9/org/x/Item", "", bus, path) && bus == ":1.9" &&
                path == "/org/x/Item");
    LUMEN_CHECK(!parse_sni_service("", ":1.5", bus, path));
    LUMEN_CHECK(!parse_sni_service("nodots", ":1.5", bus, path));
    LUMEN_CHECK(!parse_sni_service("bad name!/x", ":1.5", bus, path));
}

LUMEN_TEST(registry) {
    sni_registry r;
    LUMEN_CHECK(r.add_item(":1.5/StatusNotifierItem"));
    LUMEN_CHECK(!r.add_item(":1.5/StatusNotifierItem"));
    LUMEN_CHECK(r.add_item(":1.5/other"));
    LUMEN_CHECK(r.add_item(":1.6/StatusNotifierItem"));
    const std::vector<std::string> gone = r.remove_bus(":1.5");
    LUMEN_CHECK(gone.size() == 2 && r.items().size() == 1 &&
                r.items()[0] == ":1.6/StatusNotifierItem");
    LUMEN_CHECK(r.remove_item(":1.6/StatusNotifierItem") && r.items().empty());
    for (unsigned i = 0; i < k_max_tray_items; ++i)
        LUMEN_CHECK(r.add_item(":1." + std::to_string(100 + i) + "/i"));
    LUMEN_CHECK(!r.add_item(":1.999/i")); // bounded at 32 (§3.5's cap)
    LUMEN_CHECK(!r.host_registered() && r.add_host("h") && !r.add_host("h") && r.host_registered());
    LUMEN_CHECK(r.remove_host("h") && !r.host_registered());
}

LUMEN_TEST(pixmaps) {
    // 2x1: opaque red, then half-transparent white (A, R, G, B bytes).
    const std::uint8_t data[] = {0xFF, 0xFF, 0x00, 0x00, 0x80, 0xFF, 0xFF, 0xFF};
    sni_pixmap p;
    LUMEN_CHECK(convert_sni_pixmap(2, 1, data, p));
    LUMEN_CHECK(p.argb.size() == 2 && p.argb[0] == 0xFFFF0000u && p.argb[1] == 0x80808080u);
    LUMEN_CHECK(!convert_sni_pixmap(2, 2, data, p)); // short
    LUMEN_CHECK(!convert_sni_pixmap(0, 1, data, p));
    std::vector<sni_pixmap> set(3);
    set[0].width = set[0].height = 16;
    set[1].width = set[1].height = 22;
    set[2].width = set[2].height = 48;
    LUMEN_CHECK(choose_pixmap(set, 20) == &set[1]);
    LUMEN_CHECK(choose_pixmap(set, 22) == &set[1]);
    LUMEN_CHECK(choose_pixmap(set, 16) == &set[0]);
    LUMEN_CHECK(choose_pixmap(set, 64) == &set[2]);
    LUMEN_CHECK(choose_pixmap({}, 16) == nullptr);
    // Fitted into the size asked for.
    sni_pixmap red;
    std::vector<std::uint8_t> px(22 * 22 * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = 0xFF;
        px[i + 1] = 0xFF;
    }
    LUMEN_CHECK(convert_sni_pixmap(22, 22, px, red));
    std::vector<std::uint32_t> icon;
    pixmap_to_icon(red, 16, icon);
    LUMEN_CHECK(icon.size() == 256 && icon[8 * 16 + 8] == 0xFFFF0000u);
}

LUMEN_TEST(menu_labels_and_layout) {
    int mn = -1;
    LUMEN_CHECK(menu_label("_Open", &mn) == "Open" && mn == 0);
    LUMEN_CHECK(menu_label("Save __As", &mn) == "Save _As" && mn == -1);
    LUMEN_CHECK(menu_label("E_xit", &mn) == "Exit" && mn == 1);
    dbusmenu_props p{};
    p.label = "_Toggle";
    p.toggle_type = "checkmark";
    p.toggle_state = 1;
    lx::shell::menu_entry e = dbusmenu_entry(7, p);
    LUMEN_CHECK(e.id == 7 && e.toggle_kind == lx::shell::menu_entry::toggle::check && e.toggled);
    p.toggle_type = "radio";
    p.toggle_state = 0;
    LUMEN_CHECK(dbusmenu_entry(1, p).toggle_kind == lx::shell::menu_entry::toggle::radio &&
                !dbusmenu_entry(1, p).toggled);
    std::vector<lx::shell::menu_entry> items(3);
    items[0].label = "_Open";
    items[1].separator = true;
    items[2].label = "Quit";
    menu_rows rows{};
    layout_menu(
        items, [](const char* s, void*) { return static_cast<int>(std::strlen(s)) * 7; }, nullptr,
        rows);
    LUMEN_CHECK(rows.count == 3 && rows.width == k_menu_min_w);
    LUMEN_CHECK(rows.row[1].height == k_menu_separator_h &&
                rows.row[2].y == rows.row[1].y + k_menu_separator_h);
    LUMEN_CHECK(rows.height == 2 * k_menu_pad + 2 * k_menu_row_h + k_menu_separator_h);
}

#ifdef LUMEN_HAS_LOGIND

namespace {

constexpr const char* k_watcher = "org.kde.StatusNotifierWatcher";
constexpr const char* k_watcher_path = "/StatusNotifierWatcher";

// The world's state (the other end of the pair): what its stub driver answers, what its
// stub watcher has listed and how often a host registered with it.
struct world {
    bool primary = false;     // RequestName answers 1 (primary) when true, else 2 (queued)
    unsigned host_regs = 0;   // RegisterStatusNotifierHost calls on the stub watcher
    const char* listing[4]{}; // RegisteredStatusNotifierItems (the stub watcher's)
    unsigned listing_n = 0;
};

// What the panel's watcher signalled, recorded at the world's end.
std::vector<std::string> g_signals;
[[nodiscard]] bool recorded(const std::string& s) {
    return std::find(g_signals.begin(), g_signals.end(), s) != g_signals.end();
}
int on_panel_signal(sd_bus_message* m, void*, sd_bus_error*) {
    std::string s = sd_bus_message_get_member(m);
    const char* arg = nullptr;
    if (sd_bus_message_read(m, "s", &arg) > 0 && arg)
        s += std::string{" "} + arg;
    g_signals.push_back(s);
    return 0;
}

// ── the world's stub driver ──────────────────────────────────────────────────

int driver_list_names(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "as", 1, ":1.0");
}

int driver_request_name(sd_bus_message* m, void* userdata, sd_bus_error*) {
    const char* name = nullptr;
    std::uint32_t flags = 0;
    if (sd_bus_message_read(m, "su", &name, &flags) < 0)
        return -1;
    auto& w = *static_cast<world*>(userdata);
    return sd_bus_reply_method_return(m, "u", w.primary ? 1u : 2u);
}

int driver_release_name(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "");
}

// The panel end is a bus client (sd_bus_set_bus_client — its RequestName must be one),
// so the driver machinery it starts with lands here too: Hello and the matches.
int driver_hello(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "s", ":1.0");
}

int driver_add_match(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "");
}

const sd_bus_vtable k_driver_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Hello", "", "s", driver_hello, 0),
    SD_BUS_METHOD("ListNames", "", "as", driver_list_names, 0),
    SD_BUS_METHOD("RequestName", "su", "u", driver_request_name, 0),
    SD_BUS_METHOD("ReleaseName", "s", "", driver_release_name, 0),
    SD_BUS_METHOD("AddMatch", "s", "", driver_add_match, 0),
    SD_BUS_METHOD("RemoveMatch", "s", "", driver_add_match, 0),
    SD_BUS_VTABLE_END,
};

// ── the world's stub watcher (the other one, when the panel's is queued) ─────

int stub_register_host(sd_bus_message* m, void* userdata, sd_bus_error*) {
    ++static_cast<world*>(userdata)->host_regs;
    return sd_bus_reply_method_return(m, "");
}

int stub_items(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply,
               void* userdata, sd_bus_error*) {
    auto& w = *static_cast<world*>(userdata);
    int r = sd_bus_message_open_container(reply, 'a', "s");
    for (unsigned i = 0; r >= 0 && i < w.listing_n; ++i)
        r = sd_bus_message_append(reply, "s", w.listing[i]);
    if (r >= 0)
        r = sd_bus_message_close_container(reply);
    return r;
}

const sd_bus_vtable k_stub_watcher_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", stub_register_host, 0),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", stub_items, 0, 0),
    SD_BUS_VTABLE_END,
};

// ── the world's StatusNotifierItem (its properties, read by the host's GetAll) ──

int item_prop(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*,
              sd_bus_error*) {
    const std::string p{property};
    if (p == "Id")
        return sd_bus_message_append(reply, "s", "probe-id");
    if (p == "Title")
        return sd_bus_message_append(reply, "s", "Probe title");
    if (p == "Status")
        return sd_bus_message_append(reply, "s", "NeedsAttention");
    if (p == "IconName")
        return sd_bus_message_append(reply, "s", "probe-icon");
    if (p == "ItemIsMenu")
        return sd_bus_message_append(reply, "b", 0);
    if (p == "Menu")
        return sd_bus_message_append(reply, "o", "/MenuBar");
    if (p == "ToolTip") {
        int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
        if (r >= 0)
            r = sd_bus_message_append(reply, "s", "");
        if (r >= 0)
            r = sd_bus_message_open_container(reply, 'a', "(iiay)");
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        if (r >= 0)
            r = sd_bus_message_append(reply, "ss", "Tip", "<b>tip</b> text");
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        return r;
    }
    if (p == "IconPixmap") {
        int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
        const std::uint8_t px[] = {0xFF, 0x00, 0xFF, 0x00};
        if (r >= 0)
            r = sd_bus_message_append(reply, "(iiay)", 1, 1, 4, px[0], px[1], px[2], px[3]);
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        return r;
    }
    return sd_bus_message_append(reply, "s", "");
}

const sd_bus_vtable k_item_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Id", "s", item_prop, 0, 0),
    SD_BUS_PROPERTY("Title", "s", item_prop, 0, 0),
    SD_BUS_PROPERTY("Status", "s", item_prop, 0, 0),
    SD_BUS_PROPERTY("IconName", "s", item_prop, 0, 0),
    SD_BUS_PROPERTY("IconPixmap", "a(iiay)", item_prop, 0, 0),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", item_prop, 0, 0),
    SD_BUS_PROPERTY("ItemIsMenu", "b", item_prop, 0, 0),
    SD_BUS_PROPERTY("Menu", "o", item_prop, 0, 0),
    SD_BUS_PROPERTY("IconThemePath", "s", item_prop, 0, 0),
    SD_BUS_VTABLE_END,
};

// ── the world's dbusmenu (com.canonical.dbusmenu at the item's Menu path) ─────

// What the world's menu took in. It never answers: the menu app that hangs.
struct menu_probe {
    unsigned events = 0;
    std::int32_t id = 0;
    std::string type;
    std::uint64_t serial = 0;    // the call's, for a reply sent anyway
    bool reply_expected = false; // the call's flag, read on arrival
};

int menu_take_event(sd_bus_message* m, void* userdata, sd_bus_error*) {
    auto& p = *static_cast<menu_probe*>(userdata);
    const char* type = nullptr;
    if (sd_bus_message_read(m, "is", &p.id, &type) < 0 || sd_bus_message_skip(m, "v") < 0)
        return -1;
    p.type = type ? type : "";
    ++p.events;
    (void)sd_bus_message_get_cookie(m, &p.serial);
    p.reply_expected = sd_bus_message_get_expect_reply(m) > 0;
    // The reply is this handler's to send and it never does (a 0 would have sd-bus answer
    // the caller itself).
    return 1;
}

const sd_bus_vtable k_menu_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Event", "isvu", "", menu_take_event, 0),
    SD_BUS_VTABLE_END,
};

// ── the pair ─────────────────────────────────────────────────────────────────

/// A socketpair pair of connections: the panel's end (a user_bus and its tray_service) and
/// the world's end (driver + stub watcher + item; the tests add the vtables). `step()`
/// interleaves the two ends — every panel-side path here is asynchronous, so one thread
/// drives both — until `pred` holds or the round budget passes. The world's emissions use
/// per-message sender stamps (see the file header).
struct rig {
    world w;
    menu_probe menu; // the world's dbusmenu: what its Event took in
    sd_bus* server = nullptr;
    sd_bus* client = nullptr;
    sd_bus_slot* driver_slot = nullptr;
    sd_bus_slot* stub_watcher_slot = nullptr;
    sd_bus_slot* item_slot = nullptr;
    sd_bus_slot* menu_slot = nullptr;
    sd_bus_slot* signals_slot = nullptr;
    lx::shell::user_bus bus;
    tray_service tray;

    rig() {
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
            throw lumen_test::assertion_error("socketpair");
        sd_id128_t id{};
        (void)sd_id128_randomize(&id);
        sd_bus_new(&server);
        sd_bus_set_fd(server, fds[0], fds[0]);
        sd_bus_set_server(server, 1, id);
        sd_bus_start(server);
        sd_bus_new(&client);
        sd_bus_set_fd(client, fds[1], fds[1]);
        // A bus client: its name requests and match installs go to the driver (the
        // world's stub answers them).
        LUMEN_CHECK(sd_bus_set_bus_client(client, 1) >= 0);
        sd_bus_start(client);
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &driver_slot, "/org/freedesktop/DBus",
                                             "org.freedesktop.DBus", k_driver_vtable, &w) >= 0);
        // The world listens for the panel watcher's signals (they arrive unstamped: a
        // match without a sender component).
        LUMEN_CHECK(sd_bus_add_match(server, &signals_slot,
                                     "type='signal',interface='org.kde.StatusNotifierWatcher'",
                                     on_panel_signal, nullptr) >= 0);
        bus.adopt(client);
    }

    ~rig() {
        tray.detach();
        sd_bus_slot_unref(signals_slot);
        sd_bus_slot_unref(item_slot);
        sd_bus_slot_unref(menu_slot);
        sd_bus_slot_unref(stub_watcher_slot);
        sd_bus_slot_unref(driver_slot);
        sd_bus_flush_close_unref(client);
        sd_bus_flush_close_unref(server);
    }

    /// The stub watcher exists (the world's other watcher, /StatusNotifierWatcher).
    void add_stub_watcher() {
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &stub_watcher_slot, k_watcher_path, k_watcher,
                                             k_stub_watcher_vtable, &w) >= 0);
    }

    /// The world's StatusNotifierItem at /StatusNotifierItem (its bus name is the
    /// registration's — the host's GetAll dispatches by path and interface alone).
    void add_item() {
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &item_slot, "/StatusNotifierItem",
                                             "org.kde.StatusNotifierItem", k_item_vtable,
                                             nullptr) >= 0);
    }

    /// The world's dbusmenu at /MenuBar (the item's Menu property): it takes Events in and
    /// never answers.
    void add_menu() {
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &menu_slot, "/MenuBar",
                                             "com.canonical.dbusmenu", k_menu_vtable, &menu) >= 0);
    }

    /// Emits `member` on the world's end as `sender` (null: unstamped), with one string
    /// argument when `arg` is given.
    void emit(const char* sender, const char* path, const char* iface, const char* member,
              const char* arg) {
        sd_bus_message* m = nullptr;
        LUMEN_CHECK(sd_bus_message_new_signal(server, &m, path, iface, member) >= 0);
        int r = arg ? sd_bus_message_append(m, "s", arg) : 0;
        if (r >= 0 && sender)
            r = sd_bus_message_set_sender(m, sender);
        if (r >= 0)
            r = sd_bus_send(server, m, nullptr);
        sd_bus_message_unref(m);
        LUMEN_CHECK(r >= 0);
    }

    void name_owner_changed(const char* old_owner, const char* new_owner) {
        sd_bus_message* m = nullptr;
        LUMEN_CHECK(sd_bus_message_new_signal(server, &m, "/org/freedesktop/DBus",
                                              "org.freedesktop.DBus", "NameOwnerChanged") >= 0);
        int r = sd_bus_message_append(m, "sss", k_watcher, old_owner, new_owner);
        if (r >= 0)
            r = sd_bus_message_set_sender(m, "org.freedesktop.DBus");
        if (r >= 0)
            r = sd_bus_send(server, m, nullptr);
        sd_bus_message_unref(m);
        LUMEN_CHECK(r >= 0);
    }

    /// One interleaved round: drain the world, process the bus, run after_dispatch.
    void step() {
        for (int i = 0; i < 64; ++i)
            if (sd_bus_process(server, nullptr) <= 0)
                break;
        bus.process();
        tray.after_dispatch();
    }

    /// Steps until `pred` holds or ~the round budget passes (false: a hang would spin
    /// forever, so every wait is bounded).
    template <typename F>
    bool settle(F&& pred, int rounds = 4000) {
        for (int i = 0; i < rounds; ++i) {
            if (pred())
                return true;
            step();
        }
        return pred();
    }
};

// A method call from the world at the panel's watcher, its reply awaited via settle and
// (when the test reads it) kept.
struct msg_box {
    bool done = false;
    std::string error;
    sd_bus_message* msg = nullptr;
    ~msg_box() { sd_bus_message_unref(msg); }
};
int on_reply(sd_bus_message* m, void* data, sd_bus_error*) {
    auto* box = static_cast<msg_box*>(data);
    box->done = true;
    if (sd_bus_message_is_method_error(m, nullptr))
        box->error = sd_bus_message_get_error(m)->name;
    else
        box->msg = sd_bus_message_ref(m);
    return 0;
}

bool call_register_item(rig& r, const char* service, msg_box& box) {
    box = {};
    return sd_bus_call_method_async(r.server, nullptr, k_watcher, k_watcher_path, k_watcher,
                                    "RegisterStatusNotifierItem", on_reply, &box, "s",
                                    service) >= 0;
}

// ── a GetLayout reply builder (the world's dbusmenu, sealed into a message) ──

int append_layout_item(sd_bus_message* m, int id, const char* label, const char* type,
                       const char* toggle, bool visible) {
    int r = sd_bus_message_open_container(m, 'r', "ia{sv}av");
    if (r >= 0)
        r = sd_bus_message_append(m, "i", id);
    if (r >= 0)
        r = sd_bus_message_open_container(m, 'a', "{sv}");
    if (r >= 0 && label)
        r = sd_bus_message_append(m, "{sv}", "label", "s", label);
    if (r >= 0 && type)
        r = sd_bus_message_append(m, "{sv}", "type", "s", type);
    if (r >= 0 && toggle) {
        r = sd_bus_message_append(m, "{sv}", "toggle-type", "s", toggle);
        if (r >= 0)
            r = sd_bus_message_append(m, "{sv}", "toggle-state", "i", 1);
    }
    if (r >= 0 && !visible)
        r = sd_bus_message_append(m, "{sv}", "visible", "b", 0);
    if (r >= 0)
        r = sd_bus_message_append(m, "{sv}", "unknown-property", "d", 1.5);
    if (r >= 0)
        r = sd_bus_message_close_container(m);
    if (r >= 0)
        r = sd_bus_message_open_container(m, 'a', "v");
    return r;
}

int close_layout_item(sd_bus_message* m) {
    int r = sd_bus_message_close_container(m); // av
    if (r >= 0)
        r = sd_bus_message_close_container(m); // struct
    return r;
}

} // namespace

LUMEN_TEST(dbusmenu_layout) {
    rig r; // the pair only: the reply is built, sealed and parsed, no service attached
    for (int i = 0; i < 8; ++i)
        r.step(); // the authentication done (a connection still authenticating blocks its close)
    sd_bus_message* m = nullptr;
    LUMEN_CHECK(sd_bus_message_new_method_call(r.client, &m, "x.y", "/", "x.y", "M") >= 0);
    LUMEN_CHECK(sd_bus_message_append(m, "u", 7u) >= 0);
    // root(0) { Open(1), Check(2, checkmark), separator(3), hidden(9), More(4) { Sub(5) } }
    LUMEN_CHECK(append_layout_item(m, 0, nullptr, nullptr, nullptr, true) >= 0);
    const auto child = [&](int id, const char* label, const char* type, const char* toggle,
                           bool visible) {
        LUMEN_CHECK(sd_bus_message_open_container(m, 'v', "(ia{sv}av)") >= 0);
        LUMEN_CHECK(append_layout_item(m, id, label, type, toggle, visible) >= 0);
        LUMEN_CHECK(close_layout_item(m) >= 0);
        LUMEN_CHECK(sd_bus_message_close_container(m) >= 0);
    };
    child(1, "_Open", nullptr, nullptr, true);
    child(2, "_Check", nullptr, "checkmark", true);
    child(3, nullptr, "separator", nullptr, true);
    child(9, "Hidden", nullptr, nullptr, false);
    LUMEN_CHECK(sd_bus_message_open_container(m, 'v', "(ia{sv}av)") >= 0);
    LUMEN_CHECK(append_layout_item(m, 4, "_More", nullptr, nullptr, true) >= 0);
    child(5, "_Sub", nullptr, nullptr, true);
    LUMEN_CHECK(close_layout_item(m) >= 0);
    LUMEN_CHECK(sd_bus_message_close_container(m) >= 0);
    LUMEN_CHECK(close_layout_item(m) >= 0);
    LUMEN_CHECK(sd_bus_message_seal(m, 1, 0) >= 0);
    LUMEN_CHECK(sd_bus_message_rewind(m, 1) >= 0);
    lx::shell::menu_entry root{};
    unsigned revision = 0;
    LUMEN_CHECK(parse_dbusmenu_layout(m, root, &revision));
    sd_bus_message_unref(m);
    LUMEN_CHECK(revision == 7 && root.children.size() == 4);
    LUMEN_CHECK(root.children[0].id == 1 && root.children[0].label == "_Open");
    LUMEN_CHECK(root.children[1].toggle_kind == lx::shell::menu_entry::toggle::check &&
                root.children[1].toggled);
    LUMEN_CHECK(root.children[2].separator);
    LUMEN_CHECK(root.children[3].submenu && root.children[3].children.size() == 1 &&
                root.children[3].children[0].id == 5);
}

LUMEN_TEST(watcher_and_host) {
    // The panel owns the watcher name from the start (the driver answers primary): the
    // exported object's methods register an item, the host reads it, the signals go out,
    // and the properties answer as the spec's watchers'.
    rig r;
    r.w.primary = true;
    r.add_item();
    g_signals.clear();
    LUMEN_CHECK(r.tray.attach(r.bus, true));
    // The watcher and host names are ours (the replies crossed the pair).
    LUMEN_CHECK(r.settle([&] { return r.tray.watcher_owned(); }));
    LUMEN_CHECK(r.bus.owns(k_watcher));

    msg_box box;
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-7-1", box));
    LUMEN_CHECK(r.settle([&] { return box.done; }));
    LUMEN_CHECK(box.error.empty());
    LUMEN_CHECK(r.tray.registry().items().size() == 1 &&
                r.tray.registry().items()[0] ==
                    "org.kde.StatusNotifierItem-7-1/StatusNotifierItem");
    LUMEN_CHECK(recorded("StatusNotifierItemRegistered "
                         "org.kde.StatusNotifierItem-7-1/StatusNotifierItem"));
    // The host read the item (GetAll on the world's end, its reply processed here).
    LUMEN_CHECK(
        r.settle([&] { return r.tray.count() == 1 && r.tray.item(0) && r.tray.item(0)->fetched; }));
    const tray_item* it = r.tray.item(0);
    LUMEN_CHECK(it && it->fetched && it->id == "probe-id" && it->title == "Probe title" &&
                it->status == "NeedsAttention" && it->icon_name == "probe-icon" &&
                it->menu_path == "/MenuBar" && it->has_menu() && !it->item_is_menu);
    LUMEN_CHECK(it->tooltip_title == "Tip" && it->tooltip_text == "tip text");
    LUMEN_CHECK(it->icon.size() == 1 && it->icon[0].argb[0] == 0xFF00FF00u);
    // Registered twice: once.
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-7-1", box));
    LUMEN_CHECK(r.settle([&] { return box.done; }));
    LUMEN_CHECK(box.error.empty() && r.tray.count() == 1);
    // A path with no sender (no bus here): refused.
    LUMEN_CHECK(call_register_item(r, "/org/ayatana/x", box));
    LUMEN_CHECK(r.settle([&] { return box.done; }));
    LUMEN_CHECK(!box.error.empty());

    // Properties (the world reads the panel's watcher object).
    msg_box props;
    LUMEN_CHECK(sd_bus_call_method_async(r.server, nullptr, k_watcher, k_watcher_path,
                                         "org.freedesktop.DBus.Properties", "GetAll", on_reply,
                                         &props, "s", k_watcher) >= 0);
    LUMEN_CHECK(r.settle([&] { return props.done && props.msg; }));
    LUMEN_CHECK(props.error.empty());
    bool host = false;
    int version = -1;
    unsigned items = 0;
    LUMEN_CHECK(sd_bus_message_enter_container(props.msg, 'a', "{sv}") > 0);
    while (sd_bus_message_enter_container(props.msg, 'e', "sv") > 0) {
        const char* key = nullptr;
        (void)sd_bus_message_read(props.msg, "s", &key);
        const std::string k{key};
        if (k == "IsStatusNotifierHostRegistered") {
            int b = 0;
            (void)sd_bus_message_read(props.msg, "v", "b", &b);
            host = b != 0;
        } else if (k == "ProtocolVersion") {
            (void)sd_bus_message_read(props.msg, "v", "i", &version);
        } else if (k == "RegisteredStatusNotifierItems") {
            (void)sd_bus_message_enter_container(props.msg, 'v', "as");
            (void)sd_bus_message_enter_container(props.msg, 'a', "s");
            const char* s = nullptr;
            while (sd_bus_message_read(props.msg, "s", &s) > 0)
                ++items;
            (void)sd_bus_message_exit_container(props.msg);
            (void)sd_bus_message_exit_container(props.msg);
        } else {
            (void)sd_bus_message_skip(props.msg, "v");
        }
        (void)sd_bus_message_exit_container(props.msg);
    }
    LUMEN_CHECK(host && version == 0 && items == 1);

    // (An item's change signals are matched by its bus name, which a socketpair has none
    // of: the seat probe checks the refresh on the real bus, as the shell's app-smoke
    // does. No panel loop source lands with the partition — the wake-discipline family's
    // both-directions pin joins the loop wiring it precedes.)
    g_signals.clear();
    r.tray.detach();
    LUMEN_CHECK(!r.tray.watcher_owned() && r.tray.count() == 0);
}

LUMEN_TEST(loop_wake_directions) {
    // The loop wiring the partition's header reserved (ADR-014 §5.1's lumen-panel side):
    // the tray rides the panel's bus fd in a real event_loop, exactly as panel_app's
    // bus_source holds it — and the wake-discipline family's rule pins BOTH directions
    // hermetically. Idle: a quiet pair wakes nothing — the window ends at its deadline
    // with zero pumps (prepare's −1, nothing in the epoll set). Stimulus: the world's
    // RegisterItem wakes the loop, and the registration, the watcher's announcement and
    // the host's GetAll reply all land through loop wakes alone — no manual pump, the
    // service's after_dispatch run by the source's dispatch.
    rig r;
    r.w.primary = true;
    r.add_item();
    g_signals.clear();
    LUMEN_CHECK(r.tray.attach(r.bus, true));
    LUMEN_CHECK(r.settle([&] { return r.tray.watcher_owned(); }));
    // Drain the attach's last exchanges to quiescence, so the idle half reads a quiet fd.
    for (int i = 0; i < 8; ++i)
        r.step();

    lx::runtime::event_loop loop;
    unsigned pumps = 0;
    lx::runtime::fd_source bus_fd{r.bus.fd(), [&] {
                                      r.bus.process();
                                      r.tray.after_dispatch();
                                      ++pumps;
                                      if (r.tray.count() == 1 && r.tray.item(0) &&
                                          r.tray.item(0)->fetched)
                                          loop.quit(0);
                                  }};
    loop.add_source(&bus_fd);
    // The world's end too — its stub answers the host's GetAll, so the full round trip
    // runs on loop wakes alone (in settle() the same interleaving is the manual pump).
    lx::runtime::fd_source world_fd{sd_bus_get_fd(r.server), [&] {
                                        for (int i = 0; i < 64; ++i)
                                            if (sd_bus_process(r.server, nullptr) <= 0)
                                                break;
                                    }};
    loop.add_source(&world_fd);
    lx::runtime::timer_source deadline{200'000'000, [&] { loop.quit(2); }, false};
    deadline.schedule_at(loop.now() + 200'000'000);
    loop.add_source(&deadline);
    LUMEN_CHECK(loop.run() == 2);
    LUMEN_CHECK(pumps == 0);

    msg_box box;
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-9-2", box));
    LUMEN_CHECK(sd_bus_flush(r.server) >= 0); // the queued call goes on the wire
    deadline.schedule_at(loop.now() + 2'000'000'000);
    LUMEN_CHECK(loop.run() == 0);
    LUMEN_CHECK(r.tray.count() == 1 && r.tray.item(0) && r.tray.item(0)->fetched);
    LUMEN_CHECK(pumps >= 2); // the registration's readable, then the GetAll reply's
    LUMEN_CHECK(
        recorded("StatusNotifierItemRegistered org.kde.StatusNotifierItem-9-2/StatusNotifierItem"));
    g_signals.clear();
    r.tray.detach();
}

LUMEN_TEST(menu_event_no_reply_slot) {
    // A menu Event is fire-and-forget — no reply is defined for it — so it goes out with no
    // reply expected and a menu app that never answers parks nothing on the panel's bus.
    // sd_bus_call_async with a callback held a reply slot until the call timeout (the ~25 s
    // default), the deadline user_bus::timeout_ms() hands the panel's poll: one wake to run
    // nothing. Pinned through that accessor — no deadline, before the Event as after it.
    rig r;
    r.w.primary = true;
    r.add_item();
    r.add_menu();
    g_signals.clear();
    LUMEN_CHECK(r.tray.attach(r.bus, true));
    LUMEN_CHECK(r.settle([&] { return r.tray.watcher_owned(); }));
    msg_box box;
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-7-1", box));
    LUMEN_CHECK(
        r.settle([&] { return r.tray.count() == 1 && r.tray.item(0) && r.tray.item(0)->fetched; }));
    const unsigned key = r.tray.item(0)->key;
    const auto quiesce = [&] {
        for (int i = 0; i < 8; ++i)
            r.step();
    };
    quiesce(); // both ends drained: a deadline read below is the Event's alone
    LUMEN_CHECK(r.bus.timeout_ms() == -1);

    r.tray.menu_event(key, 5, "clicked");
    LUMEN_CHECK(r.settle([&] { return r.menu.events == 1; }));
    quiesce();
    LUMEN_CHECK(r.menu.id == 5 && r.menu.type == "clicked");
    const int armed = r.bus.timeout_ms();
    if (armed != -1)
        throw lumen_test::assertion_error(
            std::format("a menu Event to an app that never answers parks a reply deadline on "
                        "the panel's bus: {} ms",
                        armed));
    LUMEN_CHECK(!r.menu.reply_expected); // the flag on the wire

    // A menu app that answers anyway (the flag is a request): sd-bus suppresses the honest
    // reply to such a call, so the stray one is built on a stand-in call carrying the
    // Event's serial. It finds no slot, is dropped, and the bus carries on.
    sd_bus_message* call = nullptr;
    sd_bus_message* stray = nullptr;
    LUMEN_CHECK(sd_bus_message_new_method_call(r.server, &call, "x.y", "/MenuBar",
                                               "com.canonical.dbusmenu", "Event") >= 0);
    int sent = sd_bus_message_seal(call, r.menu.serial, 0);
    if (sent >= 0)
        sent = sd_bus_message_new_method_return(call, &stray);
    sd_bus_message_unref(call);
    if (sent >= 0)
        sent = sd_bus_send(r.server, stray, nullptr);
    sd_bus_message_unref(stray);
    LUMEN_CHECK(sent >= 0);
    r.tray.menu_event(key, 6, "clicked");
    LUMEN_CHECK(r.settle([&] { return r.menu.events == 2; }));
    quiesce();
    LUMEN_CHECK(r.bus.is_open() && r.bus.timeout_ms() == -1);
    g_signals.clear();
    r.tray.detach();
}

LUMEN_TEST(watcher_owner_change_reregistration) {
    // ADR-014 §5.1: "An item re-registers when the watcher's owner changes, as it does
    // today when the shell restarts." The panel's watcher starts queued behind another
    // one (the driver answers in-queue): host only, its items followed from the other
    // watcher's listing — never in the registry of ours. A new owner of the watcher name
    // re-registers the host and re-reads the listing (an owner change is the same
    // stimulus as the first follow). When the name becomes ours (the queued request taken
    // up after a re-attach — the restart), the followed item is dropped and the item's
    // own re-registration lands it exactly once, announced.
    rig r;
    r.add_stub_watcher();
    r.add_item();
    g_signals.clear();
    const char* item_service = "org.kde.StatusNotifierItem-7-1/StatusNotifierItem";
    r.w.listing[0] = item_service;
    r.w.listing_n = 1;

    LUMEN_CHECK(r.tray.attach(r.bus, true));
    // Queued: the host role runs against the other watcher.
    LUMEN_CHECK(r.settle([&] { return r.w.host_regs == 1; }));
    LUMEN_CHECK(!r.tray.watcher_owned());
    LUMEN_CHECK(r.tray.registry().items().empty()); // followed, not ours
    LUMEN_CHECK(
        r.settle([&] { return r.tray.count() == 1 && r.tray.item(0) && r.tray.item(0)->fetched; }));
    LUMEN_CHECK(r.tray.item(0)->id == "probe-id");

    // Another owner takes the watcher name (the old one exited, a new one appeared):
    // the same stimulus again — the host re-registers, the listing is re-read, the item
    // stays one.
    r.name_owner_changed("", ":1.99");
    LUMEN_CHECK(r.settle([&] { return r.w.host_regs == 2; }));
    LUMEN_CHECK(r.tray.count() == 1 && !r.tray.watcher_owned());

    // The owner leaves and nobody has the name yet: nothing changes (still following).
    r.name_owner_changed(":1.99", "");
    LUMEN_CHECK(r.settle([&] { return r.w.host_regs == 2; }));
    LUMEN_CHECK(r.tray.count() == 1 && !r.tray.watcher_owned());

    // The name becomes ours: detach + attach with the driver now answering primary (the
    // restart's shape, the queued request taken up). The followed item is dropped; the
    // registry is empty until the item re-registers itself.
    r.w.primary = true;
    r.tray.detach();
    LUMEN_CHECK(r.tray.attach(r.bus, true));
    LUMEN_CHECK(r.settle([&] { return r.tray.watcher_owned(); }));
    LUMEN_CHECK(r.tray.count() == 0 && r.tray.registry().items().empty());

    // The item sees the watcher's owner change and registers again (libappindicator,
    // KStatusNotifierItem and Qt all do): exactly one item, announced to hosts.
    g_signals.clear();
    msg_box box;
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-7-1", box));
    LUMEN_CHECK(r.settle([&] { return box.done; }));
    LUMEN_CHECK(box.error.empty());
    LUMEN_CHECK(r.tray.registry().items().size() == 1 &&
                r.tray.registry().items()[0] == item_service);
    LUMEN_CHECK(recorded("StatusNotifierItemRegistered " + std::string{item_service}));
    LUMEN_CHECK(
        r.settle([&] { return r.tray.count() == 1 && r.tray.item(0) && r.tray.item(0)->fetched; }));
    LUMEN_CHECK(r.tray.item(0)->id == "probe-id");

    // Registering again after that (the re-registration retry the item's libraries do):
    // still one.
    LUMEN_CHECK(call_register_item(r, "org.kde.StatusNotifierItem-7-1", box));
    LUMEN_CHECK(r.settle([&] { return box.done; }));
    LUMEN_CHECK(r.tray.count() == 1 && r.tray.registry().items().size() == 1);
    g_signals.clear();
}

#endif // LUMEN_HAS_LOGIND

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
